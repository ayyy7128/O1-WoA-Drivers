/*
 * o1rtctherm_core.h - Freestanding, integer-only, host-testable core engine for:
 *   1. PMIC Hardware RTC via SPMI Ch1 (0xE0001000, USID 0x0F):
 *      - Anti-tear read of TOP_REG_RTC_TIME_0..3 (0x0228..0x022B)
 *      - Verified reload via TOP_REG_SW_RELOAD_RTC_CFG_0..3 (0x0239..0x023C) +
 *        TOP_REG_SW_RELOAD_RTC_EN (0x0230) + 35us settle + readback check
 *      - Hard <0x2000 NS fence + strict RTC-only write allowlist
 *   2. SoC tsensor@0xEB008000 (22 channels, strictly read-only, xr_tsens_v1_0.c ABI)
 *   3. BL31 0xC3002400 5-Domain CPU/L3 profile decoder + jinghu/dijun OPP tables
 *   4. VoteMng 0xEB010000 7-Domain read-only frequency telemetry
 *   5. Pure-integer UNIX Epoch <-> UTC Calendar & Windows FILETIME conversion
 *
 * Strictly zero floating-point / SIMD types or operations.
 */
#ifndef O1RTCTHERM_CORE_H
#define O1RTCTHERM_CORE_H

#include <stdint.h>
#include <stddef.h>
#include "o1rtctherm_ioctl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. Verified XRING O1 Physical Addresses & Security Fences
 * ========================================================================= */

#define O1RT_SPMI_PA                    0xE0001000ULL
#define O1RT_SPMI_SIZE                  0x00001000U
#define O1RT_TSENSOR_PA                 0xEB008000ULL
#define O1RT_TSENSOR_SIZE               0x00004000U
#define O1RT_VOTEMNG_XCTRLCPU_PA        0xEB010000ULL
#define O1RT_VOTEMNG_SIZE               0x00001000U

/* Security Fences */
#define O1RT_PRJ060_SAFE_LIMIT          0x0800U  /* NS-EL1 CRG/LPCTRL strictly < +0x800 */
#define O1RT_SPMI_NS_ADDR_LIMIT         0x2000U  /* SPMI_SEC_REG_MIN = 0x2000 */

/* SPMI Channel 1 (AP Non-Secure) registers - NEVER touch Channel 0 (0x0180/0x0190) */
#define O1RT_SPMI_CH1_DATA0             0x01A0U
#define O1RT_SPMI_CH1_CMD               0x01B0U
#define O1RT_SPMI_CMD_EN                (1U << 31)
#define O1RT_SPMI_TRANS_FAIL            (1U << 30)
#define O1RT_SPMI_TRANS_DONE            (1U << 29)
#define O1RT_SPMI_OPC_EXT_WRITEL        0x30U    /* MIPI SPMI Extended Register Write Long */
#define O1RT_SPMI_OPC_EXT_READL         0x38U    /* MIPI SPMI Extended Register Read Long */
#define O1RT_SPMI_USID_MPMIC            0x0FU
#define O1RT_SPMI_MAX_BYTES             8U       /* MIPI SPMI EXT_READL/EXT_WRITEL: 1..8 bytes (3-bit BC) */
#define O1RT_SPMI_POLL_ITERS            200U

/* Verified PMIC RTC Registers from platform/O1/pmic/top_reg.h & pmic_rtc.c */
#define O1RT_PMIC_RTC_TIME_0            0x0228U  /* 0x0228..0x022B: 32-bit LE UNIX epoch (RO) */
#define O1RT_PMIC_SW_RELOAD_RTC_EN      0x0230U  /* bit 0 = PMIC_RTC_RELOAD_EN (RW) */
#define O1RT_PMIC_SW_RELOAD_RTC_CFG_0   0x0239U  /* 0x0239..0x023C: 32-bit LE target epoch (RW) */
#define O1RT_PMIC_SW_RTC_CNT_EN         0x0244U  /* bit 0 = PMIC_RTC_CNT_EN (RW) */
#define O1RT_PMIC_RELOAD_WAIT_US        35U      /* >= RELOAD_RTC_TIME_US (31 us) */

/* Plausible UNIX Epoch range: 2023-11-14 .. 2099-12-03 */
#define O1RT_RTC_MIN_EPOCH              1700000000U
#define O1RT_RTC_MAX_EPOCH              4100000000U

/* Status codes */
#define O1RT_OK                         0
#define O1RT_ERR_PARAM                 -1
#define O1RT_ERR_SECURITY_FENCE        -2
#define O1RT_ERR_IO                    -3
#define O1RT_ERR_TIMEOUT               -4
#define O1RT_ERR_RANGE                 -5
#define O1RT_ERR_VERIFY                -6

/* Abstract MMIO operations for kernel & host unit tests */
typedef struct _O1RT_MMIO_OPS {
    uint32_t (*rd32)(void *ctx, uint32_t offset);
    void     (*wr32)(void *ctx, uint32_t offset, uint32_t val);
    void     (*delay_us)(void *ctx, uint32_t us);
} O1RT_MMIO_OPS;

static inline int o1rt_prj060_crg_offset_allowed(uint32_t offset) {
    return (offset < O1RT_PRJ060_SAFE_LIMIT) && ((offset & 3U) == 0U);
}

static inline int o1rt_spmi_read_allowed(uint16_t addr, uint32_t bc) {
    if (bc == 0U || bc > O1RT_SPMI_MAX_BYTES) return 0;
    return (((uint32_t)addr + bc) <= O1RT_SPMI_NS_ADDR_LIMIT);
}

/* STRICT write allowlist: ONLY verified PMIC RTC control registers < 0x2000! */
static inline int o1rt_spmi_rtc_write_allowed(uint16_t addr, uint32_t bc) {
    if (!o1rt_spmi_read_allowed(addr, bc)) return 0;
    if (addr == O1RT_PMIC_SW_RELOAD_RTC_CFG_0 && bc == 4U) return 1;
    if (addr == O1RT_PMIC_SW_RELOAD_RTC_EN    && bc == 1U) return 1;
    if (addr == O1RT_PMIC_SW_RTC_CNT_EN       && bc == 1U) return 1;
    return 0; /* Rejects Secure 0x2200+ RTC_SE, 0x0E04, regulators, and all other PMIC regs */
}

/* =========================================================================
 * 2. SPMI Channel 1 (Non-Secure) Transaction Engine & PMIC Hardware RTC
 * ========================================================================= */

static inline int o1rt_spmi_ch1_wait_done(const O1RT_MMIO_OPS *ops, void *ctx) {
    uint32_t iter;
    for (iter = 0U; iter < O1RT_SPMI_POLL_ITERS; iter++) {
        uint32_t st = ops->rd32(ctx, O1RT_SPMI_CH1_CMD);
        int fail = (st & O1RT_SPMI_TRANS_FAIL) != 0U;
        int done = (st & O1RT_SPMI_TRANS_DONE) != 0U;

        if (!fail && !done) {
            if (ops->delay_us) ops->delay_us(ctx, 5U);
            continue;
        }
        if (!fail && done) {
            /* Exact double-read TRANS_DONE handshake from xr-spmi-controller.c */
            uint32_t st2 = ops->rd32(ctx, O1RT_SPMI_CH1_CMD);
            int fail2 = (st2 & O1RT_SPMI_TRANS_FAIL) != 0U;
            int done2 = (st2 & O1RT_SPMI_TRANS_DONE) != 0U;
            if (!fail2 && !done2) return O1RT_OK;
            if (fail2 && !done2)  return O1RT_ERR_IO;
            continue;
        }
        if (fail && !done) (void)ops->rd32(ctx, O1RT_SPMI_CH1_CMD);
        return O1RT_ERR_IO;
    }
    return O1RT_ERR_TIMEOUT;
}

static inline int o1rt_spmi_ch1_read(
    const O1RT_MMIO_OPS *ops, void *ctx,
    uint8_t usid, uint16_t addr, uint8_t *out_buf, uint32_t bc,
    uint32_t *fence_blocked
) {
    uint32_t cmd, words[4], nwords, w, i;
    int rc;

    if (!ops || !ops->rd32 || !ops->wr32 || !out_buf || usid > 0x0FU) return O1RT_ERR_PARAM;
    if (!o1rt_spmi_read_allowed(addr, bc)) {
        if (fence_blocked) (*fence_blocked)++;
        return O1RT_ERR_SECURITY_FENCE;
    }

    cmd = O1RT_SPMI_CMD_EN |
          (((uint32_t)usid & 0x0FU) << 24) |
          (((uint32_t)addr & 0xFFFFU) << 8) |
          (uint32_t)(O1RT_SPMI_OPC_EXT_READL | ((bc - 1U) & 0x07U));

    ops->wr32(ctx, O1RT_SPMI_CH1_CMD, cmd);
    rc = o1rt_spmi_ch1_wait_done(ops, ctx);
    if (rc != O1RT_OK) return rc;

    nwords = (bc + 3U) >> 2;
    for (w = 0U; w < 4U; w++) words[w] = 0U;
    for (w = 0U; w < nwords && w < 4U; w++) {
        words[w] = ops->rd32(ctx, O1RT_SPMI_CH1_DATA0 + (w * 4U));
    }
    for (i = 0U; i < bc; i++) {
        out_buf[i] = (uint8_t)((words[i >> 2] >> ((i & 3U) * 8U)) & 0xFFU);
    }
    return O1RT_OK;
}

static inline int o1rt_spmi_ch1_write_rtc(
    const O1RT_MMIO_OPS *ops, void *ctx,
    uint8_t usid, uint16_t addr, const uint8_t *in_buf, uint32_t bc,
    uint32_t *fence_blocked
) {
    uint32_t cmd, words[4], nwords, w, i;

    if (!ops || !ops->rd32 || !ops->wr32 || !in_buf || usid > 0x0FU) return O1RT_ERR_PARAM;
    if (!o1rt_spmi_rtc_write_allowed(addr, bc)) {
        if (fence_blocked) (*fence_blocked)++;
        return O1RT_ERR_SECURITY_FENCE;
    }

    for (w = 0U; w < 4U; w++) words[w] = 0U;
    for (i = 0U; i < bc; i++) {
        words[i >> 2] |= ((uint32_t)in_buf[i] << ((i & 3U) * 8U));
    }
    nwords = (bc + 3U) >> 2;
    for (w = 0U; w < nwords && w < 4U; w++) {
        ops->wr32(ctx, O1RT_SPMI_CH1_DATA0 + (w * 4U), words[w]);
    }

    cmd = O1RT_SPMI_CMD_EN |
          (((uint32_t)usid & 0x0FU) << 24) |
          (((uint32_t)addr & 0xFFFFU) << 8) |
          (uint32_t)(O1RT_SPMI_OPC_EXT_WRITEL | ((bc - 1U) & 0x07U));

    ops->wr32(ctx, O1RT_SPMI_CH1_CMD, cmd);
    return o1rt_spmi_ch1_wait_done(ops, ctx);
}

static inline uint32_t o1rt_decode_le32(const uint8_t b[4]) {
    return (uint32_t)b[0] |
           ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
}

static inline void o1rt_encode_le32(uint32_t v, uint8_t b[4]) {
    b[0] = (uint8_t)(v & 0xFFU);
    b[1] = (uint8_t)((v >> 8) & 0xFFU);
    b[2] = (uint8_t)((v >> 16) & 0xFFU);
    b[3] = (uint8_t)((v >> 24) & 0xFFU);
}

/* Anti-tear double-read of PMIC RTC 0x0228..0x022B (caller holds O1SpmiFfaSync!) */
static inline int o1rt_pmic_rtc_read(
    const O1RT_MMIO_OPS *ops, void *ctx, O1RT_RTC_DATA *out, uint32_t *fence_blocked
) {
    uint8_t rawA[4], rawB[4], cnt_en = 0U;
    uint32_t attempt;

    if (!ops || !out) return O1RT_ERR_PARAM;
    out->abi_version  = O1RT_ABI_VERSION;
    out->valid        = 0U;
    out->epoch_sec    = 0U;
    out->cnt_enabled  = 0U;
    out->status_code  = 1U;
    out->retries_used = 0U;

    if (o1rt_spmi_ch1_read(ops, ctx, O1RT_SPMI_USID_MPMIC, O1RT_PMIC_SW_RTC_CNT_EN,
                           &cnt_en, 1U, fence_blocked) == O1RT_OK) {
        out->cnt_enabled = (cnt_en & 1U);
    }

    for (attempt = 0U; attempt < 4U; attempt++) {
        int r1, r2;
        uint32_t eA, eB;
        out->retries_used = attempt;
        r1 = o1rt_spmi_ch1_read(ops, ctx, O1RT_SPMI_USID_MPMIC, O1RT_PMIC_RTC_TIME_0, rawA, 4U, fence_blocked);
        r2 = o1rt_spmi_ch1_read(ops, ctx, O1RT_SPMI_USID_MPMIC, O1RT_PMIC_RTC_TIME_0, rawB, 4U, fence_blocked);
        if (r1 != O1RT_OK || r2 != O1RT_OK) {
            out->status_code = (r1 != O1RT_OK) ? (uint32_t)(-r1) : (uint32_t)(-r2);
            return (r1 != O1RT_OK) ? r1 : r2;
        }
        eA = o1rt_decode_le32(rawA);
        eB = o1rt_decode_le32(rawB);
        if (eA >= O1RT_RTC_MIN_EPOCH && eA <= O1RT_RTC_MAX_EPOCH &&
            eB >= O1RT_RTC_MIN_EPOCH && eB <= O1RT_RTC_MAX_EPOCH &&
            eB >= eA && (eB - eA) <= 1U) {
            out->valid       = 1U;
            out->epoch_sec   = eB;
            out->status_code = 0U;
            return O1RT_OK;
        }
        if (ops->delay_us) ops->delay_us(ctx, 100U);
    }

    out->status_code = (uint32_t)(-O1RT_ERR_RANGE);
    return O1RT_ERR_RANGE;
}

/* Safe PMIC RTC reload matching pmic_rtc.c: 0x0239..0x023C -> 0x0230=1 -> 35us -> verify */
static inline int o1rt_pmic_rtc_write(
    const O1RT_MMIO_OPS *ops, void *ctx,
    uint32_t target_epoch, int ensure_cnt_en,
    O1RT_RTC_DATA *verify_out, uint32_t *fence_blocked
) {
    uint8_t le4[4], reg = 0U;
    int rc;

    if (!ops || !verify_out) return O1RT_ERR_PARAM;
    verify_out->abi_version = O1RT_ABI_VERSION;
    verify_out->valid       = 0U;
    verify_out->epoch_sec   = 0U;
    verify_out->status_code = (uint32_t)(-O1RT_ERR_RANGE);

    if (target_epoch < O1RT_RTC_MIN_EPOCH || target_epoch > O1RT_RTC_MAX_EPOCH) {
        return O1RT_ERR_RANGE;
    }

    if (ensure_cnt_en) {
        rc = o1rt_spmi_ch1_read(ops, ctx, O1RT_SPMI_USID_MPMIC, O1RT_PMIC_SW_RTC_CNT_EN,
                                &reg, 1U, fence_blocked);
        if (rc == O1RT_OK && (reg & 1U) == 0U) {
            reg |= 1U;
            (void)o1rt_spmi_ch1_write_rtc(ops, ctx, O1RT_SPMI_USID_MPMIC,
                                          O1RT_PMIC_SW_RTC_CNT_EN, &reg, 1U, fence_blocked);
        }
    }

    o1rt_encode_le32(target_epoch, le4);
    rc = o1rt_spmi_ch1_write_rtc(ops, ctx, O1RT_SPMI_USID_MPMIC,
                                 O1RT_PMIC_SW_RELOAD_RTC_CFG_0, le4, 4U, fence_blocked);
    if (rc != O1RT_OK) {
        verify_out->status_code = (uint32_t)(-rc);
        return rc;
    }

    reg = 1U; /* PMIC_RTC_RELOAD_EN = BIT(0) */
    rc = o1rt_spmi_ch1_write_rtc(ops, ctx, O1RT_SPMI_USID_MPMIC,
                                 O1RT_PMIC_SW_RELOAD_RTC_EN, &reg, 1U, fence_blocked);
    if (rc != O1RT_OK) {
        verify_out->status_code = (uint32_t)(-rc);
        return rc;
    }

    if (ops->delay_us) ops->delay_us(ctx, O1RT_PMIC_RELOAD_WAIT_US);

    rc = o1rt_pmic_rtc_read(ops, ctx, verify_out, fence_blocked);
    if (rc != O1RT_OK) return rc;

    /* Confirm readback is within [target, target + 2s] */
    if (verify_out->epoch_sec < target_epoch || (verify_out->epoch_sec - target_epoch) > 2U) {
        verify_out->valid       = 0U;
        verify_out->status_code = (uint32_t)(-O1RT_ERR_VERIFY);
        return O1RT_ERR_VERIFY;
    }
    return O1RT_OK;
}

/* =========================================================================
 * 3. Pure-Integer UNIX Epoch <-> UTC Calendar & Windows FILETIME Helpers
 * ========================================================================= */

typedef struct _O1RT_UTC_TIME {
    uint16_t year;
    uint16_t month;      /* 1..12 */
    uint16_t day_of_week;/* 0=Sun..6=Sat */
    uint16_t day;        /* 1..31 */
    uint16_t hour;       /* 0..23 */
    uint16_t minute;     /* 0..59 */
    uint16_t second;     /* 0..59 */
} O1RT_UTC_TIME;

#define O1RT_FILETIME_UNIX_EPOCH_DIFF_SEC   11644473600ULL

static inline void o1rt_epoch_to_utc(uint64_t epoch_sec, O1RT_UTC_TIME *out) {
    uint64_t days = epoch_sec / 86400ULL;
    uint32_t rem  = (uint32_t)(epoch_sec % 86400ULL);
    int64_t  z, era, yoe, y, doy, mp, d, m;

    if (!out) return;
    out->hour        = (uint16_t)(rem / 3600U);
    out->minute      = (uint16_t)((rem % 3600U) / 60U);
    out->second      = (uint16_t)(rem % 60U);
    out->day_of_week = (uint16_t)((days + 4ULL) % 7ULL); /* 1970-01-01 = Thu (4) */

    /* Howard Hinnant's civil_from_days (pure 64-bit integer, exact through year 9999+) */
    z   = (int64_t)days + 719468LL;
    era = (z >= 0 ? z : z - 146096LL) / 146097LL;
    yoe = z - era * 146097LL;
    y   = (yoe - yoe / 1460LL + yoe / 36524LL - yoe / 146096LL) / 365LL;
    doy = yoe - (365LL * y + y / 4LL - y / 100LL);
    mp  = (5LL * doy + 2LL) / 153LL;
    d   = doy - (153LL * mp + 2LL) / 5LL + 1LL;
    m   = mp + (mp < 10LL ? 3LL : -9LL);
    y  += era * 400LL + (m <= 2LL ? 1LL : 0LL);

    out->year  = (uint16_t)y;
    out->month = (uint16_t)m;
    out->day   = (uint16_t)d;
}

static inline uint64_t o1rt_filetime_to_epoch(uint64_t ft100ns) {
    uint64_t secs = ft100ns / 10000000ULL;
    if (secs < O1RT_FILETIME_UNIX_EPOCH_DIFF_SEC) return 0ULL;
    return secs - O1RT_FILETIME_UNIX_EPOCH_DIFF_SEC;
}

static inline uint64_t o1rt_epoch_to_filetime(uint64_t epoch_sec) {
    return (epoch_sec + O1RT_FILETIME_UNIX_EPOCH_DIFF_SEC) * 10000000ULL;
}

/* =========================================================================
 * 4. SoC tsensor@0xEB008000 (22 Channels, Strictly Read-Only, xr_tsens_v1_0.c)
 * ========================================================================= */

#define O1RT_TSENS_VENDOR_OFFSET        0x2000U
#define O1RT_TSENS_SENSOR1_MSG          (O1RT_TSENS_VENDOR_OFFSET + 0x0000U)
#define O1RT_TSENS_FAULTN_REG           (O1RT_TSENS_VENDOR_OFFSET + 0x0058U)
#define O1RT_TSENS_MONITOR_MSG0         (O1RT_TSENS_VENDOR_OFFSET + 0x0200U)
#define O1RT_TSENS_FAULTN_BIT           31U
#define O1RT_TSENS_MSG_SHIFT            14U
#define O1RT_TSENS_MSG_BITS             9U
#define O1RT_TSENS_MON_MAX_SHIFT        0U
#define O1RT_TSENS_MON_MIN_SHIFT        15U

/* Verified subsystem bitmasks from platform/O1/common/tsens/tsens_id.h */
#define O1RT_TSENS_MASK_CPUL            ((1U << 0) | (1U << 4))
#define O1RT_TSENS_MASK_CPUB            ((1U << 1) | (1U << 2))
#define O1RT_TSENS_MASK_CPUM            ((1U << 3) | (1U << 12))
#define O1RT_TSENS_MASK_NPU             ((1U << 10) | (1U << 13) | (1U << 14) | (1U << 15))
#define O1RT_TSENS_MASK_GPU             ((1U << 16) | (1U << 18) | (1U << 19) | (1U << 20) | (1U << 21))

/* Default safe thermal alert thresholds (mC) & guardrail clamps */
#define O1RT_THRESH_WARM_DEFAULT_MC     75000
#define O1RT_THRESH_HOT_DEFAULT_MC      85000
#define O1RT_THRESH_CRIT_DEFAULT_MC     95000
#define O1RT_THRESH_WARM_MIN_MC         50000
#define O1RT_THRESH_WARM_MAX_MC         85000
#define O1RT_THRESH_HOT_MIN_MC          65000
#define O1RT_THRESH_HOT_MAX_MC          95000
#define O1RT_THRESH_CRIT_MIN_MC         80000
#define O1RT_THRESH_CRIT_MAX_MC         105000

static inline int32_t o1rt_sign_extend_9b(uint32_t raw, uint32_t shift) {
    uint32_t v = (raw >> shift) & 0x1FFU;
    if ((v & 0x100U) != 0U) v |= 0xFFFFFE00U;
    return (int32_t)v;
}

static inline int o1rt_tsens_decode_channel(uint32_t vreg, int32_t *temp_mc_out) {
    int32_t deg_c;
    if (!temp_mc_out) return 0;
    if ((vreg & (1U << O1RT_TSENS_FAULTN_BIT)) == 0U) {
        *temp_mc_out = O1RT_TEMP_INVALID_MC;
        return 0;
    }
    deg_c = o1rt_sign_extend_9b(vreg, O1RT_TSENS_MSG_SHIFT);
    if (deg_c < -60 || deg_c > 160) {
        *temp_mc_out = O1RT_TEMP_INVALID_MC;
        return 0;
    }
    *temp_mc_out = deg_c * 1000;
    return 1;
}

static inline void o1rt_clamp_thresholds(
    int32_t req_warm, int32_t req_hot, int32_t req_crit,
    int32_t *out_warm, int32_t *out_hot, int32_t *out_crit
) {
    int32_t w = req_warm, h = req_hot, c = req_crit;
    if (w < O1RT_THRESH_WARM_MIN_MC) w = O1RT_THRESH_WARM_MIN_MC;
    if (w > O1RT_THRESH_WARM_MAX_MC) w = O1RT_THRESH_WARM_MAX_MC;
    if (h < O1RT_THRESH_HOT_MIN_MC)  h = O1RT_THRESH_HOT_MIN_MC;
    if (h > O1RT_THRESH_HOT_MAX_MC)  h = O1RT_THRESH_HOT_MAX_MC;
    if (c < O1RT_THRESH_CRIT_MIN_MC) c = O1RT_THRESH_CRIT_MIN_MC;
    if (c > O1RT_THRESH_CRIT_MAX_MC) c = O1RT_THRESH_CRIT_MAX_MC;
    if (h < w + 5000) h = w + 5000;
    if (c < h + 5000) c = h + 5000;
    if (out_warm) *out_warm = w;
    if (out_hot)  *out_hot  = h;
    if (out_crit) *out_crit = c;
}

static inline uint32_t o1rt_classify_thermal_level(
    int32_t peak_mc, int32_t warm_mc, int32_t hot_mc, int32_t crit_mc
) {
    if (peak_mc == O1RT_TEMP_INVALID_MC) return O1RT_THERM_LEVEL_NORMAL;
    if (peak_mc >= crit_mc) return O1RT_THERM_LEVEL_CRITICAL;
    if (peak_mc >= hot_mc)  return O1RT_THERM_LEVEL_HOT;
    if (peak_mc >= warm_mc) return O1RT_THERM_LEVEL_WARM;
    return O1RT_THERM_LEVEL_NORMAL;
}

static inline int32_t o1rt_max_masked_temp(
    const int32_t temps[O1RT_TSENS_COUNT], uint32_t valid_mask, uint32_t group_mask
) {
    uint32_t ch;
    int32_t peak = O1RT_TEMP_INVALID_MC;
    for (ch = 0U; ch < O1RT_TSENS_COUNT; ch++) {
        uint32_t bit = (1U << ch);
        if ((valid_mask & group_mask & bit) != 0U) {
            if (peak == O1RT_TEMP_INVALID_MC || temps[ch] > peak) peak = temps[ch];
        }
    }
    return peak;
}

static inline void o1rt_tsens_sample_all(
    const O1RT_MMIO_OPS *ops, void *ctx, O1RT_STATUS_INFO *st
) {
    uint32_t ch, vmask = 0U, mon0;
    int32_t smax = O1RT_TEMP_INVALID_MC, smin = O1RT_TEMP_INVALID_MC;

    if (!ops || !ops->rd32 || !st) return;

    st->tsens_hw_faultn_reg = ops->rd32(ctx, O1RT_TSENS_FAULTN_REG);
    mon0 = ops->rd32(ctx, O1RT_TSENS_MONITOR_MSG0);
    st->hw_max_temp_mc = o1rt_sign_extend_9b(mon0, O1RT_TSENS_MON_MAX_SHIFT) * 1000;
    st->hw_min_temp_mc = o1rt_sign_extend_9b(mon0, O1RT_TSENS_MON_MIN_SHIFT) * 1000;

    for (ch = 0U; ch < O1RT_TSENS_COUNT; ch++) {
        uint32_t vreg = ops->rd32(ctx, O1RT_TSENS_SENSOR1_MSG + (ch << 2));
        int32_t tmc = O1RT_TEMP_INVALID_MC;
        if (o1rt_tsens_decode_channel(vreg, &tmc)) {
            vmask |= (1U << ch);
            if (smax == O1RT_TEMP_INVALID_MC || tmc > smax) smax = tmc;
            if (smin == O1RT_TEMP_INVALID_MC || tmc < smin) smin = tmc;
        }
        st->tsens_temp_mc[ch] = tmc;
    }

    st->tsens_valid_mask = vmask;
    st->soc_max_temp_mc  = smax;
    st->soc_min_temp_mc  = smin;
    st->cpub_max_mc      = o1rt_max_masked_temp(st->tsens_temp_mc, vmask, O1RT_TSENS_MASK_CPUB);
    st->cpum_max_mc      = o1rt_max_masked_temp(st->tsens_temp_mc, vmask, O1RT_TSENS_MASK_CPUM);
    st->cpul_max_mc      = o1rt_max_masked_temp(st->tsens_temp_mc, vmask, O1RT_TSENS_MASK_CPUL);
    st->gpu_max_mc       = o1rt_max_masked_temp(st->tsens_temp_mc, vmask, O1RT_TSENS_MASK_GPU);
    st->npu_max_mc       = o1rt_max_masked_temp(st->tsens_temp_mc, vmask, O1RT_TSENS_MASK_NPU);

    st->thermal_level = o1rt_classify_thermal_level(
        smax, st->thresh_warm_mc, st->thresh_hot_mc, st->thresh_critical_mc
    );
    if (st->thermal_level >= O1RT_THERM_LEVEL_HOT) {
        st->thermal_alert_events++;
    }
}

/* =========================================================================
 * 5. BL31 0xC3002400 CPU 4-Cluster + L3 Profile & VoteMng 7-Domain Telemetry
 * ========================================================================= */

#define O1RT_FID_BL31_CPU_PROFILE_GET   0xC3002400ULL
#define O1RT_CPU_FREQ_KHZ_MIN           100000U
#define O1RT_CPU_FREQ_KHZ_MAX           5000000U
#define O1RT_CPU_VOLT_MV_MIN            300U
#define O1RT_CPU_VOLT_MV_MAX            1500U

/* VoteMng xctrlcpu (0xEB010000) Mode 2 read-only result offsets (arb 0..6) */
#define O1RT_VM_M2_MAX_BASE             0x124U
#define O1RT_VM_M2_MIN_BASE             0x128U
#define O1RT_VM_M2_DMD_BASE             0x12CU
#define O1RT_VM_M2_ARB_STRIDE           0x0C0U
#define O1RT_VM_M2_MAX_RES(arb)         (O1RT_VM_M2_MAX_BASE + ((arb) * O1RT_VM_M2_ARB_STRIDE) - 0x0CU)
#define O1RT_VM_M2_MIN_RES(arb)         (O1RT_VM_M2_MIN_BASE + ((arb) * O1RT_VM_M2_ARB_STRIDE) - 0x0CU)
#define O1RT_VM_M2_DMD_RES(arb)         (O1RT_VM_M2_DMD_BASE + ((arb) * O1RT_VM_M2_ARB_STRIDE) - 0x0CU)

typedef struct _O1RT_SMC_RES {
    uint64_t a0;
    uint64_t a1;
    uint64_t a2;
    uint64_t a3;
} O1RT_SMC_RES;

typedef void (*O1RT_SMC_FN)(void *ctx, uint64_t fid, uint64_t arg1, O1RT_SMC_RES *out);

static inline void o1rt_fill_board_opp_bounds(uint32_t board_id, O1RT_CPU_DOMAIN_INFO domains[O1RT_CPU_DOMAIN_COUNT]) {
    /* Verified from live_fdt.dts (05_sensors_rtc_power.md §1.1) */
    if (board_id == O1RT_BOARD_DIJUN) {
        /* dijun (Xiaomi 15S Pro, O2S, freq-level=2, X925 up to 3897.6 MHz) */
        domains[0].opp_min_mhz = 334U;  domains[0].opp_max_mhz = 1795U; domains[0].opp_max_mv = 695U;
        domains[1].opp_min_mhz = 418U;  domains[1].opp_max_mhz = 1891U; domains[1].opp_max_mv = 685U;
        domains[2].opp_min_mhz = 691U;  domains[2].opp_max_mhz = 3398U; domains[2].opp_max_mv = 1030U;
        domains[3].opp_min_mhz = 1891U; domains[3].opp_max_mhz = 3898U; domains[3].opp_max_mv = 1095U;
        domains[4].opp_min_mhz = 334U;  domains[4].opp_max_mhz = 2400U; domains[4].opp_max_mv = 950U;
    } else {
        /* jinghu (Xiaomi Pad 7 Ultra, O80, freq-level=1, X925 up to 3696.0 MHz) */
        domains[0].opp_min_mhz = 334U;  domains[0].opp_max_mhz = 1795U; domains[0].opp_max_mv = 715U;
        domains[1].opp_min_mhz = 418U;  domains[1].opp_max_mhz = 1891U; domains[1].opp_max_mv = 705U;
        domains[2].opp_min_mhz = 691U;  domains[2].opp_max_mhz = 3043U; domains[2].opp_max_mv = 910U;
        domains[3].opp_min_mhz = 1891U; domains[3].opp_max_mhz = 3696U; domains[3].opp_max_mv = 1040U;
        domains[4].opp_min_mhz = 334U;  domains[4].opp_max_mhz = 2400U; domains[4].opp_max_mv = 950U;
    }
}

static inline int o1rt_decode_cpu_profile(const O1RT_SMC_RES *res, O1RT_CPU_DOMAIN_INFO *out) {
    if (!res || !out) return 0;
    out->valid         = 0U;
    out->freq_khz      = 0U;
    out->freq_mhz      = 0U;
    out->logic_volt_mv = 0U;
    out->mem_volt_mv   = 0U;

    if (res->a0 != 0ULL) return 0;
    if (res->a1 < O1RT_CPU_FREQ_KHZ_MIN || res->a1 > O1RT_CPU_FREQ_KHZ_MAX) return 0;
    if (res->a2 > 0ULL && (res->a2 < O1RT_CPU_VOLT_MV_MIN || res->a2 > O1RT_CPU_VOLT_MV_MAX)) return 0;
    if (res->a3 > 0ULL && (res->a3 < O1RT_CPU_VOLT_MV_MIN || res->a3 > O1RT_CPU_VOLT_MV_MAX)) return 0;

    out->valid         = 1U;
    out->freq_khz      = (uint32_t)res->a1;
    out->freq_mhz      = (uint32_t)((res->a1 + 500ULL) / 1000ULL);
    out->logic_volt_mv = (uint32_t)res->a2;
    out->mem_volt_mv   = (uint32_t)res->a3;
    return 1;
}

static inline uint32_t o1rt_sample_cpu_profiles(
    uint32_t board_id, O1RT_SMC_FN smc_fn, void *ctx, O1RT_STATUS_INFO *st
) {
    uint32_t c, ok = 0U;
    if (!st) return 0U;
    st->cpu_valid_mask = 0U;
    o1rt_fill_board_opp_bounds(board_id, st->cpu_domains);
    if (!smc_fn) return 0U;

    for (c = 0U; c < O1RT_CPU_DOMAIN_COUNT; c++) {
        O1RT_SMC_RES res;
        res.a0 = 1ULL; res.a1 = 0ULL; res.a2 = 0ULL; res.a3 = 0ULL;
        smc_fn(ctx, O1RT_FID_BL31_CPU_PROFILE_GET, (uint64_t)c, &res);
        st->smc_calls++;
        if (o1rt_decode_cpu_profile(&res, &st->cpu_domains[c])) {
            st->cpu_valid_mask |= (1U << c);
            ok++;
        }
    }
    return ok;
}

/* Read-only 7-domain VoteMng m2_arbiter_xctrlcpu telemetry (ZERO writes!) */
static inline void o1rt_sample_votemng_domains(
    const O1RT_MMIO_OPS *ops, void *ctx, O1RT_STATUS_INFO *st
) {
    uint32_t arb;
    if (!ops || !ops->rd32 || !st) return;
    st->votemng_ready = 1U;
    for (arb = 0U; arb < O1RT_VOTEMNG_DOMAIN_COUNT; arb++) {
        uint32_t off_max = O1RT_VM_M2_MAX_RES(arb);
        uint32_t off_min = O1RT_VM_M2_MIN_RES(arb);
        uint32_t off_dmd = O1RT_VM_M2_DMD_RES(arb);
        if (off_dmd + 4U > O1RT_VOTEMNG_SIZE) {
            st->votemng_domains[arb].valid = 0U;
            continue;
        }
        st->votemng_domains[arb].max_mhz = ops->rd32(ctx, off_max) & 0xFFFFU;
        st->votemng_domains[arb].min_mhz = ops->rd32(ctx, off_min) & 0xFFFFU;
        st->votemng_domains[arb].dmd_mhz = ops->rd32(ctx, off_dmd) & 0xFFFFU;
        st->votemng_domains[arb].valid   = 1U;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* O1RTCTHERM_CORE_H */
