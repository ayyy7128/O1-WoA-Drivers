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

/* DW APB GPIO register offsets (within 0x80 window) */
#define O1_GPIO_DDR                 0x04U
#define O1_GPIO_DR0                 0x08U    /* bits 0..15, upper 16b = write mask */
#define O1_GPIO_DR1                 0x0CU    /* bits 16..31, upper 16b = write mask */

/* OTG 5V Boost GPIO bit assignments (verified from live_fdt.dts & O1AcpiDxe.c) */
#define O1_GPIO6_BIT_OTG_BOOST_EN   27U      /* PAD_GPIO_210 (DR1 sub 11) - both boards */
#define O1_GPIO6_BIT_VBUSP          29U      /* PAD_GPIO_212 (DR1 sub 13) - both boards */
#define O1_GPIO7_BIT_OTG_EN_JINGHU  14U      /* PAD_GPIO_229 (DR0 sub 14) - jinghu ONLY! */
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
#define O1BATT_MAX_SAFE_PDO_MV          5500U  /* Hard ceiling: NEVER request >5V PDO (6V OVP fence!) */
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
#define SC6601A_REG_WD_CTRL         0x07U  /* [3]=WD_RST, [2:0]=WD_TIMER */
#define SC6601A_REG_HK_INT_STAT     0x09U  /* [0]=VAC_PRESENT, [1]=VBUS_PRESENT */
#define SC6601A_REG_ADC_CTRL        0x0FU  /* [7]=ADC_EN, [5]=ADC_RATE */
#define SC6601A_REG_IBUS_ADC        0x11U  /* BE16, 2.50 mA/LSB */
#define SC6601A_REG_VBUS_ADC        0x13U  /* BE16, 3.75 mV/LSB */
#define SC6601A_REG_VAC_ADC         0x15U  /* BE16, 5.00 mV/LSB */
#define SC6601A_REG_VBAT_ADC        0x19U  /* BE16, 1.25 mV/LSB */
#define SC6601A_REG_IBAT_ADC        0x1BU  /* BE16, 1.22 mA/LSB */
#define SC6601A_REG_TDIE_ADC        0x23U  /* BE16, (440 - raw) / 2 degC */
#define SC6601A_REG_VBAT_TERM       0x31U  /* FORBIDDEN TO WRITE: VBAT regulation */
#define SC6601A_REG_ICHG            0x32U  /* [6:0]: 50 mA/LSB (0..3600 mA), clamped <=3000 */
#define SC6601A_REG_IINDPM          0x34U  /* [5:0]: 100 + code*50 mA (100..3250 mA), clamped <=3000 */
#define SC6601A_REG_OTG_CFG         0x39U  /* [7:3]=BOOST_V, [2:0]=BOOST_I */
#define SC6601A_REG_SHIP_MODE       0x3BU  /* FORBIDDEN TO WRITE: BATFET/Ship Mode! */
#define SC6601A_REG_CHG_CTRL        0x3CU  /* [7]=EN_HIZ(FORBIDDEN!), [6]=IINDPM_DIS, [1]=OTG_EN, [0]=CHG_EN */
#define SC6601A_REG_CHG_INT_STAT0   0x41U  /* [0]=VBUS_GOOD */
#define SC6601A_REG_CHG_INT_STAT1   0x42U  /* [7:5]=CHG_STAT (0..5) */
#define SC6601A_REG_TEST_MODE       0xFCU  /* FORBIDDEN TO WRITE: factory test mode! */

typedef struct _O1BATT_SC6601A_SAMPLE {
    uint8_t  valid;
    uint8_t  dev_id;
    uint8_t  hk_stat;
    uint8_t  chg_stat0;
    uint8_t  chg_stat1;
    uint8_t  reg_adc_ctrl;
    uint8_t  reg_iindpm;
    uint8_t  reg_ichg;
    uint8_t  reg_chg_ctrl;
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

/* STRICT allowlist guard for SC6601A @ 0x61 writes: blocks SHIP_MODE/VBAT/HIZ/OVP/TEST! */
static inline int o1batt_sc6601_reg_write_allowed(uint8_t reg, uint8_t mask) {
    if (mask == 0U) return 0;
    if (reg == SC6601A_REG_IINDPM)   return ((mask & ~0x3FU) == 0U);
    if (reg == SC6601A_REG_ICHG)     return ((mask & ~0x7FU) == 0U);
    if (reg == SC6601A_REG_CHG_CTRL) return ((mask & ~0x01U) == 0U); /* ONLY bit0 CHG_EN! Never HIZ(bit7)! */
    if (reg == SC6601A_REG_ADC_CTRL) return ((mask & ~0x80U) == 0U); /* ONLY bit7 ADC_EN */
    if (reg == SC6601A_REG_WD_CTRL)  return ((mask & ~0x08U) == 0U); /* ONLY bit3 WD_RST */
    return 0; /* Rejects 0x3B SHIP_MODE, 0x31 VBAT, 0xFC TEST_MODE, and all OVP/OCP regs */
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

/* Read-only SC6601A @ 0x61 telemetry snapshot */
static inline int o1batt_sc6601_read_sample(O1BATT_I2C_BUS *bus, O1BATT_SC6601A_SAMPLE *out) {
    uint8_t id = 0U, hk = 0U, s0 = 0U, s1 = 0U;
    uint8_t r_adc = 0U, r_icl = 0U, r_ichg = 0U, r_ctrl = 0U;
    uint16_t raw_ibus = 0U, raw_vbus = 0U, raw_vbat = 0U, raw_ibat = 0U, raw_tdie = 0U;

    if (!bus || !out) return O1BATT_I2C_ERR_PARAM;
    out->valid = 0U;

    if (o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_DEV_ID, &id) != O1BATT_I2C_OK) return O1BATT_I2C_ERR_ABRT;
    if ((id & 0xF0U) != 0x60U) return O1BATT_I2C_ERR_NOT_READY;

    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_HK_INT_STAT,   &hk);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_CHG_INT_STAT0, &s0);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_CHG_INT_STAT1, &s1);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_ADC_CTRL,      &r_adc);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_IINDPM,        &r_icl);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_ICHG,          &r_ichg);
    (void)o1batt_i2c_read_u8(bus, SC6601A_ADDR, SC6601A_REG_CHG_CTRL,      &r_ctrl);

    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_IBUS_ADC, &raw_ibus);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_VBUS_ADC, &raw_vbus);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_VBAT_ADC, &raw_vbat);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_IBAT_ADC, &raw_ibat);
    (void)o1batt_i2c_read_be16(bus, SC6601A_ADDR, SC6601A_REG_TDIE_ADC, &raw_tdie);

    out->valid        = 1U;
    out->dev_id       = id;
    out->hk_stat      = hk;
    out->chg_stat0    = s0;
    out->chg_stat1    = s1;
    out->reg_adc_ctrl = r_adc;
    out->reg_iindpm   = r_icl;
    out->reg_ichg     = r_ichg;
    out->reg_chg_ctrl = r_ctrl;
    out->ibus_ma      = o1batt_sc6601_decode_ibus_ma(raw_ibus);
    out->vbus_mv      = o1batt_sc6601_decode_vbus_mv(raw_vbus);
    out->vbat_mv      = o1batt_sc6601_decode_vbat_mv(raw_vbat);
    out->ibat_ma      = o1batt_sc6601_decode_ibat_ma(raw_ibat);
    out->die_temp_c   = (raw_tdie > 0U && raw_tdie < 600U) ? o1batt_sc6601_decode_tdie_c(raw_tdie) : 30;
    {
        /* Xiaomi subpmic_sc6601a_driver.c:3751: online requires HK_INT_STAT BIT(0)&&BIT(1) (0x03).
         * When live ADC is running (ADC_EN or valid VBAT_ADC), VBUS_ADC (>= 3800 mV) is authoritative
         * physical truth and overrides stale/latched HK/CHG_STAT bits on jinghu when unplugged (VBUS ~7 mV). */
        uint32_t adc_live  = (((r_adc & 0x80U) != 0U) || (out->vbat_mv >= 2500U)) ? 1U : 0U;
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

static inline void o1batt_combine_telemetry(
    uint32_t                     board_id,
    uint32_t                     configured_topo,
    const O1BATT_FG_SAMPLE      *fg_master,
    const O1BATT_FG_SAMPLE      *fg_slave,
    const O1BATT_SC6601A_SAMPLE *sc,
    uint32_t                     pmic_chg_det,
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
        volt_mv = g->voltage_mv;
        curr_ma = g->current_ma;
        avg_ma  = g->avg_current_ma;
        soc     = g->soc_pct;
        soh     = g->soh_pct;
        rm_mah  = g->rm_mah;
        fcc_mah = g->fcc_mah;
        dc_mah  = g->dc_mah;
        temp_dk = g->temp_dk;
        cc      = g->cycle_count;
        tte     = g->tte_min;
        ttf     = g->ttf_min;
        flags   = g->flags;
        if (volt_mv > O1BATT_VOLT_MAX_1S_MV) {
            eff_topo = O1BATT_TOPO_JINGHU_2S;
        } else if (eff_topo == O1BATT_TOPO_AUTO) {
            eff_topo = O1BATT_TOPO_DIJUN_1S;
        }
    } else if (sc && sc->valid && sc->vbat_mv >= 2500U && sc->vbat_mv <= 5200U) {
        /* Emergency SC6601A VBAT_ADC fallback when I2C20 fuel gauge is temporarily unavailable */
        uint32_t ratio = (board_id == O1BATT_BOARD_JINGHU || configured_topo == O1BATT_TOPO_JINGHU_2S) ? 2U : 1U;
        uint32_t cell_mv = sc->vbat_mv;
        eff_topo = (ratio == 2U) ? O1BATT_TOPO_JINGHU_2S : O1BATT_TOPO_DIJUN_1S;
        volt_mv  = cell_mv * ratio;
        if (cell_mv <= 3300U) soc = 0U;
        else if (cell_mv >= 4350U) soc = 100U;
        else soc = ((cell_mv - 3300U) * 100U) / (4350U - 3300U);
        dc_mah  = (ratio == 2U) ? 6000U : 6100U;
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
    if (dc_mah == 0U) dc_mah = (fcc_mah > 0U) ? fcc_mah : ((series == 2U) ? 6000U : 6100U);
    if (fcc_mah == 0U) fcc_mah = dc_mah;

    /* Determine Windows BATTERY_STATUS.PowerState flags */
    if (sc && sc->valid) {
        sc_online   = sc->online;
        sc_charging = (sc_online && sc->chg_phase >= O1BATT_CHG_STAT_TRICKLE && sc->chg_phase <= O1BATT_CHG_STAT_CV) ? 1U : 0U;
    }
    if (sc_online || pmic_chg_det || curr_ma > 50) {
        pwr |= O1BATT_PWR_ON_LINE;
    }
    fully_charged = (((flags & BQ27Z561_FLAG_FC) != 0U) ||
                     (sc && sc->valid && sc->chg_phase == O1BATT_CHG_STAT_TERM_FULL) ||
                     (soc >= 100U && (pwr & O1BATT_PWR_ON_LINE) != 0U && curr_ma <= 50)) ? 1U : 0U;

    if ((pwr & O1BATT_PWR_ON_LINE) != 0U && !fully_charged && (sc_charging || curr_ma > 20)) {
        pwr |= O1BATT_PWR_CHARGING;
    } else if ((pwr & O1BATT_PWR_ON_LINE) == 0U || (!fully_charged && curr_ma < -200)) {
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
        st->sc_online     = sc->online;
        st->sc_chg_stat   = sc->chg_phase;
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
    st->pmic_chg_det = pmic_chg_det ? 1U : 0U;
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
#define TCPC_REG_RX_DATA            0x34U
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

/* USB-PD Control & Data Message Types */
#define PD_CTRL_GOODCRC             0x01U
#define PD_CTRL_ACCEPT              0x03U
#define PD_CTRL_REJECT              0x04U
#define PD_CTRL_PS_RDY              0x06U
#define PD_CTRL_GET_SOURCE_CAP      0x07U
#define PD_CTRL_DR_SWAP             0x09U
#define PD_DATA_SOURCE_CAP          0x01U
#define PD_DATA_REQUEST             0x02U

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

/* Safe PDO selector: strictly Fixed 5V ONLY (<= 5500 mV, <= max_sink_ma <= 3000 mA) */
static inline int o1batt_pd_select_safe_rdo(
    const uint32_t *pdos, uint32_t pdo_count, uint32_t max_sink_ma,
    uint32_t *rdo_out, uint32_t *sel_mv_out, uint32_t *sel_ma_out
) {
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
        /* HARD SAFETY FENCE: NEVER request > 5500 mV (protects 6.0V/6.5V VBUS_OVP!) */
        if (mv < 4500U || mv > O1BATT_MAX_SAFE_PDO_MV) continue;
        if (ma == 0U) continue;
        op_ma = (ma > max_sink_ma) ? max_sink_ma : ma;
        if (op_ma > best_ma) {
            best_pos = i + 1U;
            best_mv  = mv;
            best_ma  = op_ma;
        }
    }
    if (best_pos == 0U) return -1;

    {
        uint32_t op_10ma = best_ma / 10U;
        /* ObjectPos[30:28] | USB_Comm_Cap[25]=1 | OpCurr[19:10] | MaxCurr[9:0] */
        *rdo_out = (best_pos << 28) | (1U << 25) | ((op_10ma & 0x3FFU) << 10) | (op_10ma & 0x3FFU);
    }
    if (sel_mv_out) *sel_mv_out = best_mv;
    if (sel_ma_out) *sel_ma_out = best_ma;
    return 0;
}

/* Quirk #2: Southchip SetMsgHeader dual-write */
static inline int o1batt_pd_set_msg_header(O1BATT_I2C_BUS *bus, uint32_t pr, uint32_t dr) {
    uint16_t hdr = (uint16_t)(((pr & 1U) << 8) | ((dr & 1U) << 5));
    uint8_t b[2];
    int rc;
    b[0] = (uint8_t)(hdr & 0xFFU);
    b[1] = (uint8_t)((hdr >> 8) & 0xFFU);
    rc = o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_MSG_HDR_INFO, 0x02U);
    if (rc != O1BATT_I2C_OK) return rc;
    return o1batt_i2c_write_block(bus, SC6601A_PD_ADDR, TCPC_REG_SC_MSG_HDR, b, 2U);
}

/* Quirk #1: Southchip TX_BYTE_CNT = 6 + 4*NDO in single block write to 0x51 */
static inline int o1batt_pd_send_msg(
    O1BATT_I2C_BUS *bus, O1BATT_PD_STATE *pd, uint8_t msg_type, const uint32_t *vdos, uint8_t ndo
) {
    uint8_t buf[3 + 28];
    uint16_t hdr;
    uint8_t i;
    int rc;

    if (!bus || !pd || ndo > 7U) return O1BATT_I2C_ERR_PARAM;
    hdr = (uint16_t)((msg_type & 0x1FU) |
                     ((pd->data_role & 1U) << 5) |
                     (1U << 6) | /* PD Rev 2.0 */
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
    return o1batt_i2c_write_u8(bus, SC6601A_PD_ADDR, TCPC_REG_TRANSMIT, 0x30U); /* SOP, retry=3 */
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

    /* Coexistence guard: if o1dp.sys already initialized TCPC & holds an active attached contract,
     * do NOT reset TCPC registers! Preserve contract non-destructively. */
    if ((rx_det & 0x21U) == 0x21U && (cc & 0x0FU) != 0U && (pwr & 0x04U) != 0U) {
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

    if (pd->drp_mode == O1BATT_DRP_FORCE_SINK) {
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
        /* CRITICAL: Immediately turn off UEFI-forced OTG 5V boost to prevent VBUS collision! */
        if (pd->otg_boost_on || !was_attached) {
            if (otg_gpio_fn) otg_gpio_fn(otg_ctx, pd->board_id, 0);
            pd->otg_boost_on = 0U;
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

        /* Process incoming USB-PD message if RX_STATUS alert set */
        if ((alert & TCPC_ALERT_RX_STATUS) != 0U) {
            uint8_t rxcnt = 0U;
            if (o1batt_i2c_read_u8(bus, SC6601A_PD_ADDR, TCPC_REG_RX_BYTE_CNT, &rxcnt) == O1BATT_I2C_OK && rxcnt >= 3U) {
                uint8_t rxbuf[32];
                uint32_t payload = (uint32_t)rxcnt - 1U;
                if (payload > 30U) payload = 30U;
                if (o1batt_i2c_read_block(bus, SC6601A_PD_ADDR, TCPC_REG_RX_DATA, rxbuf, payload) == O1BATT_I2C_OK) {
                    uint16_t hdr  = (uint16_t)((uint16_t)rxbuf[0] | ((uint16_t)rxbuf[1] << 8));
                    uint8_t  type = (uint8_t)(hdr & 0x1FU);
                    uint8_t  ndo  = (uint8_t)((hdr >> 12) & 0x07U);

                    if (ndo > 0U && type == PD_DATA_SOURCE_CAP) {
                        uint32_t pdos[7];
                        uint32_t rdo = 0U, smv = 0U, sma = 0U;
                        uint8_t k;
                        if (ndo > 7U) ndo = 7U;
                        for (k = 0U; k < ndo; k++) {
                            uint32_t off = 2U + 4U * (uint32_t)k;
                            if (off + 4U <= payload) {
                                pdos[k] = (uint32_t)rxbuf[off] |
                                          ((uint32_t)rxbuf[off + 1U] << 8) |
                                          ((uint32_t)rxbuf[off + 2U] << 16) |
                                          ((uint32_t)rxbuf[off + 3U] << 24);
                            } else {
                                pdos[k] = 0U;
                            }
                        }
                        if (o1batt_pd_select_safe_rdo(pdos, ndo, pd->max_sink_ma, &rdo, &smv, &sma) == 0) {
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
                    }
                }
            }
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
