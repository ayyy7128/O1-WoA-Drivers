/* Host unit tests for o1audio_violin_core.h */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "o1audio_violin_core.h"
#include "o1audio_portcls_abi.h"

typedef struct {
    uint32_t vote_ack;
    uint32_t vote_w[4];
    uint32_t vote_trig;
    uint32_t ring[O1V_ADSP_IPC_RING_SIZE / 4];
    uint32_t ipcm[0x1000 / 4];
    uint32_t spmi_cmd_reads;
    uint32_t spmi_data0;
    uint32_t mute_writes;
    uint32_t irq_mask_writes;
    /* CS47L92 mock registers + LPIS_IOM/LPIS_ACTRL tracking */
    uint16_t cs47_regs[0x2000];
    uint32_t cs47_wr_count;
    uint32_t cs47_reset_pulses;
    uint32_t lpis_iom[0x200];
    uint32_t lms_crg[0x200];
} MockHw;

static uint32_t m_rd32(void *ctx, O1VBlk blk, uint32_t off) {
    MockHw *m = (MockHw *)ctx;
    assert(o1v_mmio_offset_safe(blk, off));
    if (blk == O1V_BLK_VOTE_MNG) {
        if (off == O1V_VM_M1_ACK_REG) return m->vote_ack;
        if (off == O1V_VM_M1_CH2_W2)  return 0u; /* ack = 0 */
    } else if (blk == O1V_BLK_IPC_RING) {
        return m->ring[off / 4];
    } else if (blk == O1V_BLK_IPC1_NS) {
        if (off == O1V_IPCM_SEND(O1V_IPCM_TX_MBOX)) return 2u; /* ACK */
        return m->ipcm[off / 4];
    } else if (blk == O1V_BLK_SPMI) {
        if (off == O1V_SPMI_CH1_CMD) {
            m->spmi_cmd_reads++;
            return (m->spmi_cmd_reads & 1u) ? O1V_SPMI_TRANS_DONE : 0u;
        }
        if (off == O1V_SPMI_CH1_DATA0) return m->spmi_data0;
    }
    return 0u;
}

static void m_wr32(void *ctx, O1VBlk blk, uint32_t off, uint32_t val) {
    MockHw *m = (MockHw *)ctx;
    assert(o1v_mmio_offset_safe(blk, off));
    if (blk == O1V_BLK_VOTE_MNG) {
        if (off == O1V_VM_M1_TRIG_REG) m->vote_trig = val;
        if (off >= O1V_VM_M1_CH2_W0 && off <= O1V_VM_M1_CH2_W3)
            m->vote_w[(off - O1V_VM_M1_CH2_W0) / 4] = val;
    } else if (blk == O1V_BLK_IPC_RING) {
        m->ring[off / 4] = val;
    } else if (blk == O1V_BLK_IPC1_NS) {
        m->ipcm[off / 4] = val;
    } else if (blk == O1V_BLK_LPIS_IOM) {
        m->lpis_iom[off / 4] = val;
    } else if (blk == O1V_BLK_LMS_CRG) {
        m->lms_crg[off / 4] = val;
    }
}

static int m_i2c_rd16(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint16_t *out) {
    MockHw *m = (MockHw *)ctx;
    assert(bus == 2u && addr7 == O1V_I2C2_CS47L92_ADDR);
    assert(o1v_i2c_allowed(bus, addr7));
    if (reg32 == CS47L92_REG_SOFTWARE_RESET) *out = CS47L92_DEVID_EXPECTED;
    else if (reg32 == CS47L92_REG_IRQ1_RAW_STATUS_1) *out = 0x0080u; /* BOOT_DONE */
    else if (reg32 == CS47L92_REG_IRQ1_RAW_STATUS_2) *out = 0x0100u; /* FLL1_LOCK_STS */
    else if (reg32 < 0x2000u) *out = m->cs47_regs[reg32];
    else *out = 0u;
    return 0;
}

static int m_i2c_wr16(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint16_t val) {
    MockHw *m = (MockHw *)ctx;
    assert(bus == 2u && addr7 == O1V_I2C2_CS47L92_ADDR);
    assert(o1v_i2c_allowed(bus, addr7));
    if (reg32 < 0x2000u) m->cs47_regs[reg32] = val;
    m->cs47_wr_count++;
    return 0;
}

static int m_gpio_set(void *ctx, uint32_t gpio, int high) {
    MockHw *m = (MockHw *)ctx;
    if (gpio == O1V_GPIO_CS47L92_RESET && high) m->cs47_reset_pulses++;
    return 0;
}

static int m_i2c_rd(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t *out) {
    (void)ctx;
    assert(o1v_i2c_allowed(bus, addr7));
    if (reg32 == CS35L43_REG_DEVID) *out = 0x0035A430u;
    else if (reg32 == CS35L43_REG_REVID8) *out = 0x000000B2u;
    else *out = 0u;
    return 0;
}

static int m_i2c_wr(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t val) {
    MockHw *m = (MockHw *)ctx;
    assert(o1v_i2c_allowed(bus, addr7));
    if (reg32 == CS35L43_REG_AMP_DIG_VOL && val == CS35L43_DIG_VOL_MUTE_VAL) m->mute_writes++;
    if (reg32 >= CS35L43_REG_IRQ1_MASK1 && reg32 <= CS35L43_REG_IRQ1_MASK8 && val == 0xFFFFFFFFu)
        m->irq_mask_writes++;
    return 0;
}

static void m_delay(void *ctx, uint32_t us) { (void)ctx; (void)us; }

int main(void) {
    /* 1. PRJ-060 Firewall tests */
    assert(o1v_mmio_offset_safe(O1V_BLK_PERI_CRG, 0x010u) == 1);
    assert(o1v_mmio_offset_safe(O1V_BLK_PERI_CRG, 0x800u) == 0);
    assert(o1v_mmio_offset_safe(O1V_BLK_PERI_IOM, 0x084u) == 1);
    assert(o1v_mmio_offset_safe(O1V_BLK_PERI_IOM, 0x810u) == 0); /* PAD_GPIO_227 blocked */
    assert(o1v_mmio_offset_safe(O1V_BLK_LPIS_IOM, 0x0D8u) == 1);
    assert(o1v_mmio_offset_safe(O1V_BLK_LPIS_IOM, 0x848u) == 0); /* PAD_GPIO_069 blocked */

    /* 2. I2C allowlist tests */
    assert(o1v_i2c_allowed(0, 0x40) == 1);
    assert(o1v_i2c_allowed(1, 0x42) == 1);
    assert(o1v_i2c_allowed(0, 0x43) == 0); /* forbidden */
    assert(o1v_i2c_allowed(2, 0x1A) == 1); /* CS47L92 on dw_i2c2 allowed */
    assert(o1v_i2c_allowed(2, 0x1B) == 0); /* forbidden */
    assert(o1v_i2c_allowed(13, 0x42) == 0);

    /* 3. SPMI NS fence */
    assert(o1v_spmi_addr_safe(0x0A1Cu, 4u) == 1);
    assert(o1v_spmi_addr_safe(0x2000u, 1u) == 0);

    MockHw hw;
    memset(&hw, 0, sizeof(hw));
    hw.vote_ack = (1u << O1V_VM_M1_CH_ASP);
    hw.spmi_data0 = 0x00001201u;

    O1VOps ops = { &hw, m_rd32, m_wr32, m_i2c_rd, m_i2c_wr, m_gpio_set, m_delay, m_i2c_rd16, m_i2c_wr16, NULL };

    /* 4. SPMI mldo8 read */
    uint8_t mbuf[4] = { 0 };
    assert(o1v_spmi_read(&ops, O1V_SPMI_USID_MPMIC, O1V_SPMI_REG_MLDO8_EN, mbuf, 4u) == 0);
    assert(mbuf[0] == 0x01u && mbuf[1] == 0x12u);

    /* 5. 6x CS35L43 probe + mandatory mute + IRQ mask */
    O1AudProbeResult pr;
    assert(o1v_cs35l43_probe_all(&ops, &pr) == 0);
    assert(pr.amps_found == 6u);
    assert(hw.mute_writes == 6u);
    assert(hw.irq_mask_writes == 30u);

    /* 6. VoteMng M1 asp ON */
    uint32_t ack = 0xFFu;
    assert(o1v_vote_asp(&ops, 1u, &ack) == 0);
    assert(ack == 0u);
    assert(hw.vote_w[0] == 0x10u && hw.vote_w[1] == 1u && hw.vote_trig == (1u << 2));

    /* 7. IPC ring init + 13 puts (wraparound test) */
    o1v_ipc_ring_init(&ops);
    assert(hw.ring[0] == (uint32_t)(O1V_PA_ADSP_IPC_RING + 0x20u));
    assert(hw.ring[1] == ((0x100u << 16) | 12u));
    assert(hw.ring[O1V_IPC_RX_HDR_OFF / 4] == (uint32_t)(O1V_PA_ADSP_IPC_RING + 0xC40u));
    assert(hw.ring[O1V_IPC_RX_HDR_OFF / 4 + 1] == ((0x100u << 16) | 28u));

    uint8_t msg[8] = { 1, 2, 3, 4, 8, 0, 0, 0 };
    for (int i = 0; i < 13; ++i) assert(o1v_ipc_ring_put(&ops, msg, 8u) == 0);
    assert(hw.ring[2] == 13u);
    assert(hw.ring[3] == 1u); /* wrapped 12 -> 0 -> 1 */

    /* 8. PERI_IPC1_NS doorbell */
    assert(o1v_ipcm_send_doorbell(&ops, msg, 8u) == 0);
    assert(hw.ipcm[O1V_IPCM_DEST(5) / 4] == (1u << 0x17));

    /* 9. Verified CS35L43 IRQ addresses + ADSP RX ring drain */
    assert(CS35L43_REG_IRQ1_STATUS1 == 0x00010010u);
    assert(CS35L43_REG_IRQ1_MASK1   == 0x00010110u);
    assert(CS35L43_FAULT_CRIT_MASK  == 0x18700000u);
    hw.ring[O1V_IPC_RX_HDR_OFF / 4 + 2] = 30u; /* wr_cnt = 30 (> 28 slots -> resync) */
    hw.ring[O1V_IPC_RX_HDR_OFF / 4 + 3] = 2u;  /* wr_idx = 2 */
    hw.ring[(O1V_IPC_RX_DATA_OFF + 1u * O1V_IPC_SLOT_SIZE) / 4] = 0xCAFEBABEu;
    hw.ipcm[O1V_IPCM_SEND(O1V_IPCM_RX_MBOX) / 4] = 1u;
    uint32_t last_rx[4] = { 0 };
    assert(o1v_ipc_rx_drain(&ops, last_rx) == 28u);
    assert(hw.ring[O1V_IPC_RX_HDR_OFF / 4 + 4] == 30u); /* rd_cnt == wr_cnt */
    assert(hw.ring[O1V_IPC_RX_HDR_OFF / 4 + 5] == 2u);  /* rd_idx == wr_idx */
    assert(last_rx[0] == 0xCAFEBABEu);
    assert(hw.ipcm[O1V_IPCM_SEND(O1V_IPCM_RX_MBOX) / 4] == 0u);

    /* 10. PortCls WaveRT + Topology ABI & anti-burn volume clamping */
    assert(sizeof(KSDATAFORMAT) == 64u);
    assert(sizeof(KSDATARANGE_AUDIO) == 88u);
    assert(sizeof(WAVEFORMATEX) == 18u);
    assert(sizeof(KSDATAFORMAT_WAVEFORMATEX) == 82u);
    assert(sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE) == 104u);
    assert(sizeof(KSPIN_DESCRIPTOR) == 88u);
    assert(sizeof(PCPIN_DESCRIPTOR) == 112u);
    assert(sizeof(PCNODE_DESCRIPTOR) == 32u);
    assert(sizeof(PCFILTER_DESCRIPTOR) == 80u);
    assert(sizeof(PCPROPERTY_REQUEST) == 72u);
    assert(o1_is_iunknown(&O1_IID_IUnknown) == 1);
    assert(o1_is_iunknown(&O1_IID_IUnknown_PortCls) == 1);
    assert(o1_is_iunknown(&O1_CLSID_PortWaveRT) == 0);
    assert(o1v_cs35l43_encode_safe_vol(0) == o1v_cs35l43_encode_safe_vol(-72)); /* hard ceiling <= -9.0 dB */

    /* 11. MCLK1 (CDC_CLK on LMS_CRG 0xE0000000) + I2S9/TDM9 PRJ-060 safe pinmux & clock enable */
    assert(o1v_mmio_offset_safe(O1V_BLK_LPIS_IOM, O1V_LPIS_IOM_CDC_CLK) == 1);
    assert(o1v_mmio_offset_safe(O1V_BLK_LPIS_IOM, O1V_LPIS_IOM_I2S9_BASE + 12u) == 1);
    assert(o1v_mmio_offset_safe(O1V_BLK_LMS_CRG,  O1V_LMS_CRG_CLK_CODEC_GT) == 1);
    assert(o1v_mmio_offset_safe(O1V_BLK_LMS_CRG,  0x800u) == 0);
    o1v_enable_mclk1_and_i2s9(&ops);
    assert(hw.lpis_iom[O1V_LPIS_IOM_CDC_CLK / 4] == 1u);
    assert(hw.lpis_iom[O1V_LPIS_IOM_I2S9_BASE / 4] == 2u);
    assert(hw.lpis_iom[(O1V_LPIS_IOM_I2S9_BASE + 12u) / 4] == 2u);
    assert(hw.lms_crg[O1V_LMS_CRG_CLK_CODEC_MUX / 4] == 0x00C000C0u);
    assert(hw.lms_crg[O1V_LMS_CRG_CLK_CODEC_GT / 4] == 0xBF00A700u);
    assert(hw.lms_crg[O1V_LMS_CRG_CLK_CODEC / 4] == 0x00000400u);

    /* 12. CS47L92 probe/init + FLL1/SYSCLK/AIF1TX + start/stop + volume/mute */
    uint16_t devid = 0u, boot_raw = 0u;
    assert(o1v_cs47l92_probe_init(&ops, &devid, &boot_raw) == 0);
    assert(devid == CS47L92_DEVID_EXPECTED);
    assert((boot_raw & 0x0080u) != 0u);
    assert(hw.cs47_reset_pulses == 1u);
    assert(hw.cs47_regs[CS47L92_REG_MIC_CHARGE_PUMP_CTL] == 0x0005u);
    assert((hw.cs47_regs[CS47L92_REG_MIC_CHARGE_PUMP_1] & 0x07E0u) == 0x0400u);
    assert((hw.cs47_regs[CS47L92_REG_GPIO5_CTRL_1] & 0x63FFu) == 0x6000u);
    assert((hw.cs47_regs[CS47L92_REG_GPIO6_CTRL_1] & 0x63FFu) == 0x6000u);
    assert((hw.cs47_regs[CS47L92_REG_GPIO7_CTRL_1] & 0x63FFu) == 0x6000u);
    assert((hw.cs47_regs[CS47L92_REG_GPIO8_CTRL_1] & 0x63FFu) == 0x6000u);
    assert(hw.cs47_regs[CS47L92_REG_FLL1_CONTROL_1] == 0x0001u);
    assert(hw.cs47_regs[CS47L92_REG_FLL1_CONTROL_2] == 0x8004u);
    assert(hw.cs47_regs[CS47L92_REG_FLL1_CONTROL_11] == 0x0011u);
    assert(hw.cs47_regs[CS47L92_REG_FLL1_CONTROL_8] == 0x21F0u);
    assert(hw.cs47_regs[CS47L92_REG_SYSTEM_CLOCK_1] == 0x0444u);
    assert(hw.cs47_regs[CS47L92_REG_SAMPLE_RATE_1]  == 0x0003u);
    assert(hw.cs47_regs[CS47L92_REG_AIF1_FRAME_CTRL_1] == 0x1020u);
    assert(hw.cs47_regs[CS47L92_REG_AIF1TX1_IN1_SRC] == CS47L92_MIXER_SRC_IN2L);
    assert(hw.cs47_regs[CS47L92_REG_AIF1TX2_IN1_SRC] == CS47L92_MIXER_SRC_IN1L);
    assert(hw.cs47_regs[CS47L92_REG_AIF1TX4_IN1_SRC] == CS47L92_MIXER_SRC_IN1R);
    assert(o1v_cs47l92_start_mic(&ops, 0, 0) == 0);
    assert(hw.cs47_regs[CS47L92_REG_INPUT_ENABLES] == 0x000Fu);
    assert(hw.cs47_regs[CS47L92_REG_AIF1_TX_ENABLES] == 0x000Fu);
    assert(hw.cs47_regs[CS47L92_REG_ADC_DIG_VOL_1L] == 0x0280u); /* 0 dB */
    assert(o1v_cs47l92_set_mic_vol_mute(&ops, 0, 1) == 0);
    assert(hw.cs47_regs[CS47L92_REG_ADC_DIG_VOL_1L] == 0x0300u); /* muted */
    assert(o1v_cs47l92_stop_mic(&ops) == 0);
    assert(hw.cs47_regs[CS47L92_REG_AIF1_TX_ENABLES] == 0x0000u);

    /* 13. ADSP Capture IPC packet builders (XR_media0 <- XR_TDM9_TX, UL @ p+0x0C) */
    uint8_t cap_up[129];
    o1v_build_capture_startup(cap_up, 0x492A0000u, 0x492A0020u, 3840u, 8u);
    assert(cap_up[0] == 0x01u && cap_up[1] == 0x00u && cap_up[2] == 0x00u);
    assert(cap_up[4] == 0x81u && cap_up[5] == 0x00u);
    assert(cap_up[13] == 2u && cap_up[14] == 16u);
    assert(cap_up[0x1Du + 0] == 0x00u && cap_up[0x1Du + 1] == 0x02u); /* bit 9 = TDM9_TX */
    assert(cap_up[0x1Du + 10] == 4u && cap_up[0x1Du + 11] == 16u);
    assert(cap_up[0x1Du + 0x0Cu + 0] == 0x09u && cap_up[0x1Du + 0x0Cu + 1] == 0x00u);
    assert(cap_up[0x1Du + 0x0Cu + 2] == 0x09u && cap_up[0x1Du + 0x0Cu + 3] == 0x01u);
    assert(cap_up[0x1Du + 0x20u] == 0x00u);
    uint8_t cap_cmd[8];
    o1v_build_capture_cmd8(cap_cmd, 3u, 3u);
    assert(cap_cmd[0] == 0x01u && cap_cmd[1] == 0x00u && cap_cmd[2] == 3u && cap_cmd[3] == 3u);

    /* 14. Pure-integer PCM capture converter (16/24/32-bit, mono/stereo, mute, wraparound, peak/RMS) */
    int16_t src_s16[8] = { 1000, -1000, 2000, 2000, -4000, 4000, 8000, -8000 };
    uint8_t ring16[16];
    memset(ring16, 0, sizeof(ring16));
    uint32_t pk = 0u, rms = 0u;
    /* Start at offset 12 so 4 stereo 16-bit frames (16 bytes) wrap around! */
    uint32_t next_pos = o1v_capture_convert_pcm(src_s16, 4u, ring16, 16u, 12u, 2u, 16u, 32768u, 0, &pk, &rms);
    assert(next_pos == 12u);
    assert(pk == 8000u && rms > 4000u && rms < 5000u);
    assert((int16_t)(ring16[12] | ((uint16_t)ring16[13] << 8)) == 1000);
    assert((int16_t)(ring16[14] | ((uint16_t)ring16[15] << 8)) == -1000);
    assert((int16_t)(ring16[0]  | ((uint16_t)ring16[1]  << 8)) == 2000);

    /* Mono 32-bit + mute check */
    uint8_t ring32[16];
    memset(ring32, 0xAA, sizeof(ring32));
    next_pos = o1v_capture_convert_pcm(src_s16, 4u, ring32, 16u, 0u, 1u, 32u, 32768u, 1, &pk, &rms);
    assert(next_pos == 0u && pk == 0u && rms == 0u);
    for (int i = 0; i < 16; ++i) assert(ring32[i] == 0u);

    printf("ALL violin audio core + CS47L92 capture + PortCls ABI unit tests PASSED (14/14 groups)!\n");
    return 0;
}
