/*
 * o1hall_ioctl.h — Shared IOCTL & Telemetry ABI for XRING O1 Hall Sensor Driver (o1hall.sys)
 *
 * Target      : Xiaomi Pad 7S Pro (violin / O81A, XRING O1)
 * ACPI HID    : ACPI\XRNG0D01 (Device HAL0 in violin DSDT)
 * Device path : \\.\O1Hall (\Device\O1Hall <-> \DosDevices\O1Hall)
 * Hardware    : LPIS GPIO0 (DW-APB-GPIO @ 0xE000C000, EXT_PORTA = +0x50, DDR = +0x04)
 *                 - lid_hall   : GPIO_004 (bit 4),  active-LOW (0 = cover closed, 1 = open)
 *                 - table_hall : GPIO_010 (bit 10), active-LOW (0 = folded behind tablet, 1 = normal)
 *               LPIS_IOC (0xE000D000, NS < 0x800): +0x002C (GPIO_004), +0x0040 (GPIO_010)
 *               LPIS_IOM (0xE1506000, NS < 0x800): +0x002C (GPIO_004), +0x0040 (GPIO_010)
 */

#ifndef O1HALL_IOCTL_H
#define O1HALL_IOCTL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O1HALL_ABI_VERSION              0x00010000u

/* CTL_CODE(FILE_DEVICE_UNKNOWN=0x22, Func, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define O1HALL_CTL_CODE(func)           ((0x00000022u << 16) | ((uint32_t)(func) << 2))

#define IOCTL_O1HALL_GET_STATUS         O1HALL_CTL_CODE(0x800u) /* OUT: O1HALL_STATUS_INFO */
#define IOCTL_O1HALL_SET_CONFIG         O1HALL_CTL_CODE(0x801u) /* IN:  O1HALL_CONFIG_REQ  */
#define IOCTL_O1HALL_SIMULATE           O1HALL_CTL_CODE(0x802u) /* IN:  O1HALL_SIM_REQ, OUT: O1HALL_SIM_RESP */

/* CloseAction policy */
#define O1HALL_CLOSE_ACTION_NONE        0u /* Monitor-only: log & telemetry, emit no HID report */
#define O1HALL_CLOSE_ACTION_LOCK_WIN_L  1u /* Default: emit Win+L (Left GUI 0x08 + 'L' 0x0F, 40ms) */
#define O1HALL_CLOSE_ACTION_SYS_SLEEP   2u /* Optional: emit System Control Sleep (Usage 0x82) */

/* Config update bitmask flags */
#define O1HALL_CFG_FLAG_CLOSE_ACTION        (1u << 0)
#define O1HALL_CFG_FLAG_WAKE_ON_OPEN        (1u << 1)
#define O1HALL_CFG_FLAG_IGNORE_WHEN_TABLE   (1u << 2)
#define O1HALL_CFG_FLAG_DEBOUNCE_MS         (1u << 3)
#define O1HALL_CFG_FLAG_COOLDOWN_MS         (1u << 4)
#define O1HALL_CFG_FLAG_POLL_MS             (1u << 5)

/* Simulation actions for IOCTL_O1HALL_SIMULATE */
#define O1HALL_SIM_ACTION_QUERY         0u /* Dry-run / query current configured close/open actions */
#define O1HALL_SIM_ACTION_LID_CLOSE     1u /* Trigger (or dry-run) configured Lid Close HID action */
#define O1HALL_SIM_ACTION_LID_OPEN      2u /* Trigger (or dry-run) configured Lid Open wake tap */
#define O1HALL_SIM_ACTION_RESET_COUNTS  3u /* Reset telemetry edge counters */

typedef struct _O1HALL_STATUS_INFO {
    uint32_t abi_version;
    uint32_t ext_porta;                     /* Raw LPIS GPIO0 EXT_PORTA (+0x50) */
    uint32_t lid_closed;                    /* Debounced lid state: 1=closed, 0=open */
    uint32_t table_active;                  /* Debounced table hall: 1=folded behind, 0=normal */
    uint32_t lid_raw;                       /* Instantaneous active-LOW lid state (1=magnet near) */
    uint32_t table_raw;                     /* Instantaneous active-LOW table state (1=magnet near) */
    uint32_t close_count;                   /* Debounced lid-close edge count */
    uint32_t open_count;                    /* Debounced lid-open edge count */
    uint32_t table_count;                   /* Debounced table-hall assert edge count */
    uint32_t close_action;                  /* O1HALL_CLOSE_ACTION_* */
    uint32_t wake_on_open;                  /* 0 or 1 */
    uint32_t ignore_when_table;             /* 0 or 1 */
    uint32_t debounce_ms;                   /* default 80 */
    uint32_t cooldown_ms;                   /* default 1000 */
    uint32_t poll_interval_ms;              /* default 20 */
    uint32_t boot_suppressed;               /* 1 if booted closed and not yet opened */
    uint64_t gpio_phys;                     /* 0xE000C000 */
    int32_t  pinctrl_rc;                    /* 0 = NS IOC/IOM pull-up OK, <0 = error */
    uint32_t gpio_ready;                    /* 1 if LPIS GPIO0 mapped & readable */
    uint32_t ioc_lid_val;                   /* LPIS_IOC +0x002C post-config value */
    uint32_t ioc_table_val;                 /* LPIS_IOC +0x0040 post-config value */
    uint32_t iom_lid_val;                   /* LPIS_IOM +0x002C post-config value */
    uint32_t iom_table_val;                 /* LPIS_IOM +0x0040 post-config value */
    uint32_t close_suppressed_table_cnt;
    uint32_t close_suppressed_cooldown_cnt;
    uint32_t hid_desc_cnt;
    uint32_t hid_rdesc_cnt;
    uint32_t hid_read_irp_cnt;
    uint32_t hid_deliver_cnt;
    uint32_t hid_queue_cnt;
    uint32_t sim_cnt;
} O1HALL_STATUS_INFO;

typedef struct _O1HALL_CONFIG_REQ {
    uint32_t flags;                         /* O1HALL_CFG_FLAG_* */
    uint32_t close_action;                  /* 0=none, 1=Win+L, 2=Sleep */
    uint32_t wake_on_open;                  /* 0 or 1 */
    uint32_t ignore_when_table;             /* 0 or 1 */
    uint32_t debounce_ms;                   /* clamped 20..1000 */
    uint32_t cooldown_ms;                   /* clamped 100..10000 */
    uint32_t poll_interval_ms;              /* clamped 10..100 */
} O1HALL_CONFIG_REQ;

typedef struct _O1HALL_SIM_REQ {
    uint32_t action;                        /* O1HALL_SIM_ACTION_* */
    uint32_t dry_run;                       /* 1 = query/dry-run only, 0 = emit HID reports */
} O1HALL_SIM_REQ;

typedef struct _O1HALL_SIM_RESP {
    uint32_t report_id;                     /* 0=none, 1=Keyboard, 2=SystemControl */
    uint32_t code;                          /* Keyboard: (mod<<8)|key; SystemControl: usage bits */
    uint32_t executed;                      /* 1 if HID report was actually delivered */
    uint32_t reserved;
} O1HALL_SIM_RESP;

#ifdef __cplusplus
}
#endif

#endif /* O1HALL_IOCTL_H */
