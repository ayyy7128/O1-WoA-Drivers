/*
 * o1npu_core.h - Freestanding Pure C11 Core for XRING O1 NPU Driver (o1npu.sys)
 *
 * Zero OS / libc dependencies, zero SIMD/FP — compiled into both ARM64 o1npu.sys
 * and native Windows x64 Host Unit Tests:
 *   - PRJ-060 TrustZone physical address firewall guard
 *   - LPIS hwspinlock (#83) register offset & bitmask math
 *   - VoteMng Mode 3 power-domain & Mode 2 5-OPP (177..1200 MHz) validators
 *   - LPIS_ACTRL +0x7B8 NPU usage state codec
 *   - ARM SMMUv3 IDR0/1/3/5 signature checker
 *   - HPC Mailbox (hpc_mbox@E9626000) channel & IPCM register offset validator
 *   - VirtIO RPMsg vring (8-descriptor ring @ 0x60AC0000) task queue manager
 */

#ifndef O1NPU_CORE_H
#define O1NPU_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "o1npu_regs.h"
#include "o1npu_ioctl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 5 AICore OPPs in MHz (verified from aicore-opp-table in both jinghu & dijun FDTs) */
extern const uint32_t g_o1npu_opp_mhz[XRING_NPU_OPP_COUNT];

/* PRJ-060 TrustZone physical address firewall guard (1 = safe NS-EL1 access, 0 = FORBIDDEN!) */
int o1npu_is_phys_addr_allowed(uint64_t phys_base, uint32_t offset, uint32_t width);

/* LPIS HWSpinlock math for global lock ID (verified against xring_hwspinlock.c) */
typedef struct _O1NPU_HWLOCK_SPEC {
    uint32_t req_off;
    uint32_t mid_h_off;
    uint32_t mid_l_off;
    uint32_t req_val;
    uint32_t clr_val;
    uint32_t mid_shift;
    uint8_t  use_mid_h;
} O1NPU_HWLOCK_SPEC;

int o1npu_hwlock_compute(uint32_t global_lock_id, uint32_t mid, O1NPU_HWLOCK_SPEC *out);

/* LPIS_ACTRL +0x7B8 usage status encode/decode (verified against xring-hpc.ko) */
uint32_t o1npu_decode_usage_status(uint32_t raw_reg);
uint32_t o1npu_encode_usage_write(uint32_t usage_status);

/* VoteMng Mode 3 power domain helpers (verified against stock xr_vote_mng.ko) */
int      o1npu_m3_domain_to_arb(uint32_t single_domain_bit, uint32_t *arb_out);
uint32_t o1npu_m3_vote_word(uint32_t ch, int enable);

/* Mode 3 anti-false-positive handshake + EL3 SMC (0xC3002300 + 0xC3002501) power gate */
typedef struct _O1NPU_M3_HANDSHAKE {
    uint32_t ack_before;       /* bit ch before vote write (1 = IDLE) */
    uint32_t saw_busy_low;     /* 1 if ack bit ch observed dropping to 0 after write */
    uint32_t ack_after;        /* bit ch after poll (1 = ACK, both ON and OFF_SYNC) */
    uint32_t spin_count;       /* poll count to observe ACK after BUSY */
    uint32_t was_already_on;   /* 1 ONLY if 0xC3002501 confirmed active before vote */
} O1NPU_M3_HANDSHAKE;

typedef struct _O1NPU_SMC_POWER_STATUS {
    uint64_t xctrl_rc;         /* x0 from 0xC3002300 (MUST be 0) */
    uint64_t xctrl_x1;         /* x1 from 0xC3002300 */
    uint64_t xctrl_x2;         /* x2 from 0xC3002300 */
    uint64_t xctrl_x3;         /* x3 from 0xC3002300 */
    uint64_t prof_rc;          /* x0 from 0xC3002501 (MUST be 0) */
    uint64_t prof_freq0_khz;   /* x1 from 0xC3002501 (MUST be > 0) */
    uint64_t prof_freq1_khz;   /* x2 from 0xC3002501 */
    uint64_t prof_volt_raw;    /* x3 from 0xC3002501 (MUST be > 0) */
    uint64_t prof_active_flag; /* x4 from 0xC3002501 (MUST be 0x2EE) */
} O1NPU_SMC_POWER_STATUS;

int o1npu_m3_eval_handshake(const O1NPU_M3_HANDSHAKE *hs, int enable);
int o1npu_is_xctrl_powered(const O1NPU_SMC_POWER_STATUS *st);
int o1npu_is_npu_profile_active(const O1NPU_SMC_POWER_STATUS *st);
int o1npu_eval_subsys_power_gate(const O1NPU_M3_HANDSHAKE *hs, const O1NPU_SMC_POWER_STATUS *st);

/* Hardware-agnostic ops used by both ARM64 WDM driver and x64 Host Unit Tests */
typedef struct _O1NPU_HW_OPS {
    void    *ctx;
    uint32_t (*rd32)(void *ctx, uint64_t phys_base, uint32_t off);
    void     (*wr32)(void *ctx, uint64_t phys_base, uint32_t off, uint32_t val);
    void     (*stall_us)(void *ctx, uint32_t us);
    void     (*smc5)(void *ctx, uint64_t fid, uint64_t a1, uint64_t a2,
                     uint64_t a3, uint64_t a4, uint64_t out[5]);
} O1NPU_HW_OPS;

typedef struct _O1NPU_BOOT_TELEM {
    O1NPU_SMC_POWER_STATUS smc;
    uint32_t lpis_freq0_raw;
    uint32_t lpis_freq1_raw;
    uint32_t lpis_volt_raw;
    uint32_t lpis_usage_raw;
    uint32_t lpis_usage_status;
    uint32_t lpis_hwlock83_mid;
    uint32_t vm_m2_min_mhz;
    uint32_t vm_m2_max_mhz;
    uint32_t vm_m2_dmd_mhz;
    uint32_t vm_m3_ack_subsys;
    uint32_t vm_m3_ack_vdsp;
    uint32_t vm_m3_ack_ocm;
} O1NPU_BOOT_TELEM;

typedef struct _O1NPU_PROBE_RESULT {
    int32_t                gate_rc;
    uint32_t               smmu_accessed;
    uint32_t               mbox_accessed;
    uint32_t               smmu_idr0;
    uint32_t               smmu_idr1;
    uint32_t               smmu_idr3;
    uint32_t               smmu_idr5;
    uint32_t               smmu_idr_match;
    uint32_t               mbox_ris[3];
    O1NPU_M3_HANDSHAKE     hs;
    O1NPU_SMC_POWER_STATUS smc;
} O1NPU_PROBE_RESULT;

/* Strictly read-only Stage 2..3 boot telemetry (ZERO writes, ZERO 0xE9400000/0xE9626000 access) */
int o1npu_boot_telemetry_readonly(const O1NPU_HW_OPS *ops, O1NPU_BOOT_TELEM *out);

/* Hardened VoteMng Mode 3 vote + 0xC3002300/0xC3002501 confirmation */
int o1npu_m3_vote_guarded(const O1NPU_HW_OPS *ops, uint32_t arb, uint32_t ch, int enable,
                          O1NPU_M3_HANDSHAKE *hs_out, O1NPU_SMC_POWER_STATUS *smc_out);

/* Explicit gated power-on & SMMU/MBOX probe (HARD-BLOCKS 0xE9400000/0xE9626000 on any failure) */
int o1npu_subsys_probe_guarded(const O1NPU_HW_OPS *ops, O1NPU_PROBE_RESULT *res_out);

/* VoteMng Mode 2 npu_freq helpers (verified against vote_mng_internal.h & npu_freq_drv.c) */
int      o1npu_freq_is_valid_opp(uint32_t mhz);
uint32_t o1npu_m2_decode_mhz(uint32_t raw_reg);
uint32_t o1npu_m2_encode_vote(uint32_t mhz);

/* ARM SMMUv3 IDR0/1/3/5 signature checker */
int o1npu_smmu_verify_idrs(uint32_t idr0, uint32_t idr1, uint32_t idr3, uint32_t idr5);

/* HPC Mailbox (hpc_mbox@E9626000) safety & channel validator */
int o1npu_mbox_validate_tx(uint32_t ch, uint32_t dst_irq, uint32_t ack_irq, uint32_t word_count);
int o1npu_mbox_validate_rx(uint32_t ch);

/* Standard VirtIO split vring descriptor + rings (matching hpc@E9000000 vring0sp: num=8, align=0x100) */
#define O1NPU_VRING_DESC_F_NEXT     1U
#define O1NPU_VRING_DESC_F_WRITE    2U

typedef struct _O1NPU_VRING_DESC {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} O1NPU_VRING_DESC;

typedef struct _O1NPU_VRING_AVAIL {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[HPC_VRING_DESC_NUM];
} O1NPU_VRING_AVAIL;

typedef struct _O1NPU_VRING_USED_ELEM {
    uint32_t id;
    uint32_t len;
} O1NPU_VRING_USED_ELEM;

typedef struct _O1NPU_VRING_USED {
    uint16_t              flags;
    uint16_t              idx;
    O1NPU_VRING_USED_ELEM ring[HPC_VRING_DESC_NUM];
} O1NPU_VRING_USED;

typedef struct _O1NPU_VRING_QUEUE {
    O1NPU_VRING_DESC  desc[HPC_VRING_DESC_NUM];
    O1NPU_VRING_AVAIL avail;
    O1NPU_VRING_USED  used;
    uint64_t          next_task_id;
    uint16_t          last_used_idx;
    uint16_t          inflight;
    uint8_t           slot_used[HPC_VRING_DESC_NUM];
    uint8_t           payload_pool[HPC_VRING_DESC_NUM][64];
} O1NPU_VRING_QUEUE;

void     o1npu_vring_init(O1NPU_VRING_QUEUE *q);
uint32_t o1npu_crc32_simple(const uint8_t *data, uint32_t len);
int      o1npu_vring_enqueue(O1NPU_VRING_QUEUE *q, const uint8_t *payload, uint32_t len,
                             uint32_t *desc_idx_out, uint64_t *task_id_out, uint32_t *checksum_out);
int      o1npu_vring_complete_one(O1NPU_VRING_QUEUE *q, uint32_t desc_idx, uint32_t written_len);

#ifdef __cplusplus
}
#endif

#endif /* O1NPU_CORE_H */
