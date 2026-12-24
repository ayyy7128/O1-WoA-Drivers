/*
 * o1batt_ioctl.h - Shared kernel/userspace ABI for XRING O1 Battery, Fast-Charge
 *                  & USB-C PD DRP Pass-Through Driver (\Device\O1Batt).
 *
 * Targets:
 *   - jinghu (Xiaomi Pad 7 Ultra, O80): 2S series pack, bq27z561 @ I2C20:0x55,
 *                                       SC6601A @ I2C6:0x61, SC6601A_PD @ I2C6:0x62
 *   - dijun  (Xiaomi 15S Pro, O2S):     1S single pack, bq27z561 @ I2C20:0x55,
 *                                       SC6601A @ I2C6:0x61, SC6601A_PD @ I2C6:0x62
 *
 * Freestanding C11 - zero CRT/WDK headers required, zero floating-point types.
 */
#ifndef O1BATT_IOCTL_H
#define O1BATT_IOCTL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O1BATT_ABI_VERSION          0x00010000U

#define O1BATT_NT_DEVICE_NAME       L"\\Device\\O1Batt"
#define O1BATT_DOS_LINK_NAME        L"\\DosDevices\\O1Batt"
#define O1BATT_USER_PATH            L"\\\\.\\O1Batt"

/* Win32 CTL_CODE(FILE_DEVICE_UNKNOWN=0x22, Function, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define O1BATT_CTL_CODE(fn)         ((0x00000022U << 16) | (0U << 14) | ((fn) << 2) | 0U)

#define IOCTL_O1BATT_GET_STATUS         O1BATT_CTL_CODE(0x800U)
#define IOCTL_O1BATT_SET_CHARGE_POLICY  O1BATT_CTL_CODE(0x801U)
#define IOCTL_O1BATT_SET_DRP_MODE       O1BATT_CTL_CODE(0x802U)
#define IOCTL_O1BATT_FORCE_POLL         O1BATT_CTL_CODE(0x803U)
#define IOCTL_O1BATT_GET_DIAG           O1BATT_CTL_CODE(0x804U)

/* Board target identifiers */
#define O1BATT_BOARD_UNKNOWN        0U
#define O1BATT_BOARD_JINGHU         1U  /* Xiaomi Pad 7 Ultra (O80, 2S, otg_en=GPIO_229) */
#define O1BATT_BOARD_DIJUN          2U  /* Xiaomi 15S Pro     (O2S, 1S, otg_en=GPIO_230) */

/* Fuel-gauge / pack topology identifiers */
#define O1BATT_TOPO_AUTO            0U
#define O1BATT_TOPO_DIJUN_1S        1U  /* 1S standalone bq27z561 on I2C20@0x55 */
#define O1BATT_TOPO_JINGHU_2S       2U  /* 2S standalone bq27z561 on I2C20@0x55 */
#define O1BATT_TOPO_DUAL_PARALLEL   3U  /* Dual parallel bq27z561 on I2C20@0x55 + I2C9@0x55 */

/* Active telemetry source bitmask */
#define O1BATT_SRC_FG_MASTER        0x00000001U  /* I2C20 @ 0x55 */
#define O1BATT_SRC_FG_SLAVE         0x00000002U  /* I2C9  @ 0x55 (optional parallel variant) */
#define O1BATT_SRC_SC6601A          0x00000004U  /* I2C6  @ 0x61 */
#define O1BATT_SRC_SC6601A_PD       0x00000008U  /* I2C6  @ 0x62 */
#define O1BATT_SRC_SPMI_CHG_DET     0x00000010U  /* SPMI Ch1 USID 0x0F reg 0x0E04 bit6 */

/* Windows BATTERY_STATUS PowerState flags */
#define O1BATT_PWR_ON_LINE          0x00000001U
#define O1BATT_PWR_DISCHARGING      0x00000002U
#define O1BATT_PWR_CHARGING         0x00000004U
#define O1BATT_PWR_CRITICAL         0x00000008U

/* SC6601A CHG_INT_STAT1[7:5] charger phase */
#define O1BATT_CHG_STAT_NONE        0U
#define O1BATT_CHG_STAT_TRICKLE     1U
#define O1BATT_CHG_STAT_PRECHG      2U
#define O1BATT_CHG_STAT_CC          3U
#define O1BATT_CHG_STAT_CV          4U
#define O1BATT_CHG_STAT_TERM_FULL   5U

/* JEITA thermal protection zones */
#define O1BATT_JEITA_COLD_STOP      0U  /* <  0.0 C : stop charging */
#define O1BATT_JEITA_COOL           1U  /*  0..10 C : reduced charge current */
#define O1BATT_JEITA_NORMAL         2U  /* 10..45 C : full safe charge current */
#define O1BATT_JEITA_WARM           3U  /* 45..52 C : derated charge current */
#define O1BATT_JEITA_HOT_STOP       4U  /* > 52.0 C or die >= 110 C : emergency stop */

/* User-selectable charging profiles (always subject to JEITA & hardware safety guardrails) */
#define O1BATT_PROFILE_AUTO                 0U  /* Hardware default + JEITA supervision */
#define O1BATT_PROFILE_CONSERVATIVE_500MA   1U  /* 500 mA ICL / 500 mA ICHG */
#define O1BATT_PROFILE_STANDARD_1500MA      2U  /* 1500 mA ICL / 1500 mA ICHG */
#define O1BATT_PROFILE_FAST_3000MA          3U  /* 3000 mA ICL / 3000 mA ICHG (5V safe cap) */
#define O1BATT_PROFILE_PAUSE_CHARGE         4U  /* CHG_EN=0 (VBUS still powers system) */
#define O1BATT_PROFILE_RESUME_CHARGE        5U  /* Re-enable CHG_EN=1 at active profile */
#define O1BATT_PROFILE_CUSTOM               6U  /* Custom ICL/ICHG clamped to safe ceiling */

/* Policy clamping reason bits */
#define O1BATT_CLAMP_ICL_MAX        0x00000001U
#define O1BATT_CLAMP_ICL_MIN        0x00000002U
#define O1BATT_CLAMP_ICHG_MAX       0x00000004U
#define O1BATT_CLAMP_JEITA_DERATED  0x00000008U
#define O1BATT_CLAMP_JEITA_STOPPED  0x00000010U
#define O1BATT_CLAMP_DIE_THERMAL    0x00000020U
#define O1BATT_CLAMP_READONLY_GUARD 0x00000040U

/* USB-C PD DRP / Pass-Through operating modes */
#define O1BATT_DRP_AUTO                 0U  /* Dynamic DRP: Rp->Sink+DR_Swap(DFP), Rd->OTG 5V */
#define O1BATT_DRP_SINK_HOST_PASSTHRU   1U  /* Prefer Sink charging + USB Host (DFP via DR_Swap) */
#define O1BATT_DRP_FORCE_SINK           2U  /* Force Rd/Rd Sink only, OTG 5V boost strictly off */
#define O1BATT_DRP_OTG_SOURCE_5V_SAFE   3U  /* Enable 5V OTG boost only when Rd partner & no live VBUS */

/* USB-PD roles */
#define O1BATT_PD_PR_SINK           0U
#define O1BATT_PD_PR_SOURCE         1U
#define O1BATT_PD_DR_UFP            0U
#define O1BATT_PD_DR_DFP            1U

/* PD state flags */
#define O1BATT_PD_FLAG_ATTACHED         0x00000001U
#define O1BATT_PD_FLAG_CONTRACT_ACTIVE  0x00000002U
#define O1BATT_PD_FLAG_PASSTHRU_ACTIVE  0x00000004U  /* Sink + DFP USB Host active! */
#define O1BATT_PD_FLAG_OTG_BOOST_ON     0x00000008U
#define O1BATT_PD_FLAG_DP_PRESERVED     0x00000010U  /* Active o1dp contract preserved */
#define O1BATT_PD_FLAG_DR_SWAP_DONE     0x00000020U
#define O1BATT_PD_FLAG_VBUS_GUARD_TRIP  0x00000040U  /* OTG blocked due to live VBUS or low SoC */

/* Main status structure returned by IOCTL_O1BATT_GET_STATUS / IOCTL_O1BATT_FORCE_POLL */
typedef struct _O1BATT_STATUS_INFO {
    uint32_t abi_version;
    uint32_t board_id;              /* O1BATT_BOARD_* */
    uint32_t topology;              /* O1BATT_TOPO_* */
    uint32_t series_cells;          /* 1 (dijun) or 2 (jinghu) */
    uint32_t active_sources;        /* O1BATT_SRC_* bitmask */
    uint32_t power_state;           /* O1BATT_PWR_* bitmask */

    /* Battery fuel-gauge telemetry */
    uint32_t voltage_mv;            /* Pack voltage in mV */
    int32_t  current_ma;            /* Signed pack current in mA (>0 chg, <0 dsg) */
    int32_t  avg_current_ma;        /* Signed average current in mA */
    int32_t  power_mw;              /* Signed power in mW (>0 chg, <0 dsg) */
    uint32_t soc_pct;               /* 0..100 % */
    uint32_t soh_pct;               /* 0..100 % */
    uint32_t remaining_mah;
    uint32_t full_charge_mah;
    uint32_t design_mah;
    uint32_t remaining_mwh;
    uint32_t full_charge_mwh;
    uint32_t design_mwh;
    uint32_t temp_dk;               /* 0.1 Kelvin (e.g. 2982 = 25.0 C) */
    int32_t  temp_centi_c;          /* 0.01 degC (e.g. 2500 = 25.00 C) */
    uint32_t cycle_count;
    uint32_t tte_min;               /* 0xFFFF = unknown */
    uint32_t ttf_min;               /* 0xFFFF = unknown */
    uint32_t fg_flags;              /* bq27z561 flags (bit5=FC, bit6=DSG) */

    /* SC6601A @ 0x61 charger & ADC telemetry */
    uint32_t sc_online;             /* 1 if VBUS/VAC present */
    uint32_t sc_chg_stat;           /* O1BATT_CHG_STAT_* */
    uint32_t vbus_mv;               /* VBUS ADC mV */
    uint32_t ibus_ma;               /* IBUS ADC mA */
    uint32_t sc_vbat_mv;            /* SC6601A side VBAT ADC mV (half pack on jinghu) */
    uint32_t sc_ibat_ma;            /* SC6601A side IBAT ADC mA */
    int32_t  sc_die_temp_c;         /* SC6601A die temp in degC */
    uint32_t pmic_chg_det;          /* SPMI 0x0E04 bit6 CHG_DET */

    /* Active charging policy & JEITA thermal guardrails */
    uint32_t charge_profile;        /* O1BATT_PROFILE_* */
    uint32_t jeita_zone;            /* O1BATT_JEITA_* */
    uint32_t applied_icl_ma;        /* Effective IINDPM limit in mA */
    uint32_t applied_ichg_ma;       /* Effective ICHG limit in mA */
    uint32_t chg_enabled;           /* 1=charging allowed, 0=paused/thermal-stopped */
    uint32_t clamp_flags;           /* O1BATT_CLAMP_* */

    /* USB-C PD DRP / Pass-Through state */
    uint32_t drp_mode;              /* O1BATT_DRP_* */
    uint32_t pd_flags;              /* O1BATT_PD_FLAG_* */
    uint32_t pd_power_role;         /* O1BATT_PD_PR_* */
    uint32_t pd_data_role;          /* O1BATT_PD_DR_* */
    uint32_t pd_orientation;        /* 0=CC1, 1=CC2 */
    uint32_t pd_contract_mv;        /* Negotiated PDO voltage (strictly <= 5500 mV) */
    uint32_t pd_contract_ma;        /* Negotiated PDO current (strictly <= 3000 mA) */

    /* Health & diagnostics counters */
    uint32_t poll_count;
    uint32_t i2c20_errors;
    uint32_t i2c6_errors;
    uint32_t i2c_recoveries;
    uint32_t battc_registered;
} O1BATT_STATUS_INFO;

/* Request for IOCTL_O1BATT_SET_CHARGE_POLICY */
typedef struct _O1BATT_CHARGE_POLICY_REQ {
    uint32_t abi_version;
    uint32_t profile;               /* O1BATT_PROFILE_* */
    uint32_t requested_icl_ma;      /* Used when profile == CUSTOM */
    uint32_t requested_ichg_ma;     /* Used when profile == CUSTOM */
    uint32_t apply_to_hw;           /* 1 = write verified safe SC6601A regs, 0 = shadow policy only */
} O1BATT_CHARGE_POLICY_REQ;

typedef struct _O1BATT_CHARGE_POLICY_RESP {
    uint32_t abi_version;
    uint32_t effective_profile;
    uint32_t applied_icl_ma;
    uint32_t applied_ichg_ma;
    uint32_t chg_enabled;
    uint32_t jeita_zone;
    uint32_t clamp_flags;
    uint32_t hw_write_status;       /* 0 = ok or shadow, nonzero = I2C/guard error */
} O1BATT_CHARGE_POLICY_RESP;

/* Request for IOCTL_O1BATT_SET_DRP_MODE */
typedef struct _O1BATT_DRP_MODE_REQ {
    uint32_t abi_version;
    uint32_t drp_mode;              /* O1BATT_DRP_* */
    uint32_t request_dr_swap;       /* 1 = immediately attempt DR_Swap when Sink+UFP */
    uint32_t max_sink_ma;           /* 0 = default (3000mA), strictly clamped <= 3000mA */
    uint32_t max_source_ma;         /* 0 = board default (1000mA jinghu / 1200mA dijun) */
} O1BATT_DRP_MODE_REQ;

typedef struct _O1BATT_DRP_MODE_RESP {
    uint32_t abi_version;
    uint32_t active_drp_mode;
    uint32_t pd_flags;
    uint32_t pd_power_role;
    uint32_t pd_data_role;
    uint32_t pd_contract_mv;
    uint32_t pd_contract_ma;
    uint32_t otg_boost_on;
    uint32_t action_status;         /* 0 = ok, nonzero = error/deferred */
} O1BATT_DRP_MODE_RESP;

/* Raw diagnostic snapshot returned by IOCTL_O1BATT_GET_DIAG */
typedef struct _O1BATT_DIAG_INFO {
    uint32_t abi_version;
    uint32_t board_id;
    uint32_t fg_master_valid;
    uint32_t fg_slave_valid;
    uint32_t fg_master_mv;
    int32_t  fg_master_ma;
    uint32_t fg_master_soc;
    uint32_t fg_slave_mv;
    int32_t  fg_slave_ma;
    uint32_t fg_slave_soc;

    uint8_t  sc_dev_id;
    uint8_t  sc_hk_stat;
    uint8_t  sc_chg_stat0;
    uint8_t  sc_chg_stat1;
    uint8_t  sc_reg_iindpm;         /* reg 0x34 */
    uint8_t  sc_reg_ichg;           /* reg 0x32 */
    uint8_t  sc_reg_chg_ctrl;       /* reg 0x3C */
    uint8_t  sc_reg_adc_ctrl;       /* reg 0x0F */

    uint16_t tcpc_vid;
    uint16_t tcpc_pid;
    uint8_t  tcpc_role_ctrl;        /* reg 0x1A */
    uint8_t  tcpc_cc_status;        /* reg 0x1D */
    uint8_t  tcpc_pwr_status;       /* reg 0x1E */
    uint8_t  tcpc_rx_detect;        /* reg 0x2F */

    uint32_t prj060_blocked;
    uint32_t forbidden_reg_blocked;
    uint32_t i2c6_lock_timeouts;
    uint32_t spmi_lock_timeouts;
    uint32_t i2c20_last_abrt;
    uint32_t i2c6_last_abrt;
    uint32_t i2c20_recoveries;
    uint32_t i2c6_recoveries;
    uint32_t battc_status_notifies;
    uint32_t reserved;
} O1BATT_DIAG_INFO;

#ifdef __cplusplus
}
#endif

#endif /* O1BATT_IOCTL_H */
