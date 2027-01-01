/*
 * o1batt_core.h - Freestanding, integer-only, host-testable core engine for
 *                 XRING O1 Battery Fuel Gauge (bq27z561), Sub-PMIC Charger
 *                 (SC6601A @ 0x61), USB-C PD DRP Pass-Through (SC6601A_PD @ 0x62),
 *                 DW APB I2C polling master, PRJ-060 TrustZone fence, and
 *                 Windows 11 ARM64 battc.sys native battery class ABI.
 *
 * Strictly zero floating-point / SIMD types or operations.
 */
#ifndef O1BATT_CORE_H
#define O1BATT_CORE_H

#include <stdint.h>
#include <stddef.h>
#include "o1batt_ioctl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. PRJ-060 TrustZone Security Fences & Verified XRING O1 Physical Map
 * ========================================================================= */

#define O1BATT_PRJ060_SAFE_LIMIT    0x0800U  /* NS-EL1 strictly < +0x800 on CRG/IOM/IOC */
#define O1BATT_SPMI_SAFE_LIMIT      0x2000U  /* NS-EL1 SPMI PMIC register window < 0x2000 */

#define O1_PERI_CRG_PA              0xEC001000ULL
#define O1_PERI_IOM_PA              0xEC130000ULL
#define O1_PERIR_IOC_PA             0xEC139000ULL
#define O1_I2C6_PA                  0xEC106000ULL
#define O1_I2C9_PA                  0xEC109000ULL
#define O1_I2C20_PA                 0xEC10E000ULL
#define O1_GPIO3_PA                 0xEC128000ULL
#define O1_GPIO4_PA                 0xEC128080ULL
#define O1_GPIO6_PA                 0xEC128180ULL
#define O1_GPIO7_PA                 0xEC128200ULL
#define O1_SPMI_PA                  0xE0001000ULL

/* PERI_CRG non-secure (< 0x800) I2C clock/reset register offsets */
#define O1_CRG_CLKGT1_W1S           0x010U
#define O1_CRG_CLKGT1_W1C           0x014U
#define O1_CRG_CLKGT1_RO            0x018U
#define O1_CRG_CLKGT2_W1S           0x020U
#define O1_CRG_CLKGT2_W1C           0x024U
#define O1_CRG_CLKGT2_RO            0x028U
#define O1_CRG_RST1_W1S             0x110U
#define O1_CRG_RST1_W1C             0x114U
#define O1_CRG_RST1_RO              0x118U
#define O1_CRG_RST2_W1S             0x120U
#define O1_CRG_RST2_W1C             0x124U
#define O1_CRG_RST2_RO              0x128U

/* Verified PERI_CRG bit indices (NOTE: I2C20 is bit 14, NOT bit 20!) */
#define O1_CRG_BIT_I2C6             6U
#define O1_CRG_BIT_I2C9             9U
#define O1_CRG_BIT_I2C20            14U

/* Verified NS (< 0x800) Pinmux offsets (I2C20 pinmux is in TZ >=0x800: NEVER touch!) */
#define O1_PERI_IOM_I2C6_SCL        148U     /* 0x094, func = 1 */
#define O1_PERI_IOM_I2C6_SDA        152U     /* 0x098, func = 1 */
#define O1_PERIR_IOC_I2C6_SCL       40U      /* 0x028, val  = 0x10 */
#define O1_PERIR_IOC_I2C6_SDA       44U      /* 0x02C, val  = 0x10 */
#define O1_PERI_IOM_I2C9_SCL        0x190U   /* GPIO_205, func = 1 */
#define O1_PERI_IOM_I2C9_SDA        0x194U   /* GPIO_206, func = 1 */
#define O1_PERI_IOM_GPIO107         0x0BCU   /* PAD_GPIO_107 (SC8585 Master NLPM), func = 0 */
#define O1_PERI_IOM_GPIO119         0x0E4U   /* PAD_GPIO_119 (SC8585 Slave NLPM),  func = 0 */

/* DW APB GPIO register offsets (within 0x80 window) */
#define O1_GPIO_DDR                 0x04U
#define O1_GPIO_DR0                 0x08U    /* bits 0..15, upper 16b = write mask */
#define O1_GPIO_DR1                 0x0CU    /* bits 16..31, upper 16b = write mask */
#define O1_GPIO_EXT                 0x50U    /* live external pin levels */
#define O1_GPIO_VER                 0x6CU

/* OTG 5V Boost & SC8585 NLPM GPIO bit assignments (verified from live_fdt.dts & O1AcpiDxe.c) */
#define O1_GPIO3_BIT_SC8585_NLPM    26U      /* PAD_GPIO_107 (dw_gpio3 DR1 sub 10) - violin SC8585 Master NLPM */
#define O1_GPIO4_BIT_SC8585_SL_NLPM 6U       /* PAD_GPIO_119 (dw_gpio4 DR0 sub 6)  - violin SC8585 Slave NLPM  */
#define O1_GPIO6_BIT_OTG_BOOST_EN   27U      /* PAD_GPIO_210 (DR1 sub 11) - all boards */
#define O1_GPIO6_BIT_VBUSP          29U      /* PAD_GPIO_212 (DR1 sub 13) - all boards */
#define O1_GPIO7_BIT_OTG_EN_JINGHU  14U      /* PAD_GPIO_229 (DR0 sub 14) - jinghu & violin */
#define O1_GPIO7_BIT_OTG_EN_DIJUN   15U      /* PAD_GPIO_230 (DR0 sub 15) - dijun ONLY!  */

/* SPMI Ch1 registers (verified from o1wifi.c; always guarded by \BaseNamedObjects\O1SpmiFfaSync) */
#define O1_SPMI_CH1_DATA            0x01A0U  /* RDATA0 / WDATA0 */
#define O1_SPMI_CH1_CMD             0x01B0U  /* CMD write / bit29=DONE, bit30=ERR */
#define O1_SPMI_PMIC_USID           0x0FU
#define O1_PMIC_PCTRL_STATUS3       0x0E04U  /* bit 6 = CHG_DET (Active-High) */
#define O1_PMIC_CHG_DET_BIT         (1U << 6)

static inline int o1batt_prj060_offset_allowed(uint32_t offset) {
    return (offset < O1BATT_PRJ060_SAFE_LIMIT) && ((offset & 3U) == 0U);
}

static inline int o1batt_spmi_addr_allowed(uint16_t addr) {
    return (addr < O1BATT_SPMI_SAFE_LIMIT);
}

/* =========================================================================
 * 2. Hard Safety Ceilings & Guardrail Constants (Audit-Enforced)
 * ========================================================================= */

#define O1BATT_SAFE_ICL_MIN_MA          100U
#define O1BATT_MAX_SAFE_ICL_MA          3000U  /* Hard ceiling: SC6601A DT iindpm max = 3000 mA */
#define O1BATT_MAX_SAFE_ICHG_MA         3000U  /* Hard ceiling: conservative buck ICHG cap */
#define O1BATT_MAX_SAFE_PDO_MV          5500U  /* Default ceiling when 14V OVP interlock NOT verified */
#define O1BATT_MAX_SAFE_PDO_9V_MV       9500U  /* Hard 9V Buck ceiling ONLY when BOTH SC6601A & SC8585 14V OVP verified! */
#define O1BATT_MAX_SAFE_OTG_MA_JINGHU   1000U  /* jinghu DT source-pdo = 5V/1.0A (0x19064) */
#define O1BATT_MAX_SAFE_OTG_MA_DIJUN    1200U  /* dijun  DT source-pdo = 5V/1.2A (0x19078) */
#define O1BATT_OTG_VBUS_GUARD_MV        1500U  /* Never enable OTG boost if VBUS >= 1500 mV */
#define O1BATT_OTG_MIN_SOC_PCT          10U    /* Refuse OTG 5V source if battery <= 10% */

/* JEITA temperature thresholds in 0.1 Kelvin (2731 = 0.0 C, 3181 = 45.0 C) */
#define O1BATT_JEITA_COLD_STOP_DK       2731U  /* <  0.0 C -> stop charging */
#define O1BATT_JEITA_COOL_MAX_DK        2831U  /* < 10.0 C -> cool derate (1000 mA) */
#define O1BATT_JEITA_NORMAL_MAX_DK      3181U  /* <=45.0 C -> normal (3000 mA) */
#define O1BATT_JEITA_WARM_MAX_DK        3251U  /* <=52.0 C -> warm derate (1500 mA) */
                                               /* > 52.0 C -> emergency hot stop */
#define O1BATT_JEITA_COOL_ICHG_LIMIT    1000U
#define O1BATT_JEITA_COOL_ICL_LIMIT     1500U
#define O1BATT_JEITA_WARM_ICHG_LIMIT    1500U
#define O1BATT_JEITA_WARM_ICL_LIMIT     1500U
#define O1BATT_JEITA_STOP_ICL_LIMIT     500U   /* System-power-only input limit during stop */

#define O1BATT_DIE_TEMP_WARM_C          95     /* SC6601A die >= 95 C -> derate to 1000 mA */
#define O1BATT_DIE_TEMP_HOT_STOP_C      110    /* SC6601A die >= 110 C -> stop charging */

/* =========================================================================
 * 3. DW APB I2C Controller Register Definitions & Polling Engine
 * ========================================================================= */

#define DW_I2C_CON                  0x00U
#define DW_I2C_TAR                  0x04U
#define DW_I2C_DATA_CMD             0x10U
#define DW_I2C_FS_SCL_HCNT          0x1CU
#define DW_I2C_FS_SCL_LCNT          0x20U
#define DW_I2C_INTR_MASK            0x30U
#define DW_I2C_RAW_INTR_STAT        0x34U
#define DW_I2C_CLR_INTR             0x40U
#define DW_I2C_CLR_TX_ABRT          0x54U
#define DW_I2C_ENABLE               0x6CU
#define DW_I2C_STATUS               0x70U
#define DW_I2C_RXFLR                0x78U
#define DW_I2C_TX_ABRT_SOURCE       0x80U
#define DW_I2C_ENABLE_STATUS        0x9CU
#define DW_I2C_COMP_TYPE            0xFCU

#define DW_I2C_COMP_TYPE_VAL        0x44570140U
#define DW_I2C_CON_MASTER_FAST      0x65U      /* MASTER | FAST(2<<1) | RESTART_EN | SLAVE_DIS */
#define DW_I2C_FS_HCNT_DEFAULT      0x58U
#define DW_I2C_FS_LCNT_DEFAULT      0xA4U

#define DW_I2C_CMD_READ             0x100U
#define DW_I2C_CMD_STOP             0x200U
#define DW_I2C_CMD_RESTART          0x400U

#define DW_I2C_STAT_TFNF            (1U << 1)
#define DW_I2C_STAT_TFE             (1U << 2)
#define DW_I2C_STAT_RFNE            (1U << 3)
#define DW_I2C_STAT_MST_ACTIVITY    (1U << 5)

#define DW_I2C_INTR_TX_ABRT         (1U << 6)
#define DW_I2C_INTR_STOP_DET        (1U << 9)

#define O1BATT_I2C_OK               0
#define O1BATT_I2C_ERR_PARAM       -1
#define O1BATT_I2C_ERR_PRJ060      -2
#define O1BATT_I2C_ERR_TIMEOUT     -3
#define O1BATT_I2C_ERR_ABRT        -4
#define O1BATT_I2C_ERR_BUSY        -5
#define O1BATT_I2C_ERR_NOT_READY   -6
#define O1BATT_I2C_ERR_GUARD       -7

/* Abstract MMIO callback table (real kernel MmMapIoSpace or host unit test mock) */
typedef struct _O1BATT_MMIO_OPS {
    uint32_t (*rd32)(void *ctx, uint32_t offset);
    void     (*wr32)(void *ctx, uint32_t offset, uint32_t val);
    void     (*delay_us)(void *ctx, uint32_t us);
} O1BATT_MMIO_OPS;

typedef struct _O1BATT_I2C_BUS {
    const O1BATT_MMIO_OPS *ops;
    void                  *i2c_ctx;
    const O1BATT_MMIO_OPS *crg_ops;     /* Optional PERI_CRG for clock/reset recovery */
    void                  *crg_ctx;
    uint32_t               crg_bit;     /* 6, 9, or 14 */
    uint32_t               poll_limit;  /* Default 4000 iterations (~20 ms) */
    uint32_t               last_abrt;
    uint32_t               error_count;
    uint32_t               recovery_count;
    uint32_t               prj060_blocked;
} O1BATT_I2C_BUS;

static inline int o1batt_crg_rd32_safe(O1BATT_I2C_BUS *bus, uint32_t off, uint32_t *out) {
    if (!bus || !bus->crg_ops || !bus->crg_ops->rd32 || !out) return O1BATT_I2C_ERR_PARAM;
    if (!o1batt_prj060_offset_allowed(off)) {
        bus->prj060_blocked++;
        return O1BATT_I2C_ERR_PRJ060;
    }
    *out = bus->crg_ops->rd32(bus->crg_ctx, off);
    return O1BATT_I2C_OK;
}

static inline int o1batt_crg_wr32_safe(O1BATT_I2C_BUS *bus, uint32_t off, uint32_t val) {
    if (!bus || !bus->crg_ops || !bus->crg_ops->wr32) return O1BATT_I2C_ERR_PARAM;
    if (!o1batt_prj060_offset_allowed(off)) {
        bus->prj060_blocked++;
        return O1BATT_I2C_ERR_PRJ060;
    }
    bus->crg_ops->wr32(bus->crg_ctx, off, val);
    return O1BATT_I2C_OK;
}

/* Ensure PERI_CRG clocks & reset deassertion for an I2C bus (strictly < 0x800) */
static inline int o1batt_i2c_ensure_clocks(O1BATT_I2C_BUS *bus) {
    uint32_t mask, c1 = 0, c2 = 0, r1 = 0, r2 = 0;
    if (!bus || !bus->crg_ops) return O1BATT_I2C_OK;
    if (bus->crg_bit >= 32U) return O1BATT_I2C_ERR_PARAM;
    mask = (1U << bus->crg_bit);

    if (o1batt_crg_rd32_safe(bus, O1_CRG_CLKGT1_RO, &c1) != 0 ||
        o1batt_crg_rd32_safe(bus, O1_CRG_CLKGT2_RO, &c2) != 0 ||
        o1batt_crg_rd32_safe(bus, O1_CRG_RST1_RO,   &r1) != 0 ||
        o1batt_crg_rd32_safe(bus, O1_CRG_RST2_RO,   &r2) != 0) {
        return O1BATT_I2C_ERR_PRJ060;
    }

    if ((c1 & c2 & r1 & r2 & mask) != 0U) return O1BATT_I2C_OK;

    (void)o1batt_crg_wr32_safe(bus, O1_CRG_CLKGT1_W1S, mask);
    (void)o1batt_crg_wr32_safe(bus, O1_CRG_CLKGT2_W1S, mask);
    (void)o1batt_crg_wr32_safe(bus, O1_CRG_RST1_W1S,   mask);
    (void)o1batt_crg_wr32_safe(bus, O1_CRG_RST2_W1S,   mask);
    if (bus->ops && bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 200U);

    (void)o1batt_crg_rd32_safe(bus, O1_CRG_CLKGT1_RO, &c1);
    (void)o1batt_crg_rd32_safe(bus, O1_CRG_CLKGT2_RO, &c2);
    (void)o1batt_crg_rd32_safe(bus, O1_CRG_RST1_RO,   &r1);
    (void)o1batt_crg_rd32_safe(bus, O1_CRG_RST2_RO,   &r2);
    return ((c1 & c2 & r1 & r2 & mask) != 0U) ? O1BATT_I2C_OK : O1BATT_I2C_ERR_NOT_READY;
}

static inline int o1batt_i2c_disable(O1BATT_I2C_BUS *bus) {
    uint32_t i;
    bus->ops->wr32(bus->i2c_ctx, DW_I2C_ENABLE, 0U);
    for (i = 0U; i < 200U; i++) {
        if ((bus->ops->rd32(bus->i2c_ctx, DW_I2C_ENABLE_STATUS) & 1U) == 0U) {
            return O1BATT_I2C_OK;
        }
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 10U);
    }
    return O1BATT_I2C_ERR_TIMEOUT;
}

/* Pulse controller reset via PERI_CRG when DW APB I2C wedges or times out */
static inline int o1batt_i2c_recover(O1BATT_I2C_BUS *bus) {
    uint32_t mask;
    if (!bus || !bus->ops) return O1BATT_I2C_ERR_PARAM;
    bus->recovery_count++;

    /* First try soft abort + disable */
    bus->ops->wr32(bus->i2c_ctx, DW_I2C_ENABLE, 2U); /* ABORT bit */
    if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 50U);
    (void)o1batt_i2c_disable(bus);
    (void)bus->ops->rd32(bus->i2c_ctx, DW_I2C_CLR_TX_ABRT);
    (void)bus->ops->rd32(bus->i2c_ctx, DW_I2C_CLR_INTR);

    /* If PERI_CRG available and controller still wedged/active, pulse RST1/RST2 */
    if (bus->crg_ops && bus->crg_bit < 32U) {
        mask = (1U << bus->crg_bit);
        (void)o1batt_crg_wr32_safe(bus, O1_CRG_RST1_W1C, mask);
        (void)o1batt_crg_wr32_safe(bus, O1_CRG_RST2_W1C, mask);
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 50U);
        (void)o1batt_crg_wr32_safe(bus, O1_CRG_CLKGT1_W1S, mask);
        (void)o1batt_crg_wr32_safe(bus, O1_CRG_CLKGT2_W1S, mask);
        (void)o1batt_crg_wr32_safe(bus, O1_CRG_RST1_W1S,   mask);
        (void)o1batt_crg_wr32_safe(bus, O1_CRG_RST2_W1S,   mask);
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 200U);
    }
    return o1batt_i2c_disable(bus);
}

static inline int o1batt_i2c_prepare(O1BATT_I2C_BUS *bus, uint8_t slave7) {
    uint32_t hcnt, lcnt, i;
    for (i = 0U; i < 400U; i++) {
        if ((bus->ops->rd32(bus->i2c_ctx, DW_I2C_STATUS) & 0x21U) == 0U) break;
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 10U);
    }
    if (o1batt_i2c_disable(bus) != O1BATT_I2C_OK) {
        if (o1batt_i2c_recover(bus) != O1BATT_I2C_OK) {
            bus->error_count++;
            return O1BATT_I2C_ERR_BUSY;
        }
    }

    hcnt = bus->ops->rd32(bus->i2c_ctx, DW_I2C_FS_SCL_HCNT);
    lcnt = bus->ops->rd32(bus->i2c_ctx, DW_I2C_FS_SCL_LCNT);
    if (hcnt < 6U || lcnt < 8U) {
        bus->ops->wr32(bus->i2c_ctx, DW_I2C_FS_SCL_HCNT, DW_I2C_FS_HCNT_DEFAULT);
        bus->ops->wr32(bus->i2c_ctx, DW_I2C_FS_SCL_LCNT, DW_I2C_FS_LCNT_DEFAULT);
    }

    bus->ops->wr32(bus->i2c_ctx, DW_I2C_CON, DW_I2C_CON_MASTER_FAST);
    bus->ops->wr32(bus->i2c_ctx, DW_I2C_INTR_MASK, 0U);
    bus->ops->wr32(bus->i2c_ctx, DW_I2C_TAR, (uint32_t)(slave7 & 0x7FU));
    (void)bus->ops->rd32(bus->i2c_ctx, DW_I2C_CLR_INTR);
    bus->ops->wr32(bus->i2c_ctx, DW_I2C_ENABLE, 1U);
    for (i = 0U; i < 400U; i++) {
        if ((bus->ops->rd32(bus->i2c_ctx, DW_I2C_ENABLE_STATUS) & 1U) != 0U) break;
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 10U);
    }
    return O1BATT_I2C_OK;
}

static inline int o1batt_i2c_check_abort(O1BATT_I2C_BUS *bus) {
    uint32_t raw = bus->ops->rd32(bus->i2c_ctx, DW_I2C_RAW_INTR_STAT);
    if ((raw & DW_I2C_INTR_TX_ABRT) != 0U) {
        bus->last_abrt = bus->ops->rd32(bus->i2c_ctx, DW_I2C_TX_ABRT_SOURCE);
        (void)bus->ops->rd32(bus->i2c_ctx, DW_I2C_CLR_TX_ABRT);
        bus->error_count++;
        (void)o1batt_i2c_disable(bus);
        return O1BATT_I2C_ERR_ABRT;
    }
    return O1BATT_I2C_OK;
}

static inline int o1batt_i2c_read_block(
    O1BATT_I2C_BUS *bus, uint8_t slave7, uint8_t reg, uint8_t *buf, uint32_t len
) {
    uint32_t limit, issued = 0U, received = 0U, spins = 0U, st, cmd;
    int rc;

    if (!bus || !bus->ops || !buf || len == 0U || len > 64U) return O1BATT_I2C_ERR_PARAM;
    limit = bus->poll_limit ? bus->poll_limit : 4000U;

    rc = o1batt_i2c_prepare(bus, slave7);
    if (rc != O1BATT_I2C_OK) return rc;

    /* Phase 1: Write register index (NO STOP; O1 holds master until RESTART) */
    bus->ops->wr32(bus->i2c_ctx, DW_I2C_DATA_CMD, (uint32_t)reg);

    /* Phase 2: Issue READ commands with RESTART on byte 0 and STOP on last byte */
    while (received < len) {
        rc = o1batt_i2c_check_abort(bus);
        if (rc != O1BATT_I2C_OK) return rc;

        st = bus->ops->rd32(bus->i2c_ctx, DW_I2C_STATUS);

        if (issued < len && (issued - received) < 8U && (st & DW_I2C_STAT_TFNF) != 0U) {
            cmd = DW_I2C_CMD_READ;
            if (issued == 0U) cmd |= DW_I2C_CMD_RESTART;
            if (issued + 1U == len) cmd |= DW_I2C_CMD_STOP;
            bus->ops->wr32(bus->i2c_ctx, DW_I2C_DATA_CMD, cmd);
            issued++;
            spins = 0U;
        }

        st = bus->ops->rd32(bus->i2c_ctx, DW_I2C_STATUS);
        while (received < len && (st & DW_I2C_STAT_RFNE) != 0U) {
            buf[received++] = (uint8_t)(bus->ops->rd32(bus->i2c_ctx, DW_I2C_DATA_CMD) & 0xFFU);
            spins = 0U;
            st = bus->ops->rd32(bus->i2c_ctx, DW_I2C_STATUS);
        }

        if (++spins > limit) {
            bus->error_count++;
            (void)o1batt_i2c_recover(bus);
            return O1BATT_I2C_ERR_TIMEOUT;
        }
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 5U);
    }

    /* Phase 3: Wait for STOP_DET and idle master */
    for (spins = 0U; spins < limit; spins++) {
        uint32_t raw = bus->ops->rd32(bus->i2c_ctx, DW_I2C_RAW_INTR_STAT);
        st = bus->ops->rd32(bus->i2c_ctx, DW_I2C_STATUS);
        if ((raw & DW_I2C_INTR_TX_ABRT) != 0U) return o1batt_i2c_check_abort(bus);
        if ((raw & DW_I2C_INTR_STOP_DET) != 0U && (st & DW_I2C_STAT_MST_ACTIVITY) == 0U) {
            break;
        }
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 5U);
    }
    if (spins >= limit) {
        bus->error_count++;
        (void)o1batt_i2c_recover(bus);
        return O1BATT_I2C_ERR_TIMEOUT;
    }

    (void)bus->ops->rd32(bus->i2c_ctx, DW_I2C_CLR_INTR);
    (void)o1batt_i2c_disable(bus);
    return O1BATT_I2C_OK;
}

static inline int o1batt_i2c_write_block(
    O1BATT_I2C_BUS *bus, uint8_t slave7, uint8_t reg, const uint8_t *data, uint32_t len
) {
    uint32_t limit, i, spins, st, cmd;
    int rc;

    if (!bus || !bus->ops || (!data && len > 0U) || len > 64U) return O1BATT_I2C_ERR_PARAM;
    limit = bus->poll_limit ? bus->poll_limit : 4000U;

    rc = o1batt_i2c_prepare(bus, slave7);
    if (rc != O1BATT_I2C_OK) return rc;

    cmd = (uint32_t)reg;
    if (len == 0U) cmd |= DW_I2C_CMD_STOP;
    bus->ops->wr32(bus->i2c_ctx, DW_I2C_DATA_CMD, cmd);

    for (i = 0U; i < len; i++) {
        for (spins = 0U; spins < limit; spins++) {
            rc = o1batt_i2c_check_abort(bus);
            if (rc != O1BATT_I2C_OK) return rc;
            st = bus->ops->rd32(bus->i2c_ctx, DW_I2C_STATUS);
            if ((st & DW_I2C_STAT_TFNF) != 0U) break;
            if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 5U);
        }
        if (spins >= limit) {
            bus->error_count++;
            (void)o1batt_i2c_recover(bus);
            return O1BATT_I2C_ERR_TIMEOUT;
        }
        cmd = (uint32_t)data[i];
        if (i + 1U == len) cmd |= DW_I2C_CMD_STOP;
        bus->ops->wr32(bus->i2c_ctx, DW_I2C_DATA_CMD, cmd);
    }

    for (spins = 0U; spins < limit; spins++) {
        uint32_t raw = bus->ops->rd32(bus->i2c_ctx, DW_I2C_RAW_INTR_STAT);
        st = bus->ops->rd32(bus->i2c_ctx, DW_I2C_STATUS);
        if ((raw & DW_I2C_INTR_TX_ABRT) != 0U) return o1batt_i2c_check_abort(bus);
        if ((raw & DW_I2C_INTR_STOP_DET) != 0U &&
            (st & DW_I2C_STAT_TFE) != 0U &&
            (st & DW_I2C_STAT_MST_ACTIVITY) == 0U) {
            break;
        }
        if (bus->ops->delay_us) bus->ops->delay_us(bus->i2c_ctx, 5U);
    }
    if (spins >= limit) {
        bus->error_count++;
        (void)o1batt_i2c_recover(bus);
        return O1BATT_I2C_ERR_TIMEOUT;
    }

    (void)bus->ops->rd32(bus->i2c_ctx, DW_I2C_CLR_INTR);
    (void)o1batt_i2c_disable(bus);
    return O1BATT_I2C_OK;
}

static inline int o1batt_i2c_read_u8(O1BATT_I2C_BUS *bus, uint8_t slave7, uint8_t reg, uint8_t *out) {
    return o1batt_i2c_read_block(bus, slave7, reg, out, 1U);
}

static inline int o1batt_i2c_write_u8(O1BATT_I2C_BUS *bus, uint8_t slave7, uint8_t reg, uint8_t val) {
    return o1batt_i2c_write_block(bus, slave7, reg, &val, 1U);
}

static inline int o1batt_i2c_read_le16(O1BATT_I2C_BUS *bus, uint8_t slave7, uint8_t reg, uint16_t *out) {
    uint8_t b[2];
    int rc = o1batt_i2c_read_block(bus, slave7, reg, b, 2U);
    if (rc == O1BATT_I2C_OK) *out = (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
    return rc;
}

static inline int o1batt_i2c_read_be16(O1BATT_I2C_BUS *bus, uint8_t slave7, uint8_t reg, uint16_t *out) {
    uint8_t b[2];
    int rc = o1batt_i2c_read_block(bus, slave7, reg, b, 2U);
    if (rc == O1BATT_I2C_OK) {
        const volatile uint8_t *vp = b;
        uint32_t hi = (uint32_t)vp[0];
        uint32_t lo = (uint32_t)vp[1];
        *out = (uint16_t)((hi << 8) | lo);
    }
    return rc;
}

/* =========================================================================
 * 4. TI bq27z561 Fuel Gauge (1S / 2S / Dual-Parallel Combiner)
 * ========================================================================= */

#define BQ27Z561_ADDR               0x55U
#define BQ27Z561_REG_TEMP           0x06U  /* 0.1 K */
#define BQ27Z561_REG_VOLT           0x08U  /* mV */
#define BQ27Z561_REG_FLAGS          0x0AU  /* bit5=FC, bit6=DSG */
#define BQ27Z561_REG_CURR           0x0CU  /* int16 mA */
#define BQ27Z561_REG_RM             0x10U  /* mAh */
#define BQ27Z561_REG_FCC            0x12U  /* mAh */
#define BQ27Z561_REG_AI             0x14U  /* int16 mA */
#define BQ27Z561_REG_TTE            0x16U  /* min */
#define BQ27Z561_REG_TTF            0x18U  /* min */
#define BQ27Z561_REG_CC             0x2AU  /* cycle count */
#define BQ27Z561_REG_RSOC           0x2CU  /* % */
#define BQ27Z561_REG_SOH            0x2EU  /* % */
#define BQ27Z561_REG_DC             0x3CU  /* mAh */

#define BQ27Z561_FLAG_FC            (1U << 5)
#define BQ27Z561_FLAG_DSG           (1U << 6)

#define O1BATT_NOMINAL_1S_MV        3870U
#define O1BATT_NOMINAL_2S_MV        7740U
#define O1BATT_VOLT_MIN_1S_MV       2500U
#define O1BATT_VOLT_MAX_1S_MV       5200U
#define O1BATT_VOLT_MIN_2S_MV       5201U
#define O1BATT_VOLT_MAX_2S_MV       9600U
#define O1BATT_TEMP_MIN_DK          2230U  /* -50 C */
#define O1BATT_TEMP_MAX_DK          3630U  /* +90 C */

typedef struct _O1BATT_FG_SAMPLE {
    uint8_t  valid;
    uint16_t voltage_mv;
    int16_t  current_ma;
    int16_t  avg_current_ma;
    uint16_t soc_pct;
    uint16_t soh_pct;
    uint16_t rm_mah;
    uint16_t fcc_mah;
    uint16_t dc_mah;
    uint16_t temp_dk;
    uint16_t cycle_count;
    uint16_t tte_min;
    uint16_t ttf_min;
    uint16_t flags;
} O1BATT_FG_SAMPLE;

static inline int o1batt_fg_sample_plausible(const O1BATT_FG_SAMPLE *s, uint32_t expected_topo) {
    if (!s || !s->valid) return 0;
    if (s->soc_pct > 100U) return 0;
    if (s->temp_dk < O1BATT_TEMP_MIN_DK || s->temp_dk > O1BATT_TEMP_MAX_DK) return 0;
    if (expected_topo == O1BATT_TOPO_DIJUN_1S || expected_topo == O1BATT_TOPO_DUAL_PARALLEL) {
        return (s->voltage_mv >= O1BATT_VOLT_MIN_1S_MV && s->voltage_mv <= O1BATT_VOLT_MAX_1S_MV);
    }
    if (expected_topo == O1BATT_TOPO_JINGHU_2S) {
        return (s->voltage_mv >= O1BATT_VOLT_MIN_2S_MV && s->voltage_mv <= O1BATT_VOLT_MAX_2S_MV);
    }
    /* AUTO accepts both 1S (2500..5200) and 2S (5201..9600) */
    return (s->voltage_mv >= O1BATT_VOLT_MIN_1S_MV && s->voltage_mv <= O1BATT_VOLT_MAX_2S_MV);
}

/* Read-only SBS snapshot from bq27z561 @ 0x55 (NEVER writes Control 0x00/0x01!) */
static inline int o1batt_fg_read_sample(O1BATT_I2C_BUS *bus, uint32_t expected_topo, O1BATT_FG_SAMPLE *out) {
    uint16_t v = 0, soc = 0, rm = 0, fcc = 0, dc = 0, temp = 0, flags = 0;
    uint16_t cur = 0, ai = 0, tte = 0xFFFFU, ttf = 0xFFFFU, cc = 0, soh = 100U;
    if (!bus || !out) return O1BATT_I2C_ERR_PARAM;

    out->valid = 0U;
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_VOLT,  &v)     != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_RSOC,  &soc)   != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_TEMP,  &temp)  != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_CURR,  &cur)   != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_RM,    &rm)    != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_FCC,   &fcc)   != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_FLAGS, &flags) != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;

    /* Secondary non-fatal SBS fields */
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_AI,  &ai)  != O1BATT_I2C_OK) ai = cur;
    (void)o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_TTE, &tte);
    (void)o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_TTF, &ttf);
    (void)o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_CC,  &cc);
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_SOH, &soh) != O1BATT_I2C_OK || soh > 100U) {
        soh = (dc > 0U && fcc > 0U) ? (uint16_t)(((uint32_t)fcc * 100U) / (uint32_t)dc) : 100U;
        if (soh > 100U) soh = 100U;
    }
    if (o1batt_i2c_read_le16(bus, BQ27Z561_ADDR, BQ27Z561_REG_DC, &dc) != O1BATT_I2C_OK) dc = fcc;

    out->valid          = 1U;
    out->voltage_mv     = v;
    out->current_ma     = (int16_t)cur;
    out->avg_current_ma = (int16_t)ai;
    out->soc_pct        = soc;
    out->soh_pct        = soh;
    out->rm_mah         = rm;
    out->fcc_mah        = fcc;
    out->dc_mah         = dc;
    out->temp_dk        = temp;
    out->cycle_count    = cc;
    out->tte_min        = tte;
    out->ttf_min        = ttf;
    out->flags          = flags;

    if (!o1batt_fg_sample_plausible(out, expected_topo)) {
        out->valid = 0U;
        return O1BATT_I2C_ERR_NOT_READY;
    }
    return O1BATT_I2C_OK;
}

/* Convert mAh to mWh accurately for both 1S and 2S packs */
static inline uint32_t o1batt_mah_to_mwh(uint32_t mah, uint32_t series_cells, uint32_t ref_dc_mah) {
    uint32_t nom_mv;
    if (series_cells >= 2U) {
        /* If bq27z561 reports 2S cell-series mAh (~6000 mAh), multiply by 7740 mV;
         * if firmware already doubled to 1S-equivalent (~12000 mAh), multiply by 3870 mV. */
        nom_mv = (ref_dc_mah > 7500U) ? O1BATT_NOMINAL_1S_MV : O1BATT_NOMINAL_2S_MV;
    } else {
        nom_mv = O1BATT_NOMINAL_1S_MV;
    }
    return (uint32_t)(((uint64_t)mah * (uint64_t)nom_mv) / 1000ULL);
}

/* =========================================================================
 * 5. SC6601A Sub-PMIC Charger (@ I2C6 0x61) — Verified from subpmic_sc6601a_driver.ko
 * ========================================================================= */

#define SC6601A_ADDR                0x61U
#define SC6601A_REG_DEV_ID          0x00U  /* (val & 0xF0) == 0x60 */
#define SC6601A_REG_VAC_VBUS_OVP    0x04U  /* [7:4]=VAC_OVP(4=14V), [2:0]=VBUS_OVP(3=14V) -> 0x43 */
#define SC6601A_OVP_14V_VAL         0x43U  /* Binary-verified from subpmic_chg_hw_init @ 0x1c24/0x1c64 */
#define SC6601A_REG_WD_CTRL         0x07U  /* [3]=WD_RST, [2:0]=WD_TIMER */
#define SC6601A_REG_HK_CTRL2        0x08U  /* [5]=VAC_PD (0=adapter in, 1=unplug/otg off) */
#define SC6601A_REG_HK_INT_STAT     0x09U  /* [0]=VAC_PRESENT, [1]=VBUS_PRESENT */
#define SC6601A_REG_ADC_CTRL        0x0FU  /* [7]=ADC_EN, [5]=ADC_FREEZE */
#define SC6601A_REG_ADC_FN_DIS      0x10U  /* 0x02 standard init (subpmic_chg_hw_init) */
#define SC6601A_REG_IBUS_ADC        0x11U  /* BE16, 2.50 mA/LSB */
#define SC6601A_REG_VBUS_ADC        0x13U  /* BE16, 3.75 mV/LSB */
#define SC6601A_REG_VAC_ADC         0x15U  /* BE16, 5.00 mV/LSB */
#define SC6601A_REG_VBAT_ADC        0x19U  /* BE16, 1.25 mV/LSB */
#define SC6601A_REG_IBAT_ADC        0x1BU  /* BE16, 1.22 mA/LSB */
#define SC6601A_REG_TDIE_ADC        0x23U  /* BE16, (440 - raw) / 2 degC */
#define SC6601A_REG_VBAT_TERM       0x31U  /* FORBIDDEN TO WRITE: VBAT regulation */
#define SC6601A_REG_ICHG            0x32U  /* [6:0]: 50 mA/LSB (0..3600 mA), clamped <=3000 */
#define SC6601A_REG_VINDPM          0x33U  /* [4]=VINDPM_DIS(0), [3:0]=LUT idx (6=4600mV, 10=8200mV) */
#define SC6601A_REG_IINDPM          0x34U  /* [5:0]: 100 + code*50 mA (100..3250 mA), clamped <=3000 */
#define SC6601A_REG_ICO_CTRL        0x35U  /* [6]=ICO_EN (0=disabled for deterministic IINDPM) */
#define SC6601A_REG_OTG_CFG         0x39U  /* [7:3]=BOOST_V, [2:0]=BOOST_I */
#define SC6601A_REG_SHIP_MODE       0x3BU  /* FORBIDDEN TO WRITE: BATFET/Ship Mode! */
#define SC6601A_REG_CHG_CTRL        0x3CU  /* [7]=EN_HIZ(FORBIDDEN!), [6]=IINDPM_DIS, [1]=OTG_EN, [0]=CHG_EN */
#define SC6601A_REG_CHG_INT_STAT0   0x41U  /* [0]=VBUS_GOOD */
#define SC6601A_REG_CHG_INT_STAT1   0x42U  /* [7:5]=CHG_STAT (0..5), [4]=OTG_GOOD */
#define SC6601A_REG_CHG_FAULT       0x52U  /* LE16: Buck FAULT (0x52..0x53) */
#define SC6601A_REG_TEST_MODE       0xFCU  /* FORBIDDEN TO WRITE: factory test mode! */

/* SC8585 Charge Pumps (@ I2C20:0x6E Master, I2C9:0x6F Slave) — Hardware Verified from sc8581.ko */
#define SC8585_MASTER_ADDR          0x6EU
#define SC8585_SLAVE_ADDR           0x6FU
#define SC8585_REG_BAT_OVP          0x01U  /* [7]=DIS, [4:0]=(mv-4450)/25 -> 0x06=4600mV */
#define SC8585_REG_USB_OVP          0x03U  /* [7]=0(20ms), [3:0]=(mv-11000)/1000 -> 0x03=14V (2:1), 0x0B=22V (4:1) */
#define SC8585_REG_WPC_OVP          0x04U  /* [3:0]=(mv-11000)/1000 -> 0x0A=21V, 0x0B=22V */
#define SC8585_REG_BUS_OUT_OVP      0x05U  /* [5:2]=BUS_OVP, [1:0]=OUT_OVP(1=5V): 2:1 0x2D (11.9V/5V), 4:1 0x29 (23V/5V) */
#define SC8585_REG_BUS_OCP          0x06U  /* [7]=DIS, [4:0]=(ma-2100)/150 -> 0x1A=6000mA, 0x1F=6750mA */
#define SC8585_REG_BUS_UCP          0x07U  /* [7]=DIS, [4]=UCP_RISE */
#define SC8585_REG_PMID2OUT_OVP     0x08U
#define SC8585_REG_PMID2OUT_UVP     0x09U
#define SC8585_REG_CONV_STAT        0x0AU  /* [4]=VBUS_ERRORLO, [3]=VBUS_ERRORHI, [1]=CP_SWITCHING, [0]=CBOOT */
#define SC8585_REG_CTRL1            0x0BU  /* [7]=CHG_EN, [5]=ACDRV_MANUAL, [4]=WPCGATE, [3]=OVPGATE_EN */
#define SC8585_REG_CTRL2            0x0CU  /* [1:0]=0x03 (sc8581_init_device) */
#define SC8585_REG_CTRL3            0x0DU  /* [5:3]=FSW(5=500kHz), [2:0]=WD_TIMER(0=DIS) -> 0x28 */
#define SC8585_REG_MODE             0x0EU  /* [2:0]: 0=4:1, 1=2:1, 2=1:1 bypass; [3]=REG_RST (NEVER set during config!) */
#define SC8585_REG_OVPGATE_STAT     0x0FU  /* [7]=OVPGATE_STAT */
#define SC8585_REG_INT_STAT         0x10U  /* [5:0]=VBUS/VUSB/VBAT/IBUS/IBAT/TDIE present/OK */
#define SC8585_REG_FLT_STAT         0x13U  /* [6]=TDIE_FLT, [1]=VBUS_OVP */
#define SC8585_REG_ADC_CTRL         0x15U  /* [7]=ADC_EN, [6]=ADC_RATE(0=cont) */
#define SC8585_REG_ADC_FN_DIS       0x16U  /* 0x00 = enable all ADC channels */
#define SC8585_REG_ADC_IBUS         0x17U  /* BE16: raw * 1875 / 1000 mA */
#define SC8585_REG_ADC_VBUS         0x19U  /* BE16: raw * 6250 / 1000 mV */
#define SC8585_REG_ADC_VUSB         0x1BU  /* BE16: raw * 6250 / 1000 mV */
#define SC8585_REG_ADC_VBAT         0x21U  /* BE16: raw * 1250 / 1000 mV */
#define SC8585_REG_ADC_IBAT         0x23U  /* BE16: raw * 3125 / 1000 mA */
#define SC8585_REG_ADC_TDIE_H       0x27U
#define SC8585_REG_ADC_TDIE_L       0x28U  /* degC = reg28 * 5 / 10 -> 0.5 degC/LSB (stock: reg28 * 5 = dC*10) */
#define SC8585_REG_TRIM42           0x42U  /* Stock sc8581_init_device writes 0x82 for SC8585 */
#define SC8585_REG_DEV_ID           0x6EU  /* Expected 0x85 */
#define SC8585_DEV_ID_EXPECTED      0x85U

#define SC8585_BAT_OVP_4600MV_VAL   0x06U  /* [7]=0(en), (4600-4450)/25 = 6 */
#define SC8585_BAT_OVP_4700MV_VAL   0x0AU  /* [7]=0(en), (4700-4450)/25 = 10 (violin DTS 0x125c) */
#define SC8585_OVP_14V_VAL          0x03U  /* USB_OVP 14V (2:1 mode) */
#define SC8585_OVP_22V_VAL          0x0BU  /* USB_OVP 22V (4:1 mode) */
#define SC8585_WPC_OVP_21V_VAL      0x0AU
#define SC8585_WPC_OVP_22V_VAL      0x0BU
#define SC8585_BUS_OUT_OVP_2_1_VAL  0x2DU  /* 2:1 mode: BUS_OVP=11 (11.9V), OUT_OVP=1 (5V) */
#define SC8585_BUS_OUT_OVP_4_1_VAL  0x29U  /* 4:1 mode: BUS_OVP=10 (23.0V), OUT_OVP=1 (5V) */
#define SC8585_BUS_OCP_6000MA_VAL   0x1AU  /* [7]=0(en), (6000-2100)/150 = 26 (0x1A) */
#define SC8585_BUS_UCP_EN_VAL       0x10U  /* [7]=0(en), [5:4]=1 (sc8581_init_device) */
#define SC8585_BUS_UCP_DIS_VAL      0x90U  /* [7]=1(dis during soft-start ramp), [5:4]=1 */
#define SC8585_PMID2OUT_OVP_600MV   0x04U  /* [7]=0(en), (600-200)/100 = 4 (violin DTS 0x258) */
#define SC8585_PMID2OUT_UVP_100MV   0x01U  /* [7]=0(en), (100-50)/50 = 1 (violin DTS 0x64) */
#define SC8585_CTRL2_INIT_VAL       0x3BU  /* [7:3]=7 (FSW=600kHz: 180+7*60), [2:0]=3 (sc8581_set_fsw(600)) */
#define SC8585_CTRL3_INIT_VAL       0x28U  /* [5:3]=5, WDT_DIS [2:0]=0 (sc8581_init_device) */
#define SC8585_TRIM42_INIT_VAL      0x82U  /* Stock sc8581_init_device reg 0x42=0x82 */
#define SC8585_MODE_4TO1_VAL        0x00U  /* [2:0]=0 -> 4:1 mode (bit3 REG_RST MUST be 0!) */
#define SC8585_MODE_2TO1_VAL        0x01U  /* [2:0]=1 -> 2:1 mode (bit3 REG_RST MUST be 0!) */
#define SC8585_CTRL1_CHG_EN         0x80U
#define SC8585_CTRL1_ACDRV_MANUAL   0x20U
#define SC8585_CTRL1_OVPGATE_EN     0x08U
#define SC8585_CTRL1_OVPGATE_ONLY   0x28U  /* ACDRV_MANUAL | OVPGATE_EN, CHG_EN=0 */
#define SC8585_CTRL1_CP_ACTIVE      0xA8U  /* CHG_EN | ACDRV_MANUAL | OVPGATE_EN (only via gated helper!) */

/* SC6601A reg 0x04 VAC/VBUS OVP presets:
 * 0x43 = VAC_OVP(4=14V) | VBUS_OVP(3=14V) (verified from subpmic_chg_hw_init)
 * 0x77 = VAC_OVP(7=22V) | VBUS_OVP(7=22V) (max 22V protection for 4:1 CP 16..20V PPS!) */
#define SC6601A_OVP_22V_VAL         0x77U

/* Charge Pump closed-loop & hardware safety ceilings (with thermal/VBAT hysteresis) */
#define O1BATT_CP_VBAT_MAX_MV           4450U  /* Hard stop / CV ceiling for 1S2P pack */
#define O1BATT_CP_VBAT_CV_START_MV      4380U  /* Begin CV taper above 4.38V */
#define O1BATT_CP_VBAT_RESUME_MV        4200U  /* Hysteresis: resume auto-CP only after VBAT <= 4.20V */
#define O1BATT_CP_BATT_TEMP_MIN_RES_DK  2852U  /* Hysteresis: resume >= 12.0C (stop < 10.0C) */
#define O1BATT_CP_BATT_TEMP_MAX_RES_DK  3152U  /* Hysteresis: resume <= 42.0C (stop > 45.0C) */
#define O1BATT_CP_TDIE_DERATE_C         72U    /* Soft thermal derating start (65% IBUS cap) */
#define O1BATT_CP_TDIE_DERATE2_C        77U    /* Heavy thermal derating (50% IBUS cap) */
#define O1BATT_CP_TDIE_MAX_C            82U    /* SC8585 Tdie hard stop (degC) */
#define O1BATT_CP_TDIE_RESUME_C         65U    /* SC8585 Tdie hysteresis resume (degC) */
#define O1BATT_CP_SC6601_TDIE_MAX_C     95     /* SC6601A Tdie hard stop (degC) */
#define O1BATT_CP_SC6601_TDIE_RESUME_C  88     /* SC6601A Tdie entry ceiling (CP cools SC6601A to ~41C) */
#define O1BATT_CP_MAX_IBUS_MA           6000U  /* Hard ceiling 6A (120W @ 20V) */
#define O1BATT_CP_DEFAULT_2TO1_IBUS_MA  3800U  /* Safe default 2:1 CP cap (leaves ~500mA headroom for Buck VSYS) */
#define O1BATT_CP_MAX_IBAT_2TO1_MA      12000U /* 2:1 max pack current (~50-60W) */
#define O1BATT_CP_MAX_IBAT_4TO1_MA      22000U /* 4:1 max pack current (~100-120W) */
#define O1BATT_CP_MAX_PPS_2TO1_MV       11000U /* 2:1 PPS ceiling */
#define O1BATT_CP_MAX_PPS_4TO1_MV       20000U /* 4:1 PPS ceiling */
#define O1BATT_CP_SLAVE_IBUS_TH_MA      1800U  /* Enable Slave SC8585 once Master IBUS >= 1.8A (2:1) */
#define O1BATT_CP_FAULT_MAX_RETRIES     2U     /* Max auto-CP fault retries per plug-in before lockout */
#define O1BATT_CP_FAULT_COOLDOWN_TICKS  10U    /* ~30s cooldown at 3s poll cadence after a CP fault */
#define O1BATT_CP_THERM_COOLDOWN_TICKS  6U     /* ~18s cooldown after thermal exit */
#define O1BATT_CP_KEEPALIVE_MS          4000U  /* PD 3.0 tPPSRequest is 10s; refresh <= 4s */

typedef struct _O1BATT_SC6601A_SAMPLE {
    uint8_t  valid;
    uint8_t  dev_id;
    uint8_t  reg_ovp;
    uint8_t  hk_stat;
    uint8_t  chg_stat0;
    uint8_t  chg_stat1;
    uint8_t  reg_adc_ctrl;
    uint8_t  reg_hk_ctrl2;
    uint8_t  reg_vindpm;
    uint8_t  reg_iindpm;
    uint8_t  reg_ichg;
    uint8_t  reg_chg_ctrl;
    uint16_t chg_fault;
    uint32_t vbus_mv;
    uint32_t ibus_ma;
    uint32_t vbat_mv;
    uint32_t ibat_ma;
    int32_t  die_temp_c;
    uint32_t online;
    uint32_t chg_phase;
    uint32_t hw_icl_ma;
    uint32_t hw_ichg_ma;
} O1BATT_SC6601A_SAMPLE;

/* Verified ADC conversion formulas matching subpmic_sc6601a_driver.ko adc_step[] */
static inline uint32_t o1batt_sc6601_decode_ibus_ma(uint16_t raw_be) {
    return ((uint32_t)raw_be * 2500U) / 1000U;
}
static inline uint32_t o1batt_sc6601_decode_vbus_mv(uint16_t raw_be) {
    return ((uint32_t)raw_be * 3750U) / 1000U;
}
static inline uint32_t o1batt_sc6601_decode_vbat_mv(uint16_t raw_be) {
    return ((uint32_t)raw_be * 1250U) / 1000U;
}
static inline uint32_t o1batt_sc6601_decode_ibat_ma(uint16_t raw_be) {
    return ((uint32_t)raw_be * 1220U) / 1000U;
}
static inline int32_t o1batt_sc6601_decode_tdie_c(uint16_t raw_be) {
    return (440 - (int32_t)raw_be) / 2;
}

/* Verified IINDPM (reg 0x34 [5:0]) & ICHG (reg 0x32 [6:0]) encoders with hard safety clamp */
static inline uint8_t o1batt_sc6601_encode_icl(uint32_t ma) {
    if (ma < O1BATT_SAFE_ICL_MIN_MA) ma = O1BATT_SAFE_ICL_MIN_MA;
    if (ma > O1BATT_MAX_SAFE_ICL_MA) ma = O1BATT_MAX_SAFE_ICL_MA;
    return (uint8_t)(((ma - 100U) / 50U) & 0x3FU);
}

static inline uint32_t o1batt_sc6601_decode_icl(uint8_t reg_34, uint8_t reg_3c) {
    (void)reg_3c;
    if ((reg_34 & 0x80U) != 0U) return 0U; /* F_IINDPM_DIS = REG34 bit7 (subpmic_sc6601a_driver.c:415) */
    return 100U + ((uint32_t)(reg_34 & 0x3FU) * 50U);
}

static inline uint8_t o1batt_sc6601_encode_ichg(uint32_t ma) {
    if (ma > O1BATT_MAX_SAFE_ICHG_MA) ma = O1BATT_MAX_SAFE_ICHG_MA;
    return (uint8_t)((ma / 50U) & 0x7FU);
}

static inline uint32_t o1batt_sc6601_decode_ichg(uint8_t reg_32) {
    return (uint32_t)(reg_32 & 0x7FU) * 50U;
}

/* Exact 16-entry VINDPM LUT verified from subpmic_sc6601a_driver.ko .rodata vindpm[] */
static inline uint8_t o1batt_sc6601_encode_vindpm_idx(uint32_t mv) {
    static const uint16_t k_vindpm[16] = {
        4000U, 4100U, 4200U, 4300U, 4400U, 4500U, 4600U, 4700U,
        4800U, 7600U, 8200U, 8400U, 8600U, 10000U, 10500U, 10700U
    };
    uint8_t idx = 0U, i;
    for (i = 0U; i < 16U; i++) {
        idx = i;
        if (mv <= k_vindpm[i]) break;
    }
    /* Returns [4:0] with bit 4 (F_VINDPM_DIS) strictly 0 */
    return (uint8_t)(idx & 0x0FU);
}

/* STRICT allowlist guard for SC6601A @ 0x61 writes: blocks SHIP_MODE/VBAT/HIZ/OTG/TEST! */
static inline int o1batt_sc6601_reg_write_allowed(uint8_t reg, uint8_t mask) {
    if (mask == 0U) return 0;
    if (reg == SC6601A_REG_VAC_VBUS_OVP) return (mask == 0xFFU);       /* ONLY full-byte 0x43 (14V/14V) via helper */
    if (reg == SC6601A_REG_IINDPM)     return ((mask & ~0x3FU) == 0U);
    if (reg == SC6601A_REG_ICHG)       return ((mask & ~0x7FU) == 0U);
    if (reg == SC6601A_REG_VINDPM)     return ((mask & ~0x1FU) == 0U); /* ONLY [4:0] VINDPM_DIS + LUT idx */
    if (reg == SC6601A_REG_ICO_CTRL)   return ((mask & ~0x40U) == 0U); /* ONLY bit6 ICO_EN */
    if (reg == SC6601A_REG_CHG_CTRL)   return ((mask & ~0x01U) == 0U); /* ONLY bit0 CHG_EN! Never HIZ(bit7)/OTG(bit1)! */
    if (reg == SC6601A_REG_ADC_CTRL)   return ((mask & ~0xA0U) == 0U); /* ONLY bit7 ADC_EN & bit5 ADC_FREEZE */
    if (reg == SC6601A_REG_ADC_FN_DIS) return 1;                       /* Full-byte ADC channel mask (0x02) */
    if (reg == SC6601A_REG_HK_CTRL2)   return ((mask & ~0x20U) == 0U); /* ONLY bit5 VAC_PD */
    if (reg == SC6601A_REG_WD_CTRL)    return ((mask & ~0x08U) == 0U); /* ONLY bit3 WD_RST */
    return 0; /* Rejects 0x3B SHIP_MODE, 0x31 VBAT, 0xFC TEST_MODE, and all other regs */
}

/* STRICT allowlist guard for SC8585 (@ 0x6E Master / 0x6F Slave):
 * Default allowlist keeps CTRL1(0x0B) CHG_EN(bit7)=0!
 * Enabling CHG_EN=1 is ONLY permitted via o1batt_sc8585_set_chg_en_gated() when PPS+OVP+safety interlocks pass. */
static inline uint8_t o1batt_sc8585_encode_ovpgate_only(uint8_t cur_ctrl1) {
    /* Force CHG_EN(bit7)=0 and WPCGATE_EN(bit4)=0; set ACDRV_MANUAL(bit5)|OVPGATE_EN(bit3) */
    return (uint8_t)((cur_ctrl1 & (uint8_t)(~(SC8585_CTRL1_CHG_EN | 0x10U))) | SC8585_CTRL1_OVPGATE_ONLY);
}

static inline int o1batt_sc8585_reg_write_allowed(uint8_t reg, uint8_t val) {
    if (reg == SC8585_REG_BAT_OVP)      return ((val & 0x80U) == 0U && (val & 0x1FU) <= 0x0AU); /* BAT_OVP enabled, <=4700mV */
    if (reg == SC8585_REG_USB_OVP)      return (val == SC8585_OVP_14V_VAL || val == SC8585_OVP_22V_VAL);
    if (reg == SC8585_REG_WPC_OVP)      return (val == SC8585_WPC_OVP_21V_VAL || val == SC8585_WPC_OVP_22V_VAL);
    if (reg == SC8585_REG_BUS_OUT_OVP)  return (val == SC8585_BUS_OUT_OVP_2_1_VAL || val == SC8585_BUS_OUT_OVP_4_1_VAL);
    if (reg == SC8585_REG_BUS_OCP)      return ((val & 0x80U) == 0U); /* BUS_OCP must stay enabled (bit7=0) */
    if (reg == SC8585_REG_BUS_UCP)      return (val == SC8585_BUS_UCP_EN_VAL || val == SC8585_BUS_UCP_DIS_VAL);
    if (reg == SC8585_REG_PMID2OUT_OVP) return (val == SC8585_PMID2OUT_OVP_600MV);
    if (reg == SC8585_REG_PMID2OUT_UVP) return (val == SC8585_PMID2OUT_UVP_100MV);
    if (reg == SC8585_REG_CTRL2)        return (val == SC8585_CTRL2_INIT_VAL);
    if (reg == SC8585_REG_CTRL3)        return (val == SC8585_CTRL3_INIT_VAL);
    if (reg == SC8585_REG_TRIM42)       return (val == SC8585_TRIM42_INIT_VAL);
    if (reg == SC8585_REG_MODE)         return (val == SC8585_MODE_2TO1_VAL || val == SC8585_MODE_4TO1_VAL);
    if (reg == SC8585_REG_ADC_CTRL)     return (val == 0x80U || val == 0x00U); /* Continuous ADC enable/disable */
    if (reg == SC8585_REG_ADC_FN_DIS)   return (val == 0x00U);
    if (reg == SC8585_REG_CTRL1) {
        if ((val & SC8585_CTRL1_CHG_EN) != 0U) return 0; /* Ungated CHG_EN=1 ALWAYS blocked here! */
        return 1;
    }
    return 0;
}

static inline int o1batt_sc8585_safe_write_addr_u8(
    O1BATT_I2C_BUS *bus, uint8_t slave7, uint8_t reg, uint8_t val, uint32_t *blocked_counter
) {
    if (slave7 != SC8585_MASTER_ADDR && slave7 != SC8585_SLAVE_ADDR) {
        if (blocked_counter) (*blocked_counter)++;
        return O1BATT_I2C_ERR_GUARD;
    }
    if (!o1batt_sc8585_reg_write_allowed(reg, val)) {
        if (blocked_counter) (*blocked_counter)++;
        return O1BATT_I2C_ERR_GUARD;
    }
    return o1batt_i2c_write_u8(bus, slave7, reg, val);
}

/* Gated SC8585 CHG_EN control:
 * - Disabling (enable==0) is ALWAYS allowed and writes OVPGATE_ONLY (0x28, CHG_EN=0).
 * - Enabling (enable==1) REQUIRES interlock_ok!=0 (PPS active + OVP verified + JEITA==NORMAL + VBAT<4450mV + Tdie<85C)
 *   and writes CTRL1 = 0xA8 (CHG_EN | ACDRV_MANUAL | OVPGATE_EN). */
static inline int o1batt_sc8585_set_chg_en_gated(
    O1BATT_I2C_BUS *bus, uint8_t slave7, int enable, int interlock_ok, uint32_t *blocked_counter
) {
    if (slave7 != SC8585_MASTER_ADDR && slave7 != SC8585_SLAVE_ADDR) {
        if (blocked_counter) (*blocked_counter)++;
        return O1BATT_I2C_ERR_GUARD;
    }
    if (!enable) {
        return o1batt_i2c_write_u8(bus, slave7, SC8585_REG_CTRL1, SC8585_CTRL1_OVPGATE_ONLY);
    }
    if (!interlock_ok) {
        if (blocked_counter) (*blocked_counter)++;
        return O1BATT_I2C_ERR_GUARD;
    }
    return o1batt_i2c_write_u8(bus, slave7, SC8585_REG_CTRL1, SC8585_CTRL1_CP_ACTIVE);
}

/* SC8585 live ADC telemetry snapshot (verified scaling from sc8581.ko cp_get_adc_data & ops_cp_get_tdie) */
typedef struct _O1BATT_SC8585_SAMPLE {
    uint8_t  valid;
    uint8_t  dev_id;
    uint8_t  ctrl1;
    uint8_t  mode_reg;
    uint8_t  ovpgate_stat;
    uint8_t  int_stat;
    uint8_t  conv_stat;             /* reg 0x0A: [4]=ERR_LO, [3]=ERR_HI, [1]=SWITCHING, [0]=CBOOT */
    uint32_t fault_pack;            /* [31:24]=flt_mask, [23:16]=r10, [15:8]=r0F, [7:0]=r0A */
    uint32_t vbus_mv;
    uint32_t ibus_ma;
    uint32_t vbat_mv;
    uint32_t ibat_ma;
    uint32_t tdie_c;
} O1BATT_SC8585_SAMPLE;

static inline uint32_t o1batt_sc8585_decode_ibus_ma(uint16_t raw_be) {
    return ((uint32_t)raw_be * 1875U) / 1000U;
}
static inline uint32_t o1batt_sc8585_decode_vbus_mv(uint16_t raw_be) {
    return ((uint32_t)raw_be * 6250U) / 1000U;
}
static inline uint32_t o1batt_sc8585_decode_vbat_mv(uint16_t raw_be) {
    return ((uint32_t)raw_be * 1250U) / 1000U;
}
static inline uint32_t o1batt_sc8585_decode_ibat_ma(uint16_t raw_be) {
    return ((uint32_t)raw_be * 3125U) / 1000U;
}
static inline uint32_t o1batt_sc8585_decode_tdie_c(uint8_t reg28) {
    return ((uint32_t)reg28 * 5U) / 10U;
}

static inline int o1batt_sc8585_read_sample(
    O1BATT_I2C_BUS *bus, uint8_t slave7, O1BATT_SC8585_SAMPLE *out
) {
    uint8_t id = 0U, ctrl1 = 0U, mode = 0U, ovp_st = 0U, istat = 0U, cstat = 0U, td_l = 0U;
    uint8_t r01 = 0U, r03 = 0U, r06 = 0U, r07 = 0U, r08 = 0U, r09 = 0U, r13 = 0U, flt_m = 0U;
    uint16_t raw_ibus = 0U, raw_vbus = 0U, raw_vbat = 0U, raw_ibat = 0U;

    if (!bus || !out) return O1BATT_I2C_ERR_PARAM;
    out->valid = 0U;
    if (o1batt_i2c_read_u8(bus, slave7, SC8585_REG_DEV_ID, &id) != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (id != SC8585_DEV_ID_EXPECTED) return O1BATT_I2C_ERR_NOT_READY;

    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_BAT_OVP,      &r01);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_USB_OVP,      &r03);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_BUS_OCP,      &r06);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_BUS_UCP,      &r07);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_PMID2OUT_OVP, &r08);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_PMID2OUT_UVP, &r09);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_CONV_STAT,    &cstat);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_CTRL1,        &ctrl1);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_MODE,         &mode);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_OVPGATE_STAT, &ovp_st);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_INT_STAT,     &istat);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_FLT_STAT,     &r13);
    (void)o1batt_i2c_read_be16(bus, slave7, SC8585_REG_ADC_IBUS,   &raw_ibus);
    (void)o1batt_i2c_read_be16(bus, slave7, SC8585_REG_ADC_VBUS,   &raw_vbus);
    (void)o1batt_i2c_read_be16(bus, slave7, SC8585_REG_ADC_VBAT,   &raw_vbat);
    (void)o1batt_i2c_read_be16(bus, slave7, SC8585_REG_ADC_IBAT,   &raw_ibat);
    (void)o1batt_i2c_read_u8(bus, slave7, SC8585_REG_ADC_TDIE_L,   &td_l);

    if ((r01 & 0x20U) != 0U) flt_m |= 0x01U; /* VBAT_OVP */
    if ((r03 & 0x20U) != 0U) flt_m |= 0x02U; /* VUSB_OVP */
    if ((r06 & 0x20U) != 0U) flt_m |= 0x04U; /* IBUS_OCP */
    if ((r07 & 0x01U) != 0U) flt_m |= 0x08U; /* IBUS_UCP */
    if ((r08 & 0x08U) != 0U) flt_m |= 0x10U; /* PMID2OUT_OVP */
    if ((r09 & 0x08U) != 0U) flt_m |= 0x20U; /* PMID2OUT_UVP */
    if ((r13 & 0x02U) != 0U) flt_m |= 0x40U; /* VBUS_OVP */
    if ((r13 & 0x40U) != 0U) flt_m |= 0x80U; /* TDIE/OTHER */

    out->valid        = 1U;
    out->dev_id       = id;
    out->ctrl1        = ctrl1;
    out->mode_reg     = mode;
    out->ovpgate_stat = ovp_st;
    out->int_stat     = istat;
    out->conv_stat    = cstat;
    out->fault_pack   = ((uint32_t)flt_m << 24) | ((uint32_t)istat << 16) |
                        ((uint32_t)ovp_st << 8) | (uint32_t)cstat;
    out->ibus_ma      = o1batt_sc8585_decode_ibus_ma(raw_ibus);
    out->vbus_mv      = o1batt_sc8585_decode_vbus_mv(raw_vbus);
    out->vbat_mv      = o1batt_sc8585_decode_vbat_mv(raw_vbat);
    out->ibat_ma      = o1batt_sc8585_decode_ibat_ma(raw_ibat);
    out->tdie_c       = o1batt_sc8585_decode_tdie_c(td_l);
    return O1BATT_I2C_OK;
}

static inline int o1batt_sc8585_safe_write_u8(
    O1BATT_I2C_BUS *bus, uint8_t reg, uint8_t val, uint32_t *blocked_counter
) {
    return o1batt_sc8585_safe_write_addr_u8(bus, SC8585_MASTER_ADDR, reg, val, blocked_counter);
}

static inline int o1batt_sc6601_safe_update_bits(
    O1BATT_I2C_BUS *bus, uint8_t reg, uint8_t mask, uint8_t val, uint32_t *blocked_counter
) {
    uint8_t cur = 0U, next;
    int rc;
    if (!o1batt_sc6601_reg_write_allowed(reg, mask)) {
        if (blocked_counter) (*blocked_counter)++;
        return O1BATT_I2C_ERR_GUARD;
    }
    rc = o1batt_i2c_read_u8(bus, SC6601A_ADDR, reg, &cur);
    if (rc != O1BATT_I2C_OK) return rc;
    next = (uint8_t)((cur & (uint8_t)(~mask)) | (val & mask));
    if (next == cur) return O1BATT_I2C_OK;
    return o1batt_i2c_write_u8(bus, SC6601A_ADDR, reg, next);
}

/* Strictly set SC6601A 0x04 to binary-verified 0x43 (14V VAC / 14V VBUS OVP) + readback */
static inline int o1batt_sc6601_set_ovp14_verified(
    O1BATT_I2C_BUS *bus, uint8_t *rb_out, uint32_t *blocked_counter
) {
    uint8_t rb = 0U;
    int rc = o1batt_sc6601_safe_update_bits(
        bus, SC6601A_REG_VAC_VBUS_OVP, 0xFFU, SC6601A_OVP_14V_VAL, blocked_counter
    );
    if (rc != O1BATT_I2C_OK) return rc;
    rc = o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_VAC_VBUS_OVP, &rb);
    if (rb_out) *rb_out = rb;
    if (rc != O1BATT_I2C_OK) return rc;
    return (rb == SC6601A_OVP_14V_VAL) ? O1BATT_I2C_OK : O1BATT_I2C_ERR_NOT_READY;
}

/* Strictly set SC6601A 0x04 to 0x77 (22V VAC / 22V VBUS OVP) for 4:1 CP + readback */
static inline int o1batt_sc6601_set_ovp22_verified(
    O1BATT_I2C_BUS *bus, uint8_t *rb_out, uint32_t *blocked_counter
) {
    uint8_t rb = 0U;
    int rc = o1batt_sc6601_safe_update_bits(
        bus, SC6601A_REG_VAC_VBUS_OVP, 0xFFU, SC6601A_OVP_22V_VAL, blocked_counter
    );
    if (rc != O1BATT_I2C_OK) return rc;
    rc = o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_VAC_VBUS_OVP, &rb);
    if (rb_out) *rb_out = rb;
    if (rc != O1BATT_I2C_OK) return rc;
    return (rb == SC6601A_OVP_22V_VAL) ? O1BATT_I2C_OK : O1BATT_I2C_ERR_NOT_READY;
}

/* Read SC6601A @ 0x61 telemetry snapshot (with ADC_FREEZE bracket when ADC_EN==1) */
static inline int o1batt_sc6601_read_sample(O1BATT_I2C_BUS *bus, O1BATT_SC6601A_SAMPLE *out) {
    uint8_t id = 0U, r_ovp = 0U, hk = 0U, hk2 = 0U, s0 = 0U, s1 = 0U;
    uint8_t r_adc = 0U, r_vindpm = 0U, r_icl = 0U, r_ichg = 0U, r_ctrl = 0U;
    uint16_t raw_ibus = 0U, raw_vbus = 0U, raw_vbat = 0U, raw_ibat = 0U, raw_tdie = 0U, chg_flt = 0U;
    uint8_t froze = 0U;

    if (!bus || !out) return O1BATT_I2C_ERR_PARAM;
    out->valid = 0U;

    if (o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_DEV_ID, &id) != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if ((id & 0xF0U) != 0x60U) return O1BATT_I2C_ERR_NOT_READY;

    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_VAC_VBUS_OVP,  &r_ovp);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_HK_CTRL2,      &hk2);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_HK_INT_STAT,   &hk);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_CHG_INT_STAT0, &s0);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_CHG_INT_STAT1, &s1);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_ADC_CTRL,      &r_adc);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_VINDPM,        &r_vindpm);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_IINDPM,        &r_icl);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_ICHG,          &r_ichg);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_CHG_CTRL,      &r_ctrl);
    (void)o1batt_i2c_read_le16(bus, SC6601A_ADDR, SC6601A_REG_CHG_FAULT,   &chg_flt);

    /* Match stock subpmic_chg_get_adc: freeze 0x0F[5] around BE16 reads when ADC_EN(0x0F[7])==1 */
    if ((r_adc & 0x80U) != 0U) {
        if (o1batt_i2c_write_u8(bus, SC6601A_ADDR, SC6601A_REG_ADC_CTRL, (uint8_t)(r_adc | 0x20U)) == O1BATT_I2C_OK) {
            froze = 1U;
        }
    }

    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_IBUS_ADC, &raw_ibus);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_VBUS_ADC, &raw_vbus);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_VBAT_ADC, &raw_vbat);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_IBAT_ADC, &raw_ibat);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_TDIE_ADC, &raw_tdie);

    if (froze || ((r_adc & 0x20U) != 0U)) {
        uint8_t unfrozen = (uint8_t)(r_adc & (uint8_t)(~0x20U));
        (void)o1batt_i2c_write_u8(bus, SC6601A_ADDR, SC6601A_REG_ADC_CTRL, unfrozen);
        r_adc = unfrozen;
    }

    out->valid        = 1U;
    out->dev_id       = id;
    out->reg_ovp      = r_ovp;
    out->hk_stat      = hk;
    out->reg_hk_ctrl2 = hk2;
    out->chg_stat0    = s0;
    out->chg_stat1    = s1;
    out->reg_adc_ctrl = r_adc;
    out->reg_vindpm   = r_vindpm;
    out->reg_iindpm   = r_icl;
    out->reg_ichg     = r_ichg;
    out->reg_chg_ctrl = r_ctrl;
    out->chg_fault    = chg_flt;
    out->ibus_ma      = o1batt_sc6601_decode_ibus_ma(raw_ibus);
    out->vbus_mv      = o1batt_sc6601_decode_vbus_mv(raw_vbus);
    out->vbat_mv      = o1batt_sc6601_decode_vbat_mv(raw_vbat);
    out->ibat_ma      = o1batt_sc6601_decode_ibat_ma(raw_ibat);
    out->die_temp_c   = (raw_tdie > 0U && raw_tdie < 600U) ? o1batt_sc6601_decode_tdie_c(raw_tdie) : 30;
    {
        /* Only trust VBUS_ADC as authoritative when ADC_EN (0x0F[7]) is genuinely enabled!
         * Stale/frozen VBAT_ADC (>= 2500 mV) while ADC_EN==0 MUST NOT override HK/S0 online status. */
        uint32_t adc_live  = ((r_adc & 0x80U) != 0U) ? 1U : 0U;
        uint32_t hk_online = ((hk & 0x03U) == 0x03U) ? 1U : 0U;
        if (adc_live) {
            out->online = (out->vbus_mv >= 3800U) ? 1U : 0U;
        } else {
            out->online = (hk_online || ((s0 & 0x01U) != 0U) || (out->vbus_mv >= 3800U)) ? 1U : 0U;
        }
        out->chg_phase = out->online ? (uint32_t)((s1 >> 5) & 0x07U) : O1BATT_CHG_STAT_NONE;
    }
    out->hw_icl_ma    = o1batt_sc6601_decode_icl(r_icl, r_ctrl);
    out->hw_ichg_ma   = o1batt_sc6601_decode_ichg(r_ichg);
    return O1BATT_I2C_OK;
}

/* =========================================================================
 * 6. JEITA Thermal Derating & Charge Policy Guardrail Engine
 * ========================================================================= */

typedef struct _O1BATT_POLICY_RESULT {
    uint32_t jeita_zone;
    uint32_t icl_ma;
    uint32_t ichg_ma;
    uint32_t chg_en;
    uint32_t clamp_flags;
} O1BATT_POLICY_RESULT;

static inline uint32_t o1batt_eval_jeita_zone(uint32_t batt_temp_dk, int32_t die_temp_c) {
    if (die_temp_c >= O1BATT_DIE_TEMP_HOT_STOP_C) return O1BATT_JEITA_HOT_STOP;
    if (batt_temp_dk < O1BATT_JEITA_COLD_STOP_DK) return O1BATT_JEITA_COLD_STOP;
    if (batt_temp_dk < O1BATT_JEITA_COOL_MAX_DK)  return O1BATT_JEITA_COOL;
    if (batt_temp_dk <= O1BATT_JEITA_NORMAL_MAX_DK) {
        return (die_temp_c >= O1BATT_DIE_TEMP_WARM_C) ? O1BATT_JEITA_WARM : O1BATT_JEITA_NORMAL;
    }
    if (batt_temp_dk <= O1BATT_JEITA_WARM_MAX_DK) return O1BATT_JEITA_WARM;
    return O1BATT_JEITA_HOT_STOP;
}

static inline void o1batt_compute_safe_charge_policy(
    uint32_t profile,
    uint32_t req_icl_ma,
    uint32_t req_ichg_ma,
    uint32_t batt_temp_dk,
    int32_t  die_temp_c,
    O1BATT_POLICY_RESULT *out
) {
    uint32_t icl = 1500U, ichg = 1500U, en = 1U, flags = 0U, zone;

    if (!out) return;
    zone = o1batt_eval_jeita_zone(batt_temp_dk, die_temp_c);

    switch (profile) {
    case O1BATT_PROFILE_CONSERVATIVE_500MA:
        icl = 500U; ichg = 500U; en = 1U;
        break;
    case O1BATT_PROFILE_STANDARD_1500MA:
        icl = 1500U; ichg = 1500U; en = 1U;
        break;
    case O1BATT_PROFILE_FAST_3000MA:
        icl = 3000U; ichg = 3000U; en = 1U;
        break;
    case O1BATT_PROFILE_PAUSE_CHARGE:
        icl = 1500U; ichg = 0U; en = 0U;
        break;
    case O1BATT_PROFILE_CUSTOM:
        icl = req_icl_ma;
        ichg = req_ichg_ma;
        en = (ichg > 0U) ? 1U : 0U;
        break;
    case O1BATT_PROFILE_AUTO:
    case O1BATT_PROFILE_RESUME_CHARGE:
    default:
        icl = 3000U; ichg = 3000U; en = 1U;
        break;
    }

    /* Stage 1: Hard hardware safety ceiling clamps */
    if (icl > O1BATT_MAX_SAFE_ICL_MA) {
        icl = O1BATT_MAX_SAFE_ICL_MA;
        flags |= O1BATT_CLAMP_ICL_MAX;
    }
    if (icl < O1BATT_SAFE_ICL_MIN_MA) {
        icl = O1BATT_SAFE_ICL_MIN_MA;
        flags |= O1BATT_CLAMP_ICL_MIN;
    }
    if (ichg > O1BATT_MAX_SAFE_ICHG_MA) {
        ichg = O1BATT_MAX_SAFE_ICHG_MA;
        flags |= O1BATT_CLAMP_ICHG_MAX;
    }

    /* Stage 2: JEITA battery + SC6601A die thermal protection */
    if (die_temp_c >= O1BATT_DIE_TEMP_WARM_C) {
        flags |= O1BATT_CLAMP_DIE_THERMAL;
    }

    if (zone == O1BATT_JEITA_COLD_STOP || zone == O1BATT_JEITA_HOT_STOP) {
        en = 0U;
        ichg = 0U;
        if (icl > O1BATT_JEITA_STOP_ICL_LIMIT) icl = O1BATT_JEITA_STOP_ICL_LIMIT;
        flags |= O1BATT_CLAMP_JEITA_STOPPED;
    } else if (zone == O1BATT_JEITA_COOL) {
        if (ichg > O1BATT_JEITA_COOL_ICHG_LIMIT) {
            ichg = O1BATT_JEITA_COOL_ICHG_LIMIT;
            flags |= O1BATT_CLAMP_JEITA_DERATED;
        }
        if (icl > O1BATT_JEITA_COOL_ICL_LIMIT) {
            icl = O1BATT_JEITA_COOL_ICL_LIMIT;
            flags |= O1BATT_CLAMP_JEITA_DERATED;
        }
    } else if (zone == O1BATT_JEITA_WARM) {
        uint32_t warm_cap = (die_temp_c >= O1BATT_DIE_TEMP_WARM_C) ? 1000U : O1BATT_JEITA_WARM_ICHG_LIMIT;
        if (ichg > warm_cap) {
            ichg = warm_cap;
            flags |= O1BATT_CLAMP_JEITA_DERATED;
        }
        if (icl > O1BATT_JEITA_WARM_ICL_LIMIT) {
            icl = O1BATT_JEITA_WARM_ICL_LIMIT;
            flags |= O1BATT_CLAMP_JEITA_DERATED;
        }
    }

    out->jeita_zone  = zone;
    out->icl_ma      = icl;
    out->ichg_ma     = ichg;
    out->chg_en      = en;
    out->clamp_flags = flags;
}

/* =========================================================================
 * 7. Multi-Topology Telemetry Combiner (1S / 2S / Dual-Parallel + SC6601A Fallback)
 * ========================================================================= */

static inline void o1batt_combine_telemetry_v3(
    uint32_t                     board_id,
    uint32_t                     configured_topo,
    const O1BATT_FG_SAMPLE      *fg_master,
    const O1BATT_FG_SAMPLE      *fg_slave,
    const O1BATT_SC6601A_SAMPLE *sc,
    uint32_t                     pmic_chg_det,
    uint32_t                     otg_sourcing,
    uint32_t                     cp_active,
    O1BATT_STATUS_INFO          *st
) {
    int m_ok = 0, s_ok = 0;
    uint32_t eff_topo = configured_topo;
    uint32_t series = 1U;
    uint32_t sources = 0U;
    uint32_t volt_mv = 0U, soc = 0U, soh = 100U, rm_mah = 0U, fcc_mah = 0U, dc_mah = 0U;
    uint32_t temp_dk = 2982U, cc = 0U, tte = 0xFFFFU, ttf = 0xFFFFU, flags = 0U;
    int32_t  curr_ma = 0, avg_ma = 0;
    uint32_t sc_online = 0U, sc_charging = 0U, pwr = 0U, fully_charged = 0U;
    uint32_t is_dual_pack = (board_id == O1BATT_BOARD_VIOLIN || configured_topo == O1BATT_TOPO_DUAL_PARALLEL) ? 1U : 0U;

    if (!st) return;

    m_ok = o1batt_fg_sample_plausible(fg_master, configured_topo);
    s_ok = o1batt_fg_sample_plausible(fg_slave,
           (configured_topo == O1BATT_TOPO_JINGHU_2S) ? O1BATT_TOPO_AUTO : configured_topo);

    if (m_ok) sources |= O1BATT_SRC_FG_MASTER;
    if (s_ok) sources |= O1BATT_SRC_FG_SLAVE;
    if (sc && sc->valid) sources |= O1BATT_SRC_SC6601A;
    if (pmic_chg_det) sources |= O1BATT_SRC_SPMI_CHG_DET;

    if (m_ok && s_ok) {
        /* Dual parallel bq27z561 combiner (XringBatteryCore.h parity + thermal safety) */
        uint32_t fcc_sum = (uint32_t)fg_master->fcc_mah + (uint32_t)fg_slave->fcc_mah;
        eff_topo = O1BATT_TOPO_DUAL_PARALLEL;
        volt_mv  = ((uint32_t)fg_master->voltage_mv + (uint32_t)fg_slave->voltage_mv) / 2U;
        curr_ma  = (int32_t)fg_master->current_ma + (int32_t)fg_slave->current_ma;
        avg_ma   = (int32_t)fg_master->avg_current_ma + (int32_t)fg_slave->avg_current_ma;
        rm_mah   = (uint32_t)fg_master->rm_mah + (uint32_t)fg_slave->rm_mah;
        fcc_mah  = fcc_sum;
        dc_mah   = (uint32_t)fg_master->dc_mah + (uint32_t)fg_slave->dc_mah;
        if (fcc_sum > 0U) {
            uint64_t num = (uint64_t)fg_master->soc_pct * (uint64_t)fg_master->fcc_mah +
                           (uint64_t)fg_slave->soc_pct  * (uint64_t)fg_slave->fcc_mah;
            soc = (uint32_t)((num + (uint64_t)(fcc_sum / 2U)) / (uint64_t)fcc_sum);
        } else {
            soc = ((uint32_t)fg_master->soc_pct + (uint32_t)fg_slave->soc_pct) / 2U;
        }
        /* Conservative thermal & health aggregation */
        temp_dk = (fg_master->temp_dk >= fg_slave->temp_dk) ? fg_master->temp_dk : fg_slave->temp_dk;
        soh     = (fg_master->soh_pct <= fg_slave->soh_pct) ? fg_master->soh_pct : fg_slave->soh_pct;
        cc      = (fg_master->cycle_count >= fg_slave->cycle_count) ? fg_master->cycle_count : fg_slave->cycle_count;
        tte     = (fg_master->tte_min < fg_slave->tte_min) ? fg_master->tte_min : fg_slave->tte_min;
        ttf     = (fg_master->ttf_min != 0xFFFFU && fg_slave->ttf_min != 0xFFFFU)
                  ? ((fg_master->ttf_min > fg_slave->ttf_min) ? fg_master->ttf_min : fg_slave->ttf_min)
                  : ((fg_master->ttf_min != 0xFFFFU) ? fg_master->ttf_min : fg_slave->ttf_min);
        /* FC only when both full; DSG if either discharging */
        flags = ((fg_master->flags & fg_slave->flags) & BQ27Z561_FLAG_FC) |
                ((fg_master->flags | fg_slave->flags) & BQ27Z561_FLAG_DSG);
    } else if (m_ok || s_ok) {
        const O1BATT_FG_SAMPLE *g = m_ok ? fg_master : fg_slave;
        /* On 1S2P dual-parallel packs (violin), if one bq27z561 transiently NACKs (e.g. I2C20
         * contention with SC8585 Master), scale the surviving symmetric cell x2 so remaining_mwh
         * does not drop to 50% against Windows battc's cached FullChargedCapacity (40% -> 20% bug)! */
        uint32_t scale = (is_dual_pack && g->dc_mah < 7500U) ? 2U : 1U;
        volt_mv = g->voltage_mv;
        curr_ma = (int32_t)g->current_ma * (int32_t)scale;
        avg_ma  = (int32_t)g->avg_current_ma * (int32_t)scale;
        soc     = g->soc_pct;
        soh     = g->soh_pct;
        rm_mah  = (uint32_t)g->rm_mah  * scale;
        fcc_mah = (uint32_t)g->fcc_mah * scale;
        dc_mah  = (uint32_t)g->dc_mah  * scale;
        temp_dk = g->temp_dk;
        cc      = g->cycle_count;
        tte     = g->tte_min;
        ttf     = g->ttf_min;
        flags   = g->flags;
        if (scale == 2U) {
            eff_topo = O1BATT_TOPO_DUAL_PARALLEL;
        } else if (volt_mv > O1BATT_VOLT_MAX_1S_MV) {
            eff_topo = O1BATT_TOPO_JINGHU_2S;
        } else if (eff_topo == O1BATT_TOPO_AUTO) {
            eff_topo = O1BATT_TOPO_DIJUN_1S;
        }
    } else if (sc && sc->valid && sc->vbat_mv >= 2500U && sc->vbat_mv <= 5200U) {
        /* Emergency SC6601A VBAT_ADC fallback when I2C20 fuel gauge is temporarily unavailable */
        uint32_t ratio = (board_id == O1BATT_BOARD_JINGHU || configured_topo == O1BATT_TOPO_JINGHU_2S) ? 2U : 1U;
        uint32_t cell_mv = sc->vbat_mv;
        eff_topo = (ratio == 2U) ? O1BATT_TOPO_JINGHU_2S
                                 : (is_dual_pack ? O1BATT_TOPO_DUAL_PARALLEL : O1BATT_TOPO_DIJUN_1S);
        volt_mv  = cell_mv * ratio;
        if (cell_mv <= 3300U) soc = 0U;
        else if (cell_mv >= 4350U) soc = 100U;
        else soc = ((cell_mv - 3300U) * 100U) / (4350U - 3300U);
        dc_mah  = (ratio == 2U) ? 6000U : (is_dual_pack ? 10610U : 6100U);
        fcc_mah = dc_mah;
        rm_mah  = (fcc_mah * soc) / 100U;
        temp_dk = (uint32_t)(2732 + sc->die_temp_c * 10);
        curr_ma = (sc->chg_phase >= O1BATT_CHG_STAT_TRICKLE && sc->chg_phase <= O1BATT_CHG_STAT_CV)
                  ? (int32_t)sc->ibat_ma : -(int32_t)sc->ibat_ma;
        avg_ma  = curr_ma;
    }

    if (soc > 100U) soc = 100U;
    if (soh > 100U) soh = 100U;

    series = (eff_topo == O1BATT_TOPO_JINGHU_2S || volt_mv > O1BATT_VOLT_MAX_1S_MV) ? 2U : 1U;
    if (dc_mah == 0U) dc_mah = (fcc_mah > 0U) ? fcc_mah : ((series == 2U) ? 6000U : (is_dual_pack ? 10610U : 6100U));
    if (fcc_mah == 0U) fcc_mah = dc_mah;

    /* Determine Windows BATTERY_STATUS.PowerState flags.
     * CRITICAL: When tablet is sourcing 5V OTG boost to a USB Hub/peripheral (otg_sourcing != 0),
     * VBUS reads ~5V from our OWN boost regulator — NEVER report ON_LINE or CHARGING!
     * Conversely, when Dual SC8585 Charge Pump is actively running (cp_active != 0), SC6601A Buck
     * is paused (sc.online==0) and during soft-start ramp net battery current can briefly be negative
     * — keep ON_LINE | CHARGING steady so the Windows charging icon never flickers! */
    if (sc && sc->valid && !otg_sourcing) {
        sc_online   = sc->online;
        sc_charging = (sc_online && sc->chg_phase >= O1BATT_CHG_STAT_TRICKLE && sc->chg_phase <= O1BATT_CHG_STAT_CV) ? 1U : 0U;
    }
    /* Guard against ghost 5V VBUS / unpowered Hub backfeed when Fuel Gauge shows active discharge
     * and SC6601A draws negligible input current (<50mA) with no active charging phase. */
    if (sc_online && !cp_active && (m_ok || s_ok) && curr_ma < -150 && avg_ma < -150 &&
        sc && sc->valid && sc->ibus_ma < 50U && sc->vbus_mv < 6000U && !sc_charging) {
        sc_online = 0U;
    }
    if (sc_online || (!otg_sourcing && (pmic_chg_det || cp_active)) || curr_ma > 50) {
        pwr |= O1BATT_PWR_ON_LINE;
    }
    fully_charged = (((flags & BQ27Z561_FLAG_FC) != 0U) ||
                     (sc && sc->valid && !otg_sourcing && !cp_active && sc->chg_phase == O1BATT_CHG_STAT_TERM_FULL) ||
                     (soc >= 100U && (pwr & O1BATT_PWR_ON_LINE) != 0U && curr_ma <= 50)) ? 1U : 0U;

    if ((pwr & O1BATT_PWR_ON_LINE) != 0U && !fully_charged && (sc_charging || (!otg_sourcing && cp_active) || curr_ma > 20)) {
        pwr |= O1BATT_PWR_CHARGING;
    } else if ((pwr & O1BATT_PWR_ON_LINE) == 0U || (!fully_charged && !cp_active && curr_ma < -200)) {
        pwr |= O1BATT_PWR_DISCHARGING;
    }
    if ((pwr & O1BATT_PWR_ON_LINE) == 0U && soc <= 5U && (sources & (O1BATT_SRC_FG_MASTER | O1BATT_SRC_FG_SLAVE | O1BATT_SRC_SC6601A)) != 0U) {
        pwr |= O1BATT_PWR_CRITICAL;
    }

    st->abi_version     = O1BATT_ABI_VERSION;
    st->board_id        = board_id;
    st->topology        = eff_topo;
    st->series_cells    = series;
    st->active_sources  = sources;
    st->power_state     = pwr;

    st->voltage_mv      = volt_mv;
    st->current_ma      = curr_ma;
    st->avg_current_ma  = avg_ma;
    st->power_mw        = (int32_t)(((int64_t)curr_ma * (int64_t)volt_mv) / 1000LL);
    st->soc_pct         = soc;
    st->soh_pct         = soh;
    st->remaining_mah   = rm_mah;
    st->full_charge_mah = fcc_mah;
    st->design_mah      = dc_mah;
    st->remaining_mwh   = o1batt_mah_to_mwh(rm_mah,  series, dc_mah);
    st->full_charge_mwh = o1batt_mah_to_mwh(fcc_mah, series, dc_mah);
    st->design_mwh      = o1batt_mah_to_mwh(dc_mah,  series, dc_mah);
    st->temp_dk         = temp_dk;
    st->temp_centi_c    = ((int32_t)temp_dk - 2731) * 10;
    st->cycle_count     = cc;
    st->tte_min         = tte;
    st->ttf_min         = ttf;
    st->fg_flags        = flags;

    if (sc && sc->valid) {
        st->sc_online     = otg_sourcing ? 0U : sc_online;
        st->sc_chg_stat   = otg_sourcing ? O1BATT_CHG_STAT_NONE : sc->chg_phase;
        st->vbus_mv       = sc->vbus_mv;
        st->ibus_ma       = sc->ibus_ma;
        st->sc_vbat_mv    = sc->vbat_mv;
        st->sc_ibat_ma    = sc->ibat_ma;
        st->sc_die_temp_c = sc->die_temp_c;
    } else {
        st->sc_online     = 0U;
        st->sc_chg_stat   = O1BATT_CHG_STAT_NONE;
        st->vbus_mv       = 0U;
        st->ibus_ma       = 0U;
        st->sc_vbat_mv    = 0U;
        st->sc_ibat_ma    = 0U;
        st->sc_die_temp_c = 30;
    }
    st->pmic_chg_det = (!otg_sourcing && pmic_chg_det) ? 1U : 0U;
}

static inline void o1batt_combine_telemetry_ex(
    uint32_t                     board_id,
    uint32_t                     configured_topo,
    const O1BATT_FG_SAMPLE      *fg_master,
    const O1BATT_FG_SAMPLE      *fg_slave,
    const O1BATT_SC6601A_SAMPLE *sc,
    uint32_t                     pmic_chg_det,
    uint32_t                     otg_sourcing,
    O1BATT_STATUS_INFO          *st
) {
    o1batt_combine_telemetry_v3(
        board_id, configured_topo, fg_master, fg_slave, sc, pmic_chg_det, otg_sourcing, 0U, st
    );
}

static inline void o1batt_combine_telemetry(
    uint32_t                     board_id,
    uint32_t                     configured_topo,
    const O1BATT_FG_SAMPLE      *fg_master,
    const O1BATT_FG_SAMPLE      *fg_slave,
    const O1BATT_SC6601A_SAMPLE *sc,
    uint32_t                     pmic_chg_det,
    O1BATT_STATUS_INFO          *st
) {
    o1batt_combine_telemetry_ex(board_id, configured_topo, fg_master, fg_slave, sc, pmic_chg_det, 0U, st);
}

/* =========================================================================
 * 8. SC6601A_PD TCPC (@ I2C6 0x62) — All 4 Southchip Quirks + DRP Pass-Through
 * ========================================================================= */

#define SC6601A_PD_ADDR             0x62U
#define TCPC_REG_VID                0x00U  /* 2B LE = 0x311C */
#define TCPC_REG_PID                0x02U  /* 2B LE = 0x6600 / 0x6610 */
#define TCPC_REG_ALERT              0x10U  /* 2B W1C */
#define TCPC_REG_ALERT_MASK         0x12U  /* 2B */
#define TCPC_REG_PWR_STATUS_MASK    0x14U
#define TCPC_REG_FLT_STATUS_MASK    0x15U
#define TCPC_REG_TCPC_CTRL          0x19U  /* bit0: plug orientation */
#define TCPC_REG_ROLE_CTRL          0x1AU  /* 0x55=DRP 1.5A, 0x0A=Rd/Rd, 0x15=Rp 1.5A */
#define TCPC_REG_PWR_CTRL           0x1CU
#define TCPC_REG_CC_STATUS          0x1DU  /* [5]=Looking4Conn, [4]=ConnectResult(1=Rp), [3:2]=CC2, [1:0]=CC1 */
#define TCPC_REG_PWR_STATUS         0x1EU  /* [2]=VBUS_PRESENT */
#define TCPC_REG_FLT_STATUS         0x1FU
#define TCPC_REG_COMMAND            0x23U  /* 0x33=EnableVbusDet, 0x99=Look4Connection */
#define TCPC_REG_MSG_HDR_INFO       0x2EU  /* Quirk #2: write 0x02 + 2B LE to 0x52 */
#define TCPC_REG_RX_DETECT          0x2FU  /* 0x21=SOP+HardReset */
#define TCPC_REG_RX_BYTE_CNT        0x30U
#define TCPC_REG_RX_FRAME_TYPE      0x31U
#define TCPC_REG_RX_HDR             0x32U  /* 2B LE PD Header (verified from sc660x_get_message!) */
#define TCPC_REG_RX_DATA            0x34U  /* Data objects ONLY (length = RX_BYTE_CNT - 3) */
#define TCPC_REG_TRANSMIT           0x50U  /* 0x30=SOP retry=3, 0x05=HardReset */
#define TCPC_REG_TX_BYTE_CNT        0x51U  /* Quirk #1: single block write [6+4*NDO, hdr_lo, hdr_hi, vdos...] */
#define TCPC_REG_SC_MSG_HDR         0x52U  /* Quirk #2: 2B LE (pr<<8)|(dr<<5) */
#define TCPC_REG_SC_INT_STAT        0x98U
#define TCPC_REG_SC_INT_MASK1       0x99U
#define TCPC_REG_SC_INT_MASK2       0x9BU
#define TCPC_REG_SC_ANA_CTRL1       0xA2U
#define TCPC_REG_SC_ANA_CTRL2       0xA3U
#define TCPC_REG_SC_PRIV_E7         0xE7U
#define TCPC_REG_SC_PRIV_EC         0xECU

#define SC6601A_TCPC_VID            0x311CU
#define SC6601A_TCPC_PID_MASK       0xFFEFU
#define SC6601A_TCPC_PID_BASE       0x6600U

#define TCPC_ALERT_CC_STATUS        0x0001U
#define TCPC_ALERT_POWER_STATUS     0x0002U
#define TCPC_ALERT_RX_STATUS        0x0004U
#define TCPC_ALERT_RX_HARD_RESET    0x0008U
#define TCPC_ALERT_TX_FAILED        0x0010U
#define TCPC_ALERT_TX_DISCARDED     0x0020U
#define TCPC_ALERT_TX_SUCCESS       0x0040U
#define TCPC_ALERT_RX_OVERFLOW      0x0400U

/* USB-PD Control & Data Message Types */
#define PD_CTRL_GOODCRC             0x01U
#define PD_CTRL_ACCEPT              0x03U
#define PD_CTRL_REJECT              0x04U
#define PD_CTRL_PING                0x05U
#define PD_CTRL_PS_RDY              0x06U
#define PD_CTRL_GET_SOURCE_CAP      0x07U
#define PD_CTRL_GET_SINK_CAP        0x08U
#define PD_CTRL_DR_SWAP             0x09U
#define PD_CTRL_SOFT_RESET          0x0DU
#define PD_CTRL_NOT_SUPPORTED       0x10U
#define PD_DATA_SOURCE_CAP          0x01U
#define PD_DATA_REQUEST             0x02U
#define PD_DATA_SINK_CAP            0x04U
#define PD_DATA_ALERT               0x06U
#define PD_DATA_VENDOR_DEFINED_MSG  0x0FU

typedef struct _O1BATT_PD_STATE {
    uint32_t board_id;
    uint32_t drp_mode;              /* O1BATT_DRP_* */
    uint32_t flags;                 /* O1BATT_PD_FLAG_* */
    uint32_t power_role;            /* O1BATT_PD_PR_* */
    uint32_t data_role;             /* O1BATT_PD_DR_* */
    uint32_t orientation;           /* 0=CC1, 1=CC2 */
    uint32_t contract_mv;
    uint32_t contract_ma;
    uint32_t max_sink_ma;           /* Clamped <= O1BATT_MAX_SAFE_ICL_MA */
    uint32_t max_source_ma;         /* Clamped <= board max OTG */
    uint8_t  msg_id;
    uint8_t  initialized;
    uint8_t  otg_boost_on;
    uint8_t  reserved0;
    uint16_t tcpc_vid;
    uint16_t tcpc_pid;
    uint8_t  last_role_ctrl;
    uint8_t  last_cc_status;
    uint8_t  last_pwr_status;
    uint8_t  last_rx_detect;
    uint8_t  spec_rev;              /* 0=PD1.0, 1=PD2.0, 2=PD3.0 (default 2 for PD 3.0) */
} O1BATT_PD_STATE;

/* Optional OTG 5V GPIO callback (real DW APB GPIO6/GPIO7 or mock in host test) */
typedef void (*O1BATT_OTG_GPIO_FN)(void *ctx, uint32_t board_id, int enable);

/* Quirk #3: Southchip DRP CC filter */
static inline void o1batt_pd_filter_cc(uint8_t role_ctrl, uint8_t cc_status, uint8_t *cc1_out, uint8_t *cc2_out) {
    uint8_t cc1 = (uint8_t)(cc_status & 0x03U);
    uint8_t cc2 = (uint8_t)((cc_status >> 2) & 0x03U);
    if ((role_ctrl & 0x40U) != 0U && (cc_status & 0x10U) != 0U && ((uint32_t)cc1 + (uint32_t)cc2 >= 3U)) {
        if (cc1 == 1U) cc1 = 0U;
        if (cc2 == 1U) cc2 = 0U;
    }
    if (cc1_out) *cc1_out = cc1;
    if (cc2_out) *cc2_out = cc2;
}

/* Isolate SC6601A buck charger while external 5V OTG boost drives shared VBUS:
 * - Clears CHG_EN (0x3C[0]=0) so SC6601A buck does NOT sink ~1.2A from our own 5V OTG boost
 *   (prevents VBUS brownout to ~4.51V on unpowered C-to-DP cables / USB Hubs & avoids ~5W loop waste).
 * - Clears VAC_PD (0x08[5]=0) matching stock subpmic_sc6601a_driver.ko sc6601_buckchg_set_otg_en.
 * When OTG turns off (enable_isolate==0), restores CHG_EN=1 (and VAC_PD=1 if no charger Rp). */
static inline int o1batt_sc6601_set_otg_buck_isolate(
    O1BATT_I2C_BUS *bus,
    int enable_isolate,
    int restore_vac_pd,
    uint32_t *blocked_counter
) {
    int rc1, rc2;
    if (!bus) return O1BATT_I2C_ERR_PARAM;
    if (enable_isolate) {
        rc1 = o1batt_sc6601_safe_update_bits(bus, SC6601A_REG_CHG_CTRL, 0x01U, 0x00U, blocked_counter);
        rc2 = o1batt_sc6601_safe_update_bits(bus, SC6601A_REG_HK_CTRL2, 0x20U, 0x00U, blocked_counter);
    } else {
        rc1 = o1batt_sc6601_safe_update_bits(bus, SC6601A_REG_CHG_CTRL, 0x01U, 0x01U, blocked_counter);
        rc2 = restore_vac_pd
              ? o1batt_sc6601_safe_update_bits(bus, SC6601A_REG_HK_CTRL2, 0x20U, 0x20U, blocked_counter)
              : O1BATT_I2C_OK;
    }
    return (rc1 != O1BATT_I2C_OK) ? rc1 : rc2;
}

/* Determine whether the tablet is currently sourcing 5V OTG VBUS to an unpowered USB Hub/peripheral.
 * Partner presenting Rp (CC_STATUS bit 4 == 1) is always an external power source (charger/PD dock). */
static inline uint32_t o1batt_is_otg_sourcing(const O1BATT_PD_STATE *pd, uint32_t otg_gpio_high) {
    uint8_t cc1 = 0U, cc2 = 0U;
    if (!pd) return otg_gpio_high ? 1U : 0U;
    if ((pd->last_cc_status & 0x10U) != 0U) return 0U;
    if (pd->otg_boost_on != 0U || (pd->flags & O1BATT_PD_FLAG_OTG_BOOST_ON) != 0U) return 1U;
    if ((pd->last_pwr_status & 0x10U) != 0U) return 1U; /* TCPC PWR_STATUS bit 4: Sourcing VBUS */
    o1batt_pd_filter_cc(pd->last_role_ctrl, pd->last_cc_status, &cc1, &cc2);
    if ((cc1 == 2U || cc2 == 2U) &&
        (pd->power_role == O1BATT_PD_PR_SOURCE || otg_gpio_high != 0U || (pd->last_role_ctrl & 0x40U) == 0U)) {
        return 1U;
    }
    if (otg_gpio_high != 0U) return 1U;
    return 0U;
}

/* Suppress false charging flicker during OTG Hub detach & 5V VBUS capacitor decay (~2-4s).
 * - When OTG transitions 1->0, arms cooldown (2 polls) and keeps effective_otg=1 on the detach poll
 *   (because SC6601A ADC was sampled just before OTG teardown).
 * - Real charger attachment (Partner Rp on CC bit4, HV VBUS >= 6000mV, or FG charging > 100mA)
 *   cancels cooldown immediately so real charging never delays. */
static inline uint32_t o1batt_eval_otg_effective(
    uint32_t  cur_otg,
    uint32_t  prev_otg,
    uint32_t  cc_status,
    uint32_t  vbus_mv,
    int32_t   fg_pack_ma,
    uint32_t *cooldown_polls
) {
    uint32_t real_charger = (((cc_status & 0x10U) != 0U) ||
                             (vbus_mv >= 6000U) ||
                             (fg_pack_ma > 100)) ? 1U : 0U;
    if (cur_otg) {
        if (cooldown_polls) *cooldown_polls = 2U;
        return 1U;
    }
    if (real_charger) {
        if (cooldown_polls) *cooldown_polls = 0U;
        return 0U;
    }
    if (prev_otg) {
        if (cooldown_polls) *cooldown_polls = 2U;
        return 1U;
    }
    if (cooldown_polls && *cooldown_polls > 0U) {
        (*cooldown_polls)--;
        if (vbus_mv < 2000U) {
            *cooldown_polls = 0U;
            return 0U;
        }
        return 1U;
    }
    return 0U;
}

/* Safe PDO selector with hardware 14V OVP interlock:
 * - ovp14_verified == 0: strictly Fixed 5V ONLY (4500..5500 mV, <= max_sink_ma <= 3000 mA)
 * - ovp14_verified != 0: prefers Fixed 9V (8500..9500 mV, <= max_sink_ma <= 3000 mA) for Buck fast charge,
 *                        falls back to Fixed 5V, and ALWAYS rejects > 9500 mV (12V/15V/20V)! */
static inline int o1batt_pd_select_safe_rdo_ex(
    const uint32_t *pdos, uint32_t pdo_count, uint32_t max_sink_ma, uint32_t ovp14_verified,
    uint32_t *rdo_out, uint32_t *sel_mv_out, uint32_t *sel_ma_out
) {
    uint32_t best5_pos = 0U, best5_mv = 0U, best5_ma = 0U;
    uint32_t best9_pos = 0U, best9_mv = 0U, best9_ma = 0U;
    uint32_t best_pos = 0U, best_mv = 0U, best_ma = 0U, i;

    if (!pdos || pdo_count == 0U || pdo_count > 7U || !rdo_out) return -1;
    if (max_sink_ma == 0U || max_sink_ma > O1BATT_MAX_SAFE_ICL_MA) {
        max_sink_ma = O1BATT_MAX_SAFE_ICL_MA;
    }

    for (i = 0U; i < pdo_count; i++) {
        uint32_t pdo = pdos[i];
        uint32_t supply_type = (pdo >> 30) & 0x03U;
        uint32_t mv, ma, op_ma;
        if (supply_type != 0U) continue; /* Fixed Supply ONLY */
        mv = ((pdo >> 10) & 0x3FFU) * 50U;
        ma = (pdo & 0x3FFU) * 10U;
        if (ma == 0U) continue;
        op_ma = (ma > max_sink_ma) ? max_sink_ma : ma;

        if (mv >= 4500U && mv <= O1BATT_MAX_SAFE_PDO_MV) {
            if (op_ma > best5_ma) {
                best5_pos = i + 1U;
                best5_mv  = mv;
                best5_ma  = op_ma;
            }
        } else if (ovp14_verified && mv >= 8500U && mv <= O1BATT_MAX_SAFE_PDO_9V_MV) {
            if (op_ma > best9_ma) {
                best9_pos = i + 1U;
                best9_mv  = mv;
                best9_ma  = op_ma;
            }
        }
    }

    if (ovp14_verified && best9_pos != 0U) {
        best_pos = best9_pos;
        best_mv  = best9_mv;
        best_ma  = best9_ma;
    } else if (best5_pos != 0U) {
        best_pos = best5_pos;
        best_mv  = best5_mv;
        best_ma  = best5_ma;
    } else {
        return -1;
    }

    {
        uint32_t op_10ma = best_ma / 10U;
        /* ObjectPos[30:28] | USB_Comm_Cap[25]=1 | NoUsbSuspend[24]=1 | OpCurr[19:10] | MaxCurr[9:0] */
        *rdo_out = (best_pos << 28) | (1U << 25) | (1U << 24) | ((op_10ma & 0x3FFU) << 10) | (op_10ma & 0x3FFU);
    }
    if (sel_mv_out) *sel_mv_out = best_mv;
    if (sel_ma_out) *sel_ma_out = best_ma;
    return 0;
}

static inline int o1batt_pd_select_safe_rdo(
    const uint32_t *pdos, uint32_t pdo_count, uint32_t max_sink_ma,
    uint32_t *rdo_out, uint32_t *sel_mv_out, uint32_t *sel_ma_out
) {
    return o1batt_pd_select_safe_rdo_ex(pdos, pdo_count, max_sink_ma, 0U, rdo_out, sel_mv_out, sel_ma_out);
}

/* Silicon-verified SC660X RX message reader (sc660x_get_message):
 * Reads 4-byte burst at 0x30..0x33 [RX_BYTE_CNT, FRAME_TYPE, HDR_LO, HDR_HI] + 0x34.. RX_DATA! */
static inline int o1batt_pd_read_rx_msg(
    O1BATT_I2C_BUS *bus, uint16_t *hdr_out, uint32_t *objs_out, uint8_t *ndo_out
) {
    uint8_t hdr4[4];
    uint8_t rxcnt, ndo, k;
    uint16_t hdr;
    uint8_t clr[2];

    if (!bus || !hdr_out || !ndo_out) return O1BATT_I2C_ERR_PARAM;
    *hdr_out = 0U;
    *ndo_out = 0U;

    if (o1batt_i2c_read_block(bus, SC6601A_PD_ADDR, TCPC_REG_RX_BYTE_CNT, hdr4, 4U) != O1BATT_I2C_OK) {
        return O1BATT_I2C_ERR_ABRT;
    }

    rxcnt = hdr4[0];
    hdr   = (uint16_t)((uint16_t)hdr4[2] | ((uint16_t)hdr4[3] << 8));
    ndo   = (uint8_t)((hdr >> 12) & 0x07U);

    if (rxcnt < 3U) {
        clr[0] = (uint8_t)((TCPC_ALERT_RX_STATUS | TCPC_ALERT_RX_OVERFLOW) & 0xFFU);
        clr[1] = (uint8_t)(((TCPC_ALERT_RX_STATUS | TCPC_ALERT_RX_OVERFLOW) >> 8) & 0xFFU);
        (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
        return O1BATT_I2C_ERR_NOT_READY;
    }

    if (ndo > 0U && rxcnt > 3U && objs_out) {
        uint8_t raw[28];
        uint32_t dbytes = (uint32_t)rxcnt - 3U;
        uint8_t max_obj;
        if (dbytes > 28U) dbytes = 28U;
        if (o1batt_i2c_read_block(bus, SC6601A_PD_ADDR, TCPC_REG_RX_DATA, raw, dbytes) == O1BATT_I2C_OK) {
            max_obj = (uint8_t)(dbytes / 4U);
            if (ndo > max_obj) ndo = max_obj;
            if (ndo > 7U) ndo = 7U;
            for (k = 0U; k < ndo; k++) {
                uint32_t off = 4U * (uint32_t)k;
                objs_out[k] = (uint32_t)raw[off] |
                              ((uint32_t)raw[off + 1U] << 8) |
                              ((uint32_t)raw[off + 2U] << 16) |
                              ((uint32_t)raw[off + 3U] << 24);
            }
        } else {
            ndo = 0U;
        }
    } else if (ndo > 0U && rxcnt <= 3U) {
        ndo = 0U;
    }

    /* Immediately release RX buffer via W1C ALERT (RX_STATUS | RX_OVERFLOW) */
    clr[0] = (uint8_t)((TCPC_ALERT_RX_STATUS | TCPC_ALERT_RX_OVERFLOW) & 0xFFU);
    clr[1] = (uint8_t)(((TCPC_ALERT_RX_STATUS | TCPC_ALERT_RX_OVERFLOW) >> 8) & 0xFFU);
    (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);

    *hdr_out = hdr;
    *ndo_out = ndo;
    return O1BATT_I2C_OK;
}

/* Quirk #2: Southchip SetMsgHeader dual-write (EXACT match to sc660x_set_msg_header:
 * reg 0x2E MUST ALWAYS be 0x02 (PD_REV_2_0), and reg 0x52 gets (pr<<8)|(dr<<5)!) */
static inline int o1batt_pd_set_msg_header_rev(O1BATT_I2C_BUS *bus, uint32_t pr, uint32_t dr, uint8_t spec_rev) {
    uint16_t hdr = (uint16_t)(((pr & 1U) << 8) | ((dr & 1U) << 5));
    uint8_t b[2];
    int rc;
    uint8_t rev_reg = (spec_rev >= 2U) ? 0x04U : 0x02U;
    b[0] = (uint8_t)(hdr & 0xFFU);
    b[1] = (uint8_t)((hdr >> 8) & 0xFFU);
    /* Quirk #2: Southchip SC6601A reg 0x2E MUST ALWAYS be 0x02 (exact match to sc660x_set_msg_header:
     * on SC6601A, 0x2E is the 2-bit PD_REV register where 0x02 = PD 3.0, while 0x52 carries (pr<<8)|(dr<<5)!).
     * Writing 0x04/0x0C to 0x2E sets bits[1:0]=00 (PD 1.0) and breaks PD 3.0 APDO negotiation! */
    (void)rev_reg;
    rc = o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_MSG_HDR_INFO, 0x02U);
    if (rc != O1BATT_I2C_OK) return rc;
    return o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_SC_MSG_HDR, b, 2U);
}

static inline int o1batt_pd_set_msg_header(O1BATT_I2C_BUS *bus, uint32_t pr, uint32_t dr) {
    return o1batt_pd_set_msg_header_rev(bus, pr, dr, 2U);
}

/* Quirk #1: Southchip TX_BYTE_CNT = 6 + 4*NDO in single block write to 0x51 */
static inline int o1batt_pd_send_msg(
    O1BATT_I2C_BUS *bus, O1BATT_PD_STATE *pd, uint8_t msg_type, const uint32_t *vdos, uint8_t ndo
) {
    uint8_t buf[3 + 28];
    uint16_t hdr;
    uint8_t i, srev;
    int rc;

    if (!bus || !pd || ndo > 7U) return O1BATT_I2C_ERR_PARAM;
    /* NOTE: SC6601A hardware Auto-GoodCRC is fixed to PD Rev 2.0 (0x2E=0x02 per sc660x_set_msg_header).
     * For standard Sink REQUEST/Get_Source_Cap use pd->spec_rev (default 1 = PD 2.0 unless explicitly raised to 2
     * after contract active for PD 3.0 UVDM). Wait: PD 3.0 chargers accept PD 2.0 REQUEST cleanly and also
     * accept PD 3.0 VDM/REQUEST when SpecRev matches! */
    srev = (pd->spec_rev == 2U) ? 2U : 1U;
    hdr = (uint16_t)((msg_type & 0x1FU) |
                     ((pd->data_role & 1U) << 5) |
                     (((uint16_t)srev & 3U) << 6) |
                     ((pd->power_role & 1U) << 8) |
                     (((uint16_t)pd->msg_id & 7U) << 9) |
                     (((uint16_t)ndo & 7U) << 12));
    pd->msg_id = (uint8_t)((pd->msg_id + 1U) & 7U);

    buf[0] = (uint8_t)(6U + 4U * ndo); /* Quirk #1: +4 CRC bytes! */
    buf[1] = (uint8_t)(hdr & 0xFFU);
    buf[2] = (uint8_t)((hdr >> 8) & 0xFFU);
    for (i = 0U; i < ndo; i++) {
        uint32_t v = vdos[i];
        buf[3U + 4U * i + 0U] = (uint8_t)(v & 0xFFU);
        buf[3U + 4U * i + 1U] = (uint8_t)((v >> 8) & 0xFFU);
        buf[3U + 4U * i + 2U] = (uint8_t)((v >> 16) & 0xFFU);
        buf[3U + 4U * i + 3U] = (uint8_t)((v >> 24) & 0xFFU);
    }

    rc = o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_TX_BYTE_CNT, buf, (uint32_t)(3U + 4U * ndo));
    if (rc != O1BATT_I2C_OK) return rc;
    return o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_TRANSMIT, (srev >= 2U) ? 0x20U : 0x30U);
}

/* Quirk #4: Non-destructive TCPC probe & init (preserves active o1dp contract!) */
static inline int o1batt_pd_probe_and_init(O1BATT_I2C_BUS *bus, O1BATT_PD_STATE *pd) {
    uint16_t vid = 0U, pid = 0U;
    uint8_t rx_det = 0U, cc = 0U, pwr = 0U, role = 0U;
    uint8_t b2[2];

    if (!bus || !pd) return O1BATT_I2C_ERR_PARAM;
    if (o1batt_i2c_read_le16(bus, SC6601A_PD_ADDR, TCPC_REG_VID, &vid) != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_le16(bus, SC6601A_PD_ADDR, TCPC_REG_PID, &pid) != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;

    pd->tcpc_vid = vid;
    pd->tcpc_pid = pid;
    if (vid != SC6601A_TCPC_VID || (pid & SC6601A_TCPC_PID_MASK) != SC6601A_TCPC_PID_BASE) {
        return O1BATT_I2C_ERR_NOT_READY;
    }

    (void)o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_RX_DETECT,  &rx_det);
    (void)o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_CC_STATUS,  &cc);
    (void)o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_PWR_STATUS, &pwr);
    (void)o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL,  &role);
    pd->last_rx_detect  = rx_det;
    pd->last_cc_status  = cc;
    pd->last_pwr_status = pwr;
    pd->last_role_ctrl  = role;

    /* Coexistence guard: ONLY preserve o1dp contract if genuinely attached as Sink seeing partner Rp
     * (cc & 0x10 != 0). Do NOT treat UEFI's forced OTG ROLE=0x15 + CC=0x01 (Ra) + VBUS as DP_PRESERVED! */
    if ((rx_det & 0x21U) == 0x21U && (cc & 0x10U) != 0U && (cc & 0x0FU) != 0U && (pwr & 0x04U) != 0U) {
        pd->flags |= (O1BATT_PD_FLAG_ATTACHED | O1BATT_PD_FLAG_DP_PRESERVED);
        pd->initialized = 1U;
        return O1BATT_I2C_OK;
    }

    /* Full Southchip Quirk #4 initialization sequence (no destructive soft reset) */
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_SC_PRIV_E7, 0x4EU);
    b2[0] = 0x00U; b2[1] = 0x64U;
    (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_SC_PRIV_EC, b2, 2U);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x0AU);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_COMMAND,   0x33U); /* EnableVbusDet */
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_SC_ANA_CTRL1, 0x04U);
    b2[0] = 0x4AU; b2[1] = 0x01U;
    (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_SC_ANA_CTRL2, b2, 2U);
    b2[0] = 0xFFU; b2[1] = 0xFFU;
    (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_ALERT, b2, 2U);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_SC_INT_STAT,  0xFFU);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_FLT_STATUS,   0xFFU);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_PWR_STATUS_MASK, 0x04U);
    b2[0] = 0x7FU; b2[1] = 0x06U;
    (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_ALERT_MASK, b2, 2U);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_FLT_STATUS_MASK, 0x82U);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_SC_INT_MASK1, 0x02U);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_SC_INT_MASK2, 0x20U);
    (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_RX_DETECT, 0x21U);

    if (pd->drp_mode == O1BATT_DRP_FORCE_SINK ||
        (pd->board_id == O1BATT_BOARD_VIOLIN && (pwr & 0x04U) != 0U &&
         (cc & 0x10U) == 0U && (cc & 0x03U) != 2U && ((cc >> 2) & 0x03U) != 2U)) {
        /* Force Rd/Rd Sink immediately when booted plugged in under UEFI ROLE=0x15 (no replug needed!) */
        (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x0AU);
    } else {
        (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x55U);
        (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_COMMAND,   0x99U);
    }

    pd->initialized = 1U;
    return O1BATT_I2C_OK;
}

/* Single polling step of the USB-C PD DRP & Pass-Through Charging state machine */
static inline int o1batt_pd_step(
    O1BATT_I2C_BUS    *bus,
    O1BATT_PD_STATE   *pd,
    uint32_t           vbus_mv,
    uint32_t           soc_pct,
    uint32_t           batt_temp_dk,
    O1BATT_OTG_GPIO_FN otg_gpio_fn,
    void              *otg_ctx
) {
    uint8_t role = 0U, cc = 0U, pwr = 0U, cc1 = 0U, cc2 = 0U;
    uint16_t alert = 0U;
    uint32_t was_attached;
    uint8_t b2[2];

    if (!bus || !pd) return O1BATT_I2C_ERR_PARAM;
    if (!pd->initialized) {
        int rc = o1batt_pd_probe_and_init(bus, pd);
        if (rc != O1BATT_I2C_OK) return rc;
    }

    if (o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL,  &role) != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_CC_STATUS,  &cc)   != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if (o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_PWR_STATUS, &pwr)  != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    (void)o1batt_i2c_read_le16(bus, SC6601A_PD_ADDR, TCPC_REG_ALERT, &alert);

    pd->last_role_ctrl  = role;
    pd->last_cc_status  = cc;
    pd->last_pwr_status = pwr;

    o1batt_pd_filter_cc(role, cc, &cc1, &cc2);

    /* Case 1: Detached (or still looking for connection) */
    if ((cc & 0x20U) != 0U || (cc1 == 0U && cc2 == 0U)) {
        /* Clear UEFI-forced OTG 5V boost once when detached so cold-socket C-to-C chargers can attach! */
        if (pd->otg_boost_on || !pd->reserved0) {
            if (otg_gpio_fn) otg_gpio_fn(otg_ctx, pd->board_id, 0);
            pd->otg_boost_on = 0U;
            pd->reserved0    = 1U; /* uefi_otg_cleared */
        }
        if ((pd->flags & O1BATT_PD_FLAG_ATTACHED) != 0U) {
            pd->flags &= ~(O1BATT_PD_FLAG_ATTACHED | O1BATT_PD_FLAG_CONTRACT_ACTIVE |
                           O1BATT_PD_FLAG_PASSTHRU_ACTIVE | O1BATT_PD_FLAG_OTG_BOOST_ON |
                           O1BATT_PD_FLAG_DR_SWAP_DONE | O1BATT_PD_FLAG_DP_PRESERVED);
            pd->contract_mv = 0U;
            pd->contract_ma = 0U;
            if (pd->drp_mode == O1BATT_DRP_FORCE_SINK) {
                (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x0AU);
            } else {
                (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x55U);
                (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_COMMAND,   0x99U);
            }
        } else if ((cc & 0x20U) == 0U && pd->drp_mode != O1BATT_DRP_FORCE_SINK && role != 0x55U) {
            /* Booted unplugged with non-DRP ROLE_CTRL: re-arm DRP LOOK4CONNECTION for hot-plugged C-to-C chargers! */
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x55U);
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_COMMAND,   0x99U);
        }
        return O1BATT_I2C_OK;
    }

    /* Attached: determine orientation */
    was_attached = (pd->flags & O1BATT_PD_FLAG_ATTACHED);
    pd->orientation = (cc2 > cc1) ? 1U : 0U;
    pd->flags |= O1BATT_PD_FLAG_ATTACHED;
    pd->flags &= ~O1BATT_PD_FLAG_VBUS_GUARD_TRIP;

    /* Case 2: Branch A — Partner presents Rp (CONNECT_RESULT bit4 == 1): Charger or PD Dock! */
    if ((cc & 0x10U) != 0U) {
        /* CRITICAL: Immediately turn off UEFI-forced OTG 5V boost (even if already attached on boot!) */
        if (pd->otg_boost_on || !was_attached || !pd->reserved0) {
            if (otg_gpio_fn) otg_gpio_fn(otg_ctx, pd->board_id, 0);
            pd->otg_boost_on = 0U;
            pd->reserved0    = 1U; /* uefi_otg_cleared */
            pd->flags &= ~O1BATT_PD_FLAG_OTG_BOOST_ON;
        }

        if ((pd->flags & O1BATT_PD_FLAG_DP_PRESERVED) == 0U && pd->power_role != O1BATT_PD_PR_SINK) {
            pd->power_role = O1BATT_PD_PR_SINK;
            pd->data_role  = O1BATT_PD_DR_UFP;
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x0AU);
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_TCPC_CTRL, (uint8_t)(pd->orientation & 1U));
            (void)o1batt_pd_set_msg_header(bus, O1BATT_PD_PR_SINK, O1BATT_PD_DR_UFP);
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_RX_DETECT, 0x21U);
        } else if ((pd->flags & O1BATT_PD_FLAG_DP_PRESERVED) == 0U && (role & 0x40U) != 0U) {
            pd->power_role = O1BATT_PD_PR_SINK;
            pd->data_role  = O1BATT_PD_DR_UFP;
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x0AU);
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_TCPC_CTRL, (uint8_t)(pd->orientation & 1U));
            (void)o1batt_pd_set_msg_header(bus, O1BATT_PD_PR_SINK, O1BATT_PD_DR_UFP);
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_RX_DETECT, 0x21U);
        }

        /* Handle partner Hard Reset cleanly: reset msg_id=0 and contract state */
        if ((alert & TCPC_ALERT_RX_HARD_RESET) != 0U) {
            pd->msg_id = 0U;
            pd->flags &= ~(O1BATT_PD_FLAG_CONTRACT_ACTIVE | O1BATT_PD_FLAG_PPS_ACTIVE | O1BATT_PD_FLAG_DR_SWAP_DONE);
            pd->data_role = O1BATT_PD_DR_UFP;
            (void)o1batt_pd_set_msg_header(bus, O1BATT_PD_PR_SINK, O1BATT_PD_DR_UFP);
        }

        /* Process incoming USB-PD message if RX_STATUS alert set (using verified 0x30..0x33 + 0x34 layout) */
        if ((alert & TCPC_ALERT_RX_STATUS) != 0U) {
            uint16_t hdr = 0U;
            uint32_t pdos[7];
            uint8_t  ndo = 0U;
            if (o1batt_pd_read_rx_msg(bus, &hdr, pdos, &ndo) == O1BATT_I2C_OK) {
                uint8_t type = (uint8_t)(hdr & 0x1FU);

                if (ndo > 0U && type == PD_DATA_SOURCE_CAP) {
                    uint32_t rdo = 0U, smv = 0U, sma = 0U;
                    uint32_t ovp14_ok = ((pd->flags & O1BATT_PD_FLAG_OVP14_VERIFIED) != 0U) ? 1U : 0U;
                    if (o1batt_pd_select_safe_rdo_ex(pdos, ndo, pd->max_sink_ma, ovp14_ok, &rdo, &smv, &sma) == 0) {
                        if (o1batt_pd_send_msg(bus, pd, PD_DATA_REQUEST, &rdo, 1U) == O1BATT_I2C_OK) {
                            pd->contract_mv = smv;
                            pd->contract_ma = sma;
                        }
                    }
                } else if (ndo == 0U && type == PD_CTRL_PS_RDY) {
                    pd->flags |= O1BATT_PD_FLAG_CONTRACT_ACTIVE;
                    /* Pass-through charging: request DR_Swap (0x09) to become USB Host (DFP) while Sink! */
                    if ((pd->drp_mode == O1BATT_DRP_AUTO || pd->drp_mode == O1BATT_DRP_SINK_HOST_PASSTHRU) &&
                        pd->data_role == O1BATT_PD_DR_UFP &&
                        (pd->flags & O1BATT_PD_FLAG_DR_SWAP_DONE) == 0U) {
                        (void)o1batt_pd_send_msg(bus, pd, PD_CTRL_DR_SWAP, NULL, 0U);
                    }
                } else if (ndo == 0U && type == PD_CTRL_ACCEPT) {
                    if ((pd->flags & O1BATT_PD_FLAG_CONTRACT_ACTIVE) != 0U &&
                        pd->data_role == O1BATT_PD_DR_UFP &&
                        (pd->drp_mode == O1BATT_DRP_AUTO || pd->drp_mode == O1BATT_DRP_SINK_HOST_PASSTHRU)) {
                        /* DR_Swap accepted -> Sink (charging) + DFP (USB Host)! */
                        pd->data_role = O1BATT_PD_DR_DFP;
                        pd->flags |= (O1BATT_PD_FLAG_PASSTHRU_ACTIVE | O1BATT_PD_FLAG_DR_SWAP_DONE);
                        (void)o1batt_pd_set_msg_header(bus, O1BATT_PD_PR_SINK, O1BATT_PD_DR_DFP);
                    }
                } else if (ndo == 0U && type == PD_CTRL_DR_SWAP) {
                    /* Partner initiated DR_Swap: accept if switching to DFP while Sink */
                    if (pd->data_role == O1BATT_PD_DR_UFP) {
                        (void)o1batt_pd_send_msg(bus, pd, PD_CTRL_ACCEPT, NULL, 0U);
                        pd->data_role = O1BATT_PD_DR_DFP;
                        pd->flags |= (O1BATT_PD_FLAG_PASSTHRU_ACTIVE | O1BATT_PD_FLAG_DR_SWAP_DONE);
                        (void)o1batt_pd_set_msg_header(bus, O1BATT_PD_PR_SINK, O1BATT_PD_DR_DFP);
                    } else {
                        (void)o1batt_pd_send_msg(bus, pd, PD_CTRL_REJECT, NULL, 0U);
                    }
                } else if (ndo == 0U && type == PD_CTRL_GET_SINK_CAP) {
                    uint32_t snk_pdo = 0x0A01912CU; /* Fixed 5V/3A, DRP/USB_Comm/DRD */
                    (void)o1batt_pd_send_msg(bus, pd, PD_DATA_SINK_CAP, &snk_pdo, 1U);
                } else if (ndo == 0U && type == PD_CTRL_SOFT_RESET) {
                    pd->msg_id = 0U;
                    (void)o1batt_pd_send_msg(bus, pd, PD_CTRL_ACCEPT, NULL, 0U);
                } else if (ndo == 0U && type != PD_CTRL_GOODCRC && type != PD_CTRL_PING &&
                           type != PD_CTRL_REJECT && type != PD_CTRL_NOT_SUPPORTED) {
                    (void)o1batt_pd_send_msg(bus, pd, PD_CTRL_NOT_SUPPORTED, NULL, 0U);
                }
            }
            alert &= (uint16_t)(~(TCPC_ALERT_RX_STATUS | TCPC_ALERT_RX_OVERFLOW));
        }
        /* Clear handled alerts (W1C) */
        if (alert != 0U) {
            b2[0] = (uint8_t)(alert & 0xFFU);
            b2[1] = (uint8_t)((alert >> 8) & 0xFFU);
            (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_ALERT, b2, 2U);
        }
        return O1BATT_I2C_OK;
    }

    /* Case 3: Branch B — Partner presents Rd (CONNECT_RESULT == 0, cc1/cc2 == 2): Bus-powered USB peripheral! */
    if (cc1 != 2U && cc2 != 2U) {
        /* Stuck in UEFI forced Rp (ROLE=0x15) with Ra/no-Rd device: exit ROLE=0x15 cleanly! */
        if ((role & 0x40U) == 0U && pd->drp_mode != O1BATT_DRP_FORCE_SINK) {
            if ((pwr & 0x04U) != 0U) {
                /* External VBUS already present (booted plugged in): switch to Sink Rd/Rd immediately! */
                if (otg_gpio_fn) otg_gpio_fn(otg_ctx, pd->board_id, 0);
                pd->otg_boost_on = 0U;
                pd->reserved0    = 1U;
                pd->flags &= ~(O1BATT_PD_FLAG_OTG_BOOST_ON | O1BATT_PD_FLAG_DP_PRESERVED);
                (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x0AU);
            } else {
                /* No VBUS and no Rd device: re-arm DRP LOOK4CONNECTION */
                (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x55U);
                (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_COMMAND,   0x99U);
            }
        }
        return O1BATT_I2C_OK; /* Ignore Ra-only (e-marked cable without device) */
    }
    if (pd->drp_mode == O1BATT_DRP_FORCE_SINK) {
        if (pd->otg_boost_on) {
            if (otg_gpio_fn) otg_gpio_fn(otg_ctx, pd->board_id, 0);
            pd->otg_boost_on = 0U;
            pd->flags &= ~O1BATT_PD_FLAG_OTG_BOOST_ON;
        }
        return O1BATT_I2C_OK;
    }

    /* Safety guard before asserting 5V OTG boost: no live external VBUS, sufficient SoC, safe temp */
    if (!pd->otg_boost_on) {
        if (vbus_mv >= O1BATT_OTG_VBUS_GUARD_MV || soc_pct <= O1BATT_OTG_MIN_SOC_PCT ||
            batt_temp_dk > O1BATT_JEITA_WARM_MAX_DK) {
            pd->flags |= O1BATT_PD_FLAG_VBUS_GUARD_TRIP;
            return O1BATT_I2C_OK;
        }
        {
            uint32_t board_max_otg = (pd->board_id == O1BATT_BOARD_DIJUN)
                                     ? O1BATT_MAX_SAFE_OTG_MA_DIJUN
                                     : O1BATT_MAX_SAFE_OTG_MA_JINGHU;
            uint32_t src_ma = (pd->max_source_ma > 0U && pd->max_source_ma < board_max_otg)
                              ? pd->max_source_ma : board_max_otg;
            uint32_t src_pdo = (100U << 10) | ((src_ma / 10U) & 0x3FFU); /* Fixed 5V */

            pd->power_role = O1BATT_PD_PR_SOURCE;
            pd->data_role  = O1BATT_PD_DR_DFP;
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL, 0x15U); /* Rp 1.5A */
            (void)o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_TCPC_CTRL, (uint8_t)(pd->orientation & 1U));
            (void)o1batt_pd_set_msg_header(bus, O1BATT_PD_PR_SOURCE, O1BATT_PD_DR_DFP);
            /* Isolate SC6601A buck (CHG_EN=0, VAC_PD=0) BEFORE asserting 5V OTG boost so VBUS stays clean 5.0V */
            (void)o1batt_sc6601_set_otg_buck_isolate(bus, 1, 0, NULL);
            if (otg_gpio_fn) otg_gpio_fn(otg_ctx, pd->board_id, 1);
            pd->otg_boost_on = 1U;
            pd->contract_mv  = 5000U;
            pd->contract_ma  = src_ma;
            pd->flags |= O1BATT_PD_FLAG_OTG_BOOST_ON;
            (void)o1batt_pd_send_msg(bus, pd, PD_DATA_SOURCE_CAP, &src_pdo, 1U);
        }
    }

    if (alert != 0U) {
        b2[0] = (uint8_t)(alert & 0xFFU);
        b2[1] = (uint8_t)((alert >> 8) & 0xFFU);
        (void)o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_ALERT, b2, 2U);
    }
    return O1BATT_I2C_OK;
}

/* =========================================================================
 * 8B. PD 3.0 PPS APDO Selection, RDO Encoding & Closed-Loop Step Engine
 * ========================================================================= */

typedef struct _O1BATT_PPS_APDO {
    uint32_t obj_pos;   /* 1-based PDO index (1..7) */
    uint32_t min_mv;    /* APDO min voltage in mV */
    uint32_t max_mv;    /* APDO max voltage in mV */
    uint32_t max_ma;    /* APDO max current in mA */
    uint32_t raw_pdo;
} O1BATT_PPS_APDO;

/* USB-PD 3.0 PPS RDO encoder (Table 6-22):
 *   [30:28] Object Position (1..7)
 *   [25]    USB Communications Capable = 1
 *   [24]    No USB Suspend = 1
 *   [19:9]  Output Voltage in 20 mV units
 *   [6:0]   Operating Current in 50 mA units */
static inline uint32_t o1batt_pd_encode_pps_rdo(uint32_t obj_pos, uint32_t req_mv, uint32_t req_ma) {
    uint32_t v20 = (req_mv / 20U) & 0x7FFU;
    uint32_t i50 = (req_ma / 50U) & 0x7FU;
    if (obj_pos < 1U) obj_pos = 1U;
    if (obj_pos > 7U) obj_pos = 7U;
    if (i50 < 20U) i50 = 20U; /* >= 1000 mA minimum PPS request */
    return ((obj_pos & 7U) << 28) | (1U << 25) | (1U << 24) | (v20 << 9) | i50;
}

/* Select best PPS APDO for requested CP ratio (2 = 2:1 [5..11V], 4 = 4:1 [15..20V]).
 * Returns 0 if a matching APDO was found, -1 otherwise. */
static inline int o1batt_pd_select_pps_apdo(
    const uint32_t *pdos, uint32_t ndo, uint32_t target_ratio, O1BATT_PPS_APDO *out
) {
    uint32_t i;
    int found = 0;
    O1BATT_PPS_APDO best;

    if (!pdos || !out || ndo == 0U) return -1;
    best.obj_pos = 0U; best.min_mv = 0U; best.max_mv = 0U; best.max_ma = 0U; best.raw_pdo = 0U;

    for (i = 0U; i < ndo && i < 7U; i++) {
        uint32_t pdo = pdos[i];
        uint32_t ptype = (pdo >> 30) & 3U;
        uint32_t apdo_type = (pdo >> 28) & 3U;
        uint32_t min_mv, max_mv, max_ma;

        if (ptype != 3U || apdo_type != 0U) continue; /* Not SPR PPS APDO */
        min_mv = ((pdo >> 8) & 0xFFU) * 100U;
        max_mv = ((pdo >> 17) & 0xFFU) * 100U;
        max_ma = (pdo & 0x7FU) * 50U;
        if (max_ma < 2000U || max_mv <= min_mv) continue;

        if (target_ratio == 4U) {
            if (max_mv < 16000U || min_mv > 16000U) continue;
        } else {
            /* 2:1 mode needs ~8.0V..10.5V range */
            if (max_mv < 9000U || min_mv > 8000U) continue;
        }

        /* Prefer highest current, then narrowest voltage range that covers target */
        if (!found || max_ma > best.max_ma ||
            (max_ma == best.max_ma && target_ratio == 2U && max_mv < best.max_mv) ||
            (max_ma == best.max_ma && target_ratio == 4U && max_mv > best.max_mv)) {
            best.obj_pos = i + 1U;
            best.min_mv  = min_mv;
            best.max_mv  = max_mv;
            best.max_ma  = max_ma;
            best.raw_pdo = pdo;
            found = 1;
        }
    }

    if (!found) return -1;
    *out = best;
    return 0;
}

/* Closed-loop PPS voltage/current step calculation (pure integer, unit-testable):
 *   - Enforces VBAT_MAX (4450mV), CV taper (>4380mV), IBUS cap, IBAT cap, and APDO bounds.
 *   - Voltage steps are quantized to 20mV (PD 3.0 PPS granularity) with bounded slew (+100mV / -200mV).
 *   - Returns 1 if CP should stay active (updating *next_mv / *next_ma), or 0 if CV taper / safety stop reached. */
static inline int o1batt_cp_compute_pps_step(
    uint32_t ratio,           /* 2 or 4 */
    uint32_t vbat_mv,
    int32_t  ibat_ma,         /* Pack charging current (>0 charging) */
    uint32_t cp_ibus_ma,      /* Total CP IBUS (master + slave) */
    uint32_t apdo_min_mv,
    uint32_t apdo_max_mv,
    uint32_t apdo_max_ma,
    uint32_t max_ibus_cap_ma,
    uint32_t max_ibat_cap_ma,
    uint32_t cur_req_mv,
    uint32_t *next_mv_out,
    uint32_t *next_ma_out
) {
    uint32_t v_min, v_max, i_target, v_next;
    uint32_t eff_ibat_cap = max_ibat_cap_ma;

    if (!next_mv_out || !next_ma_out || (ratio != 2U && ratio != 4U)) return 0;
    if (vbat_mv >= O1BATT_CP_VBAT_MAX_MV) return 0; /* Hard VBAT ceiling reached */

    /* Effective voltage window (accounts for ~0.26 ohm cable + connector drop at up to 6A) */
    v_min = ratio * vbat_mv + (ratio == 4U ? 200U : 100U);
    if (v_min < apdo_min_mv) v_min = apdo_min_mv;
    v_max = (ratio == 4U) ? O1BATT_CP_MAX_PPS_4TO1_MV : O1BATT_CP_MAX_PPS_2TO1_MV;
    if (v_max > apdo_max_mv) v_max = apdo_max_mv;
    /* Guard against excessive VBUS overshoot above ratio*VBAT while allowing cable IR drop at 6A */
    {
        uint32_t v_headroom = ratio * vbat_mv + (ratio == 4U ? 3600U : 2600U);
        if (v_max > v_headroom) v_max = v_headroom;
    }
    if (v_max < v_min) v_max = v_min;

    /* Effective current limit */
    i_target = apdo_max_ma;
    if (i_target > O1BATT_CP_MAX_IBUS_MA) i_target = O1BATT_CP_MAX_IBUS_MA;
    if (max_ibus_cap_ma > 0U && i_target > max_ibus_cap_ma) i_target = max_ibus_cap_ma;
    if (i_target < 1500U) i_target = 1500U;

    /* CV taper: above 4380mV, linearly taper IBAT cap down toward 2500mA at 4450mV */
    if (vbat_mv >= O1BATT_CP_VBAT_CV_START_MV) {
        uint32_t rem_mv = O1BATT_CP_VBAT_MAX_MV - vbat_mv; /* 1..70 mV */
        uint32_t cv_cap = 2500U + ((eff_ibat_cap > 2500U) ? (((eff_ibat_cap - 2500U) * rem_mv) / 70U) : 0U);
        if (cv_cap < eff_ibat_cap) eff_ibat_cap = cv_cap;
    }

    v_next = (cur_req_mv >= v_min) ? cur_req_mv : v_min;

    /* Closed-loop step:
     *   - If VBAT near ceiling (>=4420mV) or IBAT > eff_ibat_cap + 300mA or IBUS > i_target + 150mA: step DOWN.
     *   - Else if IBAT < eff_ibat_cap - 400mA and IBUS < i_target - 250mA: step UP smoothly.
     *   - Otherwise hold steady. */
    if (vbat_mv >= 4420U || (ibat_ma > 0 && (uint32_t)ibat_ma > eff_ibat_cap + 300U) || cp_ibus_ma > i_target + 150U) {
        uint32_t dec = (ratio == 4U) ? 100U : 60U;
        v_next = (v_next > v_min + dec) ? (v_next - dec) : v_min;
    } else if ((ibat_ma < 0 || (uint32_t)ibat_ma + 400U < eff_ibat_cap) && (cp_ibus_ma + 250U < i_target)) {
        int far_low = ((cp_ibus_ma + 1000U < i_target) && (ibat_ma < 0 || (uint32_t)ibat_ma + 2000U < eff_ibat_cap));
        uint32_t inc = (ratio == 4U) ? (far_low ? 120U : 60U) : (far_low ? 80U : 40U);
        v_next = (v_next + inc <= v_max) ? (v_next + inc) : v_max;
    }

    /* Quantize to PD 3.0 PPS 20mV / 50mA steps */
    v_next   = (v_next / 20U) * 20U;
    i_target = (i_target / 50U) * 50U;
    if (v_next < apdo_min_mv) v_next = ((apdo_min_mv + 19U) / 20U) * 20U;
    if (v_next > apdo_max_mv) v_next = (apdo_max_mv / 20U) * 20U;

    *next_mv_out = v_next;
    *next_ma_out = i_target;
    return 1;
}

/* Pure-integer auto-CP thermal, JEITA & VBAT safety gate with anti-oscillation hysteresis.
 * Returns O1BATT_CP_EXIT_NONE (0) when safe to enter/continue CP, or O1BATT_CP_EXIT_* otherwise.
 * Outputs *ibus_derate_pct_out in {100, 65, 50} for smooth pre-cutoff SC8585 thermal throttling. */
static inline uint32_t o1batt_cp_eval_safety_gate(
    int       cp_active,
    uint32_t  vbat_mv,
    uint32_t  batt_temp_dk,
    uint32_t  jeita_zone,
    uint32_t  cp_max_tdie_c,
    int32_t   sc_tdie_c,
    uint32_t *vbat_latched_full,
    uint32_t *thermal_latched,
    uint32_t *ibus_derate_pct_out
) {
    uint32_t derate = 100U;

    if (ibus_derate_pct_out) *ibus_derate_pct_out = 100U;

    /* 1. Hard VBAT ceiling & full-charge hysteresis */
    if (vbat_mv == 0U || vbat_mv >= O1BATT_CP_VBAT_MAX_MV) {
        if (vbat_latched_full) *vbat_latched_full = 1U;
        return O1BATT_CP_EXIT_VBAT_FULL;
    }
    if (!cp_active && vbat_latched_full && *vbat_latched_full) {
        if (vbat_mv > O1BATT_CP_VBAT_RESUME_MV) {
            return O1BATT_CP_EXIT_VBAT_FULL;
        }
        *vbat_latched_full = 0U;
    }

    /* 2. Battery JEITA zone & thermal hysteresis (stop outside 10..45C, resume inside 12..42C) */
    if (jeita_zone != O1BATT_JEITA_NORMAL) {
        if (thermal_latched) *thermal_latched = 1U;
        return O1BATT_CP_EXIT_JEITA;
    }
    if (!cp_active && thermal_latched && *thermal_latched) {
        if (batt_temp_dk < O1BATT_CP_BATT_TEMP_MIN_RES_DK ||
            batt_temp_dk > O1BATT_CP_BATT_TEMP_MAX_RES_DK) {
            return O1BATT_CP_EXIT_JEITA;
        }
    }

    /* 3. SC8585 & SC6601A die thermal protection + hysteresis + soft pre-cutoff derating */
    if (cp_max_tdie_c >= O1BATT_CP_TDIE_MAX_C || sc_tdie_c >= O1BATT_CP_SC6601_TDIE_MAX_C) {
        if (thermal_latched) *thermal_latched = 1U;
        return O1BATT_CP_EXIT_TDIE_HOT;
    }
    if (!cp_active && thermal_latched && *thermal_latched) {
        if (cp_max_tdie_c > O1BATT_CP_TDIE_RESUME_C || sc_tdie_c > O1BATT_CP_SC6601_TDIE_RESUME_C) {
            return O1BATT_CP_EXIT_TDIE_HOT;
        }
        *thermal_latched = 0U;
    }
    if (!cp_active && sc_tdie_c > O1BATT_CP_SC6601_TDIE_RESUME_C) {
        return O1BATT_CP_EXIT_TDIE_HOT;
    }

    /* Smooth thermal derating before hitting hard Tdie stop */
    if (cp_max_tdie_c >= O1BATT_CP_TDIE_DERATE2_C) {
        derate = 50U;
    } else if (cp_max_tdie_c >= O1BATT_CP_TDIE_DERATE_C) {
        derate = 65U;
    }
    if (ibus_derate_pct_out) *ibus_derate_pct_out = derate;
    return O1BATT_CP_EXIT_NONE;
}

/* =========================================================================
 * 9. Windows 11 battc.sys Native Battery Class ABI (Verified from battc.sys)
 * ========================================================================= */

#define O1_BATTERY_TAG_INVALID              0U
#define O1_BATTERY_SYSTEM_BATTERY           0x80000000U
#define O1_BATTERY_UNKNOWN_CAPACITY         0xFFFFFFFFU
#define O1_BATTERY_UNKNOWN_VOLTAGE          0xFFFFFFFFU
#define O1_BATTERY_UNKNOWN_TIME             0xFFFFFFFFU
#define O1_BATTERY_UNKNOWN_RATE             ((int32_t)0x80000000U)

#define O1_BATT_LEVEL_INFORMATION           0U
#define O1_BATT_LEVEL_GRANULARITY           1U
#define O1_BATT_LEVEL_TEMPERATURE           2U
#define O1_BATT_LEVEL_ESTIMATED_TIME        3U
#define O1_BATT_LEVEL_DEVICE_NAME           4U
#define O1_BATT_LEVEL_MANUFACTURE_DATE      5U
#define O1_BATT_LEVEL_MANUFACTURE_NAME      6U
#define O1_BATT_LEVEL_UNIQUE_ID             7U
#define O1_BATT_LEVEL_SERIAL_NUMBER         8U

typedef struct _O1_BATTERY_INFORMATION {
    uint32_t Capabilities;
    uint8_t  Technology;
    uint8_t  Reserved[3];
    uint8_t  Chemistry[4];
    uint32_t DesignedCapacity;      /* mWh */
    uint32_t FullChargedCapacity;   /* mWh */
    uint32_t DefaultAlert1;         /* mWh (5% critical) */
    uint32_t DefaultAlert2;         /* mWh (10% low) */
    uint32_t CriticalBias;          /* mWh (0) */
    uint32_t CycleCount;
} O1_BATTERY_INFORMATION;

typedef struct _O1_BATTERY_STATUS {
    uint32_t PowerState;            /* O1BATT_PWR_* */
    uint32_t Capacity;              /* Remaining mWh */
    uint32_t Voltage;               /* Pack mV */
    int32_t  Rate;                  /* Signed mW (>0 chg, <0 dsg) */
} O1_BATTERY_STATUS;

typedef struct _O1_BATTERY_NOTIFY {
    uint32_t PowerState;
    uint32_t LowCapacity;
    uint32_t HighCapacity;
} O1_BATTERY_NOTIFY;

typedef struct _O1_BATTERY_REPORTING_SCALE {
    uint32_t Granularity;           /* mWh step */
    uint32_t Capacity;              /* Upper bound mWh */
} O1_BATTERY_REPORTING_SCALE;

typedef struct _O1_BATTERY_MANUFACTURE_DATE {
    uint8_t  Day;
    uint8_t  Month;
    uint16_t Year;
} O1_BATTERY_MANUFACTURE_DATE;

/* Exact BATTERY_MINIPORT_INFO_V1_1 layout verified from battc.sys BatteryClassInitializeDevice */
typedef struct _O1_BATTERY_MINIPORT_INFO_V1_1 {
    uint16_t MajorVersion;          /* +0x00: MUST be 1 */
    uint16_t MinorVersion;          /* +0x02: 1 for V1.1 */
    uint32_t _pad0;                 /* +0x04 */
    void    *Context;               /* +0x08 */
    void    *QueryTag;              /* +0x10 */
    void    *QueryInformation;      /* +0x18 */
    void    *SetInformation;        /* +0x20 */
    void    *QueryStatus;           /* +0x28 */
    void    *SetStatusNotify;       /* +0x30 */
    void    *DisableStatusNotify;   /* +0x38 */
    void    *Pdo;                   /* +0x40 */
    void    *DeviceName;            /* +0x48: PUNICODE_STRING */
    void    *Fdo;                   /* +0x50: PDEVICE_OBJECT (V1.1) */
} O1_BATTERY_MINIPORT_INFO_V1_1;

_Static_assert(sizeof(O1_BATTERY_INFORMATION)         == 36U, "BATTERY_INFORMATION must be 36 bytes");
_Static_assert(sizeof(O1_BATTERY_STATUS)              == 16U, "BATTERY_STATUS must be 16 bytes");
_Static_assert(sizeof(O1_BATTERY_NOTIFY)              == 12U, "BATTERY_NOTIFY must be 12 bytes");
_Static_assert(sizeof(O1_BATTERY_REPORTING_SCALE)     ==  8U, "BATTERY_REPORTING_SCALE must be 8 bytes");
_Static_assert(sizeof(O1_BATTERY_MANUFACTURE_DATE)    ==  4U, "BATTERY_MANUFACTURE_DATE must be 4 bytes");
_Static_assert(sizeof(O1_BATTERY_MINIPORT_INFO_V1_1)  == 88U, "BATTERY_MINIPORT_INFO_V1_1 must be 88 bytes");
_Static_assert(offsetof(O1_BATTERY_MINIPORT_INFO_V1_1, Fdo) == 0x50U, "Fdo offset must be 0x50");

static inline void o1batt_fill_win_battery_info(const O1BATT_STATUS_INFO *st, O1_BATTERY_INFORMATION *info) {
    uint32_t fcc;
    if (!st || !info) return;
    fcc = st->full_charge_mwh ? st->full_charge_mwh : st->design_mwh;
    info->Capabilities        = O1_BATTERY_SYSTEM_BATTERY;
    info->Technology          = 1U; /* Rechargeable secondary cell */
    info->Reserved[0]         = 0U;
    info->Reserved[1]         = 0U;
    info->Reserved[2]         = 0U;
    info->Chemistry[0]        = 'L';
    info->Chemistry[1]        = 'I';
    info->Chemistry[2]        = 'O';
    info->Chemistry[3]        = 'N';
    info->DesignedCapacity    = st->design_mwh;
    info->FullChargedCapacity = fcc;
    info->DefaultAlert1       = (fcc * 5U) / 100U;
    info->DefaultAlert2       = (fcc * 10U) / 100U;
    info->CriticalBias        = 0U;
    info->CycleCount          = st->cycle_count;
}

static inline void o1batt_fill_win_battery_status(const O1BATT_STATUS_INFO *st, O1_BATTERY_STATUS *bs) {
    if (!st || !bs) return;
    bs->PowerState = st->power_state;
    bs->Capacity   = (st->active_sources != 0U) ? st->remaining_mwh : O1_BATTERY_UNKNOWN_CAPACITY;
    bs->Voltage    = (st->voltage_mv > 0U)      ? st->voltage_mv    : O1_BATTERY_UNKNOWN_VOLTAGE;
    bs->Rate       = (st->active_sources != 0U) ? st->power_mw      : O1_BATTERY_UNKNOWN_RATE;
}

static inline uint32_t o1batt_compute_estimated_time_sec(const O1BATT_STATUS_INFO *st, int32_t at_rate_mw) {
    if (!st || st->active_sources == 0U) return O1_BATTERY_UNKNOWN_TIME;
    if (at_rate_mw < 0) {
        uint64_t draw_mw = (uint64_t)(-at_rate_mw);
        if (draw_mw == 0ULL) return O1_BATTERY_UNKNOWN_TIME;
        return (uint32_t)(((uint64_t)st->remaining_mwh * 3600ULL) / draw_mw);
    }
    if ((st->power_state & O1BATT_PWR_DISCHARGING) != 0U) {
        if (st->tte_min != 0U && st->tte_min != 0xFFFFU) {
            return st->tte_min * 60U;
        }
        if (st->power_mw < -50) {
            uint64_t draw_mw = (uint64_t)(-st->power_mw);
            return (uint32_t)(((uint64_t)st->remaining_mwh * 3600ULL) / draw_mw);
        }
    }
    return O1_BATTERY_UNKNOWN_TIME;
}

static inline int o1batt_should_notify_battc(
    int notify_enabled, const O1_BATTERY_NOTIFY *n, const O1_BATTERY_STATUS *cur
) {
    if (!notify_enabled || !n || !cur) return 0;
    if (cur->PowerState != n->PowerState) return 1;
    if (cur->Capacity != O1_BATTERY_UNKNOWN_CAPACITY) {
        if (cur->Capacity < n->LowCapacity)  return 1;
        if (cur->Capacity > n->HighCapacity) return 1;
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* O1BATT_CORE_H */
