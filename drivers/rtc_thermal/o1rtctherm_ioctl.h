/*
 * o1rtctherm_ioctl.h - Shared kernel/userspace ABI for XRING O1 PMIC Hardware RTC,
 *                      SoC tsensor (22-ch) Thermal Monitor & 4-Cluster CPU OPP /
 *                      VoteMng 7-Domain Telemetry Driver (\Device\O1RtcTherm).
 *
 * Targets:
 *   - jinghu (Xiaomi Pad 7 Ultra, O80): CPUB X925 max 3696.0 MHz, CPUM max 3043.2 MHz
 *   - dijun  (Xiaomi 15S Pro,     O2S): CPUB X925 max 3897.6 MHz, CPUM max 3398.4 MHz
 *
 * Freestanding C11 - zero CRT/WDK headers, zero floating-point types.
 */
#ifndef O1RTCTHERM_IOCTL_H
#define O1RTCTHERM_IOCTL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O1RT_ABI_VERSION                0x00010000U

#define O1RT_NT_DEVICE_NAME             L"\\Device\\O1RtcTherm"
#define O1RT_DOS_LINK_NAME              L"\\DosDevices\\O1RtcTherm"
#define O1RT_USER_PATH                  L"\\\\.\\O1RtcTherm"

/* Win32 CTL_CODE(FILE_DEVICE_UNKNOWN=0x22, Function, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define O1RT_CTL_CODE(fn)               ((0x00000022U << 16) | (0U << 14) | ((fn) << 2) | 0U)

#define IOCTL_O1RTCTHERM_GET_STATUS     O1RT_CTL_CODE(0x800U)
#define IOCTL_O1RTCTHERM_RTC_READ       O1RT_CTL_CODE(0x801U)
#define IOCTL_O1RTCTHERM_RTC_WRITE      O1RT_CTL_CODE(0x802U)
#define IOCTL_O1RTCTHERM_SET_THRESHOLDS O1RT_CTL_CODE(0x803U)
#define IOCTL_O1RTCTHERM_FORCE_POLL     O1RT_CTL_CODE(0x804U)

#define O1RT_BOARD_UNKNOWN              0U
#define O1RT_BOARD_JINGHU               1U  /* Xiaomi Pad 7 Ultra (O80, freq-level=1, 3.70GHz) */
#define O1RT_BOARD_DIJUN                2U  /* Xiaomi 15S Pro     (O2S, freq-level=2, 3.90GHz) */

#define O1RT_TSENS_COUNT                22U /* tsensor@0xEB008000 channels 0..21 */
#define O1RT_CPU_DOMAIN_COUNT           5U  /* 0:CPUL, 1:CPUM_LP, 2:CPUM, 3:CPUB, 4:L3 */
#define O1RT_VOTEMNG_DOMAIN_COUNT       7U  /* 0:CPUL, 1:CPUM_LP, 2:CPUM, 3:CPUB, 4:L3, 5:NPU, 6:GPU */

/* Thermal alert severity levels (strictly read-only supervision) */
#define O1RT_THERM_LEVEL_NORMAL         0U
#define O1RT_THERM_LEVEL_WARM           1U
#define O1RT_THERM_LEVEL_HOT            2U
#define O1RT_THERM_LEVEL_CRITICAL       3U

/* Invalid temperature sentinel (-273000 mC) */
#define O1RT_TEMP_INVALID_MC            (-273000)

typedef struct _O1RT_RTC_DATA {
    uint32_t abi_version;
    uint32_t valid;                 /* 1 = valid anti-tear RTC reading */
    uint32_t epoch_sec;             /* 32-bit UNIX epoch seconds */
    uint32_t cnt_enabled;           /* TOP_REG_SW_RTC_CNT_EN (0x0244) bit 0 */
    uint32_t status_code;           /* 0 = OK, nonzero = error */
    uint32_t retries_used;          /* Anti-tear retry count */
} O1RT_RTC_DATA;

typedef struct _O1RT_RTC_WRITE_REQ {
    uint32_t abi_version;
    uint32_t target_epoch_sec;      /* Strictly validated in [1700000000, 4100000000] */
    uint32_t ensure_cnt_en;         /* 1 = ensure TOP_REG_SW_RTC_CNT_EN bit 0 is set */
    uint32_t reserved;
} O1RT_RTC_WRITE_REQ;

typedef struct _O1RT_CPU_DOMAIN_INFO {
    uint32_t valid;                 /* 1 = BL31 0xC3002400 returned valid profile */
    uint32_t freq_khz;              /* Live frequency in KHz */
    uint32_t freq_mhz;              /* Rounded frequency in MHz */
    uint32_t logic_volt_mv;         /* Logic rail voltage in mV */
    uint32_t mem_volt_mv;           /* Memory rail voltage in mV */
    uint32_t opp_min_mhz;           /* Board-specific DT OPP floor (MHz) */
    uint32_t opp_max_mhz;           /* Board-specific DT OPP ceiling (MHz) */
    uint32_t opp_max_mv;            /* Board-specific DT OPP ceiling voltage (mV) */
} O1RT_CPU_DOMAIN_INFO;

typedef struct _O1RT_VOTEMNG_DOMAIN_INFO {
    uint32_t max_mhz;               /* m2_arbiter_xctrlcpu MAX_RES (MHz) */
    uint32_t min_mhz;               /* m2_arbiter_xctrlcpu MIN_RES (MHz) */
    uint32_t dmd_mhz;               /* m2_arbiter_xctrlcpu DMD_RES (MHz) */
    uint32_t valid;
} O1RT_VOTEMNG_DOMAIN_INFO;

typedef struct _O1RT_THRESHOLDS_REQ {
    uint32_t abi_version;
    int32_t  warm_mc;               /* Clamped [50000, 85000] */
    int32_t  hot_mc;                /* Clamped [65000, 95000] */
    int32_t  critical_mc;           /* Clamped [80000, 105000] */
} O1RT_THRESHOLDS_REQ;

typedef struct _O1RT_STATUS_INFO {
    uint32_t abi_version;
    uint32_t board_id;              /* O1RT_BOARD_* */
    uint32_t poll_count;
    uint32_t reserved0;

    /* PMIC Hardware RTC */
    O1RT_RTC_DATA rtc;

    /* SoC tsensor@0xEB008000 (22 sensors, strictly read-only) */
    uint32_t tsens_valid_mask;      /* Bits [21:0]: valid & FAULTN==1 */
    uint32_t tsens_hw_faultn_reg;   /* Raw TSENSORC_SENSOR_FAULTN (0x2058) */
    int32_t  tsens_temp_mc[O1RT_TSENS_COUNT];
    int32_t  hw_max_temp_mc;        /* From TSENSORC_MONITOR_MSG0 [8:0] */
    int32_t  hw_min_temp_mc;        /* From TSENSORC_MONITOR_MSG0 [23:15] */
    int32_t  soc_max_temp_mc;       /* Peak across valid channels */
    int32_t  soc_min_temp_mc;       /* Min across valid channels */
    int32_t  cpub_max_mc;           /* X925 cores (ch 1, 2) */
    int32_t  cpum_max_mc;           /* A725H cores (ch 3, 12) */
    int32_t  cpul_max_mc;           /* A520/A725L (ch 0, 4) */
    int32_t  gpu_max_mc;            /* GPU (ch 16, 18..21) */
    int32_t  npu_max_mc;            /* NPU (ch 10, 13..15) */

    uint32_t thermal_level;         /* O1RT_THERM_LEVEL_* */
    int32_t  thresh_warm_mc;
    int32_t  thresh_hot_mc;
    int32_t  thresh_critical_mc;
    uint32_t thermal_alert_events;

    /* BL31 0xC3002400 5-Domain CPU/L3 Telemetry (CPU0-pinned SMC) */
    uint32_t cpu_valid_mask;
    O1RT_CPU_DOMAIN_INFO cpu_domains[O1RT_CPU_DOMAIN_COUNT];

    /* VoteMng 0xEB010000 7-Domain Read-Only Frequency Telemetry */
    uint32_t votemng_ready;
    O1RT_VOTEMNG_DOMAIN_INFO votemng_domains[O1RT_VOTEMNG_DOMAIN_COUNT];

    /* Security & Synchronization Audit Counters */
    uint32_t spmi_lock_timeouts;
    uint32_t spmi_errors;
    uint32_t spmi_fence_blocked;
    uint32_t prj060_blocked;
    uint32_t smc_calls;
} O1RT_STATUS_INFO;

#ifdef __cplusplus
}
#endif

#endif /* O1RTCTHERM_IOCTL_H */
