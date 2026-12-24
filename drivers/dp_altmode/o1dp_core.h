/*
 * o1dp_core.h - Freestanding Pure C11 XRING O1 (jinghu / Xiaomi Pad 7 Ultra)
 *               USB-C DisplayPort Alt-Mode Hardware State Machine & Protocol Core
 *
 * Verified strictly against jinghu stock binaries & vendor sources:
 *   - ps5169.ko (I2C11 0xEC10B000 @ 0x28, GPIO_225 EN, GPIO_124 LEN1, ChipID 0x6987)
 *   - xr-usb-combophy.c (TCA 0xE1840000 phy_toggle_mode: NC -> DP 4-lane / USB+DP 2-lane)
 *   - bl31.dis (FID_BL31_DPU_DP_POWER_ENABLE = 0xC3001704: 1=ON, 2=OFF inside EL3)
 *   - platform__O1__hss1_crg.h (HSS1_CRG 0xE1A83000 safe < 0x800 clocks/resets/IPI div)
 *   - xring_drm.ko (DWC DPTX 0xE1900000, DP SCTRL 0xE1940000, DP MSGBUS 0xE1948000,
 *                   DP TMG 0xE7057000, AUX DPCD/EDID, Link Training CR/EQ, MSA)
 *   - XringI2c.cpp (Synopsys DW APB I2C polling master with explicit STOP/RESTART)
 *
 * Safety Iron Law (PRJ-060 TrustZone Firewall):
 *   NEVER reads or writes offsets >= 0x800 in PERI_CRG (0xEC001000) or HSS1_CRG (0xE1A83000).
 *   All secure CRG/SCTRL transitions execute exclusively via EL3 SMC 0xC3001704 / FF-A.
 *
 * Designed for 100% deterministic host TDD via injected MMIO / I2C / GPIO / SMC ops,
 * and freestanding ARM64 kernel compilation (-mgeneral-regs-only, 0 SIMD).
 */

#ifndef O1DP_CORE_H
#define O1DP_CORE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Physical Base Addresses (Verified from jinghu live_fdt.dts)
 * ========================================================================= */

#define O1DP_PA_PERI_CRG        0xEC001000ULL /* NS window: 0x800 ONLY (PRJ-060!) */
#define O1DP_PA_I2C6_SC6601A    0xEC106000ULL /* SC6601A PD/TCPC @ 0x62, subpmic @ 0x61 */
#define O1DP_PA_I2C11_PS5169    0xEC10B000ULL /* Parade PS5169 Redriver/Mux @ 0x28 */
#define O1DP_PA_I2C13_HL5281    0xEC10D000ULL /* HL5281 / FSA4480 SBU/AUX Switch @ 0x42 */
#define O1DP_PA_GPIO_PERI_BASE  0xEC128000ULL /* Bank 4=+0x80(GPIO113..), Bank 7=+0x200(GPIO215..) */
#define O1DP_PA_GPIO2_AO_BASE   0xE000C100ULL /* GPIO_064..080 (SC6601A IRQ = GPIO_071 = bit 7) */

#define O1DP_PA_COMBOPHY_APB    0xE1800000ULL /* size 0x40000 */
#define O1DP_PA_COMBOPHY_TCA    0xE1840000ULL /* size 0x10000 */
#define O1DP_PA_USB_SCTRL       0xE1890000ULL /* size 0x1000 */
#define O1DP_PA_DPTX_CTRL       0xE1900000ULL /* size 0x40000 (Synopsys DWC DPTX) */
#define O1DP_PA_DP_SCTRL        0xE1940000ULL /* size 0x1000 (NS window < 0x800) */
#define O1DP_PA_DP_MSGBUS       0xE1948000ULL /* size 0x8000 */
#define O1DP_PA_HSS1_CRG        0xE1A83000ULL /* size 0x800 NS window (PRJ-060!) */
#define O1DP_PA_DPU_BASE        0xE7000000ULL /* size 0x5A000 (includes Mixer1 + DP TMG) */
#define O1DP_PA_DP_TMG          0xE7057000ULL /* size 0x1000 (DPU + 0x57000) */

#define O1DP_I2C_ADDR_PS5169    0x28u
#define O1DP_I2C_ADDR_HL5281    0x42u
#define O1DP_I2C_ADDR_SC6601A   0x62u

#define O1DP_GPIO_SC6601A_IRQ   71u  /* GPIO2 bit 7 (0xE000C100) */
#define O1DP_GPIO_HL5281_UART   111u /* GPIO3 bit 30 (0xEC128000, base 81): HIGH=DP/AUX, LOW=UART */
#define O1DP_GPIO_PS5169_LEN1   124u /* GPIO4 bit 11 (0xEC128080, base 113) */
#define O1DP_GPIO_PS5169_EN     225u /* GPIO7 bit 10 (0xEC128200, base 215) */

/* EL3 BL31 SMC & xsp1 FF-A IDs (verified in bl31.dis & xr-clk.ko) */
#define O1DP_SMC_DP_POWER_ENABLE 0xC3001704ULL
#define O1DP_SMC_DP_POWER_ON     1ULL
#define O1DP_SMC_DP_POWER_OFF    2ULL
#define O1DP_FFA_FID_CLK_PLL     0xC3002802ULL /* d0=1(DP_PLL), d1=1(WR), d2=2(SET_RATE), d3=hz */
#define O1DP_FFA_PLL_ID_DP       1ULL

/* =========================================================================
 * Register Offsets (ALL HSS1_CRG / PERI_CRG offsets strictly < 0x800!)
 * ========================================================================= */

/* ---- HSS1_CRG (0xE1A83000, strictly < 0x800) ---- */
#define O1DP_HSS1_CLKGT0_W1S         0x000u
#define O1DP_HSS1_CLKGT0_W1C         0x004u
#define O1DP_HSS1_CLKGT0_RO          0x008u
#define O1DP_HSS1_RST0_W1S           0x020u
#define O1DP_HSS1_RST0_W1C           0x024u
#define O1DP_HSS1_CLKDIV5            0x054u /* bits[5:0]=DIV_DPU_DP_IPI, bit12=SC_GT, [21:16]/[28]=bmbw */
#define O1DP_HSS1_PERISTAT0          0x070u /* bit9 = DIV_DONE_DPU_DP_IPI */
#define O1DP_HSS1_PLL_LOCK_STATE     0x200u /* bit0 = DP_PLL_LOCK, bit1 = DPU_PLL_LOCK */
#define O1DP_HSS1_DP_PLL_VOTE_EN     0x400u
#define O1DP_HSS1_PERISTAT1          0x520u /* bit2 = DPTX_IDLE */

#define O1DP_HSS1_DP_CLK_MASK        0x801C4000u /* AUX16M(14)|SDP_APB1(18)|CTRL_APB0(19)|MSGBUS(31) */
#define O1DP_HSS1_DP_IPI_CLK_MASK    0x00300000u /* DPTX_IPI(20)|DPU_DP_IPI(21) */
#define O1DP_HSS1_DP_RST_ASSERT_19   0x00080000u
#define O1DP_HSS1_DP_RST_DEASSERT    0x000A0000u /* bits 19, 17 */
#define O1DP_HSS1_IPI_DIV_DONE_BIT   (1u << 9)
#define O1DP_HSS1_DP_PLL_LOCK_BIT    (1u << 0)

/* ---- ComboPHY TCA (0xE1840000, verified from xr-usb-combophy.c) ---- */
#define O1DP_TCA_INTR_EN             0x004u
#define O1DP_TCA_INTR_STS            0x008u
#define O1DP_TCA_GCFG                0x010u
#define O1DP_TCA_TCPC                0x014u
#define O1DP_TCA_CTRLSSYNC_CFG1      0x024u
#define O1DP_TCA_CTRLSSYNC_DBG0      0x028u
#define O1DP_TCA_CTRLSSYNC_DBG2      0x030u
#define O1DP_TCA_PSTATE_0            0x050u
#define O1DP_TCA_PSTATE_1            0x054u

#define O1DP_TCA_XA_ACK_EVT          (1u << 0)
#define O1DP_TCA_XA_TIMEOUT_EVT      (1u << 1)
#define O1DP_TCA_EVT_MASK            (O1DP_TCA_XA_ACK_EVT | O1DP_TCA_XA_TIMEOUT_EVT)
#define O1DP_TCA_TCPC_MUX_MASK       0x07u
#define O1DP_TCA_TCPC_ORIENT_BIT     (1u << 3)
#define O1DP_TCA_TCPC_VALID_BIT      (1u << 4)
#define O1DP_TCA_DBG0_DPALT_DIS      (1u << 1)
#define O1DP_TCA_DBG2_DPALT_EN       (1u << 2)
#define O1DP_TCA_DBG2_DPALT_VAL      (1u << 18)
#define O1DP_TCA_UPCS_PHYSTATUS_MASK ((1u << 8) | (1u << 24))

/* ---- DP SCTRL (0xE1940000, verified from xring_drm.ko) ---- */
#define O1DP_SCTRL_IPI_SRC           0x014u /* bit1: 0=DPU TMG, 1=SCTRL built-in VG self-test */
#define O1DP_SCTRL_PHY_STATUS        0x018u /* [3:0] busy, [25:24] pll_ack, [29:26] max_pclk_ack */
#define O1DP_SCTRL_RST_DEASSERT      0x0C8u /* 0x40=DPTX ctrl, 0x02=VG, 0x01=ext_sdp */
#define O1DP_SCTRL_RST_ASSERT        0x0CCu
#define O1DP_SCTRL_VG_CLK_EN         0x0D4u /* bit1 (0x02): VG clock/module enable (W1S) */
#define O1DP_SCTRL_VG_CLK_DIS        0x0D8u /* bit1 (0x02): VG clock/module disable (W1C) */
#define O1DP_SCTRL_VG_CTRL           0x0E8u /* [0]=EN, [2:1]=PAT(0=Bar,1=R,2=G,3=B), [4:3]=BPC(1=8bpc,2=10bpc) */
#define O1DP_SCTRL_AUX_CTRL          0x0ECu /* [3:0]=1, [4]=orient, [7:6]=2, [9]=aux_en, [10]=1 */
#define O1DP_SCTRL_HPD_TRIG          0x0F0u /* bit0: 1=plug-in, 0=plug-out */
#define O1DP_SCTRL_COMBO_CTRL        0x0F4u /* [0]=combo_ack, [2:1]=pll_rst, [6:3]=max_pclk_req */
#define O1DP_SCTRL_PD_SYNC_BYPASS    0x104u /* 1=bypass */
#define O1DP_SCTRL_VG_HSW_HBP        0x10Cu /* [31:16]=h_sw, [15:0]=h_bp */
#define O1DP_SCTRL_VG_HACT_HFP       0x110u /* [31:16]=h_active, [15:0]=h_fp */
#define O1DP_SCTRL_VG_VSW_VBP        0x114u /* [31:16]=v_sw, [15:0]=v_bp */
#define O1DP_SCTRL_VG_VACT_VFP       0x118u /* [31:16]=v_active, [15:0]=v_fp */

/* ---- Synopsys DWC DPTX (0xE1900000, verified from xring_drm.ko) ---- */
#define O1DP_DPTX_CCTL               0x0200u
#define O1DP_DPTX_SOFT_RESET_CTRL    0x0204u
#define O1DP_DPTX_VSAMPLE_CTRL       0x0300u
#define O1DP_DPTX_VIDEO_CONFIG0      0x030Cu
#define O1DP_DPTX_VIDEO_CONFIG1      0x0310u
#define O1DP_DPTX_VIDEO_CONFIG2      0x0314u
#define O1DP_DPTX_VIDEO_CONFIG3      0x0318u
#define O1DP_DPTX_VIDEO_CONFIG4      0x031Cu
#define O1DP_DPTX_VIDEO_CONFIG5      0x0320u
#define O1DP_DPTX_VIDEO_MSA1         0x0324u
#define O1DP_DPTX_VIDEO_MSA2         0x0328u
#define O1DP_DPTX_VIDEO_MSA3         0x032Cu
#define O1DP_DPTX_HBLANK_INTERVAL    0x0330u
#define O1DP_DPTX_PHYIF_CTRL         0x0A00u
#define O1DP_DPTX_PHY_TX_EQ          0x0A04u
#define O1DP_DPTX_AUX_CMD            0x0B00u
#define O1DP_DPTX_AUX_STATUS         0x0B04u
#define O1DP_DPTX_AUX_DATA0          0x0B08u
#define O1DP_DPTX_AUX_DATA1          0x0B0Cu
#define O1DP_DPTX_AUX_DATA2          0x0B10u
#define O1DP_DPTX_AUX_DATA3          0x0B14u
#define O1DP_DPTX_GEN_INT            0x0D00u
#define O1DP_DPTX_GEN_INT_EN         0x0D04u
#define O1DP_DPTX_HPD_STATUS         0x0D08u

#define O1DP_CCTL_SCRAMBLE_DIS       (1u << 0)
#define O1DP_CCTL_ENHANCE_FRAMING    (1u << 1)
#define O1DP_CCTL_FAST_LT_EN         (1u << 2)
#define O1DP_CCTL_AUX_WAIT_TIMEOUT   (1u << 6)

#define O1DP_AUX_CMD_I2C_WRITE       0x0u
#define O1DP_AUX_CMD_I2C_READ        0x1u
#define O1DP_AUX_CMD_I2C_MOT         0x4u
#define O1DP_AUX_CMD_NATIVE_WRITE    0x8u
#define O1DP_AUX_CMD_NATIVE_READ     0x9u

#define O1DP_AUX_REPLY_ACK           0x0u
#define O1DP_AUX_REPLY_NACK          0x1u
#define O1DP_AUX_REPLY_DEFER         0x2u

/* Standard DPCD Addresses */
#define O1DP_DPCD_REV                0x00000u
#define O1DP_DPCD_MAX_LINK_RATE      0x00001u
#define O1DP_DPCD_MAX_LANE_COUNT     0x00002u
#define O1DP_DPCD_LINK_BW_SET        0x00100u
#define O1DP_DPCD_LANE_COUNT_SET     0x00101u
#define O1DP_DPCD_TRAINING_PATTERN   0x00102u
#define O1DP_DPCD_TRAINING_LANE0_SET 0x00103u
#define O1DP_DPCD_DOWNSPREAD_CTRL    0x00107u
#define O1DP_DPCD_MAIN_LINK_CODING   0x00108u
#define O1DP_DPCD_LANE0_1_STATUS     0x00202u
#define O1DP_DPCD_LANE2_3_STATUS     0x00203u
#define O1DP_DPCD_LANE_ALIGN_STATUS  0x00204u
#define O1DP_DPCD_ADJUST_REQ_0_1     0x00206u
#define O1DP_DPCD_ADJUST_REQ_2_3     0x00207u
#define O1DP_DPCD_SET_POWER          0x00600u

/* Link rates (DT caps jinghu max-link-rate = 2 = HBR2) */
typedef enum {
    O1DP_RATE_RBR  = 0u, /* 1.62 Gbps (DPCD 0x06) */
    O1DP_RATE_HBR  = 1u, /* 2.70 Gbps (DPCD 0x0A) */
    O1DP_RATE_HBR2 = 2u, /* 5.40 Gbps (DPCD 0x14) - jinghu DT max */
    O1DP_RATE_HBR3 = 3u, /* 8.10 Gbps (DPCD 0x1E) */
} O1DpLinkRate;

typedef enum {
    O1DP_COMBO_NC     = 0u,
    O1DP_COMBO_USB    = 1u,
    O1DP_COMBO_DP_4L  = 2u, /* 4-lane DP only (g_combo_mode = 1) */
    O1DP_COMBO_USB_DP = 3u, /* 2-lane USB3 + 2-lane DP (g_combo_mode = 0) */
} O1DpComboMode;

typedef enum {
    O1DP_BLK_HSS1_CRG = 0,
    O1DP_BLK_TCA      = 1,
    O1DP_BLK_DPTX     = 2,
    O1DP_BLK_DP_SCTRL = 3,
    O1DP_BLK_MSGBUS   = 4,
    O1DP_BLK_DP_TMG   = 5,
    O1DP_BLK_COUNT
} O1DpMmioBlock;

typedef enum {
    O1DP_OK                   =  0,
    O1DP_ERR_INVALID_ARG      = -1,
    O1DP_ERR_PRJ060_BLOCKED   = -2,
    O1DP_ERR_I2C              = -3,
    O1DP_ERR_PS5169_ID        = -4,
    O1DP_ERR_TCA_TIMEOUT      = -5,
    O1DP_ERR_SMC_FAIL         = -6,
    O1DP_ERR_PHY_BUSY_TIMEOUT = -7,
    O1DP_ERR_PLL_TIMEOUT      = -8,
    O1DP_ERR_AUX_TIMEOUT      = -9,
    O1DP_ERR_AUX_NACK         = -10,
    O1DP_ERR_LT_CR_FAIL       = -11,
    O1DP_ERR_LT_EQ_FAIL       = -12,
    O1DP_ERR_EDID_BAD         = -13,
    O1DP_ERR_HL5281_VERIFY    = -14,
} O1DpStatus;

typedef struct {
    void *ctx;
    uint32_t (*mmio_rd32)(void *ctx, O1DpMmioBlock blk, uint32_t off);
    void     (*mmio_wr32)(void *ctx, O1DpMmioBlock blk, uint32_t off, uint32_t val);
    void     (*delay_us)(void *ctx, uint32_t us);
    int      (*gpio_set)(void *ctx, uint32_t gpio, int high);
    int      (*i2c_rd8)(void *ctx, uint8_t bus_id, uint8_t addr7, uint8_t reg, uint8_t *out);
    int      (*i2c_wr8)(void *ctx, uint8_t bus_id, uint8_t addr7, uint8_t reg, uint8_t val);
    int      (*smc_dp_power)(void *ctx, int power_on);
    int      (*ffa_set_dp_pll)(void *ctx, uint64_t rate_hz); /* optional: xsp1 0xC3002802 d0=1,d1=1,d2=2,d3=hz */
} O1DpOps;

typedef struct {
    uint32_t hactive;
    uint32_t hblank;
    uint32_t hfp;
    uint32_t hsync;
    uint32_t vactive;
    uint32_t vblank;
    uint32_t vfp;
    uint32_t vsync;
    uint32_t pclk_khz;
    uint8_t  hsync_pos; /* 1=positive, 0=negative */
    uint8_t  vsync_pos;
    uint8_t  bpc;       /* 8 or 10 */
    uint8_t  pad0;
} O1DpVideoTiming;

typedef struct {
    O1DpComboMode combo_mode;     /* O1DP_COMBO_DP_4L or O1DP_COMBO_USB_DP */
    uint8_t       orientation;    /* 0=CC1 normal, 1=CC2 flipped */
    uint8_t       ps5169_rev;
    uint16_t      ps5169_chip_id;
    uint8_t       dpcd_rev;
    uint8_t       max_bw_code;    /* 0x06/0x0A/0x14 */
    uint8_t       max_lanes;      /* 1, 2, or 4 */
    uint8_t       enhanced_frame;
    O1DpLinkRate  trained_rate;
    uint8_t       trained_lanes;
    uint8_t       vswing[4];
    uint8_t       preemp[4];
    uint8_t       edid[256];
    uint32_t      edid_blocks;
    uint32_t      dp_pll_locked;
    uint32_t      dp_pll_rate_hz;
    uint8_t       hl5281_dev_id;
    uint8_t       hl5281_sw_status;
} O1DpState;

/* =========================================================================
 * PRJ-060 Firewall Guarded MMIO Wrappers
 * ========================================================================= */

static inline int o1dp_offset_is_safe(O1DpMmioBlock blk, uint32_t off) {
    if (blk == O1DP_BLK_HSS1_CRG && off >= 0x800u) return 0;
    if (blk == O1DP_BLK_DP_SCTRL && off >= 0x800u) return 0;
    return 1;
}

static inline uint32_t o1dp_rd32(const O1DpOps *ops, O1DpMmioBlock blk, uint32_t off) {
    if (!o1dp_offset_is_safe(blk, off)) return 0xDEAD0600u;
    return ops->mmio_rd32(ops->ctx, blk, off);
}

static inline O1DpStatus o1dp_wr32(const O1DpOps *ops, O1DpMmioBlock blk, uint32_t off, uint32_t val) {
    if (!o1dp_offset_is_safe(blk, off)) return O1DP_ERR_PRJ060_BLOCKED;
    ops->mmio_wr32(ops->ctx, blk, off, val);
    return O1DP_OK;
}

/* =========================================================================
 * 1. Parade PS5169 Redriver/Mux (I2C11 @ 0x28, verified from ps5169.ko)
 * ========================================================================= */

typedef struct { uint8_t reg; uint8_t val; } O1DpRegPair;

static const O1DpRegPair g_o1dp_ps5169_init_seq[] = {
    { 0x40u, 0x80u }, /* Chip enable, idle */
    { 0xA0u, 0x02u }, /* AUX off */
    { 0x8Du, 0x01u },
    { 0x90u, 0x01u },
    { 0x51u, 0x87u },
    { 0x50u, 0x20u },
    { 0x54u, 0x11u },
    { 0x5Du, 0x66u },
    { 0x52u, 0x50u },
    { 0x55u, 0x00u },
    { 0x56u, 0x00u },
    { 0x57u, 0x00u },
    { 0x58u, 0x00u },
    { 0x59u, 0x00u },
    { 0x5Au, 0x00u },
    { 0x5Bu, 0x00u },
    { 0x5Eu, 0x06u },
    { 0x5Fu, 0x00u },
    { 0x60u, 0x00u },
    { 0x61u, 0x03u },
    { 0x65u, 0x40u },
    { 0x66u, 0x00u },
    { 0x67u, 0x03u },
    { 0x75u, 0x0Cu },
    { 0x77u, 0x00u },
    { 0x78u, 0x7Cu },
};

static inline uint8_t o1dp_ps5169_mode_reg40(O1DpComboMode mode, uint8_t orientation) {
    uint8_t flip_bit = orientation ? 0x10u : 0x00u;
    switch (mode) {
    case O1DP_COMBO_USB:    return (uint8_t)(0xC0u | flip_bit);
    case O1DP_COMBO_DP_4L:  return (uint8_t)(0xA0u | flip_bit);
    case O1DP_COMBO_USB_DP: return (uint8_t)(0xE0u | flip_bit);
    default:                return 0x80u;
    }
}

static inline O1DpStatus o1dp_ps5169_init_and_configure(
    const O1DpOps *ops, O1DpState *st, O1DpComboMode mode, uint8_t orientation)
{
    if (!ops || !st || !ops->i2c_rd8 || !ops->i2c_wr8 || !ops->gpio_set || !ops->delay_us) {
        return O1DP_ERR_INVALID_ARG;
    }
    /* Enable PS5169 power & reset pulse (GPIO_225 HIGH, 50 ms settle) */
    if (ops->gpio_set(ops->ctx, O1DP_GPIO_PS5169_EN, 1) != 0) return O1DP_ERR_I2C;
    ops->delay_us(ops->ctx, 50000u);

    /* Verify Chip ID: 0xAC == 0x87, 0xAD == 0x69 -> 0x6987 */
    uint8_t id_lo = 0, id_hi = 0, rev = 0;
    if (ops->i2c_rd8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0xACu, &id_lo) != 0 ||
        ops->i2c_rd8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0xADu, &id_hi) != 0 ||
        ops->i2c_rd8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0xAEu, &rev) != 0) {
        return O1DP_ERR_I2C;
    }
    st->ps5169_chip_id = (uint16_t)(((uint16_t)id_hi << 8) | id_lo);
    st->ps5169_rev = rev;
    if (st->ps5169_chip_id != 0x6987u) return O1DP_ERR_PS5169_ID;

    /* Soft reset: 0x9D = 0x80 -> 10 ms -> 0x9D = 0x00 */
    if (ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0x9Du, 0x80u) != 0) return O1DP_ERR_I2C;
    ops->delay_us(ops->ctx, 10000u);
    if (ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0x9Du, 0x00u) != 0) return O1DP_ERR_I2C;

    /* Base redriver EQ/bias configuration */
    for (size_t i = 0; i < sizeof(g_o1dp_ps5169_init_seq) / sizeof(g_o1dp_ps5169_init_seq[0]); ++i) {
        if (ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169,
                         g_o1dp_ps5169_init_seq[i].reg, g_o1dp_ps5169_init_seq[i].val) != 0) {
            return O1DP_ERR_I2C;
        }
    }

    /* Mode selection + AUX enable + HPD plug-in override */
    uint8_t r40 = o1dp_ps5169_mode_reg40(mode, orientation);
    if (ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0x40u, r40) != 0) return O1DP_ERR_I2C;
    if (mode == O1DP_COMBO_DP_4L || mode == O1DP_COMBO_USB_DP) {
        if (ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0xA0u, 0x00u) != 0 ||
            ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0xA1u, 0x04u) != 0 ||
            ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0x2Eu, 0x00u) != 0 ||
            ops->i2c_wr8(ops->ctx, 11u, O1DP_I2C_ADDR_PS5169, 0x3Au, 0x01u) != 0) {
            return O1DP_ERR_I2C;
        }
    }
    return O1DP_OK;
}

/* =========================================================================
 * 2. ComboPHY TCA Mode Toggle (0xE1840000, verified from xr-usb-combophy.c)
 * ========================================================================= */

static inline O1DpStatus o1dp_tca_wait_ack(const O1DpOps *ops) {
    for (uint32_t i = 0; i < 500u; ++i) {
        uint32_t sts = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_INTR_STS);
        if (sts & O1DP_TCA_XA_TIMEOUT_EVT) {
            (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_INTR_STS, O1DP_TCA_XA_TIMEOUT_EVT);
            return O1DP_ERR_TCA_TIMEOUT;
        }
        if (sts & O1DP_TCA_XA_ACK_EVT) {
            (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_INTR_STS, O1DP_TCA_XA_ACK_EVT);
            return O1DP_OK;
        }
        ops->delay_us(ops->ctx, 1000u);
    }
    return O1DP_ERR_TCA_TIMEOUT;
}

static inline O1DpStatus o1dp_tca_toggle_mode_ex(const O1DpOps *ops, O1DpComboMode mode, uint8_t orientation, int fresh_boot) {
    if (!ops || !ops->mmio_rd32 || !ops->mmio_wr32 || !ops->delay_us) return O1DP_ERR_INVALID_ARG;
    if ((uint32_t)mode > (uint32_t)O1DP_COMBO_USB_DP) return O1DP_ERR_INVALID_ARG;

    /* Wait UPCS PHYSTATUS not all-1 */
    int ready = 0;
    for (uint32_t i = 0; i < 30u; ++i) {
        uint32_t ps = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_PSTATE_0);
        if ((ps & O1DP_TCA_UPCS_PHYSTATUS_MASK) != O1DP_TCA_UPCS_PHYSTATUS_MASK) {
            ready = 1;
            break;
        }
        ops->delay_us(ops->ctx, 1000u);
    }
    if (!ready) return O1DP_ERR_TCA_TIMEOUT;

    /* Enable XA ACK/TIMEOUT events */
    uint32_t ie = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_INTR_EN);
    (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_INTR_EN, ie | O1DP_TCA_EVT_MASK);

    if (fresh_boot) {
        /* Fresh ComboPHY boot emits initial NC ACK automatically */
        O1DpStatus st = o1dp_tca_wait_ack(ops);
        if (st != O1DP_OK) return st;
    } else {
        /* Subsequent mode switch: clear stale status & explicitly transition to NC first */
        uint32_t stale = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_INTR_STS);
        if (stale & O1DP_TCA_EVT_MASK) {
            (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_INTR_STS, stale & O1DP_TCA_EVT_MASK);
        }
        uint32_t cur = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_TCPC);
        if ((cur & O1DP_TCA_TCPC_MUX_MASK) != O1DP_COMBO_NC) {
            uint32_t nc = (cur & ~(O1DP_TCA_TCPC_MUX_MASK | O1DP_TCA_TCPC_VALID_BIT)) | O1DP_TCA_TCPC_VALID_BIT;
            (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_TCPC, nc);
            O1DpStatus st = o1dp_tca_wait_ack(ops);
            if (st != O1DP_OK) return st;
        }
    }

    if (mode == O1DP_COMBO_USB) {
        uint32_t d2 = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_CTRLSSYNC_DBG2);
        (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_CTRLSSYNC_DBG2,
                        d2 | O1DP_TCA_DBG2_DPALT_VAL | O1DP_TCA_DBG2_DPALT_EN);
    }

    /* Program TCA_TCPC with desired mode, CC orientation, and VALID */
    uint32_t tcpc = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_TCPC);
    tcpc &= ~(O1DP_TCA_TCPC_MUX_MASK | O1DP_TCA_TCPC_ORIENT_BIT | O1DP_TCA_TCPC_VALID_BIT);
    if (orientation) tcpc |= O1DP_TCA_TCPC_ORIENT_BIT;
    tcpc |= ((uint32_t)mode & O1DP_TCA_TCPC_MUX_MASK) | O1DP_TCA_TCPC_VALID_BIT;
    (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_TCPC, tcpc);

    if (mode == O1DP_COMBO_DP_4L || mode == O1DP_COMBO_USB_DP) {
        for (uint32_t i = 0; i < 500u; ++i) {
            if ((o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_CTRLSSYNC_DBG0) & O1DP_TCA_DBG0_DPALT_DIS) == 0u) {
                break;
            }
            ops->delay_us(ops->ctx, 1000u);
        }
        uint32_t d2 = o1dp_rd32(ops, O1DP_BLK_TCA, O1DP_TCA_CTRLSSYNC_DBG2);
        d2 = (d2 & ~O1DP_TCA_DBG2_DPALT_VAL) | O1DP_TCA_DBG2_DPALT_EN;
        (void)o1dp_wr32(ops, O1DP_BLK_TCA, O1DP_TCA_CTRLSSYNC_DBG2, d2);
    }

    return o1dp_tca_wait_ack(ops);
}

static inline O1DpStatus o1dp_tca_toggle_mode(const O1DpOps *ops, O1DpComboMode mode, uint8_t orientation) {
    return o1dp_tca_toggle_mode_ex(ops, mode, orientation, 1);
}

/* =========================================================================
 * 3. DPTX Power, HSS1_CRG (< 0x800 ONLY!) & DP SCTRL / MSGBUS Setup
 * ========================================================================= */

static inline O1DpStatus o1dp_hss1_power_on(const O1DpOps *ops, O1DpState *st) {
    O1DpStatus rc;
    if (ops->smc_dp_power) {
        if (ops->smc_dp_power(ops->ctx, 1) != 0) return O1DP_ERR_SMC_FAIL;
    }
    /* Verified from xring_drm.ko dp_hw_hss1_power_on (0x1251ac), all offsets < 0x800 */
    if ((rc = o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_RST0_W1C, O1DP_HSS1_DP_RST_ASSERT_19)) != O1DP_OK) return rc;
    if ((rc = o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKGT0_W1S, O1DP_HSS1_DP_CLK_MASK)) != O1DP_OK) return rc;
    if ((rc = o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKGT0_W1C, O1DP_HSS1_DP_CLK_MASK)) != O1DP_OK) return rc;
    if ((rc = o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_RST0_W1S, O1DP_HSS1_DP_RST_DEASSERT)) != O1DP_OK) return rc;
    if ((rc = o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKGT0_W1S, O1DP_HSS1_DP_CLK_MASK)) != O1DP_OK) return rc;

    st->dp_pll_locked = (o1dp_rd32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_PLL_LOCK_STATE) & O1DP_HSS1_DP_PLL_LOCK_BIT) ? 1u : 0u;
    return O1DP_OK;
}

static inline O1DpStatus o1dp_hss1_ipi_clock_on(const O1DpOps *ops, uint32_t div) {
    if (div < 1u || div > 64u) return O1DP_ERR_INVALID_ARG;
    /* Set divider ratio first, then gate on (verified from dp_hw_hss1_set_ipi_clock_div_ratio & gate_on) */
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKDIV5, 0x003F0000u | ((div - 1u) & 0x3Fu));
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKDIV5, 0x10001000u);
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKGT0_W1S, O1DP_HSS1_DP_IPI_CLK_MASK);
    for (uint32_t i = 0; i < 100u; ++i) {
        if (o1dp_rd32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_PERISTAT0) & O1DP_HSS1_IPI_DIV_DONE_BIT) {
            return O1DP_OK;
        }
        ops->delay_us(ops->ctx, 1u);
    }
    return O1DP_ERR_PLL_TIMEOUT;
}

static inline O1DpStatus o1dp_sctrl_wait_phy_ready(const O1DpOps *ops, int is_4lane) {
    uint32_t mask = is_4lane ? 0x0Fu : 0x03u;
    for (uint32_t i = 0; i < 1000u; ++i) {
        if ((o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_PHY_STATUS) & mask) == 0u) {
            return O1DP_OK;
        }
        ops->delay_us(ops->ctx, 10u);
    }
    return O1DP_ERR_PHY_BUSY_TIMEOUT;
}

static inline O1DpStatus o1dp_sctrl_restart_pll(const O1DpOps *ops, int is_4lane) {
    uint32_t req_mask = is_4lane ? (3u << 1) : (1u << 2);
    uint32_t ack_mask = is_4lane ? (3u << 24) : (1u << 25);
    uint32_t c = o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_COMBO_CTRL);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_COMBO_CTRL, c | req_mask);
    for (uint32_t i = 0; i < 1000u; ++i) {
        if ((o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_PHY_STATUS) & ack_mask) == ack_mask) {
            (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_COMBO_CTRL, c & ~req_mask);
            return O1DP_OK;
        }
        ops->delay_us(ops->ctx, 10u);
    }
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_COMBO_CTRL, c & ~req_mask);
    return O1DP_ERR_PLL_TIMEOUT;
}

static inline O1DpStatus o1dp_sctrl_init(const O1DpOps *ops, int is_4lane, uint8_t orientation) {
    /* Deassert DPTX controller + ext_sdp + VG resets */
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_RST_DEASSERT, 0x43u);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_PD_SYNC_BYPASS, 1u);

    /* Configure AUX orientation & enable: bits[7:6]=2, bit10=1, bits[3:0]=1, bit9=aux_en, bit4=orient */
    uint32_t aux = (1u << 10) | (1u << 9) | (2u << 6) | (orientation ? (1u << 4) : 0u) | 1u;
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_AUX_CTRL, aux);

    /* Request max_pclk = 3 & wait ack */
    uint32_t pclk_req = is_4lane ? ((3u << 3) | (3u << 5)) : (3u << 5);
    uint32_t pclk_ack = is_4lane ? (0xFu << 26) : (3u << 28);
    uint32_t c = o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_COMBO_CTRL);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_COMBO_CTRL, (c & ~(0xFu << 3)) | pclk_req);
    for (uint32_t i = 0; i < 1000u; ++i) {
        if ((o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_PHY_STATUS) & pclk_ack) == pclk_ack) {
            break;
        }
        ops->delay_us(ops->ctx, 10u);
    }

    /* Assert HPD trigger into DPTX */
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_HPD_TRIG, 1u);

    /* DPTX soft reset & CCTL defaults (AUX_WAIT_TIMEOUT=1, FAST_LT=0) */
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_SOFT_RESET_CTRL, 0x3Fu);
    ops->delay_us(ops->ctx, 20u);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_SOFT_RESET_CTRL, 0u);
    O1DpStatus st = o1dp_sctrl_wait_phy_ready(ops, is_4lane);
    if (st != O1DP_OK) return st;

    uint32_t cctl = o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_CCTL);
    cctl = (cctl & ~O1DP_CCTL_FAST_LT_EN) | O1DP_CCTL_AUX_WAIT_TIMEOUT;
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_CCTL, cctl);
    return O1DP_OK;
}

static inline void o1dp_msgbus_reserve_lanes(const O1DpOps *ops, int is_4lane, uint8_t active_lanes) {
    static const uint32_t kDeempOff[4] = { 0x5808u, 0x5008u, 0x1008u, 0x1808u };
    uint32_t n = is_4lane ? 4u : 2u;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t v = o1dp_rd32(ops, O1DP_BLK_MSGBUS, kDeempOff[i]);
        if (i < active_lanes) v &= ~0x40u;
        else                  v |=  0x40u;
        (void)o1dp_wr32(ops, O1DP_BLK_MSGBUS, kDeempOff[i], v);
    }
}

static inline void o1dp_msgbus_set_lane_eq(
    const O1DpOps *ops, uint8_t lane, uint8_t orientation, uint8_t vswing, uint8_t preemp)
{
    static const uint32_t kSwingOff[4] = { 0x5820u, 0x5020u, 0x1020u, 0x1820u };
    static const uint32_t kDeempOff[4] = { 0x5808u, 0x5008u, 0x1008u, 0x1808u };
    static const uint32_t kMainOff[2][4] = {
        { 0x5010u, 0x5810u, 0x4010u, 0x4810u },
        { 0x4810u, 0x4010u, 0x5810u, 0x5010u },
    };
    static const uint32_t kPreOff[2][4] = {
        { 0x5014u, 0x5814u, 0x4014u, 0x4814u },
        { 0x4814u, 0x4014u, 0x5814u, 0x5014u },
    };
    if (lane >= 4u) return;
    uint8_t ori = orientation ? 1u : 0u;
    uint32_t sw = o1dp_rd32(ops, O1DP_BLK_MSGBUS, kSwingOff[lane]);
    sw = (sw & ~0x0Fu) | (1u << 3) | (vswing & 0x07u);
    (void)o1dp_wr32(ops, O1DP_BLK_MSGBUS, kSwingOff[lane], sw);

    uint32_t de = o1dp_rd32(ops, O1DP_BLK_MSGBUS, kDeempOff[lane]);
    de = (de & ~0x3Fu) | (preemp & 0x3Fu);
    (void)o1dp_wr32(ops, O1DP_BLK_MSGBUS, kDeempOff[lane], de);

    /* Main/post/pre cursor table (safe baseline from jinghu DT signal-table) */
    uint32_t main_c = (vswing >= 2u) ? 0x46u : 0x38u;
    uint32_t post_c = (preemp == 0u) ? 0x00u : ((preemp == 1u) ? 0x0Cu : 0x18u);
    (void)o1dp_wr32(ops, O1DP_BLK_MSGBUS, kMainOff[ori][lane], 0x4000u | ((main_c & 0x7Fu) << 7) | (post_c & 0x7Fu));
    uint32_t pr = o1dp_rd32(ops, O1DP_BLK_MSGBUS, kPreOff[ori][lane]);
    (void)o1dp_wr32(ops, O1DP_BLK_MSGBUS, kPreOff[ori][lane], pr & ~0x7Fu);
}

static inline O1DpStatus o1dp_ctrl_set_rate_lanes(
    const O1DpOps *ops, int is_4lane, O1DpLinkRate rate, uint8_t lanes)
{
    if (lanes != 1u && lanes != 2u && lanes != 4u) return O1DP_ERR_INVALID_ARG;
    if (!is_4lane && lanes == 4u) lanes = 2u;
    if (rate > O1DP_RATE_HBR2) rate = O1DP_RATE_HBR2; /* jinghu DT max-link-rate = 2 (HBR2) */

    uint32_t lane_enc = (lanes == 4u) ? 2u : ((lanes == 2u) ? 1u : 0u);
    uint32_t xmit_mask = (1u << lanes) - 1u;

    /* 1. Disable XMIT & pattern 0 */
    uint32_t phy = o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL);
    phy &= ~((0xFu << 8) | 0xFu);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);

    /* 2. Put PHY in P2 for rate change */
    phy = (phy & ~(0xFu << 17)) | (2u << 17);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);
    O1DpStatus st = o1dp_sctrl_wait_phy_ready(ops, is_4lane);
    if (st != O1DP_OK) return st;
    ops->delay_us(ops->ctx, 5000u);

    /* 3. Program link rate & lane count (temporarily >=2 during rate change if requesting 1 lane) */
    phy = (phy & ~((3u << 4) | (3u << 6))) | (((uint32_t)rate & 3u) << 4) | ((lanes == 1u ? 1u : lane_enc) << 6);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);

    /* 4. Restart ComboPHY PLL & return to P0 */
    st = o1dp_sctrl_restart_pll(ops, is_4lane);
    if (st != O1DP_OK) return st;
    phy &= ~(0xFu << 17); /* P0 */
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);
    st = o1dp_sctrl_wait_phy_ready(ops, is_4lane);
    if (st != O1DP_OK) return st;

    if (lanes == 1u) {
        phy &= ~(3u << 6);
        (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);
    }

    /* 5. Reserve unused lanes via MSGBUS & enable XMIT */
    o1dp_msgbus_reserve_lanes(ops, is_4lane, lanes);
    phy = (phy & ~(0xFu << 8)) | (xmit_mask << 8);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);
    return O1DP_OK;
}

/* =========================================================================
 * 4. Synopsys DWC DPTX AUX Channel (DPCD & I2C-over-AUX EDID)
 * ========================================================================= */

static inline uint32_t o1dp_pack_aux_cmd(uint8_t cmd, uint32_t addr, uint8_t len) {
    uint32_t len_field = (len == 0u) ? 0x10u : ((uint32_t)(len - 1u) & 0x0Fu);
    return (((uint32_t)cmd & 0x0Fu) << 28) | ((addr & 0xFFFFFu) << 8) | len_field;
}

static inline O1DpStatus o1dp_aux_xfer(
    const O1DpOps *ops, uint8_t cmd, uint32_t addr, uint8_t *buf, uint8_t len)
{
    if (!ops || len > 16u || (len > 0u && !buf)) return O1DP_ERR_INVALID_ARG;
    int is_write = (cmd == O1DP_AUX_CMD_NATIVE_WRITE || cmd == O1DP_AUX_CMD_I2C_WRITE ||
                    cmd == (O1DP_AUX_CMD_I2C_WRITE | O1DP_AUX_CMD_I2C_MOT));

    for (uint32_t retry = 0; retry < 7u; ++retry) {
        if (is_write && len > 0u) {
            uint32_t words[4] = { 0, 0, 0, 0 };
            for (uint8_t i = 0; i < len; ++i) {
                words[i >> 2] |= ((uint32_t)buf[i]) << ((i & 3u) * 8u);
            }
            for (uint32_t w = 0; w < 4u; ++w) {
                (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_AUX_DATA0 + w * 4u, words[w]);
            }
        }
        /* Clear any pending AUX_REPLY_EVENT (bit 3 in GEN_INT) & issue AUX_CMD */
        (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_GEN_INT, (1u << 3));
        (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_AUX_CMD, o1dp_pack_aux_cmd(cmd, addr, len));

        /* Poll AUX_STATUS: bit 16 = AUX_BUSY, bit 17 = TIMEOUT, bits[7:0] = reply status */
        uint32_t sts = 0;
        int done = 0;
        for (uint32_t poll = 0; poll < 500u; ++poll) {
            sts = o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_AUX_STATUS);
            if ((sts & (1u << 16)) == 0u) {
                done = 1;
                break;
            }
            ops->delay_us(ops->ctx, 10u);
        }
        if (!done || (sts & (1u << 17))) return O1DP_ERR_AUX_TIMEOUT;

        uint32_t reply = (sts >> 4) & 0x0Fu;
        if (reply == O1DP_AUX_REPLY_DEFER || (reply & 0x03u) == O1DP_AUX_REPLY_DEFER) {
            ops->delay_us(ops->ctx, 400u);
            continue;
        }
        if (reply != O1DP_AUX_REPLY_ACK) return O1DP_ERR_AUX_NACK;

        if (!is_write && len > 0u) {
            uint32_t words[4];
            for (uint32_t w = 0; w < 4u; ++w) {
                words[w] = o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_AUX_DATA0 + w * 4u);
            }
            for (uint8_t i = 0; i < len; ++i) {
                buf[i] = (uint8_t)((words[i >> 2] >> ((i & 3u) * 8u)) & 0xFFu);
            }
        }
        return O1DP_OK;
    }
    return O1DP_ERR_AUX_TIMEOUT;
}

static inline O1DpStatus o1dp_dpcd_read(const O1DpOps *ops, uint32_t addr, uint8_t *buf, uint8_t len) {
    return o1dp_aux_xfer(ops, O1DP_AUX_CMD_NATIVE_READ, addr, buf, len);
}

static inline O1DpStatus o1dp_dpcd_write(const O1DpOps *ops, uint32_t addr, const uint8_t *buf, uint8_t len) {
    uint8_t tmp[16];
    if (len > 16u) return O1DP_ERR_INVALID_ARG;
    for (uint8_t i = 0; i < len; ++i) tmp[i] = buf[i];
    return o1dp_aux_xfer(ops, O1DP_AUX_CMD_NATIVE_WRITE, addr, tmp, len);
}

static inline O1DpStatus o1dp_read_edid_block(const O1DpOps *ops, uint8_t block_idx, uint8_t out[128]) {
    uint8_t off = (uint8_t)((block_idx & 1u) * 128u);
    O1DpStatus st = o1dp_aux_xfer(ops, O1DP_AUX_CMD_I2C_WRITE | O1DP_AUX_CMD_I2C_MOT, 0x50u, &off, 1u);
    if (st != O1DP_OK) return st;

    for (uint32_t pos = 0; pos < 128u; pos += 16u) {
        uint8_t cmd = O1DP_AUX_CMD_I2C_READ | ((pos + 16u < 128u) ? O1DP_AUX_CMD_I2C_MOT : 0u);
        st = o1dp_aux_xfer(ops, cmd, 0x50u, out + pos, 16u);
        if (st != O1DP_OK) return st;
    }
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 128u; ++i) sum += out[i];
    return ((sum & 0xFFu) == 0u) ? O1DP_OK : O1DP_ERR_EDID_BAD;
}

/* =========================================================================
 * 5. DisplayPort Link Training (CR TPS1 + EQ TPS2/3) & MSA Video Config
 * ========================================================================= */

static inline uint8_t o1dp_rate_to_bw_code(O1DpLinkRate r) {
    switch (r) {
    case O1DP_RATE_RBR:  return 0x06u;
    case O1DP_RATE_HBR:  return 0x0Au;
    case O1DP_RATE_HBR2: return 0x14u;
    case O1DP_RATE_HBR3: return 0x1Eu;
    default:             return 0x0Au;
    }
}

static inline O1DpLinkRate o1dp_bw_code_to_rate(uint8_t bw) {
    if (bw >= 0x14u) return O1DP_RATE_HBR2; /* cap at jinghu DT max HBR2 */
    if (bw >= 0x0Au) return O1DP_RATE_HBR;
    return O1DP_RATE_RBR;
}

static inline int o1dp_cr_done(const uint8_t st[3], uint8_t lanes) {
    for (uint8_t i = 0; i < lanes; ++i) {
        uint8_t b = st[i >> 1];
        uint8_t nibble = (i & 1u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
        if ((nibble & 0x01u) == 0u) return 0;
    }
    return 1;
}

static inline int o1dp_eq_done(const uint8_t st[3], uint8_t lanes) {
    if ((st[2] & 0x01u) == 0u) return 0; /* INTERLANE_ALIGN_DONE */
    for (uint8_t i = 0; i < lanes; ++i) {
        uint8_t b = st[i >> 1];
        uint8_t nibble = (i & 1u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
        if ((nibble & 0x07u) != 0x07u) return 0; /* CR | CH_EQ | SYM_LOCK */
    }
    return 1;
}

static inline O1DpStatus o1dp_link_train(const O1DpOps *ops, O1DpState *st) {
    uint8_t cap[4] = { 0 };
    O1DpStatus rc = o1dp_dpcd_read(ops, O1DP_DPCD_REV, cap, 4u);
    if (rc != O1DP_OK) return rc;

    st->dpcd_rev       = cap[0];
    st->max_bw_code    = cap[1];
    st->max_lanes      = (uint8_t)(cap[2] & 0x1Fu);
    st->enhanced_frame = (cap[2] & 0x80u) ? 1u : 0u;
    if (st->max_lanes == 0u || st->max_lanes > 4u) st->max_lanes = 2u;

    int is_4lane = (st->combo_mode == O1DP_COMBO_DP_4L);
    uint8_t max_lanes = st->max_lanes;
    if (!is_4lane && max_lanes > 2u) max_lanes = 2u;
    O1DpLinkRate max_rate = o1dp_bw_code_to_rate(st->max_bw_code);

    /* Wake sink D0 (DPCD 0x600 = 1) */
    uint8_t d0 = 1u;
    (void)o1dp_dpcd_write(ops, O1DP_DPCD_SET_POWER, &d0, 1u);

    uint32_t cctl = o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_CCTL);
    if (st->enhanced_frame) cctl |= O1DP_CCTL_ENHANCE_FRAMING;
    else                    cctl &= ~O1DP_CCTL_ENHANCE_FRAMING;
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_CCTL, cctl);

    /* Try descending link rates (HBR2 -> HBR -> RBR) at max_lanes for real-world cable resilience */
    O1DpStatus last_err = O1DP_ERR_LT_CR_FAIL;
    for (int r_try = (int)max_rate; r_try >= (int)O1DP_RATE_RBR; --r_try) {
        O1DpLinkRate rate = (O1DpLinkRate)r_try;
        uint8_t lanes = max_lanes;

        rc = o1dp_ctrl_set_rate_lanes(ops, is_4lane, rate, lanes);
        if (rc != O1DP_OK) { last_err = rc; continue; }

        uint8_t bw_lc[2] = { o1dp_rate_to_bw_code(rate), (uint8_t)(lanes | (st->enhanced_frame ? 0x80u : 0u)) };
        uint8_t zero = 0u, coding = 1u;
        (void)o1dp_dpcd_write(ops, O1DP_DPCD_TRAINING_PATTERN, &zero, 1u);
        (void)o1dp_dpcd_write(ops, O1DP_DPCD_LINK_BW_SET, bw_lc, 2u);
        (void)o1dp_dpcd_write(ops, O1DP_DPCD_DOWNSPREAD_CTRL, &zero, 1u);
        (void)o1dp_dpcd_write(ops, O1DP_DPCD_MAIN_LINK_CODING, &coding, 1u);

        /* Initial swing=1, preemp=0 (jinghu DT defaults) */
        for (uint8_t i = 0; i < 4u; ++i) { st->vswing[i] = 1u; st->preemp[i] = 0u; }

        /* Phase 1: Clock Recovery (TPS1, scrambling disabled) */
        uint32_t phy = (o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL) & ~0xFu) | 1u;
        (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);
        uint8_t tps1 = 0x21u; /* TPS1 + SCRAMBLING_DISABLE */
        (void)o1dp_dpcd_write(ops, O1DP_DPCD_TRAINING_PATTERN, &tps1, 1u);

        int cr_ok = 0;
        for (uint32_t iter = 0; iter < 5u; ++iter) {
            uint8_t lane_set[4];
            for (uint8_t i = 0; i < lanes; ++i) {
                o1dp_msgbus_set_lane_eq(ops, i, st->orientation, st->vswing[i], st->preemp[i]);
                lane_set[i] = (uint8_t)((st->vswing[i] & 3u) | ((st->vswing[i] >= 3u) ? 0x04u : 0u) |
                                        ((st->preemp[i] & 3u) << 3) | ((st->preemp[i] >= 3u) ? 0x20u : 0u));
            }
            (void)o1dp_dpcd_write(ops, O1DP_DPCD_TRAINING_LANE0_SET, lane_set, lanes);
            ops->delay_us(ops->ctx, 100u);

            uint8_t link_st[6] = { 0 }; /* 0x202..0x207 */
            rc = o1dp_dpcd_read(ops, O1DP_DPCD_LANE0_1_STATUS, link_st, 6u);
            if (rc != O1DP_OK) return rc;
            if (o1dp_cr_done(link_st, lanes)) { cr_ok = 1; break; }

            for (uint8_t i = 0; i < lanes; ++i) {
                uint8_t adj = link_st[4u + (i >> 1)];
                uint8_t nib = (i & 1u) ? (uint8_t)(adj >> 4) : (uint8_t)(adj & 0x0Fu);
                st->vswing[i] = (uint8_t)(nib & 0x03u);
                st->preemp[i] = (uint8_t)((nib >> 2) & 0x03u);
            }
        }
        if (!cr_ok) {
            (void)o1dp_dpcd_write(ops, O1DP_DPCD_TRAINING_PATTERN, &zero, 1u);
            last_err = O1DP_ERR_LT_CR_FAIL;
            continue;
        }

        /* Phase 2: Channel Equalization (TPS2 for RBR/HBR, TPS3 for HBR2 if supported) */
        uint8_t eq_tps = (rate >= O1DP_RATE_HBR2 && (cap[2] & 0x40u)) ? 3u : 2u;
        phy = (o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL) & ~0xFu) | eq_tps;
        (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);
        uint8_t dpcd_eq = (uint8_t)(0x20u | eq_tps);
        (void)o1dp_dpcd_write(ops, O1DP_DPCD_TRAINING_PATTERN, &dpcd_eq, 1u);

        int eq_ok = 0;
        for (uint32_t iter = 0; iter < 5u; ++iter) {
            uint8_t lane_set[4];
            for (uint8_t i = 0; i < lanes; ++i) {
                o1dp_msgbus_set_lane_eq(ops, i, st->orientation, st->vswing[i], st->preemp[i]);
                lane_set[i] = (uint8_t)((st->vswing[i] & 3u) | ((st->vswing[i] >= 3u) ? 0x04u : 0u) |
                                        ((st->preemp[i] & 3u) << 3) | ((st->preemp[i] >= 3u) ? 0x20u : 0u));
            }
            (void)o1dp_dpcd_write(ops, O1DP_DPCD_TRAINING_LANE0_SET, lane_set, lanes);
            ops->delay_us(ops->ctx, 400u);

            uint8_t link_st[6] = { 0 };
            rc = o1dp_dpcd_read(ops, O1DP_DPCD_LANE0_1_STATUS, link_st, 6u);
            if (rc != O1DP_OK) return rc;
            if (o1dp_eq_done(link_st, lanes)) { eq_ok = 1; break; }

            for (uint8_t i = 0; i < lanes; ++i) {
                uint8_t adj = link_st[4u + (i >> 1)];
                uint8_t nib = (i & 1u) ? (uint8_t)(adj >> 4) : (uint8_t)(adj & 0x0Fu);
                st->vswing[i] = (uint8_t)(nib & 0x03u);
                st->preemp[i] = (uint8_t)((nib >> 2) & 0x03u);
            }
        }

        /* Return to normal video transmission (pattern 0) */
        phy = o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL) & ~0xFu;
        (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_PHYIF_CTRL, phy);
        (void)o1dp_dpcd_write(ops, O1DP_DPCD_TRAINING_PATTERN, &zero, 1u);
        if (eq_ok) {
            st->trained_rate  = rate;
            st->trained_lanes = lanes;
            return O1DP_OK;
        }
        last_err = O1DP_ERR_LT_EQ_FAIL;
    }
    return last_err;
}

static inline O1DpStatus o1dp_configure_video_stream(
    const O1DpOps *ops, const O1DpState *st, const O1DpVideoTiming *t, int use_sctrl_vg)
{
    if (!ops || !st || !t || t->hactive == 0u || t->vactive == 0u || st->trained_lanes == 0u) {
        return O1DP_ERR_INVALID_ARG;
    }
    /* Select IPI source: 0 = DPU DP TMG, 1 = SCTRL built-in Video Generator self-test */
    uint32_t isrc = o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_IPI_SRC);
    if (use_sctrl_vg) isrc |= (1u << 1);
    else              isrc &= ~(1u << 1);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_IPI_SRC, isrc);

    /* Quad-pixel mode (2 << 21), RGB 8bpc (mapping=0) or 10bpc (mapping=1), IPI_EN + VIDEO_EN */
    uint32_t mapping = (t->bpc >= 10u) ? 1u : 0u;
    uint32_t vsample = (2u << 21) | (mapping << 16) | (1u << 15) | (1u << 5);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VSAMPLE_CTRL, vsample);

    uint32_t vcfg0 = ((t->hsync_pos ? 1u : 0u) << 0) | ((t->vsync_pos ? 1u : 0u) << 1);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_CONFIG0, vcfg0);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_CONFIG1, (t->hactive << 16) | (t->hblank << 2));
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_CONFIG2, (t->vblank << 16) | t->vactive);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_CONFIG3, (t->hsync << 16) | t->hfp);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_CONFIG4, (t->vsync << 16) | t->vfp);

    /* Compute Transfer Unit (TU) size for 64-symbol TU: tu = ceil(64 * pclk * bpp / (link_kbps * lanes)) */
    uint64_t link_sym_khz = (st->trained_rate == O1DP_RATE_HBR2) ? 540000ULL :
                            (st->trained_rate == O1DP_RATE_HBR)  ? 270000ULL : 162000ULL;
    uint64_t bpp_bytes = (t->bpc >= 10u) ? 30ULL : 24ULL; /* bits per pixel */
    uint64_t num = 64ULL * (uint64_t)t->pclk_khz * bpp_bytes;
    uint64_t den = 8ULL * link_sym_khz * (uint64_t)st->trained_lanes;
    uint32_t tu = (den > 0ULL) ? (uint32_t)((num + den - 1ULL) / den) : 32u;
    if (tu < 4u) tu = 4u;
    if (tu > 64u) tu = 64u;
    uint32_t init_thresh = (tu < 60u) ? (tu / 2u + 8u) : 60u;
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_CONFIG5, (init_thresh << 7) | (tu & 0x7Fu));

    uint32_t hstart = t->hblank - t->hfp;
    uint32_t vstart = t->vblank - t->vfp;
    uint32_t misc0  = ((t->bpc >= 10u) ? (2u << 5) : (1u << 5)) | 0x01u; /* Sync clock | RGB | 8/10 bpc */
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_MSA1, (vstart << 16) | hstart);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_MSA2, misc0 << 24);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VIDEO_MSA3, 0u);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_HBLANK_INTERVAL, (t->hblank * 2u) & 0xFFFFu);
    return O1DP_OK;
}

/* =========================================================================
 * 6. HL5281 / FSA4480 SBU/AUX Switch (I2C13 @ 0x42 + PAD_GPIO_111)
 *    Verified verbatim from jinghu fsa4480-i2c.ko
 * ========================================================================= */

static inline O1DpStatus o1dp_hl5281_bbm_set(const O1DpOps *ops, uint8_t reg05, uint8_t reg04) {
    uint8_t cur05 = 0, cur04 = 0;
    if (ops->i2c_rd8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x05u, &cur05) != 0 ||
        ops->i2c_rd8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x04u, &cur04) != 0) {
        return O1DP_ERR_I2C;
    }
    if (cur05 == reg05 && cur04 == reg04) return O1DP_OK;
    if (ops->i2c_wr8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x04u, 0x80u) != 0 ||
        ops->i2c_wr8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x05u, reg05) != 0) {
        return O1DP_ERR_I2C;
    }
    ops->delay_us(ops->ctx, 55u);
    if (ops->i2c_wr8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x04u, reg04) != 0) {
        return O1DP_ERR_I2C;
    }
    return O1DP_OK;
}

static inline O1DpStatus o1dp_hl5281_enable_dp(const O1DpOps *ops, O1DpState *st, uint8_t orientation) {
    if (!ops || !st || !ops->i2c_rd8 || !ops->i2c_wr8 || !ops->gpio_set || !ops->delay_us) {
        return O1DP_ERR_INVALID_ARG;
    }
    uint8_t dev_id = 0;
    if (ops->i2c_rd8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x00u, &dev_id) != 0) return O1DP_ERR_I2C;
    st->hl5281_dev_id = dev_id;

    /* Clear delays 0x08..0x10 and apply fsa4480_update_reg_defaults */
    for (uint8_t r = 0x08u; r <= 0x10u; ++r) {
        if (ops->i2c_wr8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, r, 0x00u) != 0) return O1DP_ERR_I2C;
    }
    if (ops->i2c_wr8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x12u, 0x48u) != 0 ||
        ops->i2c_wr8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x1Fu, 0x07u) != 0) {
        return O1DP_ERR_I2C;
    }

    /* CRITICAL: drive PAD_GPIO_111 HIGH to disconnect board UART from SBU1/SBU2 */
    if (ops->gpio_set(ops->ctx, O1DP_GPIO_HL5281_UART, 1) != 0) return O1DP_ERR_I2C;

    /* BBM route SBU1/SBU2 -> AUX_P/AUX_N (0x18=CC1 normal, 0x78=CC2 flipped, 0xF8=DP+USB+SBU) */
    uint8_t r05 = orientation ? 0x78u : 0x18u;
    O1DpStatus rc = o1dp_hl5281_bbm_set(ops, r05, 0xF8u);
    if (rc != O1DP_OK) return rc;

    /* Validate SWITCH_STATUS1 (0x07): expect 0x1C (CC1) or 0x23 (CC2) */
    uint8_t sw1 = 0;
    if (ops->i2c_rd8(ops->ctx, 13u, O1DP_I2C_ADDR_HL5281, 0x07u, &sw1) != 0) return O1DP_ERR_I2C;
    st->hl5281_sw_status = sw1;
    if (sw1 != 0x1Cu && sw1 != 0x23u) return O1DP_ERR_HL5281_VERIFY;
    return O1DP_OK;
}

static inline O1DpStatus o1dp_hl5281_restore(const O1DpOps *ops) {
    if (!ops || !ops->i2c_rd8 || !ops->i2c_wr8 || !ops->gpio_set || !ops->delay_us) {
        return O1DP_ERR_INVALID_ARG;
    }
    (void)ops->gpio_set(ops->ctx, O1DP_GPIO_HL5281_UART, 0);
    return o1dp_hl5281_bbm_set(ops, 0x18u, 0x98u);
}

/* =========================================================================
 * 7. Quad-Pixel clk_dp_pll (xsp1 FF-A 0xC3002802 + NS Vote 0x400) & IPI Clock
 *    Verified verbatim from xr-clk.ko + xring_drm.ko
 * ========================================================================= */

static inline void o1dp_calc_ipi_clock(uint32_t pclk_khz, uint32_t *pll_hz_out, uint32_t *div_out) {
    uint64_t ipi_hz = ((uint64_t)pclk_khz * 1000ULL) / 4ULL; /* Quad-pixel mode */
    uint32_t div = 1u;
    if (ipi_hz > 0ULL && ipi_hz < 24000000ULL) {
        div = (uint32_t)((24000000ULL + ipi_hz - 1ULL) / ipi_hz);
        if (div < 1u) div = 1u;
        if (div > 64u) div = 64u;
    }
    uint64_t pll_hz = ipi_hz * (uint64_t)div;
    if (pll_hz < 24000000ULL)  pll_hz = 24000000ULL;
    if (pll_hz > 576000000ULL) pll_hz = 576000000ULL;
    if (pll_hz_out) *pll_hz_out = (uint32_t)pll_hz;
    if (div_out)    *div_out    = div;
}

static inline O1DpStatus o1dp_hss1_set_pixel_clock(const O1DpOps *ops, O1DpState *st, uint32_t pclk_khz) {
    uint32_t pll_hz = 0u, div = 1u;
    o1dp_calc_ipi_clock(pclk_khz, &pll_hz, &div);

    /* 1. Gate off IPI before changing PLL rate (dp_hw_hss1_ipi_clock_gate_off) */
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKGT0_W1C, O1DP_HSS1_DP_IPI_CLK_MASK);
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKDIV5, 0x10000000u);

    /* 2. Program DP_PLL rate via xsp1 FF-A (0xC3002802 d0=1, d1=1, d2=2, d3=pll_hz) */
    if (ops->ffa_set_dp_pll) {
        if (ops->ffa_set_dp_pll(ops->ctx, (uint64_t)pll_hz) != 0) return O1DP_ERR_SMC_FAIL;
    }
    st->dp_pll_rate_hz = pll_hz;

    /* 3. Vote enable DP_PLL (NS < 0x800: 0x400 = 0x00010001) and poll lock (0x200 bit 0) */
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_DP_PLL_VOTE_EN, 0x00010001u);
    ops->delay_us(ops->ctx, 10u);
    int locked = 0;
    for (uint32_t i = 0; i < 1000u; ++i) {
        if (o1dp_rd32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_PLL_LOCK_STATE) & O1DP_HSS1_DP_PLL_LOCK_BIT) {
            locked = 1;
            break;
        }
        ops->delay_us(ops->ctx, 1u);
    }
    st->dp_pll_locked = locked ? 1u : 0u;
    if (!locked) return O1DP_ERR_PLL_TIMEOUT;

    /* 4. Gate on IPI & apply divider ratio (dp_hw_hss1_ipi_clock_gate_on + set_div_ratio) */
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKDIV5, 0x10001000u);
    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKGT0_W1S, O1DP_HSS1_DP_IPI_CLK_MASK);
    int div_done = 0;
    for (uint32_t i = 0; i < 100u; ++i) {
        if (o1dp_rd32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_PERISTAT0) & O1DP_HSS1_IPI_DIV_DONE_BIT) {
            div_done = 1;
            break;
        }
        ops->delay_us(ops->ctx, 1u);
    }
    if (!div_done) return O1DP_ERR_PLL_TIMEOUT;

    (void)o1dp_wr32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_CLKDIV5, 0x003F0000u | ((div - 1u) & 0x3Fu));
    for (uint32_t i = 0; i < 100u; ++i) {
        if (o1dp_rd32(ops, O1DP_BLK_HSS1_CRG, O1DP_HSS1_PERISTAT0) & O1DP_HSS1_IPI_DIV_DONE_BIT) {
            return O1DP_OK;
        }
        ops->delay_us(ops->ctx, 1u);
    }
    return O1DP_ERR_PLL_TIMEOUT;
}

/* =========================================================================
 * 8. DP_SCTRL Built-In Video Generator (0xE1940000) & Standard Timings
 *    Verified verbatim from xring_drm.ko (_dp_hw_sctrl_enable_self_test)
 * ========================================================================= */

static inline O1DpVideoTiming o1dp_timing_1080p60(void) {
    O1DpVideoTiming t = {
        1920u, 280u, 88u, 44u,
        1080u,  45u,  4u,  5u,
        148500u, 1u, 1u, 8u, 0u
    };
    return t;
}

static inline O1DpVideoTiming o1dp_timing_4k60(void) {
    O1DpVideoTiming t = {
        3840u, 560u, 176u, 88u,
        2160u,  90u,   8u, 10u,
        594000u, 1u, 1u, 8u, 0u
    };
    return t;
}

/* pattern: 0=Colorbar, 1=Solid Red, 2=Solid Green, 3=Solid Blue; bpc: 8 or 10 */
static inline O1DpStatus o1dp_sctrl_vg_enable(
    const O1DpOps *ops, const O1DpState *st, const O1DpVideoTiming *t, uint32_t pattern, uint32_t bpc)
{
    if (!ops || !st || !t || t->hblank < (t->hfp + t->hsync) || t->vblank < (t->vfp + t->vsync)) {
        return O1DP_ERR_INVALID_ARG;
    }
    /* Mandatory DPTX prereq: HSYNC+VSYNC both HIGH for SCTRL VG */
    O1DpVideoTiming vt = *t;
    vt.hsync_pos = 1u;
    vt.vsync_pos = 1u;
    vt.bpc = (bpc >= 10u) ? 10u : 8u;
    O1DpStatus rc = o1dp_configure_video_stream(ops, st, &vt, 1);
    if (rc != O1DP_OK) return rc;

    uint32_t hbp = vt.hblank - vt.hfp - vt.hsync;
    uint32_t vbp = vt.vblank - vt.vfp - vt.vsync;
    uint32_t bpc_enc = (vt.bpc >= 10u) ? 2u : 1u; /* 1=8bpc, 2=10bpc */
    uint32_t vg_ctrl = (bpc_enc << 3) | ((pattern & 3u) << 1) | 1u; /* 8bpc colorbar = 0x09 */

    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_RST_DEASSERT, 0x00000002u);
    ops->delay_us(ops->ctx, 20u);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_CLK_EN, 0x00000002u);
    uint32_t isrc = o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_IPI_SRC);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_IPI_SRC, isrc | 0x02u);

    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_HSW_HBP,  (vt.hsync << 16)   | (hbp & 0xFFFFu));
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_HACT_HFP, (vt.hactive << 16) | (vt.hfp & 0xFFFFu));
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_VSW_VBP,  (vt.vsync << 16)   | (vbp & 0xFFFFu));
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_VACT_VFP, (vt.vactive << 16) | (vt.vfp & 0xFFFFu));

    uint32_t old_vg = o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_CTRL);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_CTRL, (old_vg & ~0x1Fu) | vg_ctrl);

    /* Ensure DPTX VSAMPLE_CTRL bit 5 (VIDEO_EN) is asserted */
    uint32_t vs = o1dp_rd32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VSAMPLE_CTRL);
    (void)o1dp_wr32(ops, O1DP_BLK_DPTX, O1DP_DPTX_VSAMPLE_CTRL, vs | (1u << 5));
    return O1DP_OK;
}

static inline void o1dp_sctrl_vg_disable(const O1DpOps *ops) {
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_VG_CLK_DIS, 0x00000002u);
    uint32_t isrc = o1dp_rd32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_IPI_SRC);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_IPI_SRC, isrc & ~0x02u);
    (void)o1dp_wr32(ops, O1DP_BLK_DP_SCTRL, O1DP_SCTRL_RST_ASSERT, 0x00000002u);
}

/* =========================================================================
 * 9. EDID 1.4 Summary Parser (Manufacturer PNP ID, Monitor Name, DTD1)
 * ========================================================================= */

static inline int o1dp_parse_edid_summary(
    const uint8_t edid[128], char mfr_out[4], char name_out[16],
    uint32_t *pref_w, uint32_t *pref_h, uint32_t *pref_pclk_khz)
{
    if (!edid) return 0;
    if (edid[0] != 0x00u || edid[1] != 0xFFu || edid[6] != 0xFFu || edid[7] != 0x00u) return 0;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 128u; ++i) sum += edid[i];
    if ((sum & 0xFFu) != 0u) return 0;

    if (mfr_out) {
        uint16_t raw = (uint16_t)(((uint16_t)edid[8] << 8) | edid[9]);
        mfr_out[0] = (char)('@' + ((raw >> 10) & 0x1Fu));
        mfr_out[1] = (char)('@' + ((raw >> 5) & 0x1Fu));
        mfr_out[2] = (char)('@' + (raw & 0x1Fu));
        mfr_out[3] = '\0';
    }
    if (name_out) {
        for (uint32_t i = 0; i < 16u; ++i) name_out[i] = '\0';
        for (uint32_t d = 0; d < 4u; ++d) {
            const uint8_t *desc = edid + 54u + d * 18u;
            if (desc[0] == 0u && desc[1] == 0u && desc[2] == 0u && desc[3] == 0xFCu) {
                uint32_t n = 0;
                for (uint32_t k = 0; k < 13u; ++k) {
                    uint8_t ch = desc[5u + k];
                    if (ch == 0x0Au || ch == 0x00u) break;
                    name_out[n++] = (ch >= 0x20u && ch <= 0x7Eu) ? (char)ch : ' ';
                }
                while (n > 0u && name_out[n - 1u] == ' ') name_out[--n] = '\0';
                name_out[n] = '\0';
                break;
            }
        }
    }
    /* Preferred timing from DTD1 @ offset 54 */
    uint32_t pclk10k = (uint32_t)edid[54] | ((uint32_t)edid[55] << 8);
    if (pclk10k != 0u) {
        uint32_t w = (uint32_t)edid[56] | (((uint32_t)(edid[58] >> 4)) << 8);
        uint32_t h = (uint32_t)edid[59] | (((uint32_t)(edid[61] >> 4)) << 8);
        if (pref_w)        *pref_w        = w;
        if (pref_h)        *pref_h        = h;
        if (pref_pclk_khz) *pref_pclk_khz = pclk10k * 10u;
    }
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* O1DP_CORE_H */
