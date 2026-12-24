/*
 * o1audio_smartpa.h — Pure C11 XRING O1 Audio Hardware, SmartPA Anti-Burn Guardrails,
 *                     CS47L92 Codec/Mic, HL5281/FSA4480 USB-C Audio Switch & PCM Core
 *
 * Verified strictly against:
 *   - jinghu & dijun live_fdt.dts (i2c@EC100000/EC101000/EC102000/EC10D000,
 *     xring,xr-audif@E1310000, xring,adsp-boot @ 0x41680000/0x47D80000/0x49180000,
 *     xring_ipc@EC011000 vc_id=0x05/0x48, dma-controller@ED014000)
 *   - Xiaomi stock audio_route_config.xml & audio_resource_config.xml
 *     (FK_XR_TDM7_RX speakers, FK_XR_TDM9_RX wired headset, FK_XR_TDM9_TX mics)
 *   - o1dp_core.h (HL5281/FSA4480 @ I2C13 0x42 BBM sequence + PAD_GPIO_111)
 *
 * Safety Iron Laws (Zero Hardware Damage Guarantee):
 *   1. PRJ-060 TrustZone Firewall: NEVER accesses >= +0x800 in PERI_CRG / PERIL_IOC /
 *      PERIR_IOC / PERI_IOM!
 *   2. SmartPA Anti-Burn Law:
 *      - All CS35L43 / CS35L45 boot MUTED (AMP_EN=0, GLOBAL_EN=0, DIG_VOL=-128dB).
 *      - Hard digital volume ceiling: CS35L43 <= -15.0 dB (-120 eighth-dB), CS35L45 tweeter LOCKED MUTED (-1024).
 *      - Hard analog gain ceiling: CS35L43 <= 6, CS35L45 tweeter LOCKED 0.
 *      - Hard boost peak current ceiling: CS35L43 <= 2500mA (default 2000mA), CS35L45 <= 1600mA.
 *      - PCM HPF enabled + software integer DC-blocker + constant-DC rail rejection +
 *        symmetric peak limiter (<= -12 dBFS playback, <= -18 dBFS selftest).
 *      - Auto-mute + power-down on unload, stop, remove, shutdown, idle, or any chip fault!
 *   3. dijun Haptic Protection: NEVER touches I2C0 addr 0x43 (CS40L26A linear motor) on dijun!
 *   4. DP Alt-Mode Coexistence: preserves HL5281 reg04==0xF8 owned by o1dp.sys unless forced.
 *   5. 100% Integer / Fixed-Point (ZERO SIMD / ZERO FP instructions under -mgeneral-regs-only).
 */

#ifndef O1AUDIO_SMARTPA_H
#define O1AUDIO_SMARTPA_H

#include <stddef.h>
#include <stdint.h>

#include "o1audio_ioctl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Physical Addresses (Verified from jinghu & dijun live_fdt.dts)
 * ========================================================================= */

#define O1AUD_PA_PERI_CRG               0xEC001000ULL /* NS window < 0x800 (PRJ-060!) */
#define O1AUD_PA_PERI_IOM               0xEC130000ULL /* NS window < 0x800 (PRJ-060!) */
#define O1AUD_PA_PERIL_IOC              0xEC138000ULL /* NS window < 0x800 (PRJ-060!) */
#define O1AUD_PA_PERIR_IOC              0xEC139000ULL /* NS window < 0x800 (PRJ-060!) */
#define O1AUD_PA_GPIO_PERI              0xEC128000ULL /* Bank3=+0x00, Bank4=+0x80, Bank5=+0x100 */

#define O1AUD_PA_I2C0                   0xEC100000ULL /* SmartPA primary (dijun B+T, jinghu WUL/WUR/TUL/TUR) */
#define O1AUD_PA_I2C1                   0xEC101000ULL /* SmartPA secondary (jinghu WDL/WDR/TDL/TDR; disabled on dijun) */
#define O1AUD_PA_I2C2                   0xEC102000ULL /* CS47L92 Madera Codec @ 0x1A */
#define O1AUD_PA_I2C13                  0xEC10D000ULL /* HL5281 / FSA4480 USB-C Audio Switch @ 0x42 */

#define O1AUD_PA_AUDIF                  0xE1310000ULL /* size 0x1000, GIC SPI 0x15A/0x15B */
#define O1AUD_PA_AXI_DMAC               0xED014000ULL /* size 0x4000, 30ch DW AXI DMA, GIC SPI 0xA9 */
#define O1AUD_PA_XRING_IPC              0xEC011000ULL /* size 0x1000, vc_id=0x05(PERI)/0x48(AO) */
#define O1AUD_PA_ADSP_SHMEM             0x49180000ULL /* size 0x200000 (rsv_mem_adsp_share) */

#define O1AUD_I2C_ADDR_CS47L92          0x1Au
#define O1AUD_I2C_ADDR_HL5281           0x42u
#define O1AUD_I2C_ADDR_DIJUN_HAPTIC     0x43u         /* CS40L26A on dijun I2C0 - FORBIDDEN! */

/* Verified Board Reset GPIOs (from live_fdt.dts phandle resolution) */
#define O1AUD_GPIO_CS47L92_RESET        81u  /* phandle 0x62 (0xEC128000) bit 0  = GPIO_081 */
#define O1AUD_GPIO_HL5281_UART          111u /* phandle 0x62 (0xEC128000) bit 30 = GPIO_111 */
#define O1AUD_GPIO_DIJUN_PA_B_RST       133u /* phandle 0x61 (0xEC128080) bit 20 = GPIO_133 */
#define O1AUD_GPIO_DIJUN_PA_T_RST       169u /* phandle 0x6a (0xEC128100) bit 24 = GPIO_169 */
#define O1AUD_GPIO_JINGHU_PA_ALL_RST    155u /* phandle 0x6a (0xEC128100) bit 10 = GPIO_155 */

/* =========================================================================
 * Cirrus Logic CS35L43 / CS35L45 Register Map (32-bit BE Addr, 32-bit BE Val)
 * ========================================================================= */

#define CS35L_REG_DEVID                 0x00000000u
#define CS35L45_REG_REVID               0x00000004u
#define CS35L43_REG_REVID               0x00000008u
#define CS35L_REG_SFT_RESET             0x00002000u
#define CS35L_REG_PWR_CTRL1             0x00002014u /* GLOBAL_EN (bit 0) */
#define CS35L_REG_PWR_CTRL2             0x00002018u /* AMP_EN (bit 0), BST_EN (5:4), VMON/IMON (13:12) */
#define CS35L_REG_BSTCVRT_VCTRL1        0x00003800u
#define CS35L_REG_BSTCVRT_VCTRL2        0x00003804u /* Class-H tracking */
#define CS35L_REG_BSTCVRT_PEAK_CUR      0x00003808u /* BST_IPK */
#define CS35L_REG_ASP_ENABLES1          0x00004800u
#define CS35L_REG_ASP_CONTROL2          0x00004808u
#define CS35L_REG_ASP_CONTROL3          0x0000480Cu /* ASP_DOUT_HIZ_CTRL = 3 */
#define CS35L_REG_ASP_FRAME_CTRL5       0x00004830u /* ASP_RX1_SLOT, ASP_RX2_SLOT */
#define CS35L_REG_AMP_DIG_VOL_CTRL      0x00006000u /* [14:4]=11b signed 0.125dB, [3:1]=ramp, [0]=mute */
#define CS35L_REG_AMP_GAIN_CTRL         0x00006008u /* [9:5]=AMP_GAIN_PCM */
#define CS35L_REG_DAC_PCM1_INPUT        0x00006400u /* 0x08=ASPRX1, 0x00=Zero */
#define CS35L_REG_AMP_PCM_HPF_CTRL      0x00006C00u /* bit0 = HPF_EN (blocks DC!) */
#define CS35L_REG_VPBR_CFG              0x00007400u /* VBAT brownout protection */
#define CS35L_REG_IRQ1_STATUS1          0x00010000u /* Thermal/OCP/Short fault flags */

#define CS35L43_DEVID_EXPECTED          0x0035A430u
#define CS35L45_DEVID_EXPECTED          0x0035A450u
#define CS35L_DEVID_MASK                0x00FFFFFFu

#define CS35L_PWR1_GLOBAL_EN            (1u << 0)
#define CS35L_PWR2_AMP_EN               (1u << 0)
#define CS35L_PWR2_BST_CLASS_H          (1u << 4)
#define CS35L_DIG_VOL_MUTE_BIT          (1u << 0)
#define CS35L_DIG_VOL_RAMP_4MS          (2u << 1)
#define CS35L_DIG_VOL_MUTE_CODE         0x400u /* -128.0 dB */
#define CS35L_FAULT_CRIT_MASK           0x0000003Fu /* AMP_SHORT | BST_SHORT | TEMP_ERR | BST_OVP | OCP */

/* =========================================================================
 * Cirrus Logic CS47L92 Madera Codec Registers (I2C2 @ 0x1A, 32b BE Addr/Val)
 * ========================================================================= */

#define MADERA_REG_SW_RESET             0x00000000u /* Reads 0x6370 on CS47L92 */
#define MADERA_REG_HW_REV               0x00000001u
#define MADERA_REG_MIC_BIAS_CTRL_1      0x00000218u
#define MADERA_REG_MIC_BIAS_CTRL_2      0x00000219u
#define MADERA_REG_INPUT_ENABLES        0x00000300u
#define MADERA_REG_IN1L_CONTROL         0x00000310u
#define MADERA_REG_ADC_DIG_VOL_1L       0x00000311u
#define MADERA_REG_IN1R_CONTROL         0x00000314u
#define MADERA_REG_ADC_DIG_VOL_1R       0x00000315u
#define MADERA_REG_IN2L_CONTROL         0x00000318u
#define MADERA_REG_ADC_DIG_VOL_2L       0x00000319u
#define MADERA_REG_IN2R_CONTROL         0x0000031Cu
#define MADERA_REG_ADC_DIG_VOL_2R       0x0000031Du
#define MADERA_REG_OUTPUT_ENABLES_1     0x00000400u
#define MADERA_REG_DAC_DIG_VOL_1L       0x00000411u
#define MADERA_REG_DAC_DIG_VOL_1R       0x00000415u
#define MADERA_REG_AIF1_TX_ENABLES      0x00000519u
#define MADERA_REG_AIF1_RX_ENABLES      0x0000051Au
#define MADERA_REG_AIF1TX1_SRC1         0x00000640u
#define MADERA_REG_AIF1TX2_SRC1         0x00000648u
#define MADERA_REG_AIF1TX3_SRC1         0x00000650u
#define MADERA_REG_AIF1TX4_SRC1         0x00000658u
#define MADERA_REG_OUT1L_SRC1           0x00000880u
#define MADERA_REG_OUT1R_SRC1           0x00000888u

#define CS47L92_DEVID_EXPECTED          0x00006370u
#define MADERA_SRC_NONE                 0x00u
#define MADERA_SRC_IN1L                 0x10u
#define MADERA_SRC_IN1R                 0x11u
#define MADERA_SRC_IN2L                 0x12u
#define MADERA_SRC_IN2R                 0x13u
#define MADERA_SRC_AIF1RX1              0x20u
#define MADERA_SRC_AIF1RX2              0x21u

/* =========================================================================
 * HL5281 / FSA4480 USB-C Analog Audio Switch Registers (I2C13 @ 0x42, 8b)
 * ========================================================================= */

#define HL5281_REG_DEV_ID               0x00u
#define HL5281_REG_SW_ENABLE            0x04u
#define HL5281_REG_SW_SELECT            0x05u
#define HL5281_REG_SW_STATUS0           0x06u
#define HL5281_REG_SW_STATUS1           0x07u
#define HL5281_REG_FUNC_ENABLE          0x12u
#define HL5281_REG_JACK_STATUS          0x17u
#define HL5281_REG_RESET                0x1Eu

#define HL5281_EN_BBM_OPEN              0x80u /* Device EN=1, all switches OPEN */
#define HL5281_EN_USB_DEFAULT           0x98u /* D+/D- USB */
#define HL5281_EN_ANALOG_AUDIO          0x9Fu /* L/R + MIC + AGND */
#define HL5281_EN_DP_ALT_MODE           0xF8u /* Owned by o1dp.sys */

#define HL5281_SEL_ANALOG_CC1           0x00u /* SBU1=MIC, SBU2=AGND, D+/D-=R/L */
#define HL5281_SEL_ANALOG_CC2           0x07u /* SBU1=AGND, SBU2=MIC, D+/D-=R/L */
#define HL5281_SEL_USB_DEFAULT          0x18u

/* =========================================================================
 * PRJ-060 Firewall & Error Codes
 * ========================================================================= */

typedef enum {
    O1AUD_BLK_PERI_CRG  = 0,
    O1AUD_BLK_PERI_IOM  = 1,
    O1AUD_BLK_PERIL_IOC = 2,
    O1AUD_BLK_PERIR_IOC = 3,
    O1AUD_BLK_AUDIF     = 4,
    O1AUD_BLK_AXI_DMAC  = 5,
    O1AUD_BLK_IPC       = 6,
    O1AUD_BLK_ADSP_SHM  = 7,
    O1AUD_BLK_COUNT
} O1AudMmioBlock;

typedef enum {
    O1AUD_OK                  =  0,
    O1AUD_ERR_INVALID_ARG     = -1,
    O1AUD_ERR_PRJ060_BLOCKED  = -2,
    O1AUD_ERR_I2C             = -3,
    O1AUD_ERR_BAD_DEVID       = -4,
    O1AUD_ERR_FORBIDDEN_ADDR  = -5,
    O1AUD_ERR_PA_FAULT        = -6,
    O1AUD_ERR_DP_ALT_ACTIVE   = -7,
    O1AUD_ERR_DC_REJECTED     = -8,
    O1AUD_ERR_RING_FULL       = -9
} O1AudStatus;

static inline int o1aud_mmio_offset_is_safe(O1AudMmioBlock blk, uint32_t off)
{
    if ((off & 3u) != 0u) return 0;
    switch (blk) {
    case O1AUD_BLK_PERI_CRG:
    case O1AUD_BLK_PERI_IOM:
    case O1AUD_BLK_PERIL_IOC:
    case O1AUD_BLK_PERIR_IOC:
        /* PRJ-060 HARD RED LINE: strictly < 0x800 in NS-EL1! */
        return (off < 0x800u) ? 1 : 0;
    case O1AUD_BLK_AUDIF:
    case O1AUD_BLK_IPC:
        return (off < 0x1000u) ? 1 : 0;
    case O1AUD_BLK_AXI_DMAC:
        return (off < 0x4000u) ? 1 : 0;
    case O1AUD_BLK_ADSP_SHM:
        return (off < 0x200000u) ? 1 : 0;
    default:
        return 0;
    }
}

/* Prevent touching non-audio I2C chips (especially dijun I2C0 0x43 CS40L26A haptic!) */
static inline int o1aud_i2c_target_is_allowed(uint32_t target_id, uint8_t bus_id, uint8_t addr7)
{
    if (bus_id == 2u && addr7 == O1AUD_I2C_ADDR_CS47L92) return 1;
    if (bus_id == 13u && addr7 == O1AUD_I2C_ADDR_HL5281) return 1;
    if (target_id == O1AUDIO_TARGET_ID_DIJUN) {
        if (bus_id == 0u && (addr7 == 0x40u || addr7 == 0x42u)) return 1;
        return 0; /* Blocks 0x43 haptic & disabled I2C1 */
    }
    if (target_id == O1AUDIO_TARGET_ID_JINGHU) {
        if (bus_id == 0u && (addr7 == 0x40u || addr7 == 0x41u || addr7 == 0x30u || addr7 == 0x31u)) return 1;
        if (bus_id == 1u && (addr7 == 0x42u || addr7 == 0x43u || addr7 == 0x32u || addr7 == 0x33u)) return 1;
        return 0;
    }
    return 0;
}

/* =========================================================================
 * Hardware Callback Ops (Injected by Kernel WDM Driver or Host Unit Test)
 * ========================================================================= */

typedef struct {
    void *ctx;
    uint32_t (*mmio_rd32)(void *ctx, O1AudMmioBlock blk, uint32_t off);
    void     (*mmio_wr32)(void *ctx, O1AudMmioBlock blk, uint32_t off, uint32_t val);
    int      (*i2c_rd8)(void *ctx, uint8_t bus_id, uint8_t addr7, uint8_t reg, uint8_t *out);
    int      (*i2c_wr8)(void *ctx, uint8_t bus_id, uint8_t addr7, uint8_t reg, uint8_t val);
    int      (*i2c_rd32_be)(void *ctx, uint8_t bus_id, uint8_t addr7, uint32_t reg32, uint32_t *out);
    int      (*i2c_wr32_be)(void *ctx, uint8_t bus_id, uint8_t addr7, uint32_t reg32, uint32_t val);
    int      (*gpio_set)(void *ctx, uint32_t gpio, int high);
    void     (*delay_us)(void *ctx, uint32_t us);
} O1AudOps;

static inline uint32_t o1aud_rd32(const O1AudOps *ops, O1AudMmioBlock blk, uint32_t off)
{
    if (!ops || !ops->mmio_rd32 || !o1aud_mmio_offset_is_safe(blk, off)) return 0xDEAD0600u;
    return ops->mmio_rd32(ops->ctx, blk, off);
}

static inline O1AudStatus o1aud_wr32(const O1AudOps *ops, O1AudMmioBlock blk, uint32_t off, uint32_t val)
{
    if (!ops || !ops->mmio_wr32) return O1AUD_ERR_INVALID_ARG;
    if (!o1aud_mmio_offset_is_safe(blk, off)) return O1AUD_ERR_PRJ060_BLOCKED;
    ops->mmio_wr32(ops->ctx, blk, off, val);
    return O1AUD_OK;
}

/* =========================================================================
 * SmartPA Safety Guardrail Clamp Functions (100% Deterministic Integer)
 * ========================================================================= */

static inline int32_t o1aud_clamp_dig_vol(uint8_t chip_type, int32_t req_eighth_db, uint32_t *clamp_hits)
{
    int32_t ceiling = (chip_type == O1AUDIO_PA_CS35L45_TWEETER)
                    ? O1AUDIO_CS35L45_MAX_DIG_EIGHTH_DB
                    : O1AUDIO_CS35L43_MAX_DIG_EIGHTH_DB;
    if (req_eighth_db > ceiling) {
        if (clamp_hits) (*clamp_hits)++;
        return ceiling;
    }
    if (req_eighth_db < -1024) {
        if (clamp_hits) (*clamp_hits)++;
        return -1024;
    }
    return req_eighth_db;
}

static inline uint8_t o1aud_clamp_analog_gain(uint8_t chip_type, uint32_t req_gain, uint32_t *clamp_hits)
{
    uint32_t cap = (chip_type == O1AUDIO_PA_CS35L45_TWEETER)
                 ? O1AUDIO_CS35L45_MAX_ANALOG_GAIN
                 : O1AUDIO_CS35L43_MAX_ANALOG_GAIN;
    if (req_gain > cap) {
        if (clamp_hits) (*clamp_hits)++;
        return (uint8_t)cap;
    }
    return (uint8_t)req_gain;
}

static inline uint32_t o1aud_clamp_bst_ipk(uint8_t chip_type, uint32_t req_ma, uint32_t *clamp_hits)
{
    uint32_t cap = (chip_type == O1AUDIO_PA_CS35L45_TWEETER)
                 ? O1AUDIO_CS35L45_MAX_BST_IPK_MA
                 : O1AUDIO_CS35L43_MAX_BST_IPK_MA;
    if (req_ma > cap) {
        if (clamp_hits) (*clamp_hits)++;
        return cap;
    }
    if (req_ma < 1000u) return 1000u;
    return req_ma;
}

/* Encode signed eighth-dB (-1024..0) into 11-bit two's-complement CS35L AMP_DIG_VOL field */
static inline uint32_t o1aud_encode_dig_vol_reg(int32_t eighth_db, int mute)
{
    uint32_t code;
    if (mute || eighth_db <= -1024) {
        code = CS35L_DIG_VOL_MUTE_CODE;
    } else {
        if (eighth_db > 0) eighth_db = 0; /* Defense in depth: never positive */
        code = ((uint32_t)eighth_db) & 0x7FFu;
    }
    return (code << 4) | CS35L_DIG_VOL_RAMP_4MS | (mute ? CS35L_DIG_VOL_MUTE_BIT : 0u);
}

/* =========================================================================
 * PCM Ring Buffer + Integer DC-Blocker + Peak Limiter + Sine LUT (0 SIMD/FP!)
 * ========================================================================= */

#define O1AUD_PCM_RING_DEFAULT_BYTES    65536u /* Power of 2: ~341ms @ 48kHz stereo 16-bit */

typedef struct {
    uint8_t *buf;
    uint32_t cap;     /* Must be power of 2 and multiple of 4 */
    uint32_t rpos;    /* Monotonic byte offset */
    uint32_t wpos;    /* Monotonic byte offset */
    uint32_t xruns;
} O1AudPcmRing;

typedef struct {
    int32_t  prev_x[2];
    int32_t  prev_y[2];
    int32_t  max_peak;          /* Default O1AUDIO_SAFE_PCM_PEAK_PLAYBACK (8192) */
    uint32_t dc_blocked_blocks;
    uint32_t peak_clamped_samples;
} O1AudPcmSanitizer;

static inline void o1aud_ring_init(O1AudPcmRing *r, uint8_t *buf, uint32_t cap)
{
    r->buf = buf;
    r->cap = cap;
    r->rpos = 0u;
    r->wpos = 0u;
    r->xruns = 0u;
    if (buf) {
        for (uint32_t i = 0u; i < cap; ++i) buf[i] = 0u;
    }
}

static inline void o1aud_ring_reset(O1AudPcmRing *r)
{
    r->rpos = 0u;
    r->wpos = 0u;
    if (r->buf) {
        for (uint32_t i = 0u; i < r->cap; ++i) r->buf[i] = 0u;
    }
}

static inline uint32_t o1aud_ring_avail(const O1AudPcmRing *r)
{
    return r->wpos - r->rpos;
}

static inline uint32_t o1aud_ring_free(const O1AudPcmRing *r)
{
    uint32_t av = o1aud_ring_avail(r);
    return (av >= r->cap) ? 0u : (r->cap - av);
}

static inline uint32_t o1aud_ring_write(O1AudPcmRing *r, const uint8_t *src, uint32_t len)
{
    if (!r || !r->buf || !src || r->cap == 0u || (r->cap & (r->cap - 1u)) != 0u) return 0u;
    uint32_t avail_space = o1aud_ring_free(r);
    if (len > avail_space) {
        r->xruns++;
        len = avail_space;
    }
    uint32_t mask = r->cap - 1u;
    for (uint32_t i = 0u; i < len; ++i) {
        r->buf[(r->wpos + i) & mask] = src[i];
    }
    r->wpos += len;
    return len;
}

static inline uint32_t o1aud_ring_read(O1AudPcmRing *r, uint8_t *dst, uint32_t len)
{
    if (!r || !r->buf || !dst || r->cap == 0u || (r->cap & (r->cap - 1u)) != 0u) return 0u;
    uint32_t avail = o1aud_ring_avail(r);
    if (len > avail) {
        if (avail == 0u) r->xruns++;
        len = avail;
    }
    uint32_t mask = r->cap - 1u;
    for (uint32_t i = 0u; i < len; ++i) {
        dst[i] = r->buf[(r->rpos + i) & mask];
    }
    r->rpos += len;
    return len;
}

static inline void o1aud_sanitizer_init(O1AudPcmSanitizer *s, int32_t max_peak)
{
    s->prev_x[0] = s->prev_x[1] = 0;
    s->prev_y[0] = s->prev_y[1] = 0;
    if (max_peak <= 0 || max_peak > O1AUDIO_SAFE_PCM_PEAK_PLAYBACK) {
        max_peak = O1AUDIO_SAFE_PCM_PEAK_PLAYBACK;
    }
    s->max_peak = max_peak;
    s->dc_blocked_blocks = 0u;
    s->peak_clamped_samples = 0u;
}

/*
 * Mandatory Speaker-Protection PCM Sanitizer (pure integer, 0 FP/SIMD):
 *   1. Constant-DC rail detector: if >= 64 stereo frames are stuck at non-zero constant DC
 *      (|mean| > 1024 and max_dev < 16), zero entire block and return O1AUD_ERR_DC_REJECTED!
 *   2. 1st-order integer DC-blocking high-pass filter per channel:
 *      y[n] = x[n] - x[n-1] + ((255 * y[n-1]) >> 8)
 *   3. Hard symmetric peak limiter: clamps every sample into [-max_peak, +max_peak].
 */
static inline O1AudStatus o1aud_sanitize_stereo_pcm16(
    O1AudPcmSanitizer *s, int16_t *samples, uint32_t stereo_frames,
    uint32_t *out_clamped)
{
    if (!s || !samples || stereo_frames == 0u) return O1AUD_ERR_INVALID_ARG;
    uint32_t clamped = 0u;

    if (stereo_frames >= 64u) {
        for (uint32_t ch = 0u; ch < 2u; ++ch) {
            int64_t sum = 0;
            int32_t min_v = 32767, max_v = -32768;
            for (uint32_t f = 0u; f < stereo_frames; ++f) {
                int32_t v = (int32_t)samples[f * 2u + ch];
                sum += v;
                if (v < min_v) min_v = v;
                if (v > max_v) max_v = v;
            }
            int32_t mean = (int32_t)(sum / (int64_t)stereo_frames);
            int32_t abs_mean = (mean < 0) ? -mean : mean;
            int32_t spread = max_v - min_v;
            if (abs_mean > 1024 && spread < 16) {
                for (uint32_t i = 0u; i < stereo_frames * 2u; ++i) samples[i] = 0;
                s->dc_blocked_blocks++;
                if (out_clamped) *out_clamped = 0u;
                return O1AUD_ERR_DC_REJECTED;
            }
        }
    }

    int32_t lim = s->max_peak;
    for (uint32_t f = 0u; f < stereo_frames; ++f) {
        for (uint32_t ch = 0u; ch < 2u; ++ch) {
            int32_t x = (int32_t)samples[f * 2u + ch];
            int32_t y = (x - s->prev_x[ch]) + ((s->prev_y[ch] * 255) / 256);
            s->prev_x[ch] = x;
            s->prev_y[ch] = y;
            if (y > lim) { y = lim; clamped++; }
            else if (y < -lim) { y = -lim; clamped++; }
            samples[f * 2u + ch] = (int16_t)y;
        }
    }
    s->peak_clamped_samples += clamped;
    if (out_clamped) *out_clamped = clamped;
    return O1AUD_OK;
}

/* 64-entry Q15 quarter-wave sine lookup table (0 FP/SIMD!) */
static const int16_t g_o1aud_qsin64[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

/* Lookup sin(phase) where phase is 0..65535 representing [0, 2*pi). Returns Q15 [-32767, +32767]. */
static inline int32_t o1aud_sin_q15(uint32_t phase16)
{
    uint32_t p = phase16 & 0xFFFFu;
    uint32_t quad = p >> 14;         /* 0..3 */
    uint32_t idx  = (p >> 8) & 0x3Fu;/* 0..63 */
    uint32_t frac = p & 0xFFu;
    int32_t v0, v1, val;
    if (quad == 0u || quad == 2u) {
        v0 = g_o1aud_qsin64[idx];
        v1 = g_o1aud_qsin64[idx + 1u];
    } else {
        v0 = g_o1aud_qsin64[64u - idx];
        v1 = g_o1aud_qsin64[63u - idx];
    }
    val = v0 + (((v1 - v0) * (int32_t)frac) >> 8);
    return (quad >= 2u) ? -val : val;
}

/* Generate safe low-volume soft-ramped stereo sine wave (zero DC, 0 SIMD/FP!) */
static inline void o1aud_gen_safe_sine_stereo(
    int16_t *out_stereo, uint32_t frames, uint32_t sample_rate_hz,
    uint32_t freq_hz, uint32_t peak_amp, int32_t *out_max_abs, int32_t *out_dc_mean)
{
    if (!out_stereo || frames == 0u || sample_rate_hz == 0u) return;
    if (freq_hz < 200u) freq_hz = 200u;
    if (freq_hz > 4000u) freq_hz = 4000u;
    if (peak_amp > (uint32_t)O1AUDIO_SAFE_PCM_PEAK_SELFTEST) {
        peak_amp = (uint32_t)O1AUDIO_SAFE_PCM_PEAK_SELFTEST;
    }

    uint32_t fade = sample_rate_hz / 100u; /* 10 ms fade-in & fade-out */
    if (fade * 2u > frames) fade = frames / 4u;

    uint64_t phase_step = ((uint64_t)freq_hz << 32) / (uint64_t)sample_rate_hz;
    uint64_t phase_acc  = 0ULL;
    int32_t max_abs = 0;
    int64_t sum = 0;

    for (uint32_t i = 0u; i < frames; ++i) {
        int32_t s = o1aud_sin_q15((uint32_t)(phase_acc >> 16));
        int32_t amp = (int32_t)peak_amp;
        if (fade > 0u) {
            if (i < fade) amp = (amp * (int32_t)i) / (int32_t)fade;
            else if (i >= frames - fade) amp = (amp * (int32_t)(frames - 1u - i)) / (int32_t)fade;
        }
        int32_t sample = (s * amp) / 32767;
        int32_t a = (sample < 0) ? -sample : sample;
        if (a > max_abs) max_abs = a;
        sum += sample;
        out_stereo[i * 2u + 0u] = (int16_t)sample;
        out_stereo[i * 2u + 1u] = (int16_t)sample;
        phase_acc += phase_step;
    }
    if (out_max_abs) *out_max_abs = max_abs;
    if (out_dc_mean) *out_dc_mean = (int32_t)(sum / (int64_t)frames);
}

/* =========================================================================
 * Complete Audio Pipeline State & Hardware Control Routines
 * ========================================================================= */

typedef struct {
    uint32_t target_id;
    uint32_t active_route;
    uint32_t active_mic;
    uint32_t master_muted;
    int32_t  master_vol_eighth_db;
    uint32_t pa_count;
    uint32_t pa_present_mask;
    uint32_t safety_clamp_hits;
    uint32_t fault_auto_mute_cnt;
    O1AUDIO_PA_STATUS pa[O1AUDIO_MAX_SMARTPA];

    uint32_t codec_present;
    uint32_t codec_devid;
    uint32_t codec_revid;
    uint32_t micbias1_mv;
    uint32_t micbias2_mv;

    uint32_t usbc_sw_present;
    uint8_t  usbc_dev_id;
    uint8_t  usbc_sw_enable;
    uint8_t  usbc_sw_select;
    uint8_t  usbc_sw_status1;
    uint32_t usbc_mode;

    uint32_t audif_probe_word;
    uint32_t adsp_shmem_magic;
    uint32_t dmac_id_word;
    uint32_t ipc_status_word;
} O1AudState;

static inline void o1aud_copy_label(char dst[8], const char *src)
{
    uint32_t i = 0u;
    for (; i < 7u && src[i] != '\0'; ++i) dst[i] = src[i];
    for (; i < 8u; ++i) dst[i] = '\0';
}

static inline void o1aud_state_init(O1AudState *st, uint32_t target_id)
{
    volatile uint8_t *p = (volatile uint8_t *)st;
    for (size_t i = 0; i < sizeof(*st); ++i) p[i] = 0u;

    st->target_id            = target_id;
    st->active_route         = O1AUDIO_ROUTE_MUTED;
    st->active_mic           = O1AUDIO_MIC_OFF;
    st->master_muted         = 1u; /* IRON LAW: ALWAYS start muted! */
    st->master_vol_eighth_db = O1AUDIO_CS35L43_DEF_DIG_EIGHTH_DB;
    st->micbias1_mv          = 2800u;
    st->micbias2_mv          = (target_id == O1AUDIO_TARGET_ID_DIJUN) ? 1800u : 2800u;

    if (target_id == O1AUDIO_TARGET_ID_DIJUN) {
        /* Xiaomi 15S Pro (dijun): 2x CS35L43 on I2C0 @ 0x40 (B) & 0x42 (T) */
        st->pa_count = 2u;
        st->pa[0].bus_id = 0u; st->pa[0].addr7 = 0x40u; st->pa[0].chip_type = O1AUDIO_PA_CS35L43_WOOFER;
        st->pa[0].tdm_slot = 1u; o1aud_copy_label(st->pa[0].label, "B");
        st->pa[1].bus_id = 0u; st->pa[1].addr7 = 0x42u; st->pa[1].chip_type = O1AUDIO_PA_CS35L43_WOOFER;
        st->pa[1].tdm_slot = 0u; o1aud_copy_label(st->pa[1].label, "T");
    } else {
        /* Xiaomi Pad 7 Ultra (jinghu): 8 speakers across I2C0 & I2C1 */
        st->pa_count = 8u;
        static const struct { uint8_t bus, addr, type, slot; const char *lbl; } jtbl[8] = {
            { 0u, 0x40u, O1AUDIO_PA_CS35L43_WOOFER,  0u, "WUL" },
            { 0u, 0x41u, O1AUDIO_PA_CS35L43_WOOFER,  1u, "WUR" },
            { 0u, 0x30u, O1AUDIO_PA_CS35L45_TWEETER, 2u, "TUL" },
            { 0u, 0x31u, O1AUDIO_PA_CS35L45_TWEETER, 3u, "TUR" },
            { 1u, 0x42u, O1AUDIO_PA_CS35L43_WOOFER,  0u, "WDL" },
            { 1u, 0x43u, O1AUDIO_PA_CS35L43_WOOFER,  1u, "WDR" },
            { 1u, 0x32u, O1AUDIO_PA_CS35L45_TWEETER, 2u, "TDL" },
            { 1u, 0x33u, O1AUDIO_PA_CS35L45_TWEETER, 3u, "TDR" },
        };
        for (uint32_t i = 0u; i < 8u; ++i) {
            st->pa[i].bus_id    = jtbl[i].bus;
            st->pa[i].addr7     = jtbl[i].addr;
            st->pa[i].chip_type = jtbl[i].type;
            st->pa[i].tdm_slot  = jtbl[i].slot;
            o1aud_copy_label(st->pa[i].label, jtbl[i].lbl);
        }
    }

    for (uint32_t i = 0u; i < st->pa_count; ++i) {
        st->pa[i].muted             = 1u;
        st->pa[i].amp_enabled       = 0u;
        st->pa[i].analog_gain       = (st->pa[i].chip_type == O1AUDIO_PA_CS35L45_TWEETER) ? 0u : 6u;
        st->pa[i].dig_vol_eighth_db = -1024;
        st->pa[i].bst_ipk_ma        = (st->pa[i].chip_type == O1AUDIO_PA_CS35L45_TWEETER)
                                    ? O1AUDIO_CS35L45_MAX_BST_IPK_MA
                                    : O1AUDIO_CS35L43_DEF_BST_IPK_MA;
    }
}

/* Safe I2C 32-bit BE wrappers enforcing per-board allowlist */
static inline O1AudStatus o1aud_pa_rd32(const O1AudOps *ops, const O1AudState *st,
                                        uint8_t bus, uint8_t addr7, uint32_t reg, uint32_t *val)
{
    if (!ops || !ops->i2c_rd32_be || !val) return O1AUD_ERR_INVALID_ARG;
    if (!o1aud_i2c_target_is_allowed(st->target_id, bus, addr7)) return O1AUD_ERR_FORBIDDEN_ADDR;
    return (ops->i2c_rd32_be(ops->ctx, bus, addr7, reg, val) == 0) ? O1AUD_OK : O1AUD_ERR_I2C;
}

static inline O1AudStatus o1aud_pa_wr32(const O1AudOps *ops, const O1AudState *st,
                                        uint8_t bus, uint8_t addr7, uint32_t reg, uint32_t val)
{
    if (!ops || !ops->i2c_wr32_be) return O1AUD_ERR_INVALID_ARG;
    if (!o1aud_i2c_target_is_allowed(st->target_id, bus, addr7)) return O1AUD_ERR_FORBIDDEN_ADDR;
    return (ops->i2c_wr32_be(ops->ctx, bus, addr7, reg, val) == 0) ? O1AUD_OK : O1AUD_ERR_I2C;
}

/* Probe & safely initialize one SmartPA in MUTED + POWERED-DOWN state with all limiters armed */
static inline O1AudStatus o1aud_smartpa_init_one(const O1AudOps *ops, O1AudState *st, uint32_t idx)
{
    if (!ops || !st || idx >= st->pa_count) return O1AUD_ERR_INVALID_ARG;
    O1AUDIO_PA_STATUS *pa = &st->pa[idx];
    uint32_t devid = 0u, revid = 0u;
    O1AudStatus rc = o1aud_pa_rd32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_DEVID, &devid);
    if (rc != O1AUD_OK) { pa->present = 0u; return rc; }

    uint32_t expected = (pa->chip_type == O1AUDIO_PA_CS35L45_TWEETER)
                      ? CS35L45_DEVID_EXPECTED : CS35L43_DEVID_EXPECTED;
    pa->devid = devid;
    if ((devid & CS35L_DEVID_MASK) != expected) {
        pa->present = 0u;
        return O1AUD_ERR_BAD_DEVID;
    }
    uint32_t rev_reg = (pa->chip_type == O1AUDIO_PA_CS35L45_TWEETER)
                     ? CS35L45_REG_REVID : CS35L43_REG_REVID;
    (void)o1aud_pa_rd32(ops, st, pa->bus_id, pa->addr7, rev_reg, &revid);
    pa->revid = revid;
    pa->present = 1u;
    st->pa_present_mask |= (1u << idx);

    /* 1. Force power-down & hardware mute FIRST */
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_DIG_VOL_CTRL,
                        o1aud_encode_dig_vol_reg(-1024, 1));
    if (ops->delay_us) ops->delay_us(ops->ctx, 10000u); /* >=10ms soft-mute settle */
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL2, 0u);
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL1, 0u);

    /* 2. Conservative gain, boost Class-H, peak current limit, DC HPF, VPBR brownout, TDM slot */
    uint32_t init_gain = (pa->chip_type == O1AUDIO_PA_CS35L45_TWEETER) ? 0u : 6u;
    pa->analog_gain = o1aud_clamp_analog_gain(pa->chip_type, init_gain, &st->safety_clamp_hits);
    pa->bst_ipk_ma  = o1aud_clamp_bst_ipk(pa->chip_type, pa->bst_ipk_ma, &st->safety_clamp_hits);
    uint32_t ipk_code = (pa->bst_ipk_ma >= 1600u) ? ((pa->bst_ipk_ma - 1600u) / 50u) : 0u;
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_GAIN_CTRL,
                        ((uint32_t)pa->analog_gain << 5));
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_BSTCVRT_VCTRL2, 0x00000001u); /* Class-H */
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_BSTCVRT_PEAK_CUR, ipk_code & 0x7Fu);
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_PCM_HPF_CTRL, 0x00000001u); /* HPF ON */
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_VPBR_CFG, 0x00000001u); /* VPBR ON */
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_ASP_CONTROL3, 0x00000003u); /* HiZ */
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_ASP_FRAME_CTRL5,
                        ((uint32_t)pa->tdm_slot & 0x3Fu));
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_DAC_PCM1_INPUT, 0x00000008u); /* ASPRX1 */
    (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_ASP_ENABLES1, 0x00010000u); /* ASP_RX1_EN */

    pa->muted = 1u;
    pa->amp_enabled = 0u;
    pa->dig_vol_eighth_db = -1024;
    return O1AUD_OK;
}

/* Unconditionally mute & power down ALL SmartPAs (exit/unload/error/emergency) */
static inline void o1aud_smartpa_mute_all_and_powerdown(const O1AudOps *ops, O1AudState *st)
{
    if (!st) return;
    for (uint32_t i = 0u; i < st->pa_count; ++i) {
        O1AUDIO_PA_STATUS *pa = &st->pa[i];
        if (ops && ops->i2c_wr32_be && pa->present) {
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_DIG_VOL_CTRL,
                                o1aud_encode_dig_vol_reg(-1024, 1));
            if (ops->delay_us) ops->delay_us(ops->ctx, 10000u); /* >=10ms soft-mute before power-down */
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL2, 0u);
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL1, 0u);
        }
        pa->muted = 1u;
        pa->amp_enabled = 0u;
        pa->dig_vol_eighth_db = -1024;
    }
    st->master_muted = 1u;
}

/* Poll SmartPA fault registers; auto-mute ALL speakers immediately on OTP/OCP/Short fault */
static inline int o1aud_smartpa_check_faults(const O1AudOps *ops, O1AudState *st)
{
    if (!ops || !st) return 0;
    int any_fault = 0;
    for (uint32_t i = 0u; i < st->pa_count; ++i) {
        O1AUDIO_PA_STATUS *pa = &st->pa[i];
        if (!pa->present) continue;
        uint32_t irq1 = 0u;
        if (o1aud_pa_rd32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_IRQ1_STATUS1, &irq1) == O1AUD_OK) {
            pa->fault_flags = irq1 & CS35L_FAULT_CRIT_MASK;
            if (pa->fault_flags != 0u) any_fault = 1;
        }
    }
    if (any_fault) {
        o1aud_smartpa_mute_all_and_powerdown(ops, st);
        st->fault_auto_mute_cnt++;
    }
    return any_fault;
}

/* Safely apply volume & mute/unmute across active SmartPAs with hard ceilings enforced */
static inline O1AudStatus o1aud_smartpa_set_volume(
    const O1AudOps *ops, O1AudState *st, int32_t req_eighth_db, uint32_t req_analog_gain, int mute, int earpiece_only)
{
    if (!ops || !st) return O1AUD_ERR_INVALID_ARG;
    if (mute) {
        o1aud_smartpa_mute_all_and_powerdown(ops, st);
        return O1AUD_OK;
    }
    /* Check faults before EVER unmuting */
    if (o1aud_smartpa_check_faults(ops, st)) {
        return O1AUD_ERR_PA_FAULT;
    }
    st->master_vol_eighth_db = o1aud_clamp_dig_vol(O1AUDIO_PA_CS35L43_WOOFER, req_eighth_db, &st->safety_clamp_hits);

    for (uint32_t i = 0u; i < st->pa_count; ++i) {
        O1AUDIO_PA_STATUS *pa = &st->pa[i];
        if (!pa->present) continue;

        /* IRON LAW (04_audio_buttons.md §3.1): jinghu 4x CS35L45 Tweeters MUST remain
         * hardware-muted & standby until >=2.5kHz active crossover + Halo DSP fw are loaded! */
        if (pa->chip_type == O1AUDIO_PA_CS35L45_TWEETER) {
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_DIG_VOL_CTRL,
                                o1aud_encode_dig_vol_reg(-1024, 1));
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL2, 0u);
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL1, 0u);
            pa->muted = 1u;
            pa->amp_enabled = 0u;
            pa->analog_gain = 0u;
            pa->dig_vol_eighth_db = -1024;
            st->safety_clamp_hits++;
            continue;
        }

        /* Earpiece mode on dijun: ONLY top speaker (index 1, low gain <= 2) active, bottom muted! */
        if (earpiece_only && st->target_id == O1AUDIO_TARGET_ID_DIJUN && i == 0u) {
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_DIG_VOL_CTRL,
                                o1aud_encode_dig_vol_reg(-1024, 1));
            (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL2, 0u);
            pa->muted = 1u;
            pa->amp_enabled = 0u;
            continue;
        }

        int32_t vol = o1aud_clamp_dig_vol(pa->chip_type, req_eighth_db, &st->safety_clamp_hits);
        uint8_t ag = pa->analog_gain;
        if (req_analog_gain != 0xFFFFFFFFu) {
            ag = o1aud_clamp_analog_gain(pa->chip_type, req_analog_gain, &st->safety_clamp_hits);
        }
        if (earpiece_only && ag > 2u) ag = 2u;

        /* Order matters for zero-pop & speaker protection:
         *   1. Set analog gain + clamped digital volume BEFORE enabling AMP_EN
         *   2. Enable AMP_EN + Class-H boost + GLOBAL_EN
         *   3. Wait >=10ms clock/bias settle before releasing soft-mute */
        (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_GAIN_CTRL, ((uint32_t)ag << 5));
        (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_DIG_VOL_CTRL,
                            o1aud_encode_dig_vol_reg(vol, 1));
        (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL2,
                            CS35L_PWR2_AMP_EN | CS35L_PWR2_BST_CLASS_H);
        (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_PWR_CTRL1, CS35L_PWR1_GLOBAL_EN);
        if (ops->delay_us) ops->delay_us(ops->ctx, 10000u);
        (void)o1aud_pa_wr32(ops, st, pa->bus_id, pa->addr7, CS35L_REG_AMP_DIG_VOL_CTRL,
                            o1aud_encode_dig_vol_reg(vol, 0));

        pa->analog_gain       = ag;
        pa->dig_vol_eighth_db = vol;
        pa->muted             = 0u;
        pa->amp_enabled       = 1u;
    }
    st->master_muted = 0u;
    return O1AUD_OK;
}

/* =========================================================================
 * CS47L92 Madera Audio Codec: Mic Capture & Analog Headset Path
 * ========================================================================= */

static inline O1AudStatus o1aud_codec_probe_init(const O1AudOps *ops, O1AudState *st)
{
    if (!ops || !st) return O1AUD_ERR_INVALID_ARG;
    uint32_t devid = 0u, revid = 0u;
    O1AudStatus rc = o1aud_pa_rd32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_SW_RESET, &devid);
    if (rc != O1AUD_OK) { st->codec_present = 0u; return rc; }
    st->codec_devid = devid;
    if ((devid & 0xFFFFu) != CS47L92_DEVID_EXPECTED) {
        st->codec_present = 0u;
        return O1AUD_ERR_BAD_DEVID;
    }
    (void)o1aud_pa_rd32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_HW_REV, &revid);
    st->codec_revid = revid;
    st->codec_present = 1u;

    /* Safe defaults matching audio_route_config.xml: HPOUT1 muted, IN1/IN2 HPF enabled, AIF1TX muted */
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_OUTPUT_ENABLES_1, 0u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_DAC_DIG_VOL_1L, 0x00000160u); /* Muted -16dB */
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_DAC_DIG_VOL_1R, 0x00000160u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_INPUT_ENABLES, 0u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1_TX_ENABLES, 0u);
    return O1AUD_OK;
}

static inline O1AudStatus o1aud_codec_set_mic(const O1AudOps *ops, O1AudState *st, uint32_t mic_profile)
{
    if (!ops || !st) return O1AUD_ERR_INVALID_ARG;
    st->active_mic = mic_profile;
    if (!st->codec_present) return O1AUD_OK;

    if (mic_profile == O1AUDIO_MIC_OFF) {
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1_TX_ENABLES, 0u);
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_INPUT_ENABLES, 0u);
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_MIC_BIAS_CTRL_1, 0u);
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_MIC_BIAS_CTRL_2, 0u);
        return O1AUD_OK;
    }

    uint32_t in_en = 0u, s1 = MADERA_SRC_NONE, s2 = MADERA_SRC_NONE, s3 = MADERA_SRC_NONE, s4 = MADERA_SRC_NONE;
    uint32_t in1l_mux_b = 0u;
    switch (mic_profile) {
    case O1AUDIO_MIC_MAIN_IN1L:
        in_en = (1u << 7); s1 = s2 = s3 = s4 = MADERA_SRC_IN1L;
        break;
    case O1AUDIO_MIC_TOP_IN2L:
        in_en = (1u << 5); s1 = s2 = s3 = s4 = MADERA_SRC_IN2L;
        break;
    case O1AUDIO_MIC_BACK_IN2R:
        in_en = (1u << 4); s1 = s2 = s3 = s4 = MADERA_SRC_IN2R;
        break;
    case O1AUDIO_MIC_FRONT_IN1R:
        in_en = (1u << 6); s1 = s2 = s3 = s4 = MADERA_SRC_IN1R;
        break;
    case O1AUDIO_MIC_ARRAY_QUAD:
        in_en = (0xFu << 4);
        s1 = MADERA_SRC_IN1L; s2 = MADERA_SRC_IN1R; s3 = MADERA_SRC_IN2L; s4 = MADERA_SRC_IN2R;
        break;
    case O1AUDIO_MIC_WIRED_HEADSET:
        in_en = (1u << 7); s1 = s2 = s3 = s4 = MADERA_SRC_IN1L; in1l_mux_b = 1u;
        break;
    default:
        return O1AUD_ERR_INVALID_ARG;
    }

    /* Enable MICBIAS1/2 (bit0=ENA, active discharge) & configure PGA gain=20 + HPF=1 per XML */
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_MIC_BIAS_CTRL_1, 0x000001C1u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_MIC_BIAS_CTRL_2,
                        (st->micbias2_mv >= 2500u) ? 0x000001C1u : 0x00000181u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_IN1L_CONTROL,
                        (20u << 1) | (in1l_mux_b ? (1u << 15) : 0u) | (1u << 8));
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_ADC_DIG_VOL_1L, 0x00000080u); /* 0 dB */
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_ADC_DIG_VOL_1R, 0x00000080u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_ADC_DIG_VOL_2L, 0x00000080u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_ADC_DIG_VOL_2R, 0x00000080u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1TX1_SRC1, s1);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1TX2_SRC1, s2);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1TX3_SRC1, s3);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1TX4_SRC1, s4);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_INPUT_ENABLES, in_en);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1_TX_ENABLES, 0x0000000Fu);
    return O1AUD_OK;
}

static inline O1AudStatus o1aud_codec_set_headset_out(const O1AudOps *ops, O1AudState *st, int enable)
{
    if (!ops || !st || !st->codec_present) return O1AUD_OK;
    if (!enable) {
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_DAC_DIG_VOL_1L, 0x00000160u);
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_DAC_DIG_VOL_1R, 0x00000160u);
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_OUTPUT_ENABLES_1, 0u);
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_OUT1L_SRC1, MADERA_SRC_NONE);
        (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_OUT1R_SRC1, MADERA_SRC_NONE);
        return O1AUD_OK;
    }
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_OUT1L_SRC1, MADERA_SRC_AIF1RX1);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_OUT1R_SRC1, MADERA_SRC_AIF1RX2);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_AIF1_RX_ENABLES, 0x00000003u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_OUTPUT_ENABLES_1, 0x00000003u);
    /* Safe -12 dB headset output (0x68 = 104, 0.5 dB/step where 0x80 = 0 dB) */
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_DAC_DIG_VOL_1L, 0x00000068u);
    (void)o1aud_pa_wr32(ops, st, 2u, O1AUD_I2C_ADDR_CS47L92, MADERA_REG_DAC_DIG_VOL_1R, 0x00000068u);
    return O1AUD_OK;
}

/* =========================================================================
 * HL5281 / FSA4480 USB-C Analog Audio Switch (Break-Before-Make + DP Guard)
 * ========================================================================= */

static inline O1AudStatus o1aud_hl5281_probe(const O1AudOps *ops, O1AudState *st)
{
    if (!ops || !st || !ops->i2c_rd8) return O1AUD_ERR_INVALID_ARG;
    uint8_t id = 0u, en = 0u, sel = 0u, sw1 = 0u;
    if (ops->i2c_rd8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_DEV_ID, &id) != 0) {
        st->usbc_sw_present = 0u;
        return O1AUD_ERR_I2C;
    }
    (void)ops->i2c_rd8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_ENABLE, &en);
    (void)ops->i2c_rd8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_SELECT, &sel);
    (void)ops->i2c_rd8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_STATUS1, &sw1);

    st->usbc_sw_present = 1u;
    st->usbc_dev_id     = id;
    st->usbc_sw_enable  = en;
    st->usbc_sw_select  = sel;
    st->usbc_sw_status1 = sw1;

    if (en == HL5281_EN_DP_ALT_MODE) st->usbc_mode = O1AUDIO_USBC_MODE_DP_PRESERVED;
    else if (en == HL5281_EN_ANALOG_AUDIO && sel == HL5281_SEL_ANALOG_CC1) st->usbc_mode = O1AUDIO_USBC_MODE_ANALOG_CC1;
    else if (en == HL5281_EN_ANALOG_AUDIO && sel == HL5281_SEL_ANALOG_CC2) st->usbc_mode = O1AUDIO_USBC_MODE_ANALOG_CC2;
    else st->usbc_mode = O1AUDIO_USBC_MODE_USB_DEFAULT;
    return O1AUD_OK;
}

static inline O1AudStatus o1aud_hl5281_set_mode(
    const O1AudOps *ops, O1AudState *st, uint32_t target_mode, int force_override)
{
    if (!ops || !st || !ops->i2c_rd8 || !ops->i2c_wr8 || !ops->delay_us) return O1AUD_ERR_INVALID_ARG;
    if (!st->usbc_sw_present) {
        O1AudStatus pr = o1aud_hl5281_probe(ops, st);
        if (pr != O1AUD_OK) return pr;
    }

    /* Coexistence guard: if o1dp.sys owns DP Alt-Mode (0xF8), refuse to steal SBU unless forced */
    uint8_t cur_en = 0u;
    if (ops->i2c_rd8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_ENABLE, &cur_en) != 0) {
        return O1AUD_ERR_I2C;
    }
    if (cur_en == HL5281_EN_DP_ALT_MODE && !force_override) {
        st->usbc_sw_enable = cur_en;
        st->usbc_mode = O1AUDIO_USBC_MODE_DP_PRESERVED;
        return O1AUD_ERR_DP_ALT_ACTIVE;
    }

    uint8_t new_sel = HL5281_SEL_USB_DEFAULT;
    uint8_t new_en  = HL5281_EN_USB_DEFAULT;
    if (target_mode == O1AUDIO_USBC_MODE_ANALOG_CC1) {
        new_sel = HL5281_SEL_ANALOG_CC1;
        new_en  = HL5281_EN_ANALOG_AUDIO;
    } else if (target_mode == O1AUDIO_USBC_MODE_ANALOG_CC2) {
        new_sel = HL5281_SEL_ANALOG_CC2;
        new_en  = HL5281_EN_ANALOG_AUDIO;
    } else if (target_mode == O1AUDIO_USBC_MODE_USB_DEFAULT) {
        new_sel = HL5281_SEL_USB_DEFAULT;
        new_en  = HL5281_EN_USB_DEFAULT;
    } else {
        return O1AUD_ERR_INVALID_ARG;
    }

    /* Break-Before-Make (BBM) transition: open all -> program select -> >=55us -> enable target */
    if (ops->i2c_wr8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_ENABLE, HL5281_EN_BBM_OPEN) != 0 ||
        ops->i2c_wr8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_SELECT, new_sel) != 0) {
        return O1AUD_ERR_I2C;
    }
    ops->delay_us(ops->ctx, 60u);
    if (ops->i2c_wr8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_ENABLE, new_en) != 0) {
        return O1AUD_ERR_I2C;
    }

    st->usbc_sw_enable = new_en;
    st->usbc_sw_select = new_sel;
    st->usbc_mode      = target_mode;
    (void)ops->i2c_rd8(ops->ctx, 13u, O1AUD_I2C_ADDR_HL5281, HL5281_REG_SW_STATUS1, &st->usbc_sw_status1);
    return O1AUD_OK;
}

/* Top-level audio route selector (ensures exclusive safe transitions) */
static inline O1AudStatus o1aud_apply_route(
    const O1AudOps *ops, O1AudState *st, uint32_t out_route, uint32_t mic_profile, int force_usbc)
{
    if (!ops || !st) return O1AUD_ERR_INVALID_ARG;

    /* Always mute speakers & headset before re-routing to prevent pops/crosstalk */
    o1aud_smartpa_mute_all_and_powerdown(ops, st);
    (void)o1aud_codec_set_headset_out(ops, st, 0);

    O1AudStatus rc = O1AUD_OK;
    switch (out_route) {
    case O1AUDIO_ROUTE_MUTED:
        break;
    case O1AUDIO_ROUTE_SPEAKER:
        rc = o1aud_smartpa_set_volume(ops, st, st->master_vol_eighth_db, 0xFFFFFFFFu, 0, 0);
        break;
    case O1AUDIO_ROUTE_EARPIECE:
        rc = o1aud_smartpa_set_volume(ops, st, st->master_vol_eighth_db, 2u, 0, 1);
        break;
    case O1AUDIO_ROUTE_HEADSET_CC1:
        rc = o1aud_hl5281_set_mode(ops, st, O1AUDIO_USBC_MODE_ANALOG_CC1, force_usbc);
        if (rc == O1AUD_OK) rc = o1aud_codec_set_headset_out(ops, st, 1);
        break;
    case O1AUDIO_ROUTE_HEADSET_CC2:
        rc = o1aud_hl5281_set_mode(ops, st, O1AUDIO_USBC_MODE_ANALOG_CC2, force_usbc);
        if (rc == O1AUD_OK) rc = o1aud_codec_set_headset_out(ops, st, 1);
        break;
    case O1AUDIO_ROUTE_USB_DEFAULT:
        rc = o1aud_hl5281_set_mode(ops, st, O1AUDIO_USBC_MODE_USB_DEFAULT, force_usbc);
        break;
    default:
        return O1AUD_ERR_INVALID_ARG;
    }

    if (rc == O1AUD_OK) {
        st->active_route = out_route;
        (void)o1aud_codec_set_mic(ops, st, mic_profile);
    }
    return rc;
}

#ifdef __cplusplus
}
#endif

#endif /* O1AUDIO_SMARTPA_H */
