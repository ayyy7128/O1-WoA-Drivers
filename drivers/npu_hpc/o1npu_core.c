/*
 * o1npu_core.c - Freestanding Pure C11 Implementation for XRING O1 NPU Core
 * Zero libc, zero SIMD/FP.
 */

#include "o1npu_core.h"

const uint32_t g_o1npu_opp_mhz[XRING_NPU_OPP_COUNT] = {
    177U,  /* 0x0A8CCE40 Hz */
    355U,  /* 0x1528DEC0 Hz */
    538U,  /* 0x20113A80 Hz */
    855U,  /* 0x32F643C0 Hz */
    1200U, /* 0x47868C00 Hz */
};

int o1npu_is_phys_addr_allowed(uint64_t phys_base, uint32_t offset, uint32_t width) {
    if (width == 0U || width > 8U || (offset & (width - 1U)) != 0U) return 0;
    uint64_t addr = phys_base + (uint64_t)offset;
    uint64_t end  = addr + (uint64_t)width;
    if (end < addr) return 0;

    /* PRJ-060 TrustZone Firewall Hard Blocks:
     *   - NPU Secure CRG: 0xE9C64000..0xE9C6FFFF (0xE9C64800+ raises ESR=0x96000010)
     *   - GPU CRG       : 0xE9E01000..0xE9E01FFF
     *   - PERI CRG >=+0x800 (0xEC001800..0xEC001FFF)
     *   - LPCTRL_GPU >=+0x800 (0xE9E03800..0xE9E03FFF) */
    if (addr < 0xE9C70000ULL && end > 0xE9C64000ULL) return 0;
    if (addr < 0xE9E02000ULL && end > 0xE9E01000ULL) return 0;
    if (addr < 0xEC002000ULL && end > 0xEC001800ULL) return 0;
    if (addr < 0xE9E04000ULL && end > 0xE9E03800ULL) return 0;

    /* Explicit NS-EL1 whitelist for NPU/HPC verified apertures */
    if (addr >= XRING_NPU_VOTE_MNG_BASE && end <= XRING_NPU_VOTE_MNG_BASE + XRING_NPU_VOTE_MNG_SIZE) return 1;
    if (addr >= XRING_LPIS_HWSPINLOCK_BASE && end <= XRING_LPIS_HWSPINLOCK_BASE + XRING_LPIS_HWSPINLOCK_SIZE) return 1;
    if (addr >= XRING_LPIS_ACTRL_BASE && end <= XRING_LPIS_ACTRL_BASE + XRING_LPIS_ACTRL_SIZE) return 1;
    if (addr >= XRING_NPU_SMMU_BASE && end <= XRING_NPU_SMMU_BASE + XRING_NPU_SMMU_MAP_SIZE) return 1;
    if (addr >= XRING_HPC_MBOX_BASE && end <= XRING_HPC_MBOX_BASE + XRING_HPC_MBOX_SIZE) return 1;
    return 0;
}

int o1npu_hwlock_compute(uint32_t global_lock_id, uint32_t mid, O1NPU_HWLOCK_SPEC *out) {
    if (!out || mid > 0xFFU) return -1;
    if (global_lock_id < XRING_HWLOCK_PERI_COUNT ||
        global_lock_id >= XRING_HWLOCK_PERI_COUNT + XRING_HWLOCK_LPIS_COUNT) {
        return -2; /* Must belong to LPIS hwspinlock bank (72..111) */
    }
    uint32_t local_id = global_lock_id - XRING_HWLOCK_PERI_COUNT;
    uint32_t grp = local_id / 8U;
    uint32_t bit = local_id % 8U;

    out->req_off   = grp * 0x0CU;
    out->mid_h_off = out->req_off + 0x04U;
    out->mid_l_off = out->req_off + 0x08U;
    out->req_val   = (1U << (bit + 8U))  | (mid & 0xFFU);
    out->clr_val   = (1U << (bit + 16U)) | (mid & 0xFFU);
    if (bit < 4U) {
        out->use_mid_h = 0U;
        out->mid_shift = bit * 8U;
    } else {
        out->use_mid_h = 1U;
        out->mid_shift = (bit - 4U) * 8U;
    }
    return 0;
}

uint32_t o1npu_decode_usage_status(uint32_t raw_reg) {
    return (raw_reg >> 2U) & 0x3U;
}

uint32_t o1npu_encode_usage_write(uint32_t usage_status) {
    return XRING_NPU_USAGE_WR_MASK | ((usage_status & 0x3U) << 2U);
}

int o1npu_m3_domain_to_arb(uint32_t single_domain_bit, uint32_t *arb_out) {
    if (!arb_out) return -1;
    switch (single_domain_bit) {
        case O1NPU_PWR_DOMAIN_SUBSYS: *arb_out = XRING_NPU_M3_ARB_SUBSYS; return 0;
        case O1NPU_PWR_DOMAIN_VDSP:   *arb_out = XRING_NPU_M3_ARB_VDSP;   return 0;
        case O1NPU_PWR_DOMAIN_OCM:    *arb_out = XRING_NPU_M3_ARB_OCM;    return 0;
        default: return -2;
    }
}

uint32_t o1npu_m3_vote_word(uint32_t ch, int enable) {
    if (ch >= XRING_VM_M3_CH_NUM) return 0U;
    return (enable ? XRING_VM_M3_VOTE_ON_BM : XRING_VM_M3_VOTE_OFF_BM) << ch;
}

static void o1npu_core_zero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0U;
}

int o1npu_m3_eval_handshake(const O1NPU_M3_HANDSHAKE *hs, int enable) {
    if (!hs) return O1NPU_GATE_ERR_NO_VOTE_IDLE;
    if (hs->ack_before == 0U) return O1NPU_GATE_ERR_NO_VOTE_IDLE;
    if (hs->ack_after == 0U)  return O1NPU_GATE_ERR_ACK_TIMEOUT;
    if (enable != 0) {
        /* Anti-false-positive rule: Mode 3 ack_reg idle state is 1 (per xr_vote_mng.ko).
         * If NPU was not already active before voting ON and ack_reg never dropped 1->0
         * (e.g. spin=0 stale idle ack=1), refuse to treat the vote as completed! */
        if (hs->was_already_on == 0U && hs->saw_busy_low == 0U) {
            return O1NPU_GATE_ERR_ACK_STALE_IDLE;
        }
    }
    return O1NPU_GATE_ALLOW;
}

int o1npu_is_xctrl_powered(const O1NPU_SMC_POWER_STATUS *st) {
    if (!st || st->xctrl_rc != 0ULL) return 0;
    return (st->xctrl_x1 != 0ULL || st->xctrl_x2 != 0ULL || st->xctrl_x3 != 0ULL) ? 1 : 0;
}

int o1npu_is_npu_profile_active(const O1NPU_SMC_POWER_STATUS *st) {
    if (!st || st->prof_rc != 0ULL) return 0;
    if (st->prof_freq0_khz == 0ULL || st->prof_volt_raw == 0ULL) return 0;
    if (st->prof_active_flag != (uint64_t)XRING_NPU_PROFILE_ACTIVE_MAGIC) return 0;
    return 1;
}

int o1npu_eval_subsys_power_gate(const O1NPU_M3_HANDSHAKE *hs, const O1NPU_SMC_POWER_STATUS *st) {
    int hrc = o1npu_m3_eval_handshake(hs, 1);
    if (hrc != O1NPU_GATE_ALLOW) return hrc;
    if (!st) return O1NPU_GATE_ERR_XCTRL_SMC_FAIL;
    if (st->xctrl_rc != 0ULL) return O1NPU_GATE_ERR_XCTRL_SMC_FAIL;
    if (!o1npu_is_xctrl_powered(st)) return O1NPU_GATE_ERR_XCTRL_NOT_POWERED;
    if (st->prof_rc != 0ULL) return O1NPU_GATE_ERR_PROFILE_SMC_FAIL;
    if (!o1npu_is_npu_profile_active(st)) return O1NPU_GATE_ERR_NPU_CLK_VOLT_OFF;
    return O1NPU_GATE_ALLOW;
}

int o1npu_boot_telemetry_readonly(const O1NPU_HW_OPS *ops, O1NPU_BOOT_TELEM *out) {
    if (!ops || !ops->rd32 || !ops->smc5 || !out) return -1;
    o1npu_core_zero(out, sizeof(*out));

    /* Stage 2: Read-only CPU0 EL3 SMC telemetry (0xC3002501 & 0xC3002300) */
    uint64_t prof[5]  = { 0 };
    uint64_t xctrl[5] = { 0 };
    ops->smc5(ops->ctx, XRING_FID_BL31_NPU_PROFILE_GET, 0ULL, 0ULL, 0ULL, 0ULL, prof);
    out->smc.prof_rc          = prof[0];
    out->smc.prof_freq0_khz   = prof[1];
    out->smc.prof_freq1_khz   = prof[2];
    out->smc.prof_volt_raw    = prof[3];
    out->smc.prof_active_flag = prof[4];

    ops->smc5(ops->ctx, XRING_FID_BL31_XCTRL_POWER_GET, 0ULL, 0ULL, 0ULL, 0ULL, xctrl);
    out->smc.xctrl_rc = xctrl[0];
    out->smc.xctrl_x1 = xctrl[1];
    out->smc.xctrl_x2 = xctrl[2];
    out->smc.xctrl_x3 = xctrl[3];

    /* Stage 3: Strictly read-only LPIS_ACTRL, LPIS hwspinlock MID, and VoteMng M2/M3 */
    out->lpis_freq0_raw    = ops->rd32(ops->ctx, XRING_LPIS_ACTRL_BASE, XRING_LPIS_ACTRL_NPU_FREQ0);
    out->lpis_freq1_raw    = ops->rd32(ops->ctx, XRING_LPIS_ACTRL_BASE, XRING_LPIS_ACTRL_NPU_FREQ1);
    out->lpis_volt_raw     = ops->rd32(ops->ctx, XRING_LPIS_ACTRL_BASE, XRING_LPIS_ACTRL_NPU_VOLT);
    out->lpis_usage_raw    = ops->rd32(ops->ctx, XRING_LPIS_ACTRL_BASE, XRING_LPIS_ACTRL_NPU_USAGE);
    out->lpis_usage_status = o1npu_decode_usage_status(out->lpis_usage_raw);

    O1NPU_HWLOCK_SPEC sp;
    if (o1npu_hwlock_compute(XRING_HPC_HWLOCK_GLOBAL_ID, XRING_HWLOCK_ACPU_MID, &sp) == 0) {
        uint32_t mid_off = sp.use_mid_h ? sp.mid_h_off : sp.mid_l_off;
        uint32_t mid_reg = ops->rd32(ops->ctx, XRING_LPIS_HWSPINLOCK_BASE, mid_off);
        out->lpis_hwlock83_mid = (mid_reg >> sp.mid_shift) & 0xFFU;
    }

    out->vm_m2_min_mhz = o1npu_m2_decode_mhz(
        ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, XRING_VM_M2_MIN_RES_REG(XRING_NPU_M2_ARB_FREQ)));
    out->vm_m2_max_mhz = o1npu_m2_decode_mhz(
        ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, XRING_VM_M2_MAX_RES_REG(XRING_NPU_M2_ARB_FREQ)));
    out->vm_m2_dmd_mhz = o1npu_m2_decode_mhz(
        ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, XRING_VM_M2_DMD_RES_REG(XRING_NPU_M2_ARB_FREQ)));

    out->vm_m3_ack_subsys = ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, XRING_VM_M3_ACK_REG(XRING_NPU_M3_ARB_SUBSYS));
    out->vm_m3_ack_vdsp   = ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, XRING_VM_M3_ACK_REG(XRING_NPU_M3_ARB_VDSP));
    out->vm_m3_ack_ocm    = ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, XRING_VM_M3_ACK_REG(XRING_NPU_M3_ARB_OCM));
    return 0;
}

int o1npu_m3_vote_guarded(const O1NPU_HW_OPS *ops, uint32_t arb, uint32_t ch, int enable,
                          O1NPU_M3_HANDSHAKE *hs_out, O1NPU_SMC_POWER_STATUS *smc_out) {
    if (!ops || !ops->rd32 || !ops->wr32 || !ops->smc5) return O1NPU_GATE_ERR_NO_VOTE_IDLE;
    if (arb >= XRING_VM_M3_ARB_NUM || ch >= XRING_VM_M3_CH_NUM) return O1NPU_GATE_ERR_NO_VOTE_IDLE;

    O1NPU_M3_HANDSHAKE hs;
    O1NPU_SMC_POWER_STATUS smc;
    o1npu_core_zero(&hs, sizeof(hs));
    o1npu_core_zero(&smc, sizeof(smc));

    const uint32_t vote_reg = XRING_VM_M3_VOTE_REG(arb);
    const uint32_t ack_reg  = XRING_VM_M3_ACK_REG(arb);
    const uint32_t ch_bit   = (1U << ch);
    const uint32_t vote_val = o1npu_m3_vote_word(ch, enable);

    /* Step 1: Wait for Mode 3 arbiter channel to be IDLE (ack bit == 1, per xr_vote_mng.ko) */
    for (uint32_t idle_spin = 0U; idle_spin < 3000U; ++idle_spin) {
        if ((ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, ack_reg) & ch_bit) != 0U) {
            hs.ack_before = 1U;
            break;
        }
        if (ops->stall_us) ops->stall_us(ops->ctx, 10U);
    }
    if (!hs.ack_before) {
        if (hs_out)  *hs_out  = hs;
        if (smc_out) *smc_out = smc;
        return O1NPU_GATE_ERR_NO_VOTE_IDLE;
    }

    /* Step 2: Before voting ON, check if NPU is already confirmed active via 0xC3002501 */
    if (enable) {
        uint64_t pre[5] = { 0 };
        ops->smc5(ops->ctx, XRING_FID_BL31_NPU_PROFILE_GET, 0ULL, 0ULL, 0ULL, 0ULL, pre);
        if (pre[0] == 0ULL && pre[1] > 0ULL && pre[3] > 0ULL &&
            pre[4] == (uint64_t)XRING_NPU_PROFILE_ACTIVE_MAGIC) {
            hs.was_already_on = 1U;
        }
    }

    /* Step 3: Write VoteMng Mode 3 vote register */
    ops->wr32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, vote_reg, vote_val);

    /* Step 4: Edge-capture window for 1 -> 0 BUSY drop, followed by wait for 0 -> 1 ACK.
     * Prevents spin=0 false positive when ack_reg simply remained at idle 1! */
    const uint32_t edge_window = 50U;
    const uint32_t ack_timeout = 3000U;
    for (uint32_t e = 0U; e < edge_window; ++e) {
        if ((ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, ack_reg) & ch_bit) == 0U) {
            hs.saw_busy_low = 1U;
            break;
        }
        if (ops->stall_us) ops->stall_us(ops->ctx, 1U);
    }

    if (hs.saw_busy_low) {
        for (uint32_t s = 0U; s < ack_timeout; ++s) {
            if ((ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, ack_reg) & ch_bit) != 0U) {
                hs.ack_after  = 1U;
                hs.spin_count = s + 1U;
                break;
            }
            if (ops->stall_us) ops->stall_us(ops->ctx, 10U);
        }
    } else {
        /* Never observed BUSY=0; sample current ack bit and keep spin_count=0 */
        hs.ack_after  = ((ops->rd32(ops->ctx, XRING_NPU_VOTE_MNG_BASE, ack_reg) & ch_bit) != 0U) ? 1U : 0U;
        hs.spin_count = 0U;
    }

    int hrc = o1npu_m3_eval_handshake(&hs, enable);
    if (!enable) {
        if (hs_out)  *hs_out  = hs;
        if (smc_out) *smc_out = smc;
        return hrc;
    }

    /* Step 5: Always query CPU0 EL3 SMCs 0xC3002300 + 0xC3002501 for diagnostics & strict gating.
     * NEVER ignore any non-zero SMC error return! */
    for (uint32_t tries = 0U; tries < 20U; ++tries) {
        uint64_t xout[5] = { 0 };
        ops->smc5(ops->ctx, XRING_FID_BL31_XCTRL_POWER_GET, 0ULL, 0ULL, 0ULL, 0ULL, xout);
        smc.xctrl_rc = xout[0];
        smc.xctrl_x1 = xout[1];
        smc.xctrl_x2 = xout[2];
        smc.xctrl_x3 = xout[3];
        if (smc.xctrl_rc != 0ULL || o1npu_is_xctrl_powered(&smc)) break;
        if (ops->stall_us) ops->stall_us(ops->ctx, 100U);
    }

    for (uint32_t tries = 0U; tries < 50U; ++tries) {
        uint64_t pout[5] = { 0 };
        ops->smc5(ops->ctx, XRING_FID_BL31_NPU_PROFILE_GET, 0ULL, 0ULL, 0ULL, 0ULL, pout);
        smc.prof_rc          = pout[0];
        smc.prof_freq0_khz   = pout[1];
        smc.prof_freq1_khz   = pout[2];
        smc.prof_volt_raw    = pout[3];
        smc.prof_active_flag = pout[4];
        if (smc.prof_rc != 0ULL || o1npu_is_npu_profile_active(&smc)) break;
        if (ops->stall_us) ops->stall_us(ops->ctx, 200U);
    }

    int gate_rc = o1npu_eval_subsys_power_gate(&hs, &smc);
    if (hs_out)  *hs_out  = hs;
    if (smc_out) *smc_out = smc;
    return gate_rc;
}

int o1npu_subsys_probe_guarded(const O1NPU_HW_OPS *ops, O1NPU_PROBE_RESULT *res_out) {
    if (!ops || !ops->rd32 || !ops->wr32 || !ops->smc5 || !res_out) return O1NPU_GATE_ERR_NO_VOTE_IDLE;
    o1npu_core_zero(res_out, sizeof(*res_out));

    int gate_rc = o1npu_m3_vote_guarded(ops, XRING_NPU_M3_ARB_SUBSYS, XRING_NPU_M3_DEFAULT_CH, 1,
                                        &res_out->hs, &res_out->smc);
    res_out->gate_rc = gate_rc;
    if (gate_rc != O1NPU_GATE_ALLOW) {
        /* HARD INTERCEPT: NEVER access 0xE9400000 (npu_smmu) or 0xE9626000 (hpc_mbox)! */
        res_out->smmu_accessed = 0U;
        res_out->mbox_accessed = 0U;
        return gate_rc;
    }

    /* ONLY reachable when VoteMng M3 + 0xC3002300 + 0xC3002501 ALL confirmed power & clock ready */
    res_out->smmu_accessed = 1U;
    res_out->smmu_idr0 = ops->rd32(ops->ctx, XRING_NPU_SMMU_BASE, ARM_SMMU_REG_IDR0);
    res_out->smmu_idr1 = ops->rd32(ops->ctx, XRING_NPU_SMMU_BASE, ARM_SMMU_REG_IDR1);
    res_out->smmu_idr3 = ops->rd32(ops->ctx, XRING_NPU_SMMU_BASE, ARM_SMMU_REG_IDR3);
    res_out->smmu_idr5 = ops->rd32(ops->ctx, XRING_NPU_SMMU_BASE, ARM_SMMU_REG_IDR5);
    res_out->smmu_idr_match = (uint32_t)o1npu_smmu_verify_idrs(
        res_out->smmu_idr0, res_out->smmu_idr1, res_out->smmu_idr3, res_out->smmu_idr5);

    res_out->mbox_accessed = 1U;
    res_out->mbox_ris[0] = ops->rd32(ops->ctx, XRING_HPC_MBOX_BASE, HPC_IPCM_RIS(2U));
    res_out->mbox_ris[1] = ops->rd32(ops->ctx, XRING_HPC_MBOX_BASE, HPC_IPCM_RIS(3U));
    res_out->mbox_ris[2] = ops->rd32(ops->ctx, XRING_HPC_MBOX_BASE, HPC_IPCM_RIS(4U));
    return O1NPU_GATE_ALLOW;
}

int o1npu_freq_is_valid_opp(uint32_t mhz) {
    for (uint32_t i = 0U; i < XRING_NPU_OPP_COUNT; ++i) {
        if (g_o1npu_opp_mhz[i] == mhz) return 1;
    }
    return 0;
}

uint32_t o1npu_m2_decode_mhz(uint32_t raw_reg) {
    return (raw_reg >> XRING_VM_M2_CH_NUM) & 0xFFFFU;
}

uint32_t o1npu_m2_encode_vote(uint32_t mhz) {
    return XRING_VM_M2_VOTE_DATA(mhz);
}

int o1npu_smmu_verify_idrs(uint32_t idr0, uint32_t idr1, uint32_t idr3, uint32_t idr5) {
    return (idr0 == XRING_NPU_SMMU_EXP_IDR0 &&
            idr1 == XRING_NPU_SMMU_EXP_IDR1 &&
            idr3 == XRING_NPU_SMMU_EXP_IDR3 &&
            idr5 == XRING_NPU_SMMU_EXP_IDR5) ? 1 : 0;
}

int o1npu_mbox_validate_tx(uint32_t ch, uint32_t dst_irq, uint32_t ack_irq, uint32_t word_count) {
    if (ch != HPC_MBOX_CH_MCU_TX && ch != HPC_MBOX_CH_MDR_TX && ch != HPC_MBOX_CH_VDSP_TX) {
        return -1; /* Restrict TX strictly to FDT-verified TX channels (0x0A, 0x0B, 0x11) */
    }
    if (dst_irq >= HPC_MBOX_CHAN_MAX || ack_irq >= HPC_MBOX_CHAN_MAX) return -2;
    if (word_count == 0U || word_count > HPC_MBOX_MSG_MAX_WORDS) return -3;
    if (word_count > HPC_MBOX_DATA_REG_WORDS && ch >= HPC_MBOX_NDAT_CHAN_MAX) return -4;
    return 0;
}

int o1npu_mbox_validate_rx(uint32_t ch) {
    if (ch != HPC_MBOX_CH_MCU_RX && ch != HPC_MBOX_CH_MDR_RX && ch != HPC_MBOX_CH_VDSP_RX) {
        return -1; /* Restrict RX strictly to FDT-verified RX channels (0x00, 0x01, 0x07) */
    }
    return 0;
}

void o1npu_vring_init(O1NPU_VRING_QUEUE *q) {
    if (!q) return;
    volatile uint8_t *p = (volatile uint8_t *)q;
    for (size_t i = 0; i < sizeof(*q); ++i) p[i] = 0U;
    q->next_task_id = 1ULL;
}

uint32_t o1npu_crc32_simple(const uint8_t *data, uint32_t len) {
    uint32_t h = 0x811C9DC5U; /* FNV-1a 32-bit, zero lookup tables & 0 SIMD */
    if (!data) return h;
    for (uint32_t i = 0U; i < len; ++i) {
        h ^= (uint32_t)data[i];
        h *= 0x01000193U;
    }
    return h;
}

int o1npu_vring_enqueue(
    O1NPU_VRING_QUEUE *q,
    const uint8_t *payload,
    uint32_t len,
    uint32_t *desc_idx_out,
    uint64_t *task_id_out,
    uint32_t *checksum_out)
{
    if (!q || !desc_idx_out || !task_id_out || !checksum_out) return -1;
    if (len > 48U) return -2;
    if (q->inflight >= HPC_VRING_DESC_NUM) return -3;

    int free_slot = -1;
    for (uint32_t i = 0U; i < HPC_VRING_DESC_NUM; ++i) {
        if (!q->slot_used[i]) { free_slot = (int)i; break; }
    }
    if (free_slot < 0) return -3;

    uint32_t idx = (uint32_t)free_slot;
    uint32_t csum = o1npu_crc32_simple(payload, len);
    for (uint32_t i = 0U; i < 64U; ++i) q->payload_pool[idx][i] = 0U;
    for (uint32_t i = 0U; i < len; ++i) q->payload_pool[idx][i] = payload[i];

    q->slot_used[idx] = 1U;
    q->desc[idx].addr  = (uint64_t)HPC_IOVA_RVQUEUEMEM + (uint64_t)idx * 64ULL;
    q->desc[idx].len   = len;
    q->desc[idx].flags = 0U;
    q->desc[idx].next  = 0U;

    uint16_t aidx = q->avail.idx & (HPC_VRING_DESC_NUM - 1U);
    q->avail.ring[aidx] = (uint16_t)idx;
    q->avail.idx++;
    q->inflight++;

    *desc_idx_out = idx;
    *task_id_out  = q->next_task_id++;
    *checksum_out = csum;
    return 0;
}

int o1npu_vring_complete_one(O1NPU_VRING_QUEUE *q, uint32_t desc_idx, uint32_t written_len) {
    if (!q || desc_idx >= HPC_VRING_DESC_NUM) return -1;
    if (!q->slot_used[desc_idx] || q->inflight == 0U) return -2;

    uint16_t uidx = q->used.idx & (HPC_VRING_DESC_NUM - 1U);
    q->used.ring[uidx].id  = desc_idx;
    q->used.ring[uidx].len = written_len;
    q->used.idx++;
    q->last_used_idx = q->used.idx;
    q->slot_used[desc_idx] = 0U;
    q->inflight--;
    return 0;
}
