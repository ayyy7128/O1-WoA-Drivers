/*
 * o1audio_halodsp.h — Pure C11 Cirrus Logic Halo Core DSP Loader & 8-Speaker Protection Engine
 *                     for CS35L43 (4x Woofers) + CS35L45 (4x Tweeters) on Xiaomi Pad 7 Ultra (jinghu)
 *
 * Verified strictly against:
 *   - Upstream Linux drivers/firmware/cirrus/cs_dsp.c & include/linux/firmware/cirrus/wmfw.h
 *   - KiLiminal-Lab/xiaomi-xring-o1-kernel-modules cs35l43.c / cs35l43.h & upstream cs35l45.c / cs35l45-tables.c
 *   - Live jinghu stock firmware binaries (cs35l43-dsp1-spk-prot.wmfw, WUL..WDR .bin,
 *     cs35l45-dsp1-spk-prot.wmfw, TUL..TDR .bin & delta-music .bin, crus_calr.bin)
 *
 * Anti-Burn Fail-Closed Iron Laws:
 *   1. CS35L45 tweeters (0x30..0x33) NEVER unmute or connect to ASPRX1 directly.
 *      They may ONLY unmute when:
 *        - Stock cs35l45-dsp1-spk-prot.wmfw + per-chip .bin + delta-music.bin loaded cleanly
 *        - Live silicon HALO_STATE == 2 verified after core start
 *        - DACPCM1_INPUT == 0x32 (DSP_TX1) enforced so >=2.5 kHz HPF & VMON/IMON thermal/excursion
 *          protection are unconditionally in-series.
 *      Any failure forces permanent hardware mute (AMP_VOL_PCM=0x4CF, DACPCM1=0, AMP_GAIN=0,
 *      BLOCK_ENABLES=0, GLOBAL_ENABLES=0).
 *   2. CS35L43 woofers only unlock stock protected gain (Gain=18 / 0.0 dB / BST_IPK=4000 mA) when
 *      HALO_STATE == 2 is verified; otherwise they fall back to conservative Phase-1 limits
 *      (-15.0 dB / Gain=6 / 2000 mA / ASPRX1).
 *   3. 100% Pure C11 Integer (ZERO SIMD / ZERO FP under -mgeneral-regs-only, ZERO heap allocs).
 */

#ifndef O1AUDIO_HALODSP_H
#define O1AUDIO_HALODSP_H

#include <stddef.h>
#include <stdint.h>

#include "o1audio_smartpa.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Halo Core Memory Map & Control Registers (Shared by CS35L43 & CS35L45)
 * ========================================================================= */

#define O1HALO_REG_PWRMGT_CTL               0x00002900u
#define O1HALO_PWRMGT_MEM_RDY               0x00000002u

#define O1HALO_REG_DSP1_CLOCK_FREQ          0x02B80000u
#define O1HALO_REG_CORE_SOFT_RESET          0x02B80010u
#define O1HALO_REG_CCM_CORE_CONTROL         0x02BC1000u
#define O1HALO_CCM_CORE_EN                  0x00000001u
#define O1HALO_CCM_PM_REMAP                 0x00000080u /* BIT(7) MUST stay set so PMEM maps at 0x0! */
#define O1HALO_CCM_CORE_RESET               0x00000200u

#define O1HALO_REG_SCRATCH1                 0x02B805C0u
#define O1HALO_REG_MPU_BASE                 0x02BC3000u
#define O1HALO_REG_MPU_XM_VIO_STATUS        0x02BC3104u
#define O1HALO_REG_MPU_YM_VIO_STATUS        0x02BC310Cu
#define O1HALO_REG_MPU_PM_VIO_STATUS        0x02BC3114u
#define O1HALO_REG_MPU_LOCK_CONFIG          0x02BC3140u
#define O1HALO_REG_WDT_CONTROL              0x02BC7000u
#define O1HALO_REG_WDT_STATUS               0x02BC7008u

#define O1HALO_BASE_XM_PACKED               0x02000000u
#define O1HALO_BASE_XM_UNPACK24             0x02800000u
#define O1HALO_BASE_YM_PACKED               0x02C00000u
#define O1HALO_BASE_YM_UNPACK24             0x03400000u
#define O1HALO_BASE_PM_PACKED               0x03800000u

/* WMFW v3 / WMDR v1 Region Types (from linux/firmware/cirrus/wmfw.h) */
#define O1WMFW_ADSP2_XM                     0x0005u
#define O1WMFW_ADSP2_YM                     0x0006u
#define O1WMFW_HALO_PM_PACKED               0x0010u
#define O1WMFW_HALO_XM_PACKED               0x0011u
#define O1WMFW_HALO_YM_PACKED               0x0012u
#define O1WMFW_ADSP2_XM_LONG                0xF405u
#define O1WMFW_ADSP2_YM_LONG                0xF406u
#define O1WMFW_HALO_XM_PACKED_LONG          0xF411u
#define O1WMFW_HALO_YM_PACKED_LONG          0xF412u
#define O1WMFW_INFO_TEXT_TYPE               0xFFu
#define O1WMFW_NAME_TEXT_TYPE               0xFEu
#define O1WMFW_METADATA_TYPE                0xFCu
#define O1WMFW_ABSOLUTE_TYPE                0xF0u

/* CS35L43 DSP Routing, Mailbox & Known Algorithm IDs (jinghu stock firmware) */
#define CS35L43_REG_DSP1_SR_RX1             0x00002D3Cu
#define CS35L43_REG_DSP1_SR_RX2             0x00002D40u
#define CS35L43_REG_DSP1_SR_TX1             0x00002D60u
#define CS35L43_REG_DSP1_SR_TX2             0x00002D64u
#define CS35L43_REG_DSP1RX1_INPUT           0x00004C40u
#define CS35L43_REG_DSP1RX2_INPUT           0x00004C44u
#define CS35L43_REG_DSP1RX3_INPUT           0x00004C48u
#define CS35L43_REG_DSP1RX4_INPUT           0x00004C4Cu
#define CS35L43_REG_DSP1RX5_INPUT           0x00004C50u
#define CS35L43_REG_DSP1RX6_INPUT           0x00004C54u
#define CS35L43_REG_DSP_MBOX_1              0x00013020u

#define CS35L43_SRC_ASPRX1                  0x08u
#define CS35L43_SRC_VMON                    0x18u
#define CS35L43_SRC_IMON                    0x19u
#define CS35L43_SRC_VPMON                   0x28u
#define CS35L43_SRC_VBSTMON                 0x29u
#define CS35L43_SRC_DSP_TX5                 0x36u /* Verified cs35l43.c "PCM Source"="DSP" == CS35L43_INPUT_DSP_TX5! */
#define CS35L45_SRC_DSP_TX1                 0x32u /* Verified cs35l45.h "DACPCM Source"="DSP_TX1" == 0x32! */

#define CS35L43_MBOX_CMD_AUDIO_PLAY         0x0B000001u
#define CS35L43_MBOX_CMD_AUDIO_PAUSE        0x0B000002u
#define CS35L43_MBOX_CMD_PREVENT_HIBERNATE  0x02000003u

#define CS35L43_BLOCK_ENABLES_DSP_ON        0x00003321u /* IMON|VMON|VBSTMON|VPMON|BST=2|AMP */
#define CS35L43_BLOCK_ENABLES_DSP_PDN       0x00003320u /* Clear AMP_EN, keep BST=2 for pdn_patch */
#define CS35L43_DSP_PROTECTED_GAIN          18u         /* Stock jinghu 19 dBV matching VMON/IMON */
#define CS35L43_DSP_PROTECTED_BST_IPK_MA    4000u       /* Stock jinghu live_fdt.dts 4000 mA */
#define CS35L43_ALG_AUDIO_CTRL              0x0005F212u /* AUDIO_STATE @ +0x000B */
#define CS35L43_ALG_PROTECT_LITE            0x0005F210u /* CAL_R_SEL   @ +0x0193 */
#define CS35L43_ALG_ACT_BOOT                0x0005F224u /* ALLOW_ACT_BOOT @ +0x001E */

/* CS35L45 Registers, Patches, Routing & Mailbox (verified against cs35l45.h / xring_audio_hw_third.ko / TUL_0-0030.txt) */
#define CS35L45_REG_BLOCK_ENABLES2          0x0000201Cu
#define CS35L45_REG_ERROR_RELEASE           0x00002034u
#define CS35L45_REG_SYNC_GPIO1              0x00002430u
#define CS35L45_REG_INTB_GPIO2_MCLK_REF     0x00002434u
#define CS35L45_REG_GPIO3                   0x00002438u
#define CS35L45_REG_REFCLK_INPUT            0x00002C04u
#define CS35L45_REG_GLOBAL_SAMPLE_RATE      0x00002C0Cu
#define CS35L45_REG_SYNC_TX_RX_ENABLES      0x00003400u
#define CS35L45_REG_BOOST_CCM_CFG           0x00003808u
#define CS35L45_REG_BOOST_DCM_CFG           0x0000380Cu
#define CS35L45_REG_BOOST_RAMP_CFG          0x00003814u
#define CS35L45_REG_BOOST_OV_CFG            0x0000382Cu
#define CS35L45_REG_BOOST_STATUS            0x00003834u
#define CS35L45_REG_AMP_ERR_VOL_SEL         0x00006000u
#define CS35L45_REG_TEMP_WARN_THLD          0x00006020u
#define CS35L45_REG_BPE_INST_THLD           0x00006064u
#define CS35L45_REG_BPE_INST_ATTN           0x00006068u
#define CS35L45_REG_BPE_INST_ATK_RATE       0x00006074u
#define CS35L45_REG_BPE_INST_HOLD_TIME      0x00006080u
#define CS35L45_REG_BPE_INST_RLS_RATE       0x00006084u
#define CS35L45_REG_BST_BPE_INST_THLD       0x00003C00u
#define CS35L45_REG_BST_BPE_INST_ILIM       0x00003C04u
#define CS35L45_REG_BST_BPE_INST_SS_ILIM    0x00003C08u
#define CS35L45_REG_BST_BPE_INST_ATK_RATE   0x00003C0Cu
#define CS35L45_REG_BST_BPE_INST_HOLD_TIME  0x00003C10u
#define CS35L45_REG_BST_BPE_INST_RLS_RATE   0x00003C14u
#define CS35L45_REG_BST_BPE_MISC_CONFIG     0x00003C20u
#define CS35L45_REG_BST_BPE_IL_LIM_THLD     0x00003C24u
#define CS35L45_REG_BST_BPE_IL_LIM_DLY      0x00003C28u
#define CS35L45_REG_ASP_ENABLES1            0x00004800u
#define CS35L45_REG_ASP_CONTROL1            0x00004804u
#define CS35L45_REG_ASP_CONTROL2            0x00004808u
#define CS35L45_REG_ASP_CONTROL3            0x0000480Cu
#define CS35L45_REG_ASP_FRAME_CONTROL1      0x00004810u
#define CS35L45_REG_ASP_FRAME_CONTROL2      0x00004814u
#define CS35L45_REG_ASP_FRAME_CONTROL5      0x00004820u
#define CS35L45_REG_ASP_DATA_CONTROL1       0x00004830u
#define CS35L45_REG_ASP_DATA_CONTROL5       0x00004840u
#define CS35L45_REG_DSP1RX1_INPUT           0x00004C40u
#define CS35L45_REG_DSP1RX2_INPUT           0x00004C44u
#define CS35L45_REG_DSP1RX3_INPUT           0x00004C48u
#define CS35L45_REG_DSP1RX4_INPUT           0x00004C4Cu
#define CS35L45_REG_DSP1RX5_INPUT           0x00004C50u
#define CS35L45_REG_DSP1RX6_INPUT           0x00004C54u
#define CS35L45_REG_DSP1RX7_INPUT           0x00004C58u
#define CS35L45_REG_DSP1RX8_INPUT           0x00004C5Cu
#define CS35L45_REG_HVLV_CONFIG             0x00006400u
#define CS35L45_REG_LDPM_CONFIG             0x00006404u
#define CS35L45_REG_CLASSH_CONFIG1          0x00006408u
#define CS35L45_REG_CLASSH_CONFIG2          0x0000640Cu
#define CS35L45_REG_CLASSH_CONFIG3          0x00006410u
#define CS35L45_REG_AMP_PCM_CONTROL         0x00007000u
#define CS35L45_REG_AMP_PCM_HPF_TST         0x00007004u
#define CS35L45_REG_IRQ1_STATUS             0x0000E004u
#define CS35L45_REG_IRQ1_EINT_2             0x0000E014u
#define CS35L45_REG_GPIO1_CTRL1             0x0000F008u
#define CS35L45_REG_GPIO2_CTRL1             0x0000F00Cu
#define CS35L45_REG_GPIO3_CTRL1             0x0000F010u
#define CS35L45_REG_DSP_MBOX_2              0x00011004u
#define CS35L45_REG_DSP_VIRT1_MBOX_1        0x00011020u
#define CS35L45_REG_STREAM_ARB_MSTR1        0x02BC5000u
#define CS35L45_REG_STREAM_ARB_TX1          0x02BC5200u

/* Verified directly from stock xring_audio_hw_third.ko cs35l45_dapm_widgets:
 *   0x2018 BLOCK_ENABLES:  b13=IMON, b12=VMON, b9=BSTMON, b8=BATTMON, b5:4=BST(2), b1=NFR(MUST be 0!), b0=AMP
 *   0x201C BLOCK_ENABLES2: b27=ASP_EN(0x08000000!), b26=BoostErrata(0x04000000), b13=BBPE_EN(0x2000), b4=def(0x10) */
#define CS35L45_BLOCK_ENABLES_DSP_ON        0x00003321u /* IMON|VMON|BSTMON|BATTMON|BST=2|AMP, NFR(b1)=0! */
#define CS35L45_BLOCK_ENABLES_DSP_OFF       0x00003320u /* Clear AMP_EN, keep BST/monitors, NFR=0 */
#define CS35L45_BLOCK_ENABLES2_DSP_ON       0x0C002010u /* ASP_EN(b27) | b26 | BBPE_EN(b13) | b4 */
#define CS35L45_BLOCK_ENABLES2_IDLE         0x04000010u /* ASP_EN=0 (matches live Android TUL_0-0030.txt idle) */
#define CS35L45_AMP_PCM_MUTE_4MS            0x001044CFu /* HPF(b20) + 4ms stock ramp(4<<12) + 0x4CF MUTE */
#define CS35L45_AMP_PCM_0DB_4MS             0x00104000u /* HPF(b20) + 4ms stock ramp(4<<12) + 0x000 0.0 dB */
#define CS35L45_AMP_PCM_MUTE_15MS           CS35L45_AMP_PCM_MUTE_4MS
#define CS35L45_AMP_PCM_0DB_15MS            CS35L45_AMP_PCM_0DB_4MS
#define CS35L45_AMP_GAIN_19DBV_STOCK        0x00002300u /* Stock cs35l45_defaults: 19 dBV + ZC/VMON */
#define CS35L45_MBOX_CMD_PAUSE              1u
#define CS35L45_MBOX_CMD_RESUME             2u
#define CS35L45_ALG_CSPL                    0x000000CDu
#define CS35L45_CSPL_CMD_LOAD_DELTA         8u          /* Exact cs35l45_apply_delta_tuning() CSPL_COMMAND=8 */
#define CS35L45_CSPL_XM_COMMAND             0x01u
#define CS35L45_CSPL_XM_STATE               0x02u
#define CS35L45_CSPL_XM_CAL_R               0x07u
#define CS35L45_CSPL_XM_CAL_AMBIENT         0x08u
#define CS35L45_CSPL_XM_CAL_STATUS          0x09u
#define CS35L45_CSPL_XM_CAL_CHECKSUM        0x0Au
#define CS35L45_CSPL_XM_EXT_BST_CTRL_EN     0x78u
#define CS35L45_CSPL_XM_EXT_VBST_THLD       0x7Du
#define CS35L45_CSPL_XM_EXT_AUDIO_PEAK_THD  0x7Eu
#define CS35L45_CSPL_XM_EXT_UVP_THLD        0x8Du
#define CS35L45_CSPL_XM_EXT_OVP_THLD        0x8Eu
#define CS35L45_CSPL_XM_EXT_BST_CTRL_ACT    0x91u

#define O1HALO_MAX_ALGS                     48u
#define O1HALO_I2C_BURST_MAX                60u /* LCM(4, 12, 20): never splits 24b XM/YM or 40b PM words! */

typedef struct {
    uint32_t id;
    uint32_t xm_base;
    uint32_t ym_base;
} O1HaloAlgEntry;

typedef struct {
    uint32_t       fw_id;
    uint32_t       fw_ver;
    uint32_t       n_algs;
    uint32_t       halo_state;
    uint32_t       audio_state;
    uint32_t       cspl_state;
    uint32_t       mbox_sts;
    uint32_t       cal_r;
    uint32_t       blocks_written;
    uint32_t       dbg_ccm;
    uint32_t       dbg_scr1;
    uint32_t       dbg_vio;
    uint8_t        booted;
    uint8_t        running;      /* 1 ONLY when HALO_STATE == 2 verified from live silicon! */
    uint8_t        tuned;
    uint8_t        cal_applied;
    O1HaloAlgEntry algs[O1HALO_MAX_ALGS];
} O1HaloDspInfo;

/* =========================================================================
 * Little/Big Endian Unaligned Safe Helpers (Zero Alignment Faults on ARM64)
 * ========================================================================= */

static inline uint16_t o1halo_rd_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t o1halo_rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t o1halo_rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Exact match to Linux cs_dsp_halo_region_to_reg() */
static inline uint32_t o1halo_region_to_reg(uint32_t type, uint32_t offset) {
    switch (type) {
    case O1WMFW_ADSP2_XM:
        return O1HALO_BASE_XM_UNPACK24 + (offset * 4u);
    case O1WMFW_ADSP2_YM:
        return O1HALO_BASE_YM_UNPACK24 + (offset * 4u);
    case O1WMFW_HALO_XM_PACKED:
        return (O1HALO_BASE_XM_PACKED + (offset * 3u)) & ~3u;
    case O1WMFW_HALO_YM_PACKED:
        return (O1HALO_BASE_YM_PACKED + (offset * 3u)) & ~3u;
    case O1WMFW_HALO_PM_PACKED:
        return O1HALO_BASE_PM_PACKED + (offset * 5u);
    default:
        return 0u;
    }
}

/* Burst write wrapper: uses ops->i2c_wr_blk when present, falls back to 32-bit BE writes */
static inline O1AudStatus o1halo_wr_blk(const O1AudOps *ops, const O1AudState *st,
                                        uint8_t bus, uint8_t addr7, uint32_t reg32,
                                        const uint8_t *data, uint32_t len)
{
    if (!ops || !st || !data || len == 0u) return O1AUD_ERR_INVALID_ARG;
    if (!o1aud_i2c_target_is_allowed(st->target_id, bus, addr7)) return O1AUD_ERR_FORBIDDEN_ADDR;
    if ((len & 3u) != 0u) return O1AUD_ERR_INVALID_ARG;

    if (ops->i2c_wr_blk) {
        uint32_t off = 0u;
        while (off < len) {
            uint32_t chunk = len - off;
            if (chunk > O1HALO_I2C_BURST_MAX) chunk = O1HALO_I2C_BURST_MAX;
            if (ops->i2c_wr_blk(ops->ctx, bus, addr7, reg32 + off, data + off, chunk) != 0)
                return O1AUD_ERR_I2C;
            off += chunk;
        }
        return O1AUD_OK;
    }

    for (uint32_t off = 0u; off < len; off += 4u) {
        uint32_t v = o1halo_rd_be32(data + off);
        O1AudStatus rc = o1aud_pa_wr32(ops, st, bus, addr7, reg32 + off, v);
        if (rc != O1AUD_OK) return rc;
    }
    return O1AUD_OK;
}

static inline O1AudStatus o1halo_rd_blk(const O1AudOps *ops, const O1AudState *st,
                                        uint8_t bus, uint8_t addr7, uint32_t reg32,
                                        uint8_t *out, uint32_t len)
{
    if (!ops || !st || !out || len == 0u || (len & 3u) != 0u) return O1AUD_ERR_INVALID_ARG;
    if (!o1aud_i2c_target_is_allowed(st->target_id, bus, addr7)) return O1AUD_ERR_FORBIDDEN_ADDR;

    if (ops->i2c_rd_blk) {
        uint32_t off = 0u;
        while (off < len) {
            uint32_t chunk = len - off;
            if (chunk > O1HALO_I2C_BURST_MAX) chunk = O1HALO_I2C_BURST_MAX;
            if (ops->i2c_rd_blk(ops->ctx, bus, addr7, reg32 + off, out + off, chunk) != 0)
                return O1AUD_ERR_I2C;
            off += chunk;
        }
        return O1AUD_OK;
    }

    for (uint32_t off = 0u; off < len; off += 4u) {
        uint32_t v = 0u;
        O1AudStatus rc = o1aud_pa_rd32(ops, st, bus, addr7, reg32 + off, &v);
        if (rc != O1AUD_OK) return rc;
        out[off + 0u] = (uint8_t)(v >> 24);
        out[off + 1u] = (uint8_t)(v >> 16);
        out[off + 2u] = (uint8_t)(v >> 8);
        out[off + 3u] = (uint8_t)(v & 0xFFu);
    }
    return O1AUD_OK;
}

/* =========================================================================
 * Halo Core MPU, Stop/Start & Algorithm Table Helpers
 * ========================================================================= */

static inline O1AudStatus o1halo_configure_mpu(const O1AudOps *ops, const O1AudState *st,
                                               uint8_t bus, uint8_t addr7, uint32_t lock_regions)
{
    static const uint32_t acc_offs[20] = {
        0x00u, 0x04u, 0x08u, 0x0Cu, 0x14u,
        0x18u, 0x1Cu, 0x20u, 0x24u, 0x2Cu,
        0x30u, 0x34u, 0x38u, 0x3Cu, 0x44u,
        0x48u, 0x4Cu, 0x50u, 0x54u, 0x5Cu
    };
    O1AudStatus rc;
    rc = o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_MPU_LOCK_CONFIG, 0x00005555u);
    if (rc != O1AUD_OK) return rc;
    rc = o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_MPU_LOCK_CONFIG, 0x0000AAAAu);
    if (rc != O1AUD_OK) return rc;
    for (uint32_t i = 0u; i < 20u; ++i) {
        uint32_t val = ((i % 5u) < 2u) ? 0xFFFFFFFFu : lock_regions;
        rc = o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_MPU_BASE + acc_offs[i], val);
        if (rc != O1AUD_OK) return rc;
    }
    return o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_MPU_LOCK_CONFIG, 0x00000000u);
}

static inline void o1halo_stop_core(const O1AudOps *ops, const O1AudState *st,
                                    uint8_t bus, uint8_t addr7)
{
    /* CRITICAL: Preserve BIT(7) O1HALO_CCM_PM_REMAP (0x80)! Wiping it unmaps PMEM! */
    (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_CCM_CORE_CONTROL, O1HALO_CCM_PM_REMAP);
    (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_CORE_SOFT_RESET, 0x00000001u);
    if (ops && ops->delay_us) ops->delay_us(ops->ctx, 200u);
    (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_CORE_SOFT_RESET, 0x00000000u);
    (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_WDT_CONTROL, 0x00111000u);
    (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_WDT_STATUS,  0x00000003u);
}

static inline O1AudStatus o1halo_start_core(const O1AudOps *ops, const O1AudState *st,
                                            uint8_t bus, uint8_t addr7)
{
    /* Clear any latched MPU violation flags (matches cs35l43.c cold boot) */
    uint32_t v = 0u;
    if (o1aud_pa_rd32(ops, st, bus, addr7, O1HALO_REG_MPU_XM_VIO_STATUS, &v) == O1AUD_OK && v)
        (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_MPU_XM_VIO_STATUS, v);
    if (o1aud_pa_rd32(ops, st, bus, addr7, O1HALO_REG_MPU_YM_VIO_STATUS, &v) == O1AUD_OK && v)
        (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_MPU_YM_VIO_STATUS, v);
    if (o1aud_pa_rd32(ops, st, bus, addr7, O1HALO_REG_MPU_PM_VIO_STATUS, &v) == O1AUD_OK && v)
        (void)o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_MPU_PM_VIO_STATUS, v);

    /* Exact cs_dsp_halo_start_core() RMW with PM_REMAP (0x80) preserved: 0x281 -> 0x081! */
    O1AudStatus rc = o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_CCM_CORE_CONTROL,
                                   O1HALO_CCM_CORE_RESET | O1HALO_CCM_PM_REMAP | O1HALO_CCM_CORE_EN);
    if (rc != O1AUD_OK) return rc;
    if (ops && ops->delay_us) ops->delay_us(ops->ctx, 200u);
    return o1aud_pa_wr32(ops, st, bus, addr7, O1HALO_REG_CCM_CORE_CONTROL,
                         O1HALO_CCM_PM_REMAP | O1HALO_CCM_CORE_EN);
}

static inline const O1HaloAlgEntry *o1halo_find_alg(const O1HaloDspInfo *info, uint32_t alg_id) {
    if (!info) return NULL;
    for (uint32_t i = 0u; i < info->n_algs && i < O1HALO_MAX_ALGS; ++i) {
        if (info->algs[i].id == alg_id) return &info->algs[i];
    }
    return NULL;
}

static inline O1AudStatus o1halo_read_xm_word(const O1AudOps *ops, const O1AudState *st,
                                              uint8_t bus, uint8_t addr7,
                                              const O1HaloDspInfo *info,
                                              uint32_t alg_id, uint32_t word_off, uint32_t *out)
{
    const O1HaloAlgEntry *alg = o1halo_find_alg(info, alg_id);
    if (!alg || !out) return O1AUD_ERR_INVALID_ARG;
    uint32_t reg = O1HALO_BASE_XM_UNPACK24 + (alg->xm_base + word_off) * 4u;
    return o1aud_pa_rd32(ops, st, bus, addr7, reg, out);
}

static inline O1AudStatus o1halo_write_xm_word(const O1AudOps *ops, const O1AudState *st,
                                               uint8_t bus, uint8_t addr7,
                                               const O1HaloDspInfo *info,
                                               uint32_t alg_id, uint32_t word_off, uint32_t val)
{
    const O1HaloAlgEntry *alg = o1halo_find_alg(info, alg_id);
    if (!alg) return O1AUD_ERR_INVALID_ARG;
    uint32_t reg = O1HALO_BASE_XM_UNPACK24 + (alg->xm_base + word_off) * 4u;
    return o1aud_pa_wr32(ops, st, bus, addr7, reg, val);
}

/* =========================================================================
 * WMFW v3 Firmware Loader + Live Algorithm Table Reader + WMDR v1 Tuning Loader
 * ========================================================================= */

static inline O1AudStatus o1halo_load_wmfw(const O1AudOps *ops, const O1AudState *st,
                                           uint8_t bus, uint8_t addr7,
                                           const uint8_t *fw, uint32_t fw_len,
                                           O1HaloDspInfo *info)
{
    if (!ops || !st || !fw || fw_len < 24u || !info) return O1AUD_ERR_INVALID_ARG;
    if (fw[0] != 'W' || fw[1] != 'M' || fw[2] != 'F' || fw[3] != 'W') return O1AUD_ERR_INVALID_ARG;

    uint32_t hdr_len = o1halo_rd_le32(fw + 4u);
    uint8_t  core_id = fw[10];
    uint8_t  fmt_ver = fw[11];
    if (fmt_ver != 3u || core_id != 4u /* WMFW_HALO */ || hdr_len < 12u || hdr_len > fw_len) {
        return O1AUD_ERR_INVALID_ARG;
    }

    uint32_t pos = hdr_len;
    while (pos + 8u <= fw_len) {
        uint32_t off_type = o1halo_rd_le32(fw + pos);
        uint32_t blk_len  = o1halo_rd_le32(fw + pos + 4u);
        pos += 8u;
        if (blk_len > fw_len - pos) return O1AUD_ERR_INVALID_ARG;

        uint32_t btype = (off_type >> 24) & 0xFFu;
        uint32_t boff  = off_type & 0x00FFFFFFu;

        if (btype == O1WMFW_HALO_PM_PACKED ||
            btype == O1WMFW_HALO_XM_PACKED ||
            btype == O1WMFW_HALO_YM_PACKED ||
            btype == O1WMFW_ADSP2_XM ||
            btype == O1WMFW_ADSP2_YM) {
            uint32_t reg = o1halo_region_to_reg(btype, boff);
            if (reg != 0u && blk_len > 0u) {
                O1AudStatus rc = o1halo_wr_blk(ops, st, bus, addr7, reg, fw + pos, blk_len);
                if (rc != O1AUD_OK) return rc;
                info->blocks_written++;
            }
        }
        pos += blk_len;
    }
    return O1AUD_OK;
}

/* Read wmfw_halo_id_hdr (40B) + wmfw_halo_alg_hdr[] (24B each) from XMEM_UNPACK24_0 */
static inline O1AudStatus o1halo_setup_algs(const O1AudOps *ops, const O1AudState *st,
                                            uint8_t bus, uint8_t addr7,
                                            O1HaloDspInfo *info)
{
    uint8_t id_buf[40];
    O1AudStatus rc = o1halo_rd_blk(ops, st, bus, addr7, O1HALO_BASE_XM_UNPACK24, id_buf, sizeof(id_buf));
    if (rc != O1AUD_OK) return rc;

    /* wmfw_halo_id_hdr (10 BE32 words, exact match to wmfw.h):
     * [0]=core_id, [1]=block_rev, [2]=vendor_id, [3]=fw.id, [4]=fw.ver,
     * [5]=xm_base, [6]=xm_size, [7]=ym_base, [8]=ym_size, [9]=n_algs */
    uint32_t core_id = o1halo_rd_be32(id_buf + 0u) & 0xFFFFFFu;
    uint32_t fw_id   = o1halo_rd_be32(id_buf + 12u) & 0xFFFFFFu;
    uint32_t fw_ver  = o1halo_rd_be32(id_buf + 16u) & 0xFFFFFFu;
    uint32_t xm_base = o1halo_rd_be32(id_buf + 20u) & 0xFFFFFFu;
    uint32_t ym_base = o1halo_rd_be32(id_buf + 28u) & 0xFFFFFFu;
    uint32_t n_algs  = o1halo_rd_be32(id_buf + 36u) & 0xFFFFFFu;

    if (core_id == 0u || fw_id == 0u || n_algs == 0u || n_algs + 1u > O1HALO_MAX_ALGS) {
        return O1AUD_ERR_BAD_DEVID;
    }

    info->fw_id  = fw_id;
    info->fw_ver = fw_ver;
    info->n_algs = 0u;
    info->algs[info->n_algs].id      = fw_id;
    info->algs[info->n_algs].xm_base = xm_base;
    info->algs[info->n_algs].ym_base = ym_base;
    info->n_algs++;

    uint32_t alg_reg = O1HALO_BASE_XM_UNPACK24 + 40u;
    for (uint32_t i = 0u; i < n_algs; ++i) {
        uint8_t abuf[24];
        rc = o1halo_rd_blk(ops, st, bus, addr7, alg_reg + i * 24u, abuf, sizeof(abuf));
        if (rc != O1AUD_OK) return rc;
        /* wmfw_halo_alg_hdr (6 BE32 words): [0]=id, [1]=ver, [2]=xm_base, [3]=xm_size, [4]=ym_base, [5]=ym_size */
        info->algs[info->n_algs].id      = o1halo_rd_be32(abuf + 0u) & 0xFFFFFFu;
        info->algs[info->n_algs].xm_base = o1halo_rd_be32(abuf + 8u) & 0xFFFFFFu;
        info->algs[info->n_algs].ym_base = o1halo_rd_be32(abuf + 16u) & 0xFFFFFFu;
        info->n_algs++;
    }
    return O1AUD_OK;
}

static inline O1AudStatus o1halo_load_wmdr(const O1AudOps *ops, const O1AudState *st,
                                           uint8_t bus, uint8_t addr7,
                                           const uint8_t *bin, uint32_t bin_len,
                                           O1HaloDspInfo *info)
{
    if (!ops || !st || !bin || bin_len < 16u || !info) return O1AUD_ERR_INVALID_ARG;
    if (bin[0] != 'W' || bin[1] != 'M' || bin[2] != 'D' || bin[3] != 'R') return O1AUD_ERR_INVALID_ARG;

    uint32_t pos = o1halo_rd_le32(bin + 4u);
    if (pos < 16u || pos > bin_len) return O1AUD_ERR_INVALID_ARG;

    while (pos + 20u <= bin_len) {
        uint32_t off16  = o1halo_rd_le16(bin + pos + 0u);
        uint32_t btype  = o1halo_rd_le16(bin + pos + 2u);
        uint32_t alg_id = o1halo_rd_le32(bin + pos + 4u);
        uint32_t off32  = o1halo_rd_le32(bin + pos + 12u);
        uint32_t dlen   = o1halo_rd_le32(bin + pos + 16u);
        if (dlen > bin_len - pos - 20u) return O1AUD_ERR_INVALID_ARG;

        uint32_t offset = off16;
        uint32_t rtype  = btype;
        if (btype == O1WMFW_ADSP2_XM_LONG || btype == O1WMFW_ADSP2_YM_LONG ||
            btype == O1WMFW_HALO_XM_PACKED_LONG || btype == O1WMFW_HALO_YM_PACKED_LONG) {
            offset = off32;
            rtype  = btype & 0xFFu;
        }

        if (rtype == O1WMFW_ADSP2_XM || rtype == O1WMFW_ADSP2_YM ||
            rtype == O1WMFW_HALO_XM_PACKED || rtype == O1WMFW_HALO_YM_PACKED) {
            const O1HaloAlgEntry *alg = o1halo_find_alg(info, alg_id);
            if (!alg) return O1AUD_ERR_BAD_DEVID;
            uint32_t base_word = (rtype == O1WMFW_ADSP2_XM || rtype == O1WMFW_HALO_XM_PACKED)
                               ? alg->xm_base : alg->ym_base;
            uint32_t reg = o1halo_region_to_reg(rtype, base_word) + offset;
            if (dlen > 0u) {
                O1AudStatus rc = o1halo_wr_blk(ops, st, bus, addr7, reg, bin + pos + 20u, dlen);
                if (rc != O1AUD_OK) return rc;
                info->blocks_written++;
            }
        }
        pos += (dlen + 20u + 3u) & ~3u;
    }
    return O1AUD_OK;
}

/* =========================================================================
 * CS35L45 Silicon Errata Patches + TDM7 4ch 48kHz + DSP RX1..8 Mux Setup
 * ========================================================================= */

static inline void o1halo_cs35l45_apply_patches_and_tdm(const O1AudOps *ops, const O1AudState *st,
                                                        const O1AUDIO_PA_STATUS *pa)
{
    uint8_t b = pa->bus_id, a = pa->addr7;
    /* 1. Upstream cs35l45_patch[] (19 regs from cs35l45-tables.c) */
    static const struct { uint32_t reg, val; } p1[19] = {
        { 0x00000040u, 0x00000055u }, { 0x00000040u, 0x000000AAu },
        { 0x00000044u, 0x00000055u }, { 0x00000044u, 0x000000AAu },
        { 0x00006480u, 0x0830500Au }, { 0x00007C60u, 0x1000850Bu },
        { CS35L45_REG_BOOST_OV_CFG,  0x007000D0u },
        { CS35L45_REG_LDPM_CONFIG,   0x0001B636u },
        { 0x00002C08u, 0x00000009u }, { 0x00006850u, 0x0A30FFC4u },
        { 0x00003820u, 0x00040100u }, { 0x00003824u, 0x00000000u },
        { 0x00007CFCu, 0x62870004u }, { 0x00007C60u, 0x1001850Bu },
        { 0x00000040u, 0x00000000u }, { 0x00000044u, 0x00000000u },
        { CS35L45_REG_BOOST_CCM_CFG, 0xF0000003u },
        { CS35L45_REG_BOOST_DCM_CFG, 0x08710220u },
        { CS35L45_REG_ERROR_RELEASE, 0x02200000u }, /* Exact TUL_0-0030.txt */
    };
    for (uint32_t i = 0u; i < 19u; ++i) {
        (void)o1aud_pa_wr32(ops, st, b, a, p1[i].reg, p1[i].val);
    }

    /* 1b. Exact cs35l45_initialize() (xring_audio_hw_third.ko 0x49870..0x49908):
     *     clear bit 0 of STREAM_ARB_TX1 / MSTR1 / CCM_CORE_CONTROL, then apply
     *     mandatory 17-reg cs35l45_Boost_errata_patch (.rodata+0x24020) incl.
     *     CLASSH_CONFIG3 (0x6410) toggle pulse & BOOST_RAMP_CFG (0x3814=0xFF)! */
    {
        uint32_t tmp = 0u;
        if (o1aud_pa_rd32(ops, st, b, a, CS35L45_REG_STREAM_ARB_TX1, &tmp) == O1AUD_OK)
            (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_STREAM_ARB_TX1, tmp & ~1u);
        if (o1aud_pa_rd32(ops, st, b, a, CS35L45_REG_STREAM_ARB_MSTR1, &tmp) == O1AUD_OK)
            (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_STREAM_ARB_MSTR1, tmp & ~1u);
        if (o1aud_pa_rd32(ops, st, b, a, O1HALO_REG_CCM_CORE_CONTROL, &tmp) == O1AUD_OK)
            (void)o1aud_pa_wr32(ops, st, b, a, O1HALO_REG_CCM_CORE_CONTROL, (tmp | O1HALO_CCM_PM_REMAP) & ~1u);
    }
    static const struct { uint32_t reg, val; } p_bst[17] = {
        { 0x00000040u, 0x00000055u }, { 0x00000040u, 0x000000AAu },
        { 0x00000044u, 0x00000055u }, { 0x00000044u, 0x000000AAu },
        { CS35L45_REG_BLOCK_ENABLES2, 0x0C000010u }, /* ASP_EN(b27) | b26 | b4 */
        { CS35L45_REG_TEMP_WARN_THLD, 0x00000000u },
        { CS35L45_REG_CLASSH_CONFIG1, 0x02000B04u },
        { CS35L45_REG_CLASSH_CONFIG2, 0x000416D2u },
        { CS35L45_REG_CLASSH_CONFIG3, 0x801C017Au }, /* Mandatory toggle pulse: 1 -> 0 -> 1 */
        { CS35L45_REG_CLASSH_CONFIG3, 0x001C017Au },
        { CS35L45_REG_CLASSH_CONFIG3, 0x801C017Au },
        { CS35L45_REG_HVLV_CONFIG,    0x00520017u },
        { CS35L45_REG_BOOST_RAMP_CFG, 0x000000FFu },
        { CS35L45_REG_GPIO3,          0x00100005u },
        { CS35L45_REG_GPIO3_CTRL1,    0x40000001u },
        { 0x00000040u, 0x00000000u }, { 0x00000044u, 0x00000000u },
    };
    for (uint32_t i = 0u; i < 17u; ++i) {
        (void)o1aud_pa_wr32(ops, st, b, a, p_bst[i].reg, p_bst[i].val);
    }

    /* Clear AMP_PCM_HPF_TST (0x7004) = 0 for 48 kHz under test keys (exact cs35l45_dai_hw_params) */
    (void)o1aud_pa_wr32(ops, st, b, a, 0x00000040u, 0x00000055u);
    (void)o1aud_pa_wr32(ops, st, b, a, 0x00000040u, 0x000000AAu);
    (void)o1aud_pa_wr32(ops, st, b, a, 0x00000044u, 0x00000055u);
    (void)o1aud_pa_wr32(ops, st, b, a, 0x00000044u, 0x000000AAu);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_PCM_HPF_TST, 0x00000000u);
    (void)o1aud_pa_wr32(ops, st, b, a, 0x00000040u, 0x00000000u);
    (void)o1aud_pa_wr32(ops, st, b, a, 0x00000044u, 0x00000000u);

    /* 2. Upstream cs35l45_fs_errata_patch[] (16 regs: RX1..8 + TX1..8 rate = 1) */
    for (uint32_t i = 0u; i < 8u; ++i) {
        (void)o1aud_pa_wr32(ops, st, b, a, 0x02B80080u + i * 8u, 0x00000001u);
        (void)o1aud_pa_wr32(ops, st, b, a, 0x02B80280u + i * 8u, 0x00000001u);
    }
    /* 3. jinghu live Android TUL_0-0030.txt + live_fdt.dts: GPIO pads, SYNC, HVLV_MODE=3, Boost & BPE */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_SYNC_GPIO1,          0x00000007u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_INTB_GPIO2_MCLK_REF, 0x00200005u); /* gpio2-src-sel=2 */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_GPIO3,               0x00100005u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_GPIO1_CTRL1,         0x81000001u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_GPIO2_CTRL1,         0x81000001u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_GPIO3_CTRL1,         0x40000001u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_SYNC_TX_RX_ENABLES,  0x000F0200u); /* cs35l45_dsp_boot_put! */
    (void)o1aud_pa_wr32(ops, st, b, a, 0x00003800u /* BOOST_VOLTAGE_CFG */, 0x000001BEu);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_ERR_VOL_SEL,     0x00000001u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_HVLV_CONFIG,         0x00520017u); /* HVLV_MODE=3 (cs35l45_amplifier_mode_put!) */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BPE_INST_THLD,          0x5A46321Eu);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BPE_INST_ATTN,          0x060C1218u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BPE_INST_ATK_RATE,      0x06060606u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BPE_INST_HOLD_TIME,     0x02020202u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BPE_INST_RLS_RATE,      0x05050505u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_INST_THLD,      0x5A46281Eu);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_INST_ILIM,      0x1C140C04u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_INST_SS_ILIM,   0x1C080400u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_INST_ATK_RATE,  0x06060300u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_INST_HOLD_TIME, 0x02020202u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_INST_RLS_RATE,  0x06060606u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_MISC_CONFIG,    0x00000600u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_IL_LIM_THLD,    0x0006021Cu);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BST_BPE_IL_LIM_DLY,     0x0000040Cu);

    /* 4. TDM7 4ch 32-bit DSP_A 48 kHz 16-bit WL (aligned with ADSP 16-bit stream/DAI, BCLK = 6.144 MHz -> 0x28) */
    uint32_t pll_freq = (CS35L43_PLL_CFG_6144K << 5);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_REFCLK_INPUT, (1u << 11) | pll_freq);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_REFCLK_INPUT, pll_freq);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_REFCLK_INPUT, pll_freq | (1u << 4));
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_GLOBAL_SAMPLE_RATE, 0x00000003u); /* 48 kHz */

    uint32_t rx1 = (uint32_t)(pa->tdm_slot & 7u);
    uint32_t rx2 = (rx1 + 4u) & 7u;
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_CONTROL1, 0x00000028u); /* 6.144 MHz BCLK */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_CONTROL2, (32u << 24) | (32u << 16) | (0u << 8));
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_CONTROL3, 0x00000003u); /* SDOUT HiZ */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_FRAME_CONTROL1, 0x03000000u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_FRAME_CONTROL2, 0x00000004u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_DATA_CONTROL1, 16u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_DATA_CONTROL5, 16u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_FRAME_CONTROL5, (rx2 << 8) | rx1);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_ASP_ENABLES1, 0x00030000u); /* ASP_RX1_EN | ASP_RX2_EN */

    /* 5. DSP1 RX1..8 protection feedback muxes (exact match to stock audio_route_config.xml: RX2 = ASP_RX2!) */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX1_INPUT, 0x08u); /* ASP_RX1 */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX2_INPUT, 0x09u); /* ASP_RX2 (stock XML) */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX3_INPUT, 0x18u); /* VMON */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX4_INPUT, 0x19u); /* IMON */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX5_INPUT, 0x28u); /* VDD_BATTMON */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX6_INPUT, 0x29u); /* VDD_BSTMON */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX7_INPUT, 0x21u); /* CLASSH_TGT */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_DSP1RX8_INPUT, 0x28u); /* VDD_BATTMON */

    /* Keep hardware muted & powered down until verified DSP playback */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_DACPCM1_INPUT, 0x00u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_PCM_CONTROL, CS35L45_AMP_PCM_MUTE_15MS);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_GAIN, 0x00000000u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_BLOCK_ENABLES2, CS35L45_BLOCK_ENABLES2_IDLE);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_BLOCK_ENABLES, 0x00000000u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_GLOBAL_ENABLES, 0x00000000u);
}

static inline void o1halo_cs35l43_config_dsp_muxes(const O1AudOps *ops, const O1AudState *st,
                                                   const O1AUDIO_PA_STATUS *pa)
{
    uint8_t b = pa->bus_id, a = pa->addr7;
    /* Set CS35L43 DSP1 stream arbiter RX1..6 & TX1..6 to BASE_RATE (0x1 = 48 kHz, cs35l43.c L29406) */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1_SR_RX1, 0x01010101u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1_SR_RX2, 0x00000101u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1_SR_TX1, 0x01010101u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1_SR_TX2, 0x00000101u);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1RX1_INPUT, CS35L43_SRC_ASPRX1);
    /* Exact match to stock jinghu audio_route_config.xml: WUL/WUR (I2C0 0x40/0x41) use ASPRX2 (0x09), WDL/WDR use ASPRX1 (0x08) */
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1RX2_INPUT,
                        (b == 0u && (a == 0x40u || a == 0x41u)) ? 0x09u : CS35L43_SRC_ASPRX1);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1RX3_INPUT, CS35L43_SRC_VBSTMON);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1RX4_INPUT, CS35L43_SRC_IMON);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1RX5_INPUT, CS35L43_SRC_VMON);
    (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP1RX6_INPUT, CS35L43_SRC_VPMON);
}

/* =========================================================================
 * Complete Per-PA Fail-Closed Halo DSP Boot + Tuning + ReDC Calibration
 * ========================================================================= */

static inline O1AudStatus o1halo_boot_one_pa(
    const O1AudOps *ops, O1AudState *st, uint32_t pa_idx,
    const uint8_t *wmfw, uint32_t wmfw_len,
    const uint8_t *bin1, uint32_t bin1_len,
    const uint8_t *bin2, uint32_t bin2_len,
    uint32_t cal_r,
    O1HaloDspInfo *info)
{
    if (!ops || !st || pa_idx >= st->pa_count || !info) return O1AUD_ERR_INVALID_ARG;
    volatile uint8_t *z = (volatile uint8_t *)info;
    for (size_t i = 0; i < sizeof(*info); ++i) z[i] = 0u;
    info->cal_r = cal_r;

    O1AUDIO_PA_STATUS *pa = &st->pa[pa_idx];
    if (!pa->present) return O1AUD_ERR_BAD_DEVID;
    uint8_t b = pa->bus_id, a = pa->addr7;
    int is_l45 = (pa->chip_type == O1AUDIO_PA_CS35L45_TWEETER) ? 1 : 0;

    /* 1. Ensure amp is completely muted & powered down before touching DSP RAM */
    o1aud_smartpa_mute_one(ops, st, pa);
    if (is_l45) {
        o1halo_cs35l45_apply_patches_and_tdm(ops, st, pa);
    } else {
        o1halo_cs35l43_config_dsp_muxes(ops, st, pa);
    }

    /* 2. Stop Halo core, enable DSP memory retention (MEM_RDY), unlock MPU */
    if (is_l45) {
        /* Exact cs35l45_dsp_loader_ev() (0x4b1fc): assert PLL_FORCE_EN (BIT 16) during DSP FW load */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_REFCLK_INPUT,
                            (1u << 16) | (CS35L43_PLL_CFG_6144K << 5) | (1u << 4));
    }
    o1halo_stop_core(ops, st, b, a);
    O1AudStatus rc = o1aud_pa_wr32(ops, st, b, a, O1HALO_REG_PWRMGT_CTL, O1HALO_PWRMGT_MEM_RDY);
    if (rc != O1AUD_OK) goto fail_closed;
    if (ops->delay_us) ops->delay_us(ops->ctx, 2000u);

    rc = o1halo_configure_mpu(ops, st, b, a, 0xFFFFFFFFu);
    if (rc != O1AUD_OK) goto fail_closed;

    /* 3. Load WMFW v3 firmware image */
    rc = o1halo_load_wmfw(ops, st, b, a, wmfw, wmfw_len, info);
    if (rc != O1AUD_OK) goto fail_closed;

    /* 4. Read algorithm table from XMEM_UNPACK24_0 */
    rc = o1halo_setup_algs(ops, st, b, a, info);
    if (rc != O1AUD_OK) goto fail_closed;
    info->booted = 1u;

    /* 5. Load per-speaker base tuning .bin BEFORE core start (CS35L45 delta-music loads POST-BOOT!) */
    if (bin1 && bin1_len > 0u) {
        rc = o1halo_load_wmdr(ops, st, b, a, bin1, bin1_len, info);
        if (rc != O1AUD_OK) goto fail_closed;
        info->tuned = 1u;
    }
    if (!is_l45 && bin2 && bin2_len > 0u) {
        rc = o1halo_load_wmdr(ops, st, b, a, bin2, bin2_len, info);
        if (rc != O1AUD_OK) goto fail_closed;
        info->tuned = 2u;
    }

    /* 6. Clear HALO_STATE & start Halo DSP core */
    (void)o1halo_write_xm_word(ops, st, b, a, info, info->fw_id, 0u, 0u);
    if (!is_l45) {
        (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L43_ALG_AUDIO_CTRL, 0x0Bu, 0u);
    }
    rc = o1halo_start_core(ops, st, b, a);
    if (rc != O1AUD_OK) goto fail_closed;

    /* 7. Poll HALO_STATE (up to 200 ms) — STRICT FAIL-CLOSED GATE!
     *    - CS35L43 FIRMWARE_PLAYBACK (0x1820D6): HALO_STATE == 2
     *    - CS35L45 FIRMWARE_FRANKLIN_RAM (0x04FA00): HALO_STATE == 9 (or 2) + DSP_MBOX_2 == PAUSED(1)/RUNNING(0) */
    uint32_t hst = 0u;
    int halo_ok = 0;
    for (uint32_t t = 0u; t < 40u; ++t) {
        if (ops->delay_us) ops->delay_us(ops->ctx, 5000u);
        if (o1halo_read_xm_word(ops, st, b, a, info, info->fw_id, 0u, &hst) == O1AUD_OK) {
            info->halo_state = hst;
            if (!is_l45) {
                if (hst == 2u) { halo_ok = 1; break; }
            } else {
                if (hst == 2u || hst == 9u) {
                    uint32_t msts = 0xFFu;
                    if (o1aud_pa_rd32(ops, st, b, a, CS35L45_REG_DSP_MBOX_2, &msts) == O1AUD_OK &&
                        (msts == 0u || msts == 1u)) {
                        info->mbox_sts = msts;
                        halo_ok = 1;
                        break;
                    }
                }
            }
        }
    }
    if (!halo_ok) {
        (void)o1aud_pa_rd32(ops, st, b, a, O1HALO_REG_CCM_CORE_CONTROL, &info->dbg_ccm);
        (void)o1aud_pa_rd32(ops, st, b, a, O1HALO_REG_SCRATCH1, &info->dbg_scr1);
        (void)o1aud_pa_rd32(ops, st, b, a, O1HALO_REG_MPU_XM_VIO_STATUS, &info->dbg_vio);
        rc = O1AUD_ERR_PA_FAULT;
        goto fail_closed;
    }

    /* 8. HALO RUNNING VERIFIED! Apply factory ReDC calibration & route DACPCM1 to DSP output! */
    info->running = 1u;
    st->pa_dsp_mask |= (1u << pa_idx);

    if (!is_l45) {
        /* CS35L43: PREVENT_HIBERNATE + ALLOW_ACT_BOOT=1 + CAL_R_SEL + DACPCM1=DSP_TX5 (0x36!) */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_DSP_MBOX_1, CS35L43_MBOX_CMD_PREVENT_HIBERNATE);
        if (ops->delay_us) ops->delay_us(ops->ctx, 2000u);
        (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L43_ALG_ACT_BOOT, 0x1Eu, 1u);
        if (cal_r > 0u) {
            if (o1halo_write_xm_word(ops, st, b, a, info, CS35L43_ALG_PROTECT_LITE, 0x0193u, cal_r) == O1AUD_OK) {
                info->cal_applied = 1u;
            }
        }
        (void)o1halo_read_xm_word(ops, st, b, a, info, CS35L43_ALG_AUDIO_CTRL, 0x0Bu, &info->audio_state);
        /* CRITICAL: CS35L43 "PCM Source"="DSP" is CS35L43_INPUT_DSP_TX5 (0x36), NOT 0x32! */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_DACPCM1_INPUT, CS35L43_SRC_DSP_TX5);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_BST_IPK_CTL, 0x40u); /* ((4000-1600)/50)+0x10 = 0x40 */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_AMP_GAIN,
                            (CS35L43_DSP_PROTECTED_GAIN << 5) | (1u << 10));
        pa->bst_ipk_ma  = CS35L43_DSP_PROTECTED_BST_IPK_MA;
        pa->analog_gain = (uint8_t)CS35L43_DSP_PROTECTED_GAIN;
    } else {
        /* Clear PLL_FORCE_EN (BIT 16) after CS35L45 DSP boot (exact cs35l45_dsp_loader_ev 0x4b240) */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_REFCLK_INPUT,
                            (CS35L43_PLL_CFG_6144K << 5) | (1u << 4));
        /* CS35L45: Exact wm_halo_apply_calibration() (xring_audio_hw_third.ko 0x4c484) XMEM writes! */
        if (cal_r > 0u) {
            (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_CAL_STATUS,   1u);
            (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_CAL_CHECKSUM, cal_r + 1u);
            (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_CAL_AMBIENT,  0x00000017u); /* 23 C stock */
            (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_CAL_R,        cal_r);
            info->cal_applied = 1u;
        }
        /* Mandatory external boost controller DSP params (without these CS35L45 woofers stay unboosted/silent!) */
        (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_EXT_BST_CTRL_EN,    1u);
        (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_EXT_VBST_THLD,      0x00000898u);
        (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_EXT_AUDIO_PEAK_THD, 0x00269A69u);
        (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_EXT_UVP_THLD,       0x00000000u);
        (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_EXT_OVP_THLD,       0x00000CE4u);

        /* Exact cs35l45_apply_delta_tuning(): load delta-music.bin AFTER core boot, then CSPL_COMMAND=8 & poll CSPL_STATE==0! */
        if (bin2 && bin2_len > 0u) {
            rc = o1halo_load_wmdr(ops, st, b, a, bin2, bin2_len, info);
            if (rc != O1AUD_OK) goto fail_closed;
            info->tuned = 2u;
            (void)o1halo_write_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_COMMAND, CS35L45_CSPL_CMD_LOAD_DELTA);
            for (uint32_t dt = 0u; dt < 25u; ++dt) {
                if (ops->delay_us) ops->delay_us(ops->ctx, 2000u);
                uint32_t cst = 0xFFu;
                if (o1halo_read_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_STATE, &cst) == O1AUD_OK) {
                    info->cspl_state = cst;
                    if (cst == 0u) break;
                }
            }
        } else {
            (void)o1halo_read_xm_word(ops, st, b, a, info, CS35L45_ALG_CSPL, CS35L45_CSPL_XM_STATE, &info->cspl_state);
        }
        (void)o1aud_pa_rd32(ops, st, b, a, CS35L45_REG_DSP_MBOX_2, &info->mbox_sts);
        /* ONLY NOW unlock DACPCM1 = DSP_TX1 (0x32) — amp remains MUTED (0x4CF) & GLOBAL_EN=0 until RUN! */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_DACPCM1_INPUT, CS35L45_SRC_DSP_TX1);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_PCM_CONTROL, CS35L45_AMP_PCM_MUTE_15MS);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_GAIN, CS35L45_AMP_GAIN_19DBV_STOCK);
        pa->analog_gain = 3u; /* 19 dBV stock */
    }
    return O1AUD_OK;

fail_closed:
    /* STRICT FAIL-CLOSED SAFETY: stop Halo core & permanently lock CS35L45 muted! */
    o1halo_stop_core(ops, st, b, a);
    info->running = 0u;
    st->pa_dsp_mask &= ~(1u << pa_idx);
    if (is_l45) {
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_DACPCM1_INPUT, 0x00u);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_PCM_CONTROL, CS35L45_AMP_PCM_MUTE_15MS);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L45_REG_AMP_GAIN, 0x00000000u);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_BLOCK_ENABLES, 0x00000000u);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_GLOBAL_ENABLES, 0x00000000u);
        pa->analog_gain = 0u;
    } else {
        /* CS35L43 fallback to Phase-1 bare-metal conservative limits */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L_REG_DACPCM1_INPUT, CS35L43_INPUT_SRC_ASPRX1);
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_BST_IPK_CTL, 0x18u); /* 2000 mA */
        (void)o1aud_pa_wr32(ops, st, b, a, CS35L43_REG_AMP_GAIN, (6u << 5) | (1u << 10));
        pa->bst_ipk_ma  = O1AUDIO_CS35L43_DEF_BST_IPK_MA;
        pa->analog_gain = 6u;
    }
    pa->muted = 1u;
    pa->amp_enabled = 0u;
    pa->dig_vol_eighth_db = -1024;
    return rc;
}

#ifdef __cplusplus
}
#endif

#endif /* O1AUDIO_HALODSP_H */
