/*
 * o1btn_ioctl.h — Shared IOCTL & Telemetry ABI for XRING O1 Physical Buttons Driver (o1btn.sys)
 *
 * Targets:
 *   - Xiaomi Pad 7 Ultra (jinghu / XRING O1)
 *   - Xiaomi 15S Pro     (dijun  / XRING O1)
 *
 * Device path : \\.\O1Btn  (\Device\O1Btn <-> \DosDevices\O1Btn)
 * Hardware    : Non-Secure SPMI Ch1 (0xE0001000 + 0x1A0/0x1B0) -> PMIC USID 0x0F
 *               TOP_REG_PCTRL_STATUS3 (0x0E04) [active-LOW: b3=VolDn, b4=VolUp, b5=Power, b6=ChgDet]
 * Concurrency : Serialized via \BaseNamedObjects\O1SpmiFfaSync
 */

#ifndef O1BTN_IOCTL_H
#define O1BTN_IOCTL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O1BTN_ABI_VERSION           0x00010000u

/* CTL_CODE(FILE_DEVICE_UNKNOWN=0x22, Func, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define O1BTN_CTL_CODE(func)        ((0x00000022u << 16) | ((uint32_t)(func) << 2))

#define IOCTL_O1BTN_GET_STATUS      O1BTN_CTL_CODE(0x800u) /* OUT: O1BTN_STATUS_INFO */
#define IOCTL_O1BTN_SET_CONFIG      O1BTN_CTL_CODE(0x801u) /* IN:  O1BTN_CONFIG_REQ  */
#define IOCTL_O1BTN_INJECT_KEY      O1BTN_CTL_CODE(0x802u) /* IN:  O1BTN_INJECT_REQ  */
#define IOCTL_O1BTN_RESET_COUNTERS  O1BTN_CTL_CODE(0x803u) /* none */
#define IOCTL_O1BTN_WAIT_EVENT      O1BTN_CTL_CODE(0x804u) /* OUT: O1BTN_EVENT_OUT (blocking cancel-safe wait) */

/* Event IDs returned by IOCTL_O1BTN_WAIT_EVENT */
#define O1BTN_EVENT_NONE            0u
#define O1BTN_EVENT_SLIDE_SHUTDOWN  1u /* Power button long-press -> invoke SlideToShutDown.exe */

/* Target board IDs */
#define O1BTN_TARGET_ID_JINGHU      1u
#define O1BTN_TARGET_ID_DIJUN       2u

/* Debounced logical button mask bits */
#define O1BTN_MASK_VOL_UP           (1u << 0)
#define O1BTN_MASK_VOL_DOWN         (1u << 1)
#define O1BTN_MASK_POWER            (1u << 2)
#define O1BTN_MASK_MUTE_CHORD       (1u << 3)

/* Power button policy (mode 0 = Smart Lock + SlideToShutDown for no-S3/no-AOAC Win11 ARM64 tablets!) */
#define O1BTN_PWR_MODE_SMART_LOCK_SLIDE    0u /* Default: short press -> Win+L Lock; long press (>=1.2s) -> SlideToShutDown */
#define O1BTN_PWR_MODE_SMART_LOCK_SHUTDOWN 0u /* Compatibility alias for default mode 0 */
#define O1BTN_PWR_MODE_NATIVE_POWER_BTN    0u /* Compatibility alias for default mode 0 */
#define O1BTN_PWR_MODE_ALLOW_POWER_DOWN    0u /* Compatibility alias */
#define O1BTN_PWR_MODE_SAFE_SLEEP          1u /* Optional: short press -> System Sleep (0x82); long press -> log only */
#define O1BTN_PWR_MODE_DISABLED            2u /* Telemetry only; emit zero System Control/Lock HID reports */

/* Synthetic test key IDs for IOCTL_O1BTN_INJECT_KEY */
#define O1BTN_INJECT_VOL_UP         1u /* Consumer 0xE9 press+release -> triggers Win11 native Volume OSD */
#define O1BTN_INJECT_VOL_DOWN       2u /* Consumer 0xEA press+release -> triggers Win11 native Volume OSD */
#define O1BTN_INJECT_MUTE           3u /* Consumer 0xE2 press+release -> toggles Win11 Mute OSD */
#define O1BTN_INJECT_PLAY_PAUSE     4u /* Consumer 0xCD press+release */
#define O1BTN_INJECT_SYS_SLEEP      5u /* System Control 0x82 press+release */
#define O1BTN_INJECT_SYS_POWER_DOWN 6u /* System Control 0x81 (requires allow_power_down mode + magic!) */

#define O1BTN_POWER_DOWN_MAGIC      0x50575244u /* 'PWRD' explicit unlock token */

typedef struct _O1BTN_STATUS_INFO {
    uint32_t abi_version;
    uint32_t target_id;             /* 1=jinghu, 2=dijun */
    uint32_t spmi_ready;            /* 1 if SPMI CH1 mapped & responding */
    uint32_t spmi_mutex_ready;      /* 1 if \BaseNamedObjects\O1SpmiFfaSync created */
    uint32_t pwr_mode;              /* O1BTN_PWR_MODE_* */
    uint32_t poll_interval_ms;      /* default 20 */
    uint32_t long_press_ms;         /* default 1200 */
    uint32_t chord_mute_enable;     /* default 1 */

    uint8_t  last_status3;          /* Raw PMIC TOP_REG_PCTRL_STATUS3 (0x0E04), idle ~0x39 */
    uint8_t  raw_key_mask;          /* Current instantaneous decoded O1BTN_MASK_* */
    uint8_t  stable_key_mask;       /* Debounced O1BTN_MASK_* */
    uint8_t  chg_det;               /* Bit 6 of PCTRL_STATUS3 (VBUS present) */

    uint32_t pmic_rtc_epoch;        /* Read-only snapshot of PMIC RTC 0x0228..0x022B */
    uint32_t spmi_read_ok_cnt;
    uint32_t spmi_read_err_cnt;
    uint32_t glitch_reject_cnt;     /* 0x00 / 0xFF bus glitch rejections */

    uint32_t vol_up_press_cnt;
    uint32_t vol_dn_press_cnt;
    uint32_t mute_chord_cnt;
    uint32_t pwr_short_cnt;
    uint32_t pwr_long_cnt;
    uint32_t pwr_stuck_suppressed_cnt;

    uint32_t hid_desc_cnt;
    uint32_t hid_rdesc_cnt;
    uint32_t hid_read_irp_cnt;
    uint32_t hid_deliver_cnt;
    uint32_t hid_queue_cnt;
    uint32_t inject_cnt;
} O1BTN_STATUS_INFO;

typedef struct _O1BTN_CONFIG_REQ {
    uint32_t flags;                 /* bit0=pwr_mode, bit1=poll_ms, bit2=long_press_ms, bit3=chord_mute */
    uint32_t pwr_mode;
    uint32_t poll_interval_ms;      /* clamped 10..100 ms */
    uint32_t long_press_ms;         /* clamped 600..3500 ms */
    uint32_t chord_mute_enable;     /* 0 or 1 */
} O1BTN_CONFIG_REQ;

#define O1BTN_CFG_FLAG_PWR_MODE     (1u << 0)
#define O1BTN_CFG_FLAG_POLL_MS      (1u << 1)
#define O1BTN_CFG_FLAG_LONG_MS      (1u << 2)
#define O1BTN_CFG_FLAG_CHORD_MUTE   (1u << 3)

typedef struct _O1BTN_INJECT_REQ {
    uint32_t key_id;                /* O1BTN_INJECT_* */
    uint32_t hold_ms;               /* clamped 20..300 ms */
    uint32_t safety_magic;          /* required only for O1BTN_INJECT_SYS_POWER_DOWN */
} O1BTN_INJECT_REQ;

typedef struct _O1BTN_EVENT_OUT {
    uint32_t event_id;              /* O1BTN_EVENT_* */
    uint32_t seq;                   /* Monotonic sequence counter */
    uint32_t hold_ms;               /* Button hold duration in ms */
    uint32_t reserved;
} O1BTN_EVENT_OUT;

#ifdef __cplusplus
}
#endif

#endif /* O1BTN_IOCTL_H */
