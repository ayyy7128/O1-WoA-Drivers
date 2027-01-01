/*
 * o1sensor.c - XRING O1 SensorHub HID Sensor Collection Minidriver
 *
 * Target: Xiaomi Pad 7S Pro (violin / O81A, XRING O1, Windows 11 ARM64)
 * Binding: ROOT\O1SENSOR (WDM + HIDClass Minidriver, no DSDT change needed)
 *
 * Exposes standard Windows HID Sensor Collections (Usage Page 0x20):
 *   - Report ID 1: Accelerometer 3D (0x20:0x73) -> milli-G (UnitExp -3)
 *   - Report ID 2: Gyrometer 3D     (0x20:0x76) -> milli-deg/s (UnitExp -3)
 *
 * Hardware transport (binary-verified from stock violin vendor_dlkm + vendor HAL):
 *   - LPIS_IPC_NS @ 0xE1509000 (vc_id=0x40 app_router tx=0 rx=7, vc_id=0x42 boot tx=0 rx=9)
 *   - SH_STATUS   @ 0xE1508088 (bit 29 = boot done)
 *   - SHUB DTS    @ 0x45300000 (BSP DTS + APP DTS @ +0x1050 for bmi3xy SPI10)
 *   - SHUB SHM    @ 0x45310000 (TX 0x30000, magic 0xAB55), 0x45340000 (RX 0x40000)
 *   - SPMI Ch1    @ 0xE0001000 (USID 0x0F lldo3/mldo4/hldo6, synced via O1SpmiFfaSync)
 *
 * Pure freestanding C11, 0 SIMD/FP instructions (-mgeneral-regs-only).
 */

#include <stdint.h>
#include <stddef.h>
#include "o1sensor_ioctl.h"

#define O1SENSOR_DRV_VERSION_U32  0x01000017U
#define O1SENSOR_DRV_VERSION_STR  "1.0.0.23"

/* =========================================================================
 * Freestanding memory helpers (no CRT / no SIMD)
 * ========================================================================= */
static void o1s_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; i++) p[i] = 0;
}

static void o1s_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static int o1s_memeq(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0; i < n; i++) {
        if (pa[i] != pb[i]) return 0;
    }
    return 1;
}

static uint16_t o1s_rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t o1s_rd32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t o1s_rd64(const uint8_t *p) {
    return (uint64_t)o1s_rd32(p) | ((uint64_t)o1s_rd32(p + 4) << 32);
}

static void o1s_wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void o1s_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void o1s_wr64(uint8_t *p, uint64_t v) {
    o1s_wr32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    o1s_wr32(p + 4, (uint32_t)(v >> 32));
}

/* =========================================================================
 * Pure-Integer IEEE-754 float32 -> Scaled int32_t (ZERO FP/SIMD!)
 *
 * Computes round(f32(bits) * scale_num / scale_den) with saturation to
 * [INT32_MIN, INT32_MAX].
 *   - Accel m/s^2 -> milli-G:     scale_num = 100000000ULL, scale_den = 980665ULL
 *   - Gyro rad/s  -> milli-deg/s: scale_num = 572957795ULL, scale_den = 10000ULL
 * ========================================================================= */
#define O1S_ACCEL_SCALE_NUM  100000000ULL
#define O1S_ACCEL_SCALE_DEN  980665ULL
#define O1S_GYRO_SCALE_NUM   572957795ULL
#define O1S_GYRO_SCALE_DEN   10000ULL

static int32_t o1s_f32_to_scaled_i32(uint32_t bits, uint64_t scale_num, uint64_t scale_den) {
    uint32_t sign = bits >> 31;
    uint32_t exp  = (bits >> 23) & 0xFFU;
    uint32_t frac = bits & 0x7FFFFFU;

    if (scale_den == 0ULL) return 0;

    /* NaN / Inf */
    if (exp == 0xFFU) {
        if (frac != 0U) return 0; /* NaN -> 0 */
        return sign ? (-2147483647 - 1) : 2147483647;
    }

    /* Zero */
    if (exp == 0U && frac == 0U) return 0;

    uint64_t mant;
    int32_t e;
    if (exp == 0U) {
        /* Subnormal: frac * 2^(-149) */
        mant = (uint64_t)frac;
        e = -149;
    } else {
        /* Normal: (2^23 + frac) * 2^(exp - 127 - 23) */
        mant = (1ULL << 23) | (uint64_t)frac;
        e = (int32_t)exp - 150;
    }

    /* mant < 2^24, scale_num <= 6e8 => num < 2^54 (no overflow in uint64_t) */
    uint64_t num = mant * scale_num;
    uint64_t q   = num / scale_den;
    uint64_t rem = num % scale_den;
    uint64_t mag = 0ULL;

    if (e >= 0) {
        if (e >= 32) {
            mag = 0x80000000ULL;
        } else {
            uint64_t sh = (uint64_t)e;
            if (q >= (1ULL << (32U - sh))) {
                mag = 0x80000000ULL;
            } else {
                /* rem < scale_den <= 1e6; rem << sh may exceed 64 bits only if sh large,
                 * but here sh <= 31 and scale_den <= 1e6 => rem << sh < 2^52 */
                uint64_t frac_num = (rem << sh) + (scale_den >> 1);
                mag = (q << sh) + (frac_num / scale_den);
            }
        }
    } else {
        uint32_t sh = (uint32_t)(-e);
        if (sh >= 63U) {
            mag = 0ULL;
        } else if (sh == 0U) {
            mag = q + ((rem * 2ULL >= scale_den) ? 1ULL : 0ULL);
        } else {
            uint64_t hi   = q >> sh;
            uint64_t lo   = q & ((1ULL << sh) - 1ULL);
            uint64_t half = 1ULL << (sh - 1U);
            uint64_t round_up = (lo > half || (lo == half)) ? 1ULL : 0ULL;
            mag = hi + round_up;
        }
    }

    if (sign) {
        if (mag >= 0x80000000ULL) return (-2147483647 - 1);
        return -(int32_t)mag;
    } else {
        if (mag >= 0x7FFFFFFFULL) return 2147483647;
        return (int32_t)mag;
    }
}

/* =========================================================================
 * HID Sensor Collection Report Descriptor (Usage Page 0x20, HUTRR39b)
 *
 * Collection 1 (Report ID 1): Accelerometer 3D (0x20:0x73)
 * Collection 2 (Report ID 2): Gyrometer 3D     (0x20:0x76)
 * ========================================================================= */
#define O1S_REPORT_ID_ACCEL       1U
#define O1S_REPORT_ID_GYRO        2U
#define O1S_FEATURE_REPORT_LEN    15U
#define O1S_INPUT_REPORT_LEN      15U

/* HUTRR39b selector values (1-based) */
#define O1S_CONN_INTEGRATED       1U
#define O1S_REPORTING_NO_EVENTS   1U
#define O1S_REPORTING_ALL_EVENTS  2U
#define O1S_POWER_D0_FULL         2U
#define O1S_SSTATE_READY          2U
#define O1S_SSTATE_NOT_AVAIL      3U
#define O1S_SSTATE_INITIALIZING   5U
#define O1S_SEVENT_STATE_CHANGED  2U
#define O1S_SEVENT_DATA_UPDATED   4U
#define O1S_SEVENT_POLL_RESPONSE  5U

static const uint8_t g_o1s_report_desc[] = {
    /* ===== Collection 1: Accelerometer 3D (Report ID 1) ===== */
    0x05, 0x20,                   /* Usage Page (Sensors) */
    0x09, 0x73,                   /* Usage (Motion: Accelerometer 3D) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, O1S_REPORT_ID_ACCEL,    /*   Report ID (1) */

    /* Feature: Connection Type (0x0309) - 1 byte */
    0x0A, 0x09, 0x03,             /*   Usage (Property: Sensor Connection Type) */
    0x15, 0x01,                   /*   Logical Minimum (1) */
    0x25, 0x03,                   /*   Logical Maximum (3) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x0A, 0x30, 0x08,             /*     Usage (PC Integrated) */
    0x0A, 0x31, 0x08,             /*     Usage (PC Attached) */
    0x0A, 0x32, 0x08,             /*     Usage (PC External) */
    0xB1, 0x00,                   /*     Feature (Data, Arr, Abs) */
    0xC0,                         /*   End Collection */

    /* Feature: Reporting State (0x0316) - 1 byte */
    0x0A, 0x16, 0x03,             /*   Usage (Property: Reporting State) */
    0x15, 0x01,                   /*   Logical Minimum (1) */
    0x25, 0x06,                   /*   Logical Maximum (6) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x0A, 0x40, 0x08,             /*     Usage (No Events) */
    0x0A, 0x41, 0x08,             /*     Usage (All Events) */
    0x0A, 0x42, 0x08,             /*     Usage (Threshold Events) */
    0x0A, 0x43, 0x08,             /*     Usage (No Events Wake) */
    0x0A, 0x44, 0x08,             /*     Usage (All Events Wake) */
    0x0A, 0x45, 0x08,             /*     Usage (Threshold Events Wake) */
    0xB1, 0x00,                   /*     Feature (Data, Arr, Abs) */
    0xC0,                         /*   End Collection */

    /* Feature: Power State (0x0319) - 1 byte */
    0x0A, 0x19, 0x03,             /*   Usage (Property: Power State) */
    0x15, 0x01,                   /*   Logical Minimum (1) */
    0x25, 0x06,                   /*   Logical Maximum (6) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x0A, 0x50, 0x08,             /*     Usage (Undefined) */
    0x0A, 0x51, 0x08,             /*     Usage (D0 Full Power) */
    0x0A, 0x52, 0x08,             /*     Usage (D1 Low Power) */
    0x0A, 0x53, 0x08,             /*     Usage (D2 Standby) */
    0x0A, 0x54, 0x08,             /*     Usage (D3 Sleep) */
    0x0A, 0x55, 0x08,             /*     Usage (D4 Power Off) */
    0xB1, 0x00,                   /*     Feature (Data, Arr, Abs) */
    0xC0,                         /*   End Collection */

    /* Feature: Sensor State (0x0201) - 1 byte */
    0x0A, 0x01, 0x02,             /*   Usage (Sensor State) */
    0x15, 0x01,                   /*   Logical Minimum (1) */
    0x25, 0x06,                   /*   Logical Maximum (6) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x0A, 0x00, 0x08,             /*     Usage (Undefined) */
    0x0A, 0x01, 0x08,             /*     Usage (Ready) */
    0x0A, 0x02, 0x08,             /*     Usage (Not Available) */
    0x0A, 0x03, 0x08,             /*     Usage (No Data) */
    0x0A, 0x04, 0x08,             /*     Usage (Initializing) */
    0x0A, 0x05, 0x08,             /*     Usage (Access Denied) */
    0xB1, 0x00,                   /*     Feature (Data, Arr, Abs) */
    0xC0,                         /*   End Collection */

    /* Feature: Report Interval (0x030E) - 4 bytes (ms) */
    0x0A, 0x0E, 0x03,             /*   Usage (Property: Report Interval) */
    0x15, 0x0A,                   /*   Logical Minimum (10 ms) */
    0x26, 0xE8, 0x03,             /*   Logical Maximum (1000 ms) */
    0x75, 0x20,                   /*   Report Size (32) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x55, 0x00,                   /*   Unit Exponent (0) */
    0xB1, 0x02,                   /*   Feature (Data, Var, Abs) */

    /* Feature: Accel Change Sensitivity Abs (0x1452) - 2 bytes (milli-G) */
    0x0A, 0x52, 0x14,             /*   Usage (Data Field: Accel | Mod Change Sensitivity Abs) */
    0x15, 0x00,                   /*   Logical Minimum (0) */
    0x26, 0x10, 0x27,             /*   Logical Maximum (10000) */
    0x75, 0x10,                   /*   Report Size (16) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x55, 0x0D,                   /*   Unit Exponent (-3 = milli-G) */
    0xB1, 0x02,                   /*   Feature (Data, Var, Abs) */

    /* Feature: Accel Max (0x2452) & Min (0x3452) - 2 + 2 bytes (milli-G) */
    0x0A, 0x52, 0x24,             /*   Usage (Data Field: Accel | Mod Max) */
    0x0A, 0x52, 0x34,             /*   Usage (Data Field: Accel | Mod Min) */
    0x16, 0x80, 0xC1,             /*   Logical Minimum (-16000) */
    0x26, 0x80, 0x3E,             /*   Logical Maximum (+16000) */
    0x75, 0x10,                   /*   Report Size (16) */
    0x95, 0x02,                   /*   Report Count (2) */
    0x55, 0x0D,                   /*   Unit Exponent (-3) */
    0xB1, 0x02,                   /*   Feature (Data, Var, Abs) */

    /* Input: Sensor State (0x0201) - 1 byte */
    0x0A, 0x01, 0x02,             /*   Usage (Sensor State) */
    0x15, 0x01,                   /*   Logical Minimum (1) */
    0x25, 0x06,                   /*   Logical Maximum (6) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x55, 0x00,                   /*   Unit Exponent (0) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x0A, 0x00, 0x08,
    0x0A, 0x01, 0x08,
    0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08,
    0x0A, 0x04, 0x08,
    0x0A, 0x05, 0x08,
    0x81, 0x00,                   /*     Input (Data, Arr, Abs) */
    0xC0,                         /*   End Collection */

    /* Input: Sensor Event (0x0202) - 1 byte */
    0x0A, 0x02, 0x02,             /*   Usage (Sensor Event) */
    0x15, 0x01,                   /*   Logical Minimum (1) */
    0x25, 0x06,                   /*   Logical Maximum (6) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x0A, 0x10, 0x08,             /*     Usage (Unknown) */
    0x0A, 0x11, 0x08,             /*     Usage (State Changed) */
    0x0A, 0x12, 0x08,             /*     Usage (Property Changed) */
    0x0A, 0x13, 0x08,             /*     Usage (Data Updated) */
    0x0A, 0x14, 0x08,             /*     Usage (Poll Response) */
    0x0A, 0x15, 0x08,             /*     Usage (Change Sensitivity) */
    0x81, 0x00,                   /*     Input (Data, Arr, Abs) */
    0xC0,                         /*   End Collection */

    /* Input: Accel X/Y/Z (0x0453, 0x0454, 0x0455) - 3 x int32 (milli-G) */
    0x0A, 0x53, 0x04,             /*   Usage (Acceleration Axis X) */
    0x0A, 0x54, 0x04,             /*   Usage (Acceleration Axis Y) */
    0x0A, 0x55, 0x04,             /*   Usage (Acceleration Axis Z) */
    0x17, 0x80, 0xC1, 0xFF, 0xFF, /*   Logical Minimum (-16000) */
    0x27, 0x80, 0x3E, 0x00, 0x00, /*   Logical Maximum (+16000) */
    0x75, 0x20,                   /*   Report Size (32) */
    0x95, 0x03,                   /*   Report Count (3) */
    0x55, 0x0D,                   /*   Unit Exponent (-3 = milli-G) */
    0x81, 0x02,                   /*   Input (Data, Var, Abs) */
    0xC0,                         /* End Collection (Accelerometer 3D) */

    /* ===== Collection 2: Gyrometer 3D (Report ID 2) ===== */
    0x05, 0x20,                   /* Usage Page (Sensors) */
    0x09, 0x76,                   /* Usage (Motion: Gyrometer 3D) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, O1S_REPORT_ID_GYRO,     /*   Report ID (2) */

    /* Feature: Connection Type (0x0309) - 1 byte */
    0x0A, 0x09, 0x03,
    0x15, 0x01,
    0x25, 0x03,
    0x75, 0x08,
    0x95, 0x01,
    0x55, 0x00,
    0xA1, 0x02,
    0x0A, 0x30, 0x08,
    0x0A, 0x31, 0x08,
    0x0A, 0x32, 0x08,
    0xB1, 0x00,
    0xC0,

    /* Feature: Reporting State (0x0316) - 1 byte */
    0x0A, 0x16, 0x03,
    0x15, 0x01,
    0x25, 0x06,
    0x75, 0x08,
    0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x40, 0x08,
    0x0A, 0x41, 0x08,
    0x0A, 0x42, 0x08,
    0x0A, 0x43, 0x08,
    0x0A, 0x44, 0x08,
    0x0A, 0x45, 0x08,
    0xB1, 0x00,
    0xC0,

    /* Feature: Power State (0x0319) - 1 byte */
    0x0A, 0x19, 0x03,
    0x15, 0x01,
    0x25, 0x06,
    0x75, 0x08,
    0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x50, 0x08,
    0x0A, 0x51, 0x08,
    0x0A, 0x52, 0x08,
    0x0A, 0x53, 0x08,
    0x0A, 0x54, 0x08,
    0x0A, 0x55, 0x08,
    0xB1, 0x00,
    0xC0,

    /* Feature: Sensor State (0x0201) - 1 byte */
    0x0A, 0x01, 0x02,
    0x15, 0x01,
    0x25, 0x06,
    0x75, 0x08,
    0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08,
    0x0A, 0x01, 0x08,
    0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08,
    0x0A, 0x04, 0x08,
    0x0A, 0x05, 0x08,
    0xB1, 0x00,
    0xC0,

    /* Feature: Report Interval (0x030E) - 4 bytes (ms) */
    0x0A, 0x0E, 0x03,
    0x15, 0x0A,
    0x26, 0xE8, 0x03,
    0x75, 0x20,
    0x95, 0x01,
    0x55, 0x00,
    0xB1, 0x02,

    /* Feature: Gyro Change Sensitivity Abs (0x1456) - 2 bytes (centi-deg/s) */
    0x0A, 0x56, 0x14,
    0x15, 0x00,
    0x26, 0x10, 0x27,
    0x75, 0x10,
    0x95, 0x01,
    0x55, 0x0E,                   /*   Unit Exponent (-2 = centi-deg/s) */
    0xB1, 0x02,

    /* Feature: Gyro Max (0x2456) & Min (0x3456) - 2 + 2 bytes (deg/s) */
    0x0A, 0x56, 0x24,
    0x0A, 0x56, 0x34,
    0x16, 0x30, 0xF8,             /*   Logical Minimum (-2000 deg/s) */
    0x26, 0xD0, 0x07,             /*   Logical Maximum (+2000 deg/s) */
    0x75, 0x10,
    0x95, 0x02,
    0x55, 0x00,
    0xB1, 0x02,

    /* Input: Sensor State (0x0201) - 1 byte */
    0x0A, 0x01, 0x02,
    0x15, 0x01,
    0x25, 0x06,
    0x75, 0x08,
    0x95, 0x01,
    0x55, 0x00,
    0xA1, 0x02,
    0x0A, 0x00, 0x08,
    0x0A, 0x01, 0x08,
    0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08,
    0x0A, 0x04, 0x08,
    0x0A, 0x05, 0x08,
    0x81, 0x00,
    0xC0,

    /* Input: Sensor Event (0x0202) - 1 byte */
    0x0A, 0x02, 0x02,
    0x15, 0x01,
    0x25, 0x06,
    0x75, 0x08,
    0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x10, 0x08,
    0x0A, 0x11, 0x08,
    0x0A, 0x12, 0x08,
    0x0A, 0x13, 0x08,
    0x0A, 0x14, 0x08,
    0x0A, 0x15, 0x08,
    0x81, 0x00,
    0xC0,

    /* Input: Angular Velocity X/Y/Z (0x0457, 0x0458, 0x0459) - 3 x int32 (mdeg/s) */
    0x0A, 0x57, 0x04,             /*   Usage (Angular Velocity Axis X) */
    0x0A, 0x58, 0x04,             /*   Usage (Angular Velocity Axis Y) */
    0x0A, 0x59, 0x04,             /*   Usage (Angular Velocity Axis Z) */
    0x17, 0xC0, 0x7B, 0xE1, 0xFF, /*   Logical Minimum (-2000000 mdeg/s) */
    0x27, 0x40, 0x84, 0x1E, 0x00, /*   Logical Maximum (+2000000 mdeg/s) */
    0x75, 0x20,                   /*   Report Size (32) */
    0x95, 0x03,                   /*   Report Count (3) */
    0x55, 0x0D,                   /*   Unit Exponent (-3 = milli-deg/s) */
    0x81, 0x02,                   /*   Input (Data, Var, Abs) */
    0xC0                          /* End Collection (Gyrometer 3D) */
};

/* =========================================================================
 * HID Feature & Input Report Packing (host-testable)
 * ========================================================================= */
typedef struct _O1S_SENSOR_HID_STATE {
    uint8_t  conn_type;
    uint8_t  reporting_state;
    uint8_t  power_state;
    uint8_t  sensor_state;
    uint32_t report_interval_ms;
    uint16_t change_sensitivity;
    int16_t  range_max;
    int16_t  range_min;
} O1S_SENSOR_HID_STATE;

static void o1s_hid_state_init_accel(O1S_SENSOR_HID_STATE *st) {
    st->conn_type          = O1S_CONN_INTEGRATED;
    st->reporting_state    = O1S_REPORTING_ALL_EVENTS;
    st->power_state        = O1S_POWER_D0_FULL;
    st->sensor_state       = O1S_SSTATE_READY;
    st->report_interval_ms = 20U;
    st->change_sensitivity = 10U;
    st->range_max          = 16000;
    st->range_min          = -16000;
}

static void o1s_hid_state_init_gyro(O1S_SENSOR_HID_STATE *st) {
    st->conn_type          = O1S_CONN_INTEGRATED;
    st->reporting_state    = O1S_REPORTING_ALL_EVENTS;
    st->power_state        = O1S_POWER_D0_FULL;
    st->sensor_state       = O1S_SSTATE_READY;
    st->report_interval_ms = 20U;
    st->change_sensitivity = 10U;
    st->range_max          = 2000;
    st->range_min          = -2000;
}

static uint32_t o1s_pack_feature_report(uint8_t report_id, const O1S_SENSOR_HID_STATE *st,
                                        uint8_t *buf, uint32_t buf_len) {
    if (!buf || buf_len < O1S_FEATURE_REPORT_LEN) return 0U;
    buf[0] = report_id;
    buf[1] = st->conn_type;
    buf[2] = st->reporting_state;
    buf[3] = st->power_state;
    buf[4] = st->sensor_state;
    o1s_wr32(buf + 5, st->report_interval_ms);
    o1s_wr16(buf + 9, st->change_sensitivity);
    o1s_wr16(buf + 11, (uint16_t)st->range_max);
    o1s_wr16(buf + 13, (uint16_t)st->range_min);
    return O1S_FEATURE_REPORT_LEN;
}

static int o1s_apply_feature_report(O1S_SENSOR_HID_STATE *st, const uint8_t *buf, uint32_t buf_len) {
    if (!buf || buf_len < O1S_FEATURE_REPORT_LEN) return -1;
    uint8_t rep = buf[2];
    uint8_t pwr = buf[3];
    uint32_t iv = o1s_rd32(buf + 5);
    uint16_t cs = o1s_rd16(buf + 9);
    if (rep >= 1U && rep <= 6U) st->reporting_state = rep;
    if (pwr >= 1U && pwr <= 6U) st->power_state = pwr;
    if (iv < 10U) iv = 10U;
    if (iv > 1000U) iv = 1000U;
    st->report_interval_ms = iv;
    if (cs > 10000U) cs = 10000U;
    st->change_sensitivity = cs;
    return 0;
}

static uint32_t o1s_pack_input_report(uint8_t report_id, uint8_t sensor_state, uint8_t sensor_event,
                                      int32_t x, int32_t y, int32_t z,
                                      uint8_t *buf, uint32_t buf_len) {
    if (!buf || buf_len < O1S_INPUT_REPORT_LEN) return 0U;
    buf[0] = report_id;
    buf[1] = sensor_state;
    buf[2] = sensor_event;
    o1s_wr32(buf + 3,  (uint32_t)x);
    o1s_wr32(buf + 7,  (uint32_t)y);
    o1s_wr32(buf + 11, (uint32_t)z);
    return O1S_INPUT_REPORT_LEN;
}

/* =========================================================================
 * SensorHub Hardware Constants & Protocol Framing (Binary-Verified)
 * ========================================================================= */
#define O1S_SPMI_BASE_PA        0xE0001000ULL
#define O1S_SPMI_SIZE           0x1000U
#define O1S_SPMI_NS_FENCE       0x2000U
#define O1S_SPMI_USID_PMIC      0x0FU
#define O1S_SPMI_CH1_DATA0      0x01A0U
#define O1S_SPMI_CH1_CMD        0x01B0U
#define O1S_SPMI_CMD_EN         (1U << 31)
#define O1S_SPMI_TRANS_FAIL     (1U << 30)
#define O1S_SPMI_TRANS_DONE     (1U << 29)
#define O1S_SPMI_OP_EXT_WRITEL  0x30U
#define O1S_SPMI_OP_EXT_READL   0x38U

/* PMIC sensor rails (fdt_tree.txt /sensorhub/sensor_power) */
#define O1S_PMIC_LLDO3_EN_REG   0x0A00U
#define O1S_PMIC_LLDO3_VSEL_REG 0x0A02U
#define O1S_PMIC_LLDO3_VSEL_VAL 0x42U
#define O1S_PMIC_MLDO4_EN_REG   0x0A10U
#define O1S_PMIC_MLDO4_VSEL_REG 0x0A12U
#define O1S_PMIC_MLDO4_VSEL_VAL 0x0FU
#define O1S_PMIC_HLDO6_EN_REG   0x0A34U
#define O1S_PMIC_HLDO6_VSEL_REG 0x0A36U
#define O1S_PMIC_HLDO6_VSEL_VAL 0x18U

#define O1S_SH_STATUS_PAGE_PA   0xE1508000ULL
#define O1S_SH_STATUS_OFF       0x080U  /* sh_dfx_dot (bit 29 = boot done, verified shub_boot_prepare.ko::is_shub_boot_done) */
#define O1S_SH_AOC_ON_OFF       0x7C4U
#define O1S_SH_BOOT_DONE_BIT    29U
#define O1S_SH_LOG_DDR_PA       0x45000000ULL
#define O1S_SH_LOG_DDR_SIZE     0x100000U
#define O1S_SH_LOG_RD_PTR_OFF   0xFFFF0U
#define O1S_TAG_SENSOR_DL       19U

#define O1S_IPC_BASE_PA         0xE1509000ULL
#define O1S_IPC_SIZE            0x1000U

/* Mailbox channel config from fdt_tree.txt /soc/xring_ipc@40020000 */
#define O1S_VC_APP_ROUTER       0x40U
#define O1S_AR_TX_MBOX          0U
#define O1S_AR_RX_MBOX          7U
#define O1S_AR_SRC_CHN          0U
#define O1S_AR_DST_CHN          7U

#define O1S_VC_SHUB_BOOT        0x42U
#define O1S_BOOT_TX_MBOX        0U
#define O1S_BOOT_RX_MBOX        9U
#define O1S_BOOT_SRC_CHN        2U
#define O1S_BOOT_DST_CHN        7U

/* SHM & DTS physical addresses (rsv_mem_ns_sensorhub@44d00000) */
#define O1S_SHUB_DTS_PA         0x45300000ULL
#define O1S_SHUB_DTS_SIZE       0x10000U
#define O1S_SHUB_APP_DTS_OFF    0x1050U
#define O1S_SHUB_TX_SHM_PA      0x45310000ULL
#define O1S_SHUB_TX_SHM_SIZE    0x30000U
#define O1S_SHUB_RX_SHM_PA      0x45340000ULL
#define O1S_SHUB_RX_SHM_SIZE    0x40000U

/* xr_ipc packet header constants */
#define O1S_IPC_HDR_LEN         8U
#define O1S_IPC_SHORT_MAX       52U
#define O1S_IPC_FRAG_MAX        416U
#define O1S_IPC_FLAG_FRAG       0x40U
#define O1S_IPC_FLAG_SHM        0x80U
#define O1S_IPC_FLAG_LAST       0x10U
#define O1S_IPC_SHM_MAGIC       0xAB55U

#define O1S_TAG_BOOT            1U
#define O1S_CMD_BOOT_SYNC       1U
#define O1S_BOOT_ACK_MAGIC      0xCB12U

#define O1S_TAG_APP_ROUTER      5U

/* app_router ADT framing (binary-verified shub_app_router.ko::read_rx 0x1be4) */
#define O1S_ADT_MAGIC_MASK      0xE0U  /* bits [7:5] == 0xA0; bit 4 (0x10) is wakeup flag */
#define O1S_ADT_MAGIC_VAL       0xA0U
#define O1S_ADT_FLAG_WAKEUP     0x10U
#define O1S_ADT_TYPE_MSG        0x02U
#define O1S_ADT_TYPE_REQ        0x03U
#define O1S_ADT_TYPE_RSP        0x04U
#define O1S_ADT_TYPE_WRAP       0x05U
#define O1S_ADT_TYPE_READY      0x07U
#define O1S_ADT_CLIENT_MASK     0x01U  /* HubManager::initHubManager ClientIndex=0 */

/* HyperOS 4.0 (OS4.0.7.0) XRSensorClientImpl uses 4-byte uint32_t xr_sensor_id
 * (getSensorInfo service ID = 0x51 = 81; 200B = 0xC8 reply entries).
 * HyperOS 3.0 (OS3.0.305.0) used 16-byte UUID xr_sensor_id (212B = 0xD4 reply entries). */
#define O1S_GET_INFO_ID_OS4      0x00000051U
#define O1S_GET_INFO_ENTRY_OS4   0xC8U  /* 200 = 4B u32 sensor_id + 196B XRSensorInfo */

static const uint8_t g_o1s_get_info_uuid[16] = {
    0x0C, 0x69, 0xB6, 0xD8, 0x8E, 0x29, 0x4D, 0xA3,
    0x8C, 0x47, 0x23, 0xF7, 0x2B, 0x4A, 0xE7, 0x5D
};

#define O1S_ANDROID_SENSOR_ACCEL 1U
#define O1S_ANDROID_SENSOR_GYRO  4U
#define O1S_MSG_KIND_REQ         1U
#define O1S_MSG_KIND_GET_INFO    2U
#define O1S_SENSOR_CMD_ENABLE    1U
#define O1S_SENSOR_CMD_DISABLE   2U
#define O1S_EVENT_DATA           1U
#define O1S_EVENT_GET_INFO_RSP   4U
#define O1S_EVENT_DATA_WAKEUP    0x0BU
#define O1S_GET_INFO_ENTRY_SIZE  0xD4U  /* 212 = 16B UUID + 196B XRSensorInfo (OS3) */
#define O1S_SAMPLE_STRIDE        40U    /* 8B ts_ns + 4B X + 4B Y + 4B Z + ... */

/* SPMI NS fence validation (PRJ-060) */
static int o1s_spmi_addr_safe(uint16_t addr, uint8_t bc) {
    if (bc == 0U || bc > 8U) return 0;
    return ((uint32_t)addr + (uint32_t)bc) <= O1S_SPMI_NS_FENCE;
}

/* Build xr_ipc short frame (<= 52B payload) into 60B (15 u32 words) mailbox buffer */
static uint32_t o1s_build_ipc_short(uint8_t seq, uint16_t tag, uint8_t cmd,
                                    const uint8_t *payload, uint16_t payload_len,
                                    uint8_t out_frame[60]) {
    if (!out_frame || payload_len > O1S_IPC_SHORT_MAX) return 0U;
    o1s_memzero(out_frame, 60U);
    out_frame[0] = seq;
    out_frame[1] = O1S_IPC_FLAG_LAST; /* xr_ipc.ko check_recv_pkt requires (flags & 0x1F) == 0x10 for short pkts */
    o1s_wr16(out_frame + 2, tag);
    out_frame[4] = cmd;
    out_frame[5] = 0x00U;
    o1s_wr16(out_frame + 6, payload_len);
    if (payload && payload_len > 0U) {
        o1s_memcpy(out_frame + 8, payload, payload_len);
    }
    return (uint32_t)(8U + payload_len);
}

/* Build HyperOS 4.0 app_router ADT + getSensorInfo request (4B ADT + 12B body = 16B)
 * Binary-verified from OS4.0.7.0 xr_sensor_client.so::XRSensorClientImpl::getSensorInfo @ 0xa2a8 */
static uint32_t o1s_build_get_sensor_info_pkt_os4(uint32_t android_sensor_type,
                                                  uint8_t out_pkt[32]) {
    /* 4B ADT header */
    out_pkt[0] = (uint8_t)(O1S_ADT_MAGIC_VAL | O1S_ADT_TYPE_REQ);
    out_pkt[1] = O1S_ADT_CLIENT_MASK;
    o1s_wr16(out_pkt + 2, 0x0CU);
    /* 12B body: u32 sensor_id(0x51) + u8 kind(2) + u8 rsv(0) + u16 len(4) + u32 sensor_type */
    o1s_wr32(out_pkt + 4, O1S_GET_INFO_ID_OS4);
    out_pkt[8]  = O1S_MSG_KIND_GET_INFO;
    out_pkt[9]  = 0x00U;
    o1s_wr16(out_pkt + 10, 4U);
    o1s_wr32(out_pkt + 12, android_sensor_type);
    return 16U;
}

/* Build HyperOS 3.0 app_router ADT + getSensorInfo request (4B ADT + 24B body = 28B) */
static uint32_t o1s_build_get_sensor_info_pkt(uint32_t android_sensor_type,
                                              uint8_t out_pkt[32]) {
    /* 4B ADT header */
    out_pkt[0] = (uint8_t)(O1S_ADT_MAGIC_VAL | O1S_ADT_TYPE_REQ);
    out_pkt[1] = O1S_ADT_CLIENT_MASK;
    o1s_wr16(out_pkt + 2, 0x18U);
    /* 24B body */
    o1s_memcpy(out_pkt + 4, g_o1s_get_info_uuid, 16U);
    out_pkt[20] = O1S_MSG_KIND_GET_INFO;
    out_pkt[21] = 0x00U;
    o1s_wr16(out_pkt + 22, 4U);
    o1s_wr32(out_pkt + 24, android_sensor_type);
    return 28U;
}

/* Build HyperOS 4.0 app_router ADT + SensorRequestCmd Enable/Disable (4B ADT + 28B body = 32B)
 * Binary-verified from OS4.0.7.0 xr_sensor_client.so::innerSendRequest @ 0xc7c0 + HubSensor::activate */
static uint32_t o1s_build_sensor_enable_pkt_os4(uint32_t sensor_id_u32,
                                                uint8_t cmd_id,
                                                uint64_t sampling_period_ns,
                                                uint64_t max_latency_ns,
                                                uint8_t out_pkt[48]) {
    /* 4B ADT header */
    out_pkt[0] = (uint8_t)(O1S_ADT_MAGIC_VAL | O1S_ADT_TYPE_REQ);
    out_pkt[1] = O1S_ADT_CLIENT_MASK;
    o1s_wr16(out_pkt + 2, 0x1CU);
    /* 28B body: u32 sensor_id + u8 kind(1) + u8 rsv(0) + u16 len(0x14) + 20B SensorRequestCmd */
    o1s_wr32(out_pkt + 4, sensor_id_u32);
    out_pkt[8]  = O1S_MSG_KIND_REQ;
    out_pkt[9]  = 0x00U;
    o1s_wr16(out_pkt + 10, 0x14U);
    /* 20B SensorRequestCmd */
    out_pkt[12] = cmd_id;
    out_pkt[13] = 0x00U; /* non-wakeup */
    o1s_wr16(out_pkt + 14, (cmd_id == O1S_SENSOR_CMD_DISABLE) ? 0U : 0x10U);
    o1s_wr64(out_pkt + 16, sampling_period_ns);
    o1s_wr64(out_pkt + 24, max_latency_ns);
    return 32U;
}

/* Build HyperOS 3.0 app_router ADT + SensorRequestCmd Enable/Disable (4B ADT + 40B body = 44B) */
static uint32_t o1s_build_sensor_enable_pkt(const uint8_t sensor_id[16],
                                            uint8_t cmd_id,
                                            uint64_t sampling_period_ns,
                                            uint64_t max_latency_ns,
                                            uint8_t out_pkt[48]) {
    /* 4B ADT header */
    out_pkt[0] = (uint8_t)(O1S_ADT_MAGIC_VAL | O1S_ADT_TYPE_REQ);
    out_pkt[1] = O1S_ADT_CLIENT_MASK;
    o1s_wr16(out_pkt + 2, 0x28U);
    /* 40B body */
    o1s_memcpy(out_pkt + 4, sensor_id, 16U);
    out_pkt[20] = O1S_MSG_KIND_REQ;
    out_pkt[21] = 0x00U;
    o1s_wr16(out_pkt + 22, 0x14U);
    /* 20B SensorRequestCmd */
    out_pkt[24] = cmd_id;
    out_pkt[25] = 0x00U; /* non-wakeup */
    o1s_wr16(out_pkt + 26, (cmd_id == O1S_SENSOR_CMD_DISABLE) ? 0U : 0x10U);
    o1s_wr64(out_pkt + 28, sampling_period_ns);
    o1s_wr64(out_pkt + 36, max_latency_ns);
    return 44U;
}

/* Build bmi3xy APP DTS entry (48 bytes = 0x30, proven from live tablet sec_sensorhub DDR log):
 *   Live tablet sec_sensorhub firmware advances by 0x30 (48B) per amg entry:
 *     - v1.0.0.15 (40B, orientation at +0x22..+0x24, 0x0A at app+0xA0) printed:
 *       '[30] [E] invalid dts orientation [0,0,0]' and 13x '0 loaded fail'
 *     - v1.0.0.14 (48B, orientation at +0x2A..+0x2C, 0x0A at app+0xA8) printed:
 *       NO orientation error, and '10 loaded fail' (0x0A at app+0xA8 = 0x78 + 0x30)!
 *   Putting {2,4,5,0x0D} ONLY at +0x2A..+0x2D (cleanly leaving +0x18..+0x29 zeroed so no
 *   adjacent field is clobbered) matches the tablet firmware's 48-byte amg_dts layout. */
static void o1s_build_bmi3xy_app_dts(uint8_t out_entry[48]) {
    o1s_memzero(out_entry, 48U);
    o1s_wr16(out_entry + 0, 8000U);     /* +0x00: bus_speed_khz = 8000 */
    o1s_wr16(out_entry + 2, 0x0000U);   /* +0x02: chip_id_addr = 0 */
    out_entry[4] = 0x41U;               /* +0x04: chip_id_value = 0x41 */
    out_entry[5] = 2U;                  /* +0x05: bus_type = 2 (SPI) */
    out_entry[6] = 10U;                 /* +0x06: bus_num = 10 (SPI10) */
    out_entry[7] = 0U;                  /* +0x07: slave_address = 0 */
    /* +0x08..+0x16: char driver_id[15] = "bmi3xy\0" */
    out_entry[8]  = 'b';
    out_entry[9]  = 'm';
    out_entry[10] = 'i';
    out_entry[11] = '3';
    out_entry[12] = 'x';
    out_entry[13] = 'y';
    out_entry[14] = '\0';
    out_entry[0x17] = 0U;               /* +0x17: sensor_index = 0 (amg) */
    /* +0x18..+0x29: zeroed (i3c_pid + flags + dcr + 8B firmware extension) */
    out_entry[0x2A] = 0x02U;            /* +0x2A: orientation[0] */
    out_entry[0x2B] = 0x04U;            /* +0x2B: orientation[1] */
    out_entry[0x2C] = 0x05U;            /* +0x2C: orientation[2] */
    out_entry[0x2D] = 0x0DU;            /* +0x2D: irq_num = 0x0D */
}

/* =========================================================================
 * SensorHub RX Parser (handles ADT events: getSensorInfo & 40B data samples)
 * ========================================================================= */
typedef struct _O1S_PROTO_STATE {
    uint32_t proto_ver;      /* 0=auto, 4=HyperOS 4 (u32 sensor_id), 3=HyperOS 3 (16B UUID) */
    uint32_t accel_found;
    uint32_t gyro_found;
    uint8_t  accel_id[16];   /* OS4: u32 LE in [0..3], [4..15]=0; OS3: 16B UUID */
    uint8_t  gyro_id[16];
    int32_t  accel_mg[3];
    int32_t  gyro_mdps[3];
    uint64_t accel_ts_ns;
    uint64_t gyro_ts_ns;
    uint32_t accel_samples;
    uint32_t gyro_samples;
    uint32_t new_accel_flag;
    uint32_t new_gyro_flag;
    uint32_t rsp_count;
    int32_t  last_rsp_status;
    uint32_t adt_ready;
    uint32_t adt_ready_count;
    uint32_t adt_rx_count;
    /* Multi-frag reassembly buffer (max 8 frags x 52B = 416B) */
    uint8_t  frag_buf[512];
    uint16_t frag_len;
    uint8_t  frag_seq;
    uint8_t  frag_active;
} O1S_PROTO_STATE;

static void o1s_record_imu_batch(O1S_PROTO_STATE *ps, int is_accel,
                                 const uint8_t *payload, uint32_t payload_len) {
    uint32_t n = payload_len / O1S_SAMPLE_STRIDE;
    if (n == 0U) return;
    const uint8_t *last = payload + (n - 1U) * O1S_SAMPLE_STRIDE;
    uint64_t ts = o1s_rd64(last + 0);
    uint32_t bx = o1s_rd32(last + 8);
    uint32_t by = o1s_rd32(last + 12);
    uint32_t bz = o1s_rd32(last + 16);

    if (is_accel) {
        /* Android BMI3XY reports proper acceleration (-g) in portrait panel frame
         * (ro.surface_flinger.primary_display_orientation = ORIENTATION_270:
         *  +X_and = landscape UP, +Y_and = landscape LEFT, +Z_and = OUT).
         * Windows HID Accelerometer expects gravity vector (+g) in landscape frame
         * (+X_win = RIGHT = -Y_and, +Y_win = UP = +X_and, +Z_win = OUT = +Z_and):
         *   g_and = (-ax, -ay, -az)  =>  (wx, wy, wz) = (+ay, -ax, -az). */
        int32_t ax = o1s_f32_to_scaled_i32(bx, O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN);
        int32_t ay = o1s_f32_to_scaled_i32(by, O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN);
        int32_t az = o1s_f32_to_scaled_i32(bz, O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN);
        ps->accel_mg[0] = ay;
        ps->accel_mg[1] = -ax;
        ps->accel_mg[2] = -az;
        ps->accel_ts_ns = ts;
        ps->accel_samples += n;
        ps->new_accel_flag = 1U;
    } else {
        /* Proper right-handed 90-deg Z rotation (det = +1) without gravity negation:
         * (+X_win = -Y_and, +Y_win = +X_and, +Z_win = +Z_and) => (-gy, +gx, +gz). */
        int32_t gx = o1s_f32_to_scaled_i32(bx, O1S_GYRO_SCALE_NUM, O1S_GYRO_SCALE_DEN);
        int32_t gy = o1s_f32_to_scaled_i32(by, O1S_GYRO_SCALE_NUM, O1S_GYRO_SCALE_DEN);
        int32_t gz = o1s_f32_to_scaled_i32(bz, O1S_GYRO_SCALE_NUM, O1S_GYRO_SCALE_DEN);
        ps->gyro_mdps[0] = -gy;
        ps->gyro_mdps[1] = gx;
        ps->gyro_mdps[2] = gz;
        ps->gyro_ts_ns = ts;
        ps->gyro_samples += n;
        ps->new_gyro_flag = 1U;
    }
}

static void o1s_parse_adt_packet(O1S_PROTO_STATE *ps, const uint8_t *pkt, uint32_t len) {
    if (!ps || !pkt || len < 4U) return;

    uint32_t off = 0U;
    while (off + 4U <= len) {
        const uint8_t *cur = pkt + off;
        if ((cur[0] & O1S_ADT_MAGIC_MASK) != O1S_ADT_MAGIC_VAL) break;

        uint8_t  adt_type = cur[0] & 0x0FU;
        if (adt_type == O1S_ADT_TYPE_WRAP) break;

        uint16_t body_len = o1s_rd16(cur + 2);
        uint32_t pkt_total = 4U + (uint32_t)body_len;
        if (off + pkt_total > len) {
            body_len = (uint16_t)(len - off - 4U);
            pkt_total = 4U + (uint32_t)body_len;
        }
        const uint8_t *body = cur + 4;
        ps->adt_rx_count++;

        if (adt_type == O1S_ADT_TYPE_READY) {
            ps->adt_ready = 1U;
            ps->adt_ready_count++;
            off += pkt_total;
            continue;
        }

        if (adt_type == O1S_ADT_TYPE_RSP) {
            if (ps->proto_ver == 4U || (ps->proto_ver == 0U && body_len == 0x0CU)) {
                /* OS4 Response: +0x00 u32 sensor_id, +0x04 u8 cmd_id, +0x08 i32 status */
                if (body_len >= 0x0CU) {
                    ps->rsp_count++;
                    ps->last_rsp_status = (int32_t)o1s_rd32(body + 0x08);
                }
            } else if (body_len >= 0x18U) {
                /* OS3 Response: +0x00..+0x0F UUID, +0x10 cmd_id, +0x14 i32 status */
                ps->rsp_count++;
                ps->last_rsp_status = (int32_t)o1s_rd32(body + 0x14);
            }
            off += pkt_total;
            continue;
        }

        /* Event packet (types 2, 3, 6):
         * OS4: +0x00 u8 event_id, +0x02 u16 payload_len, +0x04 u32 sensor_id, +0x08.. payload
         * OS3: +0x00 u8 event_id, +0x02..+0x11 16B UUID, +0x12 u16 payload_len, +0x14.. payload */
        if (body_len >= 8U) {
            uint8_t  event_id = body[0];
            uint16_t os4_plen = o1s_rd16(body + 2);
            uint32_t os4_sid  = o1s_rd32(body + 4);

            int is_os4 = 0;
            if (ps->proto_ver == 4U) {
                is_os4 = 1;
            } else if (ps->proto_ver == 0U) {
                if ((uint32_t)os4_plen + 8U <= (uint32_t)body_len && os4_plen > 0U) {
                    if (event_id == O1S_EVENT_GET_INFO_RSP &&
                        os4_sid == O1S_GET_INFO_ID_OS4 &&
                        os4_plen >= O1S_GET_INFO_ENTRY_OS4) {
                        is_os4 = 1;
                    } else if ((event_id == O1S_EVENT_DATA || event_id == O1S_EVENT_DATA_WAKEUP) &&
                               (os4_plen % O1S_SAMPLE_STRIDE) == 0U &&
                               (uint32_t)os4_plen + 8U == (uint32_t)body_len) {
                        is_os4 = 1;
                    }
                }
            }

            if (is_os4) {
                uint16_t payload_len = os4_plen;
                if ((uint32_t)payload_len + 8U > (uint32_t)body_len) {
                    payload_len = (uint16_t)(body_len - 8U);
                }
                const uint8_t *payload = body + 8;

                if (event_id == O1S_EVENT_GET_INFO_RSP && payload_len >= O1S_GET_INFO_ENTRY_OS4) {
                    ps->proto_ver = 4U;
                    uint32_t count = (uint32_t)payload_len / O1S_GET_INFO_ENTRY_OS4;
                    for (uint32_t i = 0; i < count; i++) {
                        const uint8_t *ent = payload + i * O1S_GET_INFO_ENTRY_OS4;
                        /* OS4 entry (200B): +0x00 u32 sensor_id, +0x04 XRSensorInfo (196B)
                         * XRSensorInfo+0x80 (+0x84)=version, +0x84 (+0x88)=handle, +0x88 (+0x8C)=type */
                        uint32_t sid   = o1s_rd32(ent + 0x00);
                        uint32_t stype = o1s_rd32(ent + 0x8C);
                        if (stype != O1S_ANDROID_SENSOR_ACCEL && stype != O1S_ANDROID_SENSOR_GYRO) {
                            /* Fallback check at +0x84 in case of alternate XRSensorInfo layout */
                            uint32_t alt = o1s_rd32(ent + 0x84);
                            if (alt == O1S_ANDROID_SENSOR_ACCEL || alt == O1S_ANDROID_SENSOR_GYRO) {
                                stype = alt;
                            }
                        }
                        if (stype == O1S_ANDROID_SENSOR_ACCEL && !ps->accel_found) {
                            o1s_memzero(ps->accel_id, 16U);
                            o1s_wr32(ps->accel_id, sid);
                            ps->accel_found = 1U;
                        } else if (stype == O1S_ANDROID_SENSOR_GYRO && !ps->gyro_found) {
                            o1s_memzero(ps->gyro_id, 16U);
                            o1s_wr32(ps->gyro_id, sid);
                            ps->gyro_found = 1U;
                        }
                    }
                } else if ((event_id == O1S_EVENT_DATA || event_id == O1S_EVENT_DATA_WAKEUP) &&
                           payload_len >= O1S_SAMPLE_STRIDE) {
                    int is_accel = (ps->accel_found && os4_sid == o1s_rd32(ps->accel_id));
                    int is_gyro  = (ps->gyro_found  && os4_sid == o1s_rd32(ps->gyro_id));
                    if (is_accel || is_gyro) {
                        o1s_record_imu_batch(ps, is_accel, payload, (uint32_t)payload_len);
                    }
                }
            } else if (body_len >= 0x14U) {
                /* HyperOS 3.0 16-byte UUID event header */
                const uint8_t *ev_id = body + 2;
                uint16_t payload_len = o1s_rd16(body + 0x12);
                if ((uint32_t)payload_len + 0x14U > (uint32_t)body_len) {
                    payload_len = (uint16_t)(body_len - 0x14U);
                }
                const uint8_t *payload = body + 0x14;

                if (event_id == O1S_EVENT_GET_INFO_RSP && payload_len >= O1S_GET_INFO_ENTRY_SIZE) {
                    ps->proto_ver = 3U;
                    uint32_t count = (uint32_t)payload_len / O1S_GET_INFO_ENTRY_SIZE;
                    for (uint32_t i = 0; i < count; i++) {
                        const uint8_t *ent = payload + i * O1S_GET_INFO_ENTRY_SIZE;
                        /* OS3 ent[0..15]=UUID, ent[16..]=XRSensorInfo (type at +0x88 => ent+0x98, fallback +0x90) */
                        uint32_t stype = o1s_rd32(ent + 0x98);
                        if (stype != O1S_ANDROID_SENSOR_ACCEL && stype != O1S_ANDROID_SENSOR_GYRO) {
                            stype = o1s_rd32(ent + 0x90);
                        }
                        if (stype == O1S_ANDROID_SENSOR_ACCEL && !ps->accel_found) {
                            o1s_memcpy(ps->accel_id, ent, 16U);
                            ps->accel_found = 1U;
                        } else if (stype == O1S_ANDROID_SENSOR_GYRO && !ps->gyro_found) {
                            o1s_memcpy(ps->gyro_id, ent, 16U);
                            ps->gyro_found = 1U;
                        }
                    }
                } else if ((event_id == O1S_EVENT_DATA || event_id == O1S_EVENT_DATA_WAKEUP) &&
                           payload_len >= O1S_SAMPLE_STRIDE) {
                    int is_accel = (ps->accel_found && o1s_memeq(ev_id, ps->accel_id, 16U));
                    int is_gyro  = (ps->gyro_found  && o1s_memeq(ev_id, ps->gyro_id, 16U));
                    if (is_accel || is_gyro) {
                        o1s_record_imu_batch(ps, is_accel, payload, (uint32_t)payload_len);
                    }
                }
            }
        }
        off += pkt_total;
    }
}

/* Process one raw 60B xr_ipc mailbox RX frame (supports short, multi-frag, and SHM) */
static void o1s_process_ipc_rx_frame(O1S_PROTO_STATE *ps,
                                     const uint8_t frame[60],
                                     uint8_t *rx_shm_va,
                                     uint32_t rx_shm_size,
                                     uint16_t *out_tag,
                                     uint16_t *out_boot_ack) {
    uint8_t  seq     = frame[0];
    uint8_t  flags   = frame[1];
    uint16_t tag     = o1s_rd16(frame + 2);
    uint8_t  cmd_pad = frame[4]; /* shub_app_router.ko::ipc_warpper uses cmd (0..3) as alignment offset */
    uint16_t plen    = o1s_rd16(frame + 6);

    if (out_tag) *out_tag = tag;

    if (tag == O1S_TAG_BOOT) {
        if (out_boot_ack && plen >= 2U) {
            *out_boot_ack = o1s_rd16(frame + 8);
        }
        return;
    }

    if (tag != O1S_TAG_APP_ROUTER) return;

    if (flags & O1S_IPC_FLAG_SHM) {
        /* SHM descriptor: {u32 offset, u32 len} at frame+8 */
        if (!rx_shm_va || plen < 8U) return;
        uint32_t shm_off = o1s_rd32(frame + 8);
        uint32_t shm_len = o1s_rd32(frame + 12);
        if (shm_off + 4U <= rx_shm_size && shm_len >= 4U) {
            uint16_t magic   = o1s_rd16(rx_shm_va + shm_off);
            uint16_t blk_len = o1s_rd16(rx_shm_va + shm_off + 2U);
            if (magic == O1S_IPC_SHM_MAGIC &&
                shm_off + 4U + blk_len <= rx_shm_size) {
                uint32_t pad = (cmd_pad <= 3U && cmd_pad < blk_len) ? cmd_pad : 0U;
                o1s_parse_adt_packet(ps, rx_shm_va + shm_off + 4U + pad, (uint32_t)blk_len - pad);
            }
            /* Release SHM slot by clearing bit 0 of header dword (verified in shub_ipc_drv.ko) */
            uint32_t hdr = o1s_rd32(rx_shm_va + shm_off);
            o1s_wr32(rx_shm_va + shm_off, hdr & ~1U);
        }
        return;
    }

    if (flags & O1S_IPC_FLAG_FRAG) {
        /* Verified in xr_ipc.ko::recv_pkt_handler (0x619c): each frag carries up to 52B
         * at frag_idx * 52, and frame[6..7] (plen) is the total payload length (or tail len). */
        uint8_t frag_idx = flags & 0x0FU;
        uint32_t frag_off = (uint32_t)frag_idx * O1S_IPC_SHORT_MAX;
        if (frag_idx == 0U || !ps->frag_active || ps->frag_seq != seq) {
            ps->frag_len = 0U;
            ps->frag_seq = seq;
            ps->frag_active = 1U;
        }
        if (frag_off < sizeof(ps->frag_buf)) {
            uint32_t avail = (uint32_t)sizeof(ps->frag_buf) - frag_off;
            uint32_t copy_n = O1S_IPC_SHORT_MAX;
            if (copy_n > avail) copy_n = avail;
            o1s_memcpy(ps->frag_buf + frag_off, frame + 8, copy_n);
            uint32_t end_pos;
            if (flags & O1S_IPC_FLAG_LAST) {
                if (plen > frag_off && plen <= frag_off + O1S_IPC_SHORT_MAX) {
                    end_pos = plen;
                } else if (plen <= O1S_IPC_SHORT_MAX) {
                    end_pos = frag_off + plen;
                } else {
                    end_pos = frag_off + copy_n;
                }
            } else {
                end_pos = frag_off + copy_n;
            }
            if (end_pos > sizeof(ps->frag_buf)) end_pos = (uint32_t)sizeof(ps->frag_buf);
            ps->frag_len = (uint16_t)end_pos;
        }
        if (flags & O1S_IPC_FLAG_LAST) {
            uint32_t pad = (cmd_pad <= 3U && cmd_pad < ps->frag_len) ? cmd_pad : 0U;
            o1s_parse_adt_packet(ps, ps->frag_buf + pad, (uint32_t)ps->frag_len - pad);
            ps->frag_active = 0U;
            ps->frag_len = 0U;
        }
        return;
    }

    /* Short single-burst frame */
    uint16_t copy_n = (plen > O1S_IPC_SHORT_MAX) ? O1S_IPC_SHORT_MAX : plen;
    uint32_t pad = (cmd_pad <= 3U && cmd_pad < copy_n) ? cmd_pad : 0U;
    o1s_parse_adt_packet(ps, frame + 8 + pad, (uint32_t)copy_n - pad);
}

/* =========================================================================
 * Windows Kernel Driver Implementation (compiled when !O1SENSOR_HOST_TEST)
 * ========================================================================= */
#ifndef O1SENSOR_HOST_TEST

typedef int32_t   NTSTATUS;
typedef uint8_t   BOOLEAN;
typedef uint8_t   UCHAR;
typedef uint16_t  USHORT;
typedef uint16_t  WCHAR;
typedef uint32_t  ULONG;
typedef int32_t   LONG;
typedef uint64_t  ULONGLONG;
typedef int64_t   LONGLONG;
typedef uintptr_t ULONG_PTR;
typedef uint64_t  KSPIN_LOCK;
typedef uint8_t   KIRQL;
typedef void     *PVOID;
typedef void     *HANDLE;

#define NT_SUCCESS(s)                 (((NTSTATUS)(s)) >= 0)
#define STATUS_SUCCESS                ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL           ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_SUPPORTED          ((NTSTATUS)0xC00000BBL)
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#define STATUS_CANCELLED              ((NTSTATUS)0xC0000120L)
#define STATUS_DEVICE_NOT_READY       ((NTSTATUS)0xC00000A3L)
#define STATUS_DELETE_PENDING         ((NTSTATUS)0xC0000056L)

#define IRP_MJ_CREATE                 0x00U
#define IRP_MJ_CLOSE                  0x02U
#define IRP_MJ_DEVICE_CONTROL         0x0EU
#define IRP_MJ_INTERNAL_DEVICE_CONTROL 0x0FU
#define IRP_MJ_CLEANUP                0x12U
#define IRP_MJ_POWER                  0x16U
#define IRP_MJ_PNP                    0x1BU
#define IRP_MJ_MAXIMUM_FUNCTION       0x1BU

#define IRP_MN_START_DEVICE           0x00U
#define IRP_MN_QUERY_REMOVE_DEVICE    0x01U
#define IRP_MN_REMOVE_DEVICE          0x02U
#define IRP_MN_CANCEL_REMOVE_DEVICE   0x03U
#define IRP_MN_STOP_DEVICE            0x04U
#define IRP_MN_QUERY_STOP_DEVICE      0x05U
#define IRP_MN_CANCEL_STOP_DEVICE     0x06U
#define IRP_MN_SURPRISE_REMOVAL       0x17U

#define IOCTL_HID_GET_DEVICE_DESCRIPTOR 0x000B0003U
#define IOCTL_HID_GET_REPORT_DESCRIPTOR 0x000B0007U
#define IOCTL_HID_READ_REPORT           0x000B000BU
#define IOCTL_HID_GET_STRING            0x000B0013U
#define IOCTL_HID_ACTIVATE_DEVICE       0x000B001FU
#define IOCTL_HID_DEACTIVATE_DEVICE     0x000B0023U
#define IOCTL_HID_GET_DEVICE_ATTRIBUTES 0x000B0027U
#define IOCTL_HID_SET_FEATURE           0x000B0191U
#define IOCTL_HID_GET_FEATURE           0x000B0192U
#define IOCTL_HID_GET_INPUT_REPORT      0x000B01A2U

#define HID_STRING_ID_IMANUFACTURER     0x0EU
#define HID_STRING_ID_IPRODUCT          0x0FU
#define HID_STRING_ID_ISERIALNUMBER     0x10U

#define FILE_DEVICE_UNKNOWN             0x00000022U
#define DO_BUFFERED_IO                  0x00000004U
#define DO_DEVICE_INITIALIZING          0x00000080U
#define SL_PENDING_RETURNED             0x01U
#define NonPagedPoolNx                  512U
#define OBJ_CASE_INSENSITIVE            0x00000040U
#define OBJ_KERNEL_HANDLE               0x00000200U
#define FILE_APPEND_DATA                0x00000004U
#define SYNCHRONIZE                     0x00100000U
#define FILE_WRITE_THROUGH              0x00000002U
#define FILE_SYNCHRONOUS_IO_NONALERT    0x00000020U
#define FILE_OPEN_IF                    0x00000003U
#define FILE_SHARE_READ                 0x00000001U
#define FILE_SHARE_WRITE                0x00000002U
#define FILE_ATTRIBUTE_NORMAL           0x00000080U

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _LIST_ENTRY {
    struct _LIST_ENTRY *Flink;
    struct _LIST_ENTRY *Blink;
} LIST_ENTRY;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
} IO_STATUS_BLOCK, *PIO_STATUS_BLOCK;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length;
    HANDLE RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;

typedef struct _KEVENT {
    uint8_t opaque[24];
} KEVENT, *PKEVENT;

typedef struct _DEVICE_OBJECT DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct _DRIVER_OBJECT DRIVER_OBJECT, *PDRIVER_OBJECT;
typedef struct _IRP IRP, *PIRP;

typedef NTSTATUS (*PDRIVER_DISPATCH)(PDEVICE_OBJECT, PIRP);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(PDRIVER_OBJECT, PDEVICE_OBJECT);
typedef void     (*PDRIVER_UNLOAD)(PDRIVER_OBJECT);
typedef void     (*PDRIVER_CANCEL)(PDEVICE_OBJECT, PIRP);
typedef void     (*PKSTART_ROUTINE)(PVOID);

struct _DEVICE_OBJECT {
    int16_t Type;
    USHORT  Size;
    LONG    ReferenceCount;
    PDRIVER_OBJECT DriverObject;
    PDEVICE_OBJECT NextDevice;
    PDEVICE_OBJECT AttachedDevice;
    PIRP    CurrentIrp;
    PVOID   Timer;
    ULONG   Flags;
    ULONG   Characteristics;
    PVOID   Vpb;
    PVOID   DeviceExtension;
    ULONG   DeviceType;
    int8_t  StackSize;
    uint8_t _pad[256];
};

struct _DRIVER_OBJECT {
    int16_t Type;
    int16_t Size;
    PDEVICE_OBJECT DeviceObject;
    ULONG   Flags;
    PVOID   DriverStart;
    ULONG   DriverSize;
    PVOID   DriverSection;
    PVOID   DriverExtension;
    UNICODE_STRING DriverName;
    PUNICODE_STRING HardwareDatabase;
    PVOID   FastIoDispatch;
    PVOID   DriverInit;
    PVOID   DriverStartIo;
    PDRIVER_UNLOAD DriverUnload;
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
};

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR Flags;
    UCHAR Control;
    union {
        struct {
            ULONG OutputBufferLength;
            ULONG _pad0;
            ULONG InputBufferLength;
            ULONG _pad1;
            ULONG IoControlCode;
            ULONG _pad2;
            PVOID Type3InputBuffer;
        } DeviceIoControl;
        struct {
            PVOID Arg1;
            PVOID Arg2;
            PVOID Arg3;
            PVOID Arg4;
        } Others;
    } Parameters;
    PDEVICE_OBJECT DeviceObject;
    PVOID FileObject;
    PVOID CompletionRoutine;
    PVOID Context;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;

struct _IRP {
    int16_t Type;
    USHORT  Size;
    PVOID   MdlAddress;
    ULONG   Flags;
    union {
        PIRP  MasterIrp;
        PVOID SystemBuffer;
    } AssociatedIrp;
    LIST_ENTRY ThreadListEntry;
    IO_STATUS_BLOCK IoStatus;
    int8_t  RequestorMode;
    BOOLEAN PendingReturned;
    int8_t  StackCount;
    int8_t  CurrentLocation;
    BOOLEAN Cancel;
    KIRQL   CancelIrql;
    int8_t  ApcEnvironment;
    UCHAR   AllocationFlags;
    PIO_STATUS_BLOCK UserIosb;
    PKEVENT UserEvent;
    uint64_t Overlay[2];
    PDRIVER_CANCEL CancelRoutine;
    PVOID   UserBuffer;
    union {
        struct {
            PVOID DriverContext[4];
            PVOID Thread;
            PVOID AuxiliaryBuffer;
            LIST_ENTRY ListEntry;
            PIO_STACK_LOCATION CurrentStackLocation;
        } Overlay;
    } Tail;
};

static inline PIO_STACK_LOCATION IoGetCurrentIrpStackLocation(PIRP irp) {
    return irp->Tail.Overlay.CurrentStackLocation;
}

static inline void IoMarkIrpPending(PIRP irp) {
    IoGetCurrentIrpStackLocation(irp)->Control |= SL_PENDING_RETURNED;
}

typedef struct _HID_MINIDRIVER_REGISTRATION {
    ULONG   Revision;
    PDRIVER_OBJECT DriverObject;
    PUNICODE_STRING RegistryPath;
    ULONG   DeviceExtensionSize;
    BOOLEAN DevicesArePolled;
    UCHAR   Reserved[3];
} HID_MINIDRIVER_REGISTRATION, *PHID_MINIDRIVER_REGISTRATION;

typedef struct _HID_DEVICE_EXTENSION {
    PDEVICE_OBJECT PhysicalDeviceObject;
    PDEVICE_OBJECT NextDeviceObject;
    PVOID          MiniDeviceExtension;
} HID_DEVICE_EXTENSION, *PHID_DEVICE_EXTENSION;

#pragma pack(push, 1)
typedef struct _HID_DESCRIPTOR {
    UCHAR  bLength;
    UCHAR  bDescriptorType;
    USHORT bcdHID;
    UCHAR  bCountry;
    UCHAR  bNumDescriptors;
    UCHAR  bReportType;
    USHORT wReportLength;
} HID_DESCRIPTOR;
#pragma pack(pop)

typedef struct _HID_DEVICE_ATTRIBUTES {
    ULONG  Size;
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
    USHORT Reserved[11];
} HID_DEVICE_ATTRIBUTES;

typedef struct _HID_XFER_PACKET {
    UCHAR *reportBuffer;
    ULONG  reportBufferLen;
    UCHAR  reportId;
} HID_XFER_PACKET, *PHID_XFER_PACKET;

/* Kernel imports (Build 26200 ntoskrnl.exe & HIDCLASS.SYS only) */
__declspec(dllimport) NTSTATUS HidRegisterMinidriver(PHID_MINIDRIVER_REGISTRATION);
__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, size_t NumberOfBytes, ULONG Tag);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING Dst, const WCHAR *Src);
__declspec(dllimport) NTSTATUS IoCreateDevice(PDRIVER_OBJECT, ULONG, PUNICODE_STRING, ULONG, ULONG, BOOLEAN, PDEVICE_OBJECT *);
__declspec(dllimport) void     IoDeleteDevice(PDEVICE_OBJECT);
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING, PUNICODE_STRING);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING);
__declspec(dllimport) void     IofCompleteRequest(PIRP, int8_t);
__declspec(dllimport) NTSTATUS IofCallDriver(PDEVICE_OBJECT, PIRP);
__declspec(dllimport) void     PoStartNextPowerIrp(PIRP);
__declspec(dllimport) NTSTATUS PoCallDriver(PDEVICE_OBJECT, PIRP);
__declspec(dllimport) void     IoAcquireCancelSpinLock(KIRQL *);
__declspec(dllimport) void     IoReleaseCancelSpinLock(KIRQL);
__declspec(dllimport) PKEVENT  IoCreateSynchronizationEvent(PUNICODE_STRING, HANDLE *);
__declspec(dllimport) void     KeInitializeSpinLock(KSPIN_LOCK *);
__declspec(dllimport) KIRQL    KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *);
__declspec(dllimport) void     KeReleaseSpinLock(KSPIN_LOCK *, KIRQL);
__declspec(dllimport) void     KeInitializeEvent(PKEVENT, ULONG, BOOLEAN);
__declspec(dllimport) LONG     KeSetEvent(PKEVENT, LONG, BOOLEAN);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID, ULONG, int8_t, BOOLEAN, const LONGLONG *);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(int8_t, BOOLEAN, const LONGLONG *);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *, ULONG, POBJECT_ATTRIBUTES, HANDLE, PVOID, PKSTART_ROUTINE, PVOID);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE, ULONG, PVOID, int8_t, PVOID *, PVOID);
__declspec(dllimport) void     ObfDereferenceObject(PVOID);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *, ULONG, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, const LONGLONG *, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, const LONGLONG *, ULONG *);
__declspec(dllimport) PVOID    MmMapIoSpaceEx(uint64_t PhysicalAddress, size_t NumberOfBytes, ULONG Protect);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddress, size_t NumberOfBytes);

#define PAGE_READWRITE      0x04U
#define PAGE_NOCACHE        0x200U
#define PAGE_WRITECOMBINE   0x400U
#define POOL_FLAG_NON_PAGED 0x0000000000000040ULL
#define O1S_POOL_TAG        0x73314F58U /* 'XO1s' */

/* =========================================================================
 * MMIO & Logging Helpers
 * ========================================================================= */
static inline uint32_t o1s_mmio_rd32(volatile uint8_t *base, uint32_t off) {
    uint32_t v = *(volatile uint32_t *)(base + off);
    __asm__ volatile("dmb ld" ::: "memory");
    return v;
}

static inline void o1s_mmio_wr32(volatile uint8_t *base, uint32_t off, uint32_t v) {
    __asm__ volatile("dmb st" ::: "memory");
    *(volatile uint32_t *)(base + off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

#define O1S_LOG_RING_CAP    8192U
static char     g_log_ring[O1S_LOG_RING_CAP];
static uint32_t g_log_ring_head = 0U; /* total bytes ever appended */

static void o1s_ring_append(const char *msg, uint32_t len) {
    for (uint32_t i = 0U; i < len; i++) {
        g_log_ring[g_log_ring_head % O1S_LOG_RING_CAP] = msg[i];
        g_log_ring_head++;
    }
}

static uint32_t o1s_ring_copy_out(char *dst, uint32_t max_len) {
    if (!dst || max_len == 0U) return 0U;
    uint32_t total = g_log_ring_head;
    uint32_t avail = (total < O1S_LOG_RING_CAP) ? total : O1S_LOG_RING_CAP;
    uint32_t take  = (avail < max_len) ? avail : max_len;
    uint32_t start = total - take;
    for (uint32_t i = 0U; i < take; i++) {
        dst[i] = g_log_ring[(start + i) % O1S_LOG_RING_CAP];
    }
    return take;
}

static void o1s_log_write(const char *msg, uint32_t len) {
    o1s_ring_append(msg, len);
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1sensor.log");
    o1s_memzero(&oa, sizeof(oa));
    oa.Length = (ULONG)sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    NTSTATUS st = ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                               FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               FILE_OPEN_IF, FILE_WRITE_THROUGH | FILE_SYNCHRONOUS_IO_NONALERT,
                               NULL, 0U);
    if (NT_SUCCESS(st) && h) {
        (void)ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)msg, len, NULL, NULL);
        (void)ZwClose(h);
    }
}

static void o1s_log_str(const char *s) {
    uint32_t n = 0;
    while (s[n] && n < 240U) n++;
    if (n > 0U) o1s_log_write(s, n);
}

static void o1s_log_hex_kv(const char *prefix, uint32_t val) {
    static const char hx[] = "0123456789ABCDEF";
    char buf[96];
    uint32_t p = 0;
    while (prefix[p] && p < 70U) { buf[p] = prefix[p]; p++; }
    buf[p++] = '0'; buf[p++] = 'x';
    for (int i = 28; i >= 0; i -= 4) buf[p++] = hx[(val >> i) & 0xFU];
    buf[p++] = '\r'; buf[p++] = '\n';
    o1s_log_write(buf, p);
}

/* =========================================================================
 * Device Extension & Global Sideband State
 * ========================================================================= */
#define O1S_REPORT_Q_CAP      8U
#define O1S_PENDING_IRP_CAP   4U

typedef struct _O1S_DEV_EXT {
    KSPIN_LOCK lock;
    PDEVICE_OBJECT fdo;

    /* HID feature states */
    O1S_SENSOR_HID_STATE accel_hid;
    O1S_SENSOR_HID_STATE gyro_hid;

    /* Async HID_READ_REPORT multi-IRP queue (handles hidclass ping-pong reads without clobbering) */
    PIRP     pending_read_irps[O1S_PENDING_IRP_CAP];
    uint8_t  report_q[O1S_REPORT_Q_CAP][O1S_INPUT_REPORT_LEN];
    uint32_t q_head;
    uint32_t q_tail;
    uint32_t q_count;

    /* MMIO & SHM mappings */
    volatile uint8_t *ipc_va;
    volatile uint8_t *sh_status_va;
    volatile uint8_t *spmi_va;
    volatile uint8_t *dts_va;
    volatile uint8_t *tx_shm_va;
    volatile uint8_t *rx_shm_va;

    /* SPMI synchronization event (shared with o1batt/o1btn/o1disp/o1audio) */
    HANDLE  spmi_sync_handle;
    PKEVENT spmi_sync_event;

    /* Worker thread */
    KEVENT  stop_event;
    KEVENT  wake_event;
    PVOID   worker_thread_obj;
    volatile uint32_t stopping;
    volatile uint32_t probe_reinit_req;

    /* Protocol & diagnostics */
    O1S_PROTO_STATE proto;
    uint8_t  ipc_seq_boot;
    uint8_t  ipc_seq_app;
    uint32_t boot_sync_sent;
    uint32_t accel_enabled;
    uint32_t gyro_enabled;
    uint32_t boot_state;
    uint32_t sh_status_raw;
    uint32_t spmi_rail_mask;
    uint32_t last_error;
    uint32_t ipc_tx_count;
    uint32_t ipc_rx_count;
    uint32_t ipc_err_count;
    uint32_t hid_reports_sent;

    /* Synthetic inject override */
    uint32_t inject_active;
    int32_t  inject_accel_mg[3];
    int32_t  inject_gyro_mdps[3];

    /* Raw RX ring */
    uint32_t raw_rx_total;
    O1SENSOR_RAW_PKT raw_rx[O1SENSOR_RAW_RING_COUNT];
} O1S_DEV_EXT;

static PDEVICE_OBJECT   g_cdo = NULL;
static O1S_DEV_EXT     *g_active_ext = NULL;
static PDRIVER_DISPATCH g_hid_orig_create  = NULL;
static PDRIVER_DISPATCH g_hid_orig_close   = NULL;
static PDRIVER_DISPATCH g_hid_orig_cleanup = NULL;
static PDRIVER_DISPATCH g_hid_orig_ioctl   = NULL;

/* =========================================================================
 * Cancel-Safe HID Input Report Delivery
 * ========================================================================= */
static void o1s_read_cancel_routine(PDEVICE_OBJECT dev, PIRP irp) {
    (void)dev;
    IoReleaseCancelSpinLock(irp->CancelIrql);
    O1S_DEV_EXT *ext = g_active_ext;
    if (ext) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
        for (uint32_t i = 0U; i < O1S_PENDING_IRP_CAP; i++) {
            if (ext->pending_read_irps[i] == irp) {
                ext->pending_read_irps[i] = NULL;
                break;
            }
        }
        KeReleaseSpinLock(&ext->lock, irql);
    }
    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, 0);
}

static void o1s_submit_hid_report(O1S_DEV_EXT *ext, const uint8_t report[O1S_INPUT_REPORT_LEN]) {
    PIRP irp_to_complete = NULL;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);

    for (uint32_t i = 0U; i < O1S_PENDING_IRP_CAP; i++) {
        PIRP cand = ext->pending_read_irps[i];
        if (!cand) continue;
        /* Atomically clear cancel routine */
        PDRIVER_CANCEL prev = (PDRIVER_CANCEL)__atomic_exchange_n(&cand->CancelRoutine, NULL, __ATOMIC_SEQ_CST);
        if (prev) {
            ext->pending_read_irps[i] = NULL;
            irp_to_complete = cand;
            break;
        }
    }

    if (!irp_to_complete) {
        if (ext->q_count == O1S_REPORT_Q_CAP) {
            /* Drop oldest to keep freshest sensor sample */
            ext->q_head = (ext->q_head + 1U) % O1S_REPORT_Q_CAP;
            ext->q_count--;
        }
        o1s_memcpy(ext->report_q[ext->q_tail], report, O1S_INPUT_REPORT_LEN);
        ext->q_tail = (ext->q_tail + 1U) % O1S_REPORT_Q_CAP;
        ext->q_count++;
    } else {
        ext->hid_reports_sent++;
    }

    KeReleaseSpinLock(&ext->lock, irql);

    if (irp_to_complete) {
        PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp_to_complete);
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (irp_to_complete->UserBuffer && out_len >= O1S_INPUT_REPORT_LEN) {
            o1s_memcpy(irp_to_complete->UserBuffer, report, O1S_INPUT_REPORT_LEN);
            irp_to_complete->IoStatus.Status = STATUS_SUCCESS;
            irp_to_complete->IoStatus.Information = O1S_INPUT_REPORT_LEN;
        } else {
            irp_to_complete->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            irp_to_complete->IoStatus.Information = 0;
        }
        IofCompleteRequest(irp_to_complete, 0);
    }
}

/* =========================================================================
 * SPMI Ch1 Ext Write Long (0x30) / Read Long (0x38) under O1SpmiFfaSync
 * Verified against working o1audio_violin_core.h / o1batt.c (DATA0=0x1A0, CMD=0x1B0)
 * ========================================================================= */
static int o1s_spmi_wait_done(O1S_DEV_EXT *ext) {
    for (uint32_t i = 0; i < 400U; i++) {
        uint32_t st = o1s_mmio_rd32(ext->spmi_va, O1S_SPMI_CH1_CMD);
        int fail = (st & O1S_SPMI_TRANS_FAIL) != 0U;
        int done = (st & O1S_SPMI_TRANS_DONE) != 0U;
        if (!fail && !done) {
            KeStallExecutionProcessor(5U);
            continue;
        }
        if (!fail && done) {
            uint32_t st2 = o1s_mmio_rd32(ext->spmi_va, O1S_SPMI_CH1_CMD);
            if ((st2 & (O1S_SPMI_TRANS_FAIL | O1S_SPMI_TRANS_DONE)) == 0U) return 0;
            if ((st2 & O1S_SPMI_TRANS_FAIL) && !(st2 & O1S_SPMI_TRANS_DONE)) return -4;
            continue;
        }
        if (fail && !done) (void)o1s_mmio_rd32(ext->spmi_va, O1S_SPMI_CH1_CMD);
        return -4;
    }
    return -3;
}

static int o1s_spmi_read1(O1S_DEV_EXT *ext, uint8_t usid, uint16_t addr, uint8_t *out) {
    if (!ext->spmi_va || !out || !o1s_spmi_addr_safe(addr, 1U)) return -1;

    if (ext->spmi_sync_event) {
        LONGLONG tmo = -5000000LL; /* 500 ms */
        NTSTATUS wst = KeWaitForSingleObject(ext->spmi_sync_event, 0U, 0, 0, &tmo);
        if (!NT_SUCCESS(wst)) return -2;
    }

    uint32_t cmd = O1S_SPMI_CMD_EN |
                   (((uint32_t)usid & 0x0FU) << 24) |
                   (((uint32_t)addr & 0xFFFFU) << 8) |
                   (uint32_t)O1S_SPMI_OP_EXT_READL;
    o1s_mmio_wr32(ext->spmi_va, O1S_SPMI_CH1_CMD, cmd);
    int rc = o1s_spmi_wait_done(ext);
    if (rc == 0) {
        *out = (uint8_t)(o1s_mmio_rd32(ext->spmi_va, O1S_SPMI_CH1_DATA0) & 0xFFU);
    }

    if (ext->spmi_sync_event) {
        (void)KeSetEvent(ext->spmi_sync_event, 0, 0);
    }
    return rc;
}

static int o1s_spmi_write1(O1S_DEV_EXT *ext, uint8_t usid, uint16_t addr, uint8_t val) {
    if (!ext->spmi_va || !o1s_spmi_addr_safe(addr, 1U)) return -1;

    if (ext->spmi_sync_event) {
        LONGLONG tmo = -5000000LL; /* 500 ms */
        NTSTATUS wst = KeWaitForSingleObject(ext->spmi_sync_event, 0U, 0, 0, &tmo);
        if (!NT_SUCCESS(wst)) return -2;
    }

    o1s_mmio_wr32(ext->spmi_va, O1S_SPMI_CH1_DATA0, (uint32_t)val);
    /* Exact XRING O1 NS SPMI Ch1 CMD layout (verified in o1audio / o1batt / o1wifi):
     *   [31]    = CMD_EN (1)
     *   [27:24] = USID (0x0F MPMIC)
     *   [23:8]  = 16-bit PMIC register address (< 0x2000 NS fence)
     *   [7:0]   = OPC | (bc - 1) (0x30 = EXT_WRITEL 1B) */
    uint32_t cmd = O1S_SPMI_CMD_EN |
                   (((uint32_t)usid & 0x0FU) << 24) |
                   (((uint32_t)addr & 0xFFFFU) << 8) |
                   (uint32_t)O1S_SPMI_OP_EXT_WRITEL;
    o1s_mmio_wr32(ext->spmi_va, O1S_SPMI_CH1_CMD, cmd);
    int rc = o1s_spmi_wait_done(ext);

    if (ext->spmi_sync_event) {
        (void)KeSetEvent(ext->spmi_sync_event, 0, 0);
    }
    return rc;
}

static void o1s_enable_sensor_pmic_rails(O1S_DEV_EXT *ext) {
    uint32_t mask = 0U;
    uint8_t rb0 = 0U, rb1 = 0U, rb2 = 0U;
    if (o1s_spmi_write1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_LLDO3_VSEL_REG, O1S_PMIC_LLDO3_VSEL_VAL) == 0 &&
        o1s_spmi_write1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_LLDO3_EN_REG, 0x01U) == 0 &&
        o1s_spmi_read1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_LLDO3_EN_REG, &rb0) == 0 && (rb0 & 1U)) {
        mask |= 0x01U;
    }
    if (o1s_spmi_write1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_MLDO4_VSEL_REG, O1S_PMIC_MLDO4_VSEL_VAL) == 0 &&
        o1s_spmi_write1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_MLDO4_EN_REG, 0x01U) == 0 &&
        o1s_spmi_read1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_MLDO4_EN_REG, &rb1) == 0 && (rb1 & 1U)) {
        mask |= 0x02U;
    }
    if (o1s_spmi_write1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_HLDO6_VSEL_REG, O1S_PMIC_HLDO6_VSEL_VAL) == 0 &&
        o1s_spmi_write1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_HLDO6_EN_REG, 0x01U) == 0 &&
        o1s_spmi_read1(ext, O1S_SPMI_USID_PMIC, O1S_PMIC_HLDO6_EN_REG, &rb2) == 0 && (rb2 & 1U)) {
        mask |= 0x04U;
    }
    ext->spmi_rail_mask = mask;
    o1s_log_hex_kv("[o1sensor] spmi_en_rb=", ((uint32_t)rb2 << 16) | ((uint32_t)rb1 << 8) | (uint32_t)rb0);
    /* Wait 20 ms for BMI3XY VDD/VDDIO power rails to stabilize before SensorHub SPI10 probe */
    LONGLONG d = -200000LL;
    (void)KeDelayExecutionThread(0, 0, &d);
}

/* =========================================================================
 * LPIS_IPC_NS (0xE1509000) Low-Level Mailbox TX / RX
 * ========================================================================= */
static int o1s_ipc_send_burst(O1S_DEV_EXT *ext, uint32_t mbox, uint32_t src_chn,
                              uint32_t dst_chn, const uint8_t frame[60]) {
    if (!ext->ipc_va) return -1;
    uint32_t moff = mbox << 6;
    uint32_t src_bit = 1U << src_chn;
    uint32_t dst_bit = 1U << dst_chn;

    /* Claim mailbox lock (+0x00) */
    int claimed = 0;
    for (uint32_t i = 0; i < 400U; i++) {
        if (o1s_mmio_rd32(ext->ipc_va, moff + 0x00U) == 0U) {
            o1s_mmio_wr32(ext->ipc_va, moff + 0x00U, src_bit);
            if (o1s_mmio_rd32(ext->ipc_va, moff + 0x00U) == src_bit) {
                claimed = 1;
                break;
            }
        }
        KeStallExecutionProcessor(10U);
    }
    if (!claimed) {
        ext->ipc_err_count++;
        ext->last_error = 0x101U;
        return -2;
    }

    /* Configure destination, mode=0, interrupt mask */
    o1s_mmio_wr32(ext->ipc_va, moff + 0x04U, dst_bit);
    o1s_mmio_wr32(ext->ipc_va, moff + 0x10U, 0U);
    o1s_mmio_wr32(ext->ipc_va, moff + 0x14U, dst_bit | src_bit);

    /* Write 15 data words (words 0..6 at moff+0x24..0x3C, words 7..14 at 0xA00+(mbox<<5)) */
    for (uint32_t w = 0; w < 7U; w++) {
        o1s_mmio_wr32(ext->ipc_va, moff + 0x24U + (w << 2), o1s_rd32(frame + (w << 2)));
    }
    uint32_t ext_off = 0xA00U + (mbox << 5);
    for (uint32_t w = 0; w < 8U; w++) {
        o1s_mmio_wr32(ext->ipc_va, ext_off + (w << 2), o1s_rd32(frame + ((w + 7U) << 2)));
    }

    /* Ring TX doorbell (+0x20 = 1) */
    o1s_mmio_wr32(ext->ipc_va, moff + 0x20U, 1U);

    /* Poll for HW ACK (bit 1 of +0x20) bounded ~20 ms */
    int acked = 0;
    for (uint32_t i = 0; i < 2000U; i++) {
        if (o1s_mmio_rd32(ext->ipc_va, moff + 0x20U) & 2U) {
            acked = 1;
            break;
        }
        KeStallExecutionProcessor(10U);
    }

    /* Clear ACK & release lock */
    o1s_mmio_wr32(ext->ipc_va, moff + 0x20U, 0U);
    o1s_mmio_wr32(ext->ipc_va, moff + 0x00U, 0U);

    if (!acked) {
        ext->ipc_err_count++;
        ext->last_error = 0x102U;
        return -3;
    }

    ext->ipc_tx_count++;
    return 0;
}

static int o1s_ipc_poll_rx(O1S_DEV_EXT *ext, uint32_t mbox, uint32_t src_chn,
                           uint8_t out_frame[60]) {
    if (!ext->ipc_va) return 0;
    uint32_t moff = mbox << 6;
    uint32_t send_reg = o1s_mmio_rd32(ext->ipc_va, moff + 0x20U);
    if ((send_reg & 1U) == 0U) return 0;

    /* Read 15 data words */
    for (uint32_t w = 0; w < 7U; w++) {
        o1s_wr32(out_frame + (w << 2), o1s_mmio_rd32(ext->ipc_va, moff + 0x24U + (w << 2)));
    }
    uint32_t ext_off = 0xA00U + (mbox << 5);
    for (uint32_t w = 0; w < 8U; w++) {
        o1s_wr32(out_frame + ((w + 7U) << 2), o1s_mmio_rd32(ext->ipc_va, ext_off + (w << 2)));
    }

    uint32_t mode = o1s_mmio_rd32(ext->ipc_va, moff + 0x10U);
    /* Clear AP IRQ & ACK SensorHub (matches xr_mdev_recv_msg + xr_mdev_ack):
     *   - +0x14 (MCLR) = 1U (bit 0 = AP_CPU; NEVER clobber bit 7 dst_chn!)
     *   - +0x08 (DCLR) = (1U << src_chn) | 1U
     *   - +0x20 (SEND) = 2U when mode == 0 (ACK doorbell back to SensorHub) */
    o1s_mmio_wr32(ext->ipc_va, moff + 0x14U, 1U);
    o1s_mmio_wr32(ext->ipc_va, moff + 0x08U, (1U << src_chn) | 1U);
    if (mode == 0U) {
        o1s_mmio_wr32(ext->ipc_va, moff + 0x20U, 2U);
    }

    ext->ipc_rx_count++;
    return 1;
}

static void o1s_log_mbox_regs(O1S_DEV_EXT *ext, const char *name, uint32_t mbox) {
    if (!ext->ipc_va) return;
    uint32_t moff = mbox << 6;
    o1s_log_str(name);
    o1s_log_hex_kv(" src=",  o1s_mmio_rd32(ext->ipc_va, moff + 0x00U));
    o1s_log_hex_kv(" dsta=", o1s_mmio_rd32(ext->ipc_va, moff + 0x0CU));
    o1s_log_hex_kv(" mode=", o1s_mmio_rd32(ext->ipc_va, moff + 0x10U));
    o1s_log_hex_kv(" msta=", o1s_mmio_rd32(ext->ipc_va, moff + 0x1CU));
    o1s_log_hex_kv(" send=", o1s_mmio_rd32(ext->ipc_va, moff + 0x20U));
}

static uint32_t o1s_buf_append_str(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    while (*s && pos < cap) dst[pos++] = *s++;
    return pos;
}

static uint32_t o1s_buf_append_hex32(char *dst, uint32_t pos, uint32_t cap, uint32_t val) {
    static const char hx[] = "0123456789ABCDEF";
    pos = o1s_buf_append_str(dst, pos, cap, "0x");
    for (int i = 28; i >= 0 && pos < cap; i -= 4) {
        dst[pos++] = hx[(val >> i) & 0xFU];
    }
    return pos;
}

static uint32_t o1s_buf_append_mbox(O1S_DEV_EXT *ext, char *dst, uint32_t pos, uint32_t cap,
                                    const char *name, uint32_t mbox) {
    if (!ext->ipc_va) return pos;
    uint32_t moff = mbox << 6;
    pos = o1s_buf_append_str(dst, pos, cap, name);
    pos = o1s_buf_append_str(dst, pos, cap, " src=");  pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->ipc_va, moff + 0x00U));
    pos = o1s_buf_append_str(dst, pos, cap, " dsta="); pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->ipc_va, moff + 0x0CU));
    pos = o1s_buf_append_str(dst, pos, cap, " mode="); pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->ipc_va, moff + 0x10U));
    pos = o1s_buf_append_str(dst, pos, cap, " msta="); pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->ipc_va, moff + 0x1CU));
    pos = o1s_buf_append_str(dst, pos, cap, " send="); pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->ipc_va, moff + 0x20U));
    pos = o1s_buf_append_str(dst, pos, cap, "\r\n");
    return pos;
}

static uint32_t o1s_format_shub_ddr_snapshot(O1S_DEV_EXT *ext, char *dst, uint32_t cap) {
    uint32_t pos = 0U;
    /* Flush SensorHub internal log ring to DDR (vc_id=0x42 src=2 tag=2 cmd=3, shub_dfx.ko::sh_dfx_ddr_fsync) */
    if (ext->ipc_va) {
        uint8_t flush_tx[60];
        o1s_build_ipc_short(ext->ipc_seq_boot++, 2U, 3U, NULL, 0U, flush_tx);
        (void)o1s_ipc_send_burst(ext, O1S_BOOT_TX_MBOX, O1S_BOOT_SRC_CHN, O1S_BOOT_DST_CHN, flush_tx);
        LONGLONG d = -800000LL; /* 80 ms for SensorHub DDR flush */
        (void)KeDelayExecutionThread(0, 0, &d);
    }
    if (ext->sh_status_va) {
        pos = o1s_buf_append_str(dst, pos, cap, "sh_dfx_dot=");  pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->sh_status_va, 0x080U));
        pos = o1s_buf_append_str(dst, pos, cap, " sh_dfx_dump="); pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->sh_status_va, 0x084U));
        pos = o1s_buf_append_str(dst, pos, cap, " sh_status=");  pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->sh_status_va, 0x088U));
        pos = o1s_buf_append_str(dst, pos, cap, " sh_aoc_on=");  pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->sh_status_va, O1S_SH_AOC_ON_OFF));
        pos = o1s_buf_append_str(dst, pos, cap, "\r\n");
    }
    pos = o1s_buf_append_mbox(ext, dst, pos, cap, "MBOX0:", 0U);
    pos = o1s_buf_append_mbox(ext, dst, pos, cap, "MBOX7:", 7U);
    pos = o1s_buf_append_mbox(ext, dst, pos, cap, "MBOX8:", 8U);
    pos = o1s_buf_append_mbox(ext, dst, pos, cap, "MBOX9:", 9U);
    pos = o1s_buf_append_mbox(ext, dst, pos, cap, "MBOX10:", 10U);
    pos = o1s_buf_append_mbox(ext, dst, pos, cap, "MBOX12:", 12U);
    pos = o1s_buf_append_mbox(ext, dst, pos, cap, "MBOX14:", 14U);
    if (ext->dts_va) {
        uint32_t app_base = O1S_SHUB_APP_DTS_OFF + 0x70U;
        pos = o1s_buf_append_str(dst, pos, cap, "APPDTS70=");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->dts_va, app_base + 0U));
        pos = o1s_buf_append_str(dst, pos, cap, " ");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->dts_va, app_base + 4U));
        pos = o1s_buf_append_str(dst, pos, cap, " ");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->dts_va, app_base + 8U));
        pos = o1s_buf_append_str(dst, pos, cap, " ");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->dts_va, app_base + 12U));
        pos = o1s_buf_append_str(dst, pos, cap, "\r\n");
    }
    if (ext->rx_shm_va) {
        pos = o1s_buf_append_str(dst, pos, cap, "RXSHM0=");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->rx_shm_va, 0U));
        pos = o1s_buf_append_str(dst, pos, cap, " ");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->rx_shm_va, 4U));
        pos = o1s_buf_append_str(dst, pos, cap, " ");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->rx_shm_va, 8U));
        pos = o1s_buf_append_str(dst, pos, cap, " ");
        pos = o1s_buf_append_hex32(dst, pos, cap, o1s_mmio_rd32(ext->rx_shm_va, 12U));
        pos = o1s_buf_append_str(dst, pos, cap, "\r\n");
    }

    volatile uint8_t *log_va = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SH_LOG_DDR_PA, O1S_SH_LOG_DDR_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!log_va) {
        pos = o1s_buf_append_str(dst, pos, cap, "sh_log map failed\r\n");
        return pos;
    }
    uint32_t p0 = o1s_mmio_rd32(log_va, 0xFFFF0U);
    uint32_t p1 = o1s_mmio_rd32(log_va, 0xFFFF4U);
    uint32_t p2 = o1s_mmio_rd32(log_va, 0xFFFF8U);
    uint32_t p3 = o1s_mmio_rd32(log_va, 0xFFFFCU);
    pos = o1s_buf_append_str(dst, pos, cap, "shlog_fff0="); pos = o1s_buf_append_hex32(dst, pos, cap, p0);
    pos = o1s_buf_append_str(dst, pos, cap, " fff4=");      pos = o1s_buf_append_hex32(dst, pos, cap, p1);
    pos = o1s_buf_append_str(dst, pos, cap, " fff8=");      pos = o1s_buf_append_hex32(dst, pos, cap, p2);
    pos = o1s_buf_append_str(dst, pos, cap, " fffc=");      pos = o1s_buf_append_hex32(dst, pos, cap, p3);

    /* SensorHub writes log ring starting from offset 0x0000; p0/p1 track wr/rd ptrs (< 0xFF000). */
    uint32_t wr_off = 0U;
    if (p0 > 0U && p0 < 0xFF000U) wr_off = p0;
    else if (p1 > 0U && p1 < 0xFF000U) wr_off = p1;
    uint32_t dump_end = (wr_off > 0U) ? wr_off : 4096U;
    uint32_t dump_start = (dump_end > 4096U) ? ((dump_end - 4096U) & ~3U) : 0U;
    pos = o1s_buf_append_str(dst, pos, cap, " range="); pos = o1s_buf_append_hex32(dst, pos, cap, dump_start);
    pos = o1s_buf_append_str(dst, pos, cap, "..");      pos = o1s_buf_append_hex32(dst, pos, cap, dump_end);
    pos = o1s_buf_append_str(dst, pos, cap, "\r\n=== SH_LOG_HEAD ===\r\n");

    for (uint32_t i = dump_start; i + 4U <= dump_end && pos + 36U < cap; i += 4U) {
        uint32_t w = o1s_mmio_rd32(log_va, i);
        for (uint32_t b = 0U; b < 4U; b++) {
            uint8_t c = (uint8_t)((w >> (b * 8U)) & 0xFFU);
            if ((c >= 0x20U && c <= 0x7EU) || c == '\r' || c == '\n' || c == '\t') {
                dst[pos++] = (char)c;
            }
        }
    }
    pos = o1s_buf_append_str(dst, pos, cap, "\r\n=== SH_LOG_END ===\r\n");
    MmUnmapIoSpace((PVOID)log_va, O1S_SH_LOG_DDR_SIZE);
    return pos;
}

static void o1s_sh_log_ddr_rd_ptr_init(void) {
    /* Matches shub_dfx.ko::sh_log_ddr_rd_ptr_init(): zero 8 bytes at 0x450FFFF0 */
    volatile uint8_t *p = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SH_LOG_DDR_PA + 0xFF000U, 0x1000U,
                                                             PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!p) return;
    o1s_mmio_wr32(p, 0xFF0U, 0U);
    o1s_mmio_wr32(p, 0xFF4U, 0U);
    MmUnmapIoSpace((PVOID)p, 0x1000U);
}

static void o1s_log_shub_ddr_tail(O1S_DEV_EXT *ext) {
    if (ext->sh_status_va) {
        o1s_log_hex_kv("[o1sensor] sh_dfx_dot=",  o1s_mmio_rd32(ext->sh_status_va, 0x080U));
        o1s_log_hex_kv("[o1sensor] sh_dfx_dump=", o1s_mmio_rd32(ext->sh_status_va, 0x084U));
        o1s_log_hex_kv("[o1sensor] sh_status2=",  o1s_mmio_rd32(ext->sh_status_va, 0x088U));
        o1s_log_hex_kv("[o1sensor] sh_aoc_on=",   o1s_mmio_rd32(ext->sh_status_va, O1S_SH_AOC_ON_OFF));
    }
    o1s_log_mbox_regs(ext, "[o1sensor] MBOX0\r\n", 0U);
    o1s_log_mbox_regs(ext, "[o1sensor] MBOX7\r\n", 7U);
    o1s_log_mbox_regs(ext, "[o1sensor] MBOX9\r\n", 9U);

    /* Flush SensorHub internal log ring to DDR before reading (tag=2 cmd=3) */
    if (ext->ipc_va) {
        uint8_t flush_tx[60];
        o1s_build_ipc_short(ext->ipc_seq_boot++, 2U, 3U, NULL, 0U, flush_tx);
        (void)o1s_ipc_send_burst(ext, O1S_BOOT_TX_MBOX, O1S_BOOT_SRC_CHN, O1S_BOOT_DST_CHN, flush_tx);
        LONGLONG d = -800000LL;
        (void)KeDelayExecutionThread(0, 0, &d);
    }

    /* Read SensorHub DDR log ring @ 0x45000000 (1 MB, metadata @ +0xFFFF0) */
    volatile uint8_t *log_va = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SH_LOG_DDR_PA, O1S_SH_LOG_DDR_SIZE,
                                                                  PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!log_va) {
        o1s_log_str("[o1sensor] sh_log map failed\r\n");
        return;
    }
    uint32_t p0 = o1s_mmio_rd32(log_va, 0xFFFF0U);
    uint32_t p1 = o1s_mmio_rd32(log_va, 0xFFFF4U);
    uint32_t p2 = o1s_mmio_rd32(log_va, 0xFFFF8U);
    uint32_t p3 = o1s_mmio_rd32(log_va, 0xFFFFCU);
    o1s_log_hex_kv("[o1sensor] shlog_fff0=", p0);
    o1s_log_hex_kv("[o1sensor] shlog_fff4=", p1);
    o1s_log_hex_kv("[o1sensor] shlog_fff8=", p2);
    o1s_log_hex_kv("[o1sensor] shlog_fffc=", p3);

    uint32_t end_off = 0U;
    if (p0 > 0U && p0 < 0xFF000U) end_off = p0;
    else if (p1 > 0U && p1 < 0xFF000U) end_off = p1;
    o1s_log_hex_kv("[o1sensor] shlog_end=", end_off);
    if (end_off > 0U) {
        uint32_t start_off = (end_off > 3072U) ? ((end_off - 3072U) & ~3U) : 0U;
        o1s_log_str("[o1sensor] === SH_LOG_TAIL ===\r\n");
        char chunk[200];
        uint32_t ci = 0U;
        for (uint32_t i = start_off; i + 4U <= end_off; i += 4U) {
            uint32_t w = o1s_mmio_rd32(log_va, i);
            for (uint32_t b = 0U; b < 4U; b++) {
                uint8_t c = (uint8_t)((w >> (b * 8U)) & 0xFFU);
                if ((c >= 0x20U && c <= 0x7EU) || c == '\r' || c == '\n' || c == '\t') {
                    chunk[ci++] = (char)c;
                    if (ci >= 190U) {
                        o1s_log_write(chunk, ci);
                        ci = 0U;
                    }
                }
            }
        }
        if (ci > 0U) o1s_log_write(chunk, ci);
        o1s_log_str("\r\n[o1sensor] === SH_LOG_END ===\r\n");
    }
    MmUnmapIoSpace((PVOID)log_va, O1S_SH_LOG_DDR_SIZE);
}

static void o1s_record_raw_rx(O1S_DEV_EXT *ext, const uint8_t frame[60], uint16_t tag) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
    uint32_t idx = ext->raw_rx_total % O1SENSOR_RAW_RING_COUNT;
    ext->raw_rx_total++;
    ext->raw_rx[idx].length = 60U;
    ext->raw_rx[idx].tag = tag;
    o1s_memcpy(ext->raw_rx[idx].data, frame, 60U);
    KeReleaseSpinLock(&ext->lock, irql);
}

/* =========================================================================
 * SensorHub Bringup & Background Worker Thread (NEVER blocks StartDevice)
 * ========================================================================= */
static uint32_t o1s_read_sh_boot_done(O1S_DEV_EXT *ext) {
    if (!ext->sh_status_va) return 0U;
    uint32_t v1 = o1s_mmio_rd32(ext->sh_status_va, O1S_SH_STATUS_OFF);
    uint32_t v2 = o1s_mmio_rd32(ext->sh_status_va, O1S_SH_STATUS_OFF);
    ext->sh_status_raw = v1 & v2;
    return (ext->sh_status_raw >> O1S_SH_BOOT_DONE_BIT) & 1U;
}

static void o1s_shub_bringup(O1S_DEV_EXT *ext) {
    uint8_t tx_frame[60];
    uint8_t rx_frame[60];
    uint8_t adt_pkt[48];

    uint32_t already = o1s_read_sh_boot_done(ext);
    o1s_log_hex_kv("[o1sensor] sh_status=", ext->sh_status_raw);

    if (already) {
        ext->boot_state = O1SENSOR_STATE_ALREADY_BOOTED;
        o1s_log_str("[o1sensor] SensorHub already booted\r\n");
    } else if (!ext->boot_sync_sent) {
        o1s_log_str("[o1sensor] SensorHub not booted; powering PMIC rails + DTS + boot sync\r\n");
        o1s_enable_sensor_pmic_rails(ext);
        o1s_log_hex_kv("[o1sensor] spmi_rail_mask=", ext->spmi_rail_mask);

        /* Write BSP DTS header (0x45300000) & APP DTS table (0x45301050)
         * Verified from shub_boot_prepare.ko (shub_parse_i3c_dts, shub_parse_conn_dts),
         * shub_boot.ko (shub_boot_probe timestamps), & shub_sensor.ko (init_module) */
        if (ext->dts_va) {
            for (uint32_t i = 0; i < 0x70U; i++) ext->dts_va[i] = 0U;
            o1s_mmio_wr32(ext->dts_va, 0x00U, O1S_SHUB_APP_DTS_OFF);
            /* i3c3: i3c_master_num=1 (+0x04), id=3 (+0x0C), i3c_slaves=0 (+0x0E), i2c_slaves=1 (+0x10) */
            *(volatile uint16_t *)(ext->dts_va + 0x04U) = 1U;
            *(volatile uint16_t *)(ext->dts_va + 0x0CU) = 3U;
            *(volatile uint16_t *)(ext->dts_va + 0x0EU) = 0U;
            *(volatile uint16_t *)(ext->dts_va + 0x10U) = 1U;
            /* conn: conn=1 (+0x4C), sh_wcn=1 (+0x4E), sh_gnss=0 (+0x50), sh_modem=0 (+0x52) */
            *(volatile uint16_t *)(ext->dts_va + 0x4CU) = 1U;
            *(volatile uint16_t *)(ext->dts_va + 0x4EU) = 1U;
            /* timestamps (+0x58 boottime, +0x60 xr_ts, +0x68 realtime) */
            o1s_mmio_wr32(ext->dts_va, 0x58U, 0x3B9ACA00U);
            o1s_mmio_wr32(ext->dts_va, 0x5CU, 0x00000000U);
            o1s_mmio_wr32(ext->dts_va, 0x60U, 0x3B9ACA00U);
            o1s_mmio_wr32(ext->dts_va, 0x64U, 0x00000000U);
            o1s_mmio_wr32(ext->dts_va, 0x68U, 0x00000000U);
            o1s_mmio_wr32(ext->dts_va, 0x6CU, 0x17980000U);

            /* APP DTS @ +0x1050: 0x70B header, 8B cat hdr (type=0 amg, cnt=1), 48B bmi3xy, end sentinel */
            volatile uint8_t *app = ext->dts_va + O1S_SHUB_APP_DTS_OFF;
            for (uint32_t i = 0; i < 0xE0U; i++) app[i] = 0U;
            app[0x70U] = 0x00U; /* type_id = 0 (amg) */
            app[0x71U] = 0x01U; /* count = 1 */
            uint8_t amg[48];
            o1s_build_bmi3xy_app_dts(amg);
            for (uint32_t i = 0; i < 48U; i++) {
                app[0x78U + i] = amg[i];
            }
            /* End sentinel at +0xA8 (0x78 + 0x30) */
            app[0xA8U] = 0x0AU;
            app[0xC7U] = 0x0AU;
            __asm__ volatile("dsb sy" ::: "memory");
        }

        /* Initialize SensorHub DDR log read pointer @ 0x450FFFF0 (shub_dfx.ko::sh_log_ddr_rd_ptr_init) */
        o1s_sh_log_ddr_rd_ptr_init();

        /* Send vc_id=0x42, tag=1, cmd=1, len=0 boot sync (verified from shub_boot.ko::shub_boot_probe;
         * verified in xr_ipc.ko::xr_ipc_dev_probe 0x77c + xr_mdev_ensure_channel 0x15fc + xr_mdev_send_msg 0x0f8c:
         * com_mbox=1 shares MBOX0 with src_chn_id distinguishing vc_id: 0x40->src=0, 0x41->src=1, 0x42->src=2!) */
        o1s_build_ipc_short(ext->ipc_seq_boot++, O1S_TAG_BOOT, O1S_CMD_BOOT_SYNC, NULL, 0U, tx_frame);
        int rc = o1s_ipc_send_burst(ext, O1S_BOOT_TX_MBOX, O1S_BOOT_SRC_CHN, O1S_BOOT_DST_CHN, tx_frame);
        o1s_log_hex_kv("[o1sensor] boot_sync tx(src=2) rc=", (uint32_t)rc);
        ext->boot_sync_sent = 1U;

        /* Signal AOC power sync registers right after boot sync (shub_boot.ko::shub_boot_probe:
         * writel(0x20000, sh_aoc_on); writel(0x40000, sh_aoc_on); where sh_aoc_on = 0xE15087C4) */
        if (ext->sh_status_va) {
            o1s_mmio_wr32(ext->sh_status_va, O1S_SH_AOC_ON_OFF, 0x00020000U);
            o1s_mmio_wr32(ext->sh_status_va, O1S_SH_AOC_ON_OFF, 0x00040000U);
            o1s_log_hex_kv("[o1sensor] sh_aoc_on after 20k/40k=", o1s_mmio_rd32(ext->sh_status_va, O1S_SH_AOC_ON_OFF));
        }

        uint16_t boot_ack = 0U;
        uint32_t post_boot_grace = 0U;
        if (rc == 0) {
            for (uint32_t t = 0; t < 200U && !ext->stopping; t++) {
                while (o1s_ipc_poll_rx(ext, O1S_BOOT_RX_MBOX, O1S_BOOT_SRC_CHN, rx_frame)) {
                    uint16_t tag = 0U;
                    o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                             O1S_SHUB_RX_SHM_SIZE, &tag, &boot_ack);
                    o1s_record_raw_rx(ext, rx_frame, tag);
                    if (tag == O1S_TAG_SENSOR_DL) {
                        /* Mirror shub_sensor.ko::dl_ipc_recv_cb: record amg probe bitmask at app_dts+0x72 */
                        uint8_t amg_mask = rx_frame[8];
                        if (ext->dts_va && amg_mask != 0U) {
                            ext->dts_va[O1S_SHUB_APP_DTS_OFF + 0x72U] = amg_mask;
                            __asm__ volatile("dsb sy" ::: "memory");
                        }
                        o1s_log_hex_kv("[o1sensor] tag19 probe_w0=", o1s_rd32(rx_frame + 8));
                    }
                }
                while (o1s_ipc_poll_rx(ext, O1S_AR_RX_MBOX, O1S_AR_SRC_CHN, rx_frame)) {
                    uint16_t tag = 0U;
                    o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                             O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
                    o1s_record_raw_rx(ext, rx_frame, tag);
                }
                /* Wait until ADT_READY (0xB7 FF 00 00) arrives, not just sh_status bit 29! */
                if (ext->proto.adt_ready) break;
                if (boot_ack == O1S_BOOT_ACK_MAGIC || o1s_read_sh_boot_done(ext)) {
                    post_boot_grace++;
                    if (post_boot_grace >= 50U) break; /* allow up to 1s for ADT_READY after boot_done */
                }
                LONGLONG d = -200000LL; /* 20 ms */
                (void)KeDelayExecutionThread(0, 0, &d);
            }
        }

        if (ext->proto.adt_ready) {
            o1s_log_hex_kv("[o1sensor] ADT_READY received, count=", ext->proto.adt_ready_count);
        }
        if (boot_ack != 0U) {
            o1s_log_hex_kv("[o1sensor] boot_ack=", (uint32_t)boot_ack);
        }
        if (boot_ack == O1S_BOOT_ACK_MAGIC || o1s_read_sh_boot_done(ext) || ext->proto.adt_ready) {
            ext->boot_state = O1SENSOR_STATE_BOOTED_BY_DRV;
            o1s_log_str("[o1sensor] SensorHub boot sync ACKed\r\n");
        } else {
            o1s_log_hex_kv("[o1sensor] SensorHub boot sync incomplete, sh_status=", ext->sh_status_raw);
            o1s_log_shub_ddr_tail(ext);
            /* Continue to probe app_router (vc_id=0x40) anyway in case SensorHub is already responsive */
        }
    } else {
        o1s_log_hex_kv("[o1sensor] Re-probe without wiping DTS, sh_status=", ext->sh_status_raw);
        /* Re-assert sh_aoc_on in case SensorHub is waiting for AOC sync, then drain pending boot RX */
        if (ext->sh_status_va) {
            o1s_mmio_wr32(ext->sh_status_va, O1S_SH_AOC_ON_OFF, 0x00020000U);
            o1s_mmio_wr32(ext->sh_status_va, O1S_SH_AOC_ON_OFF, 0x00040000U);
        }
        while (o1s_ipc_poll_rx(ext, O1S_BOOT_RX_MBOX, O1S_BOOT_SRC_CHN, rx_frame)) {
            uint16_t tag = 0U;
            o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                     O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
            o1s_record_raw_rx(ext, rx_frame, tag);
        }
        while (o1s_ipc_poll_rx(ext, O1S_AR_RX_MBOX, O1S_AR_SRC_CHN, rx_frame)) {
            uint16_t tag = 0U;
            o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                     O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
            o1s_record_raw_rx(ext, rx_frame, tag);
        }
        o1s_log_shub_ddr_tail(ext);
    }

    ext->accel_enabled = 0U;
    ext->gyro_enabled = 0U;

    /* Enable SensorHub DDR log (tag=2 cmd=1, shub_dfx.ko::sh_log_notify_control),
     * send timesync (tag=8 cmd=1, shub_boot.ko::shub_timesync_schedule), and
     * display unblank (tag=18 cmd=3, shub_boot.ko::notifier_blank_unblank_callcack) on vc_id=0x42. */
    o1s_build_ipc_short(ext->ipc_seq_boot++, 2U, 1U, NULL, 0U, tx_frame);
    (void)o1s_ipc_send_burst(ext, O1S_BOOT_TX_MBOX, O1S_BOOT_SRC_CHN, O1S_BOOT_DST_CHN, tx_frame);
    o1s_build_ipc_short(ext->ipc_seq_boot++, 8U, 1U, NULL, 0U, tx_frame);
    (void)o1s_ipc_send_burst(ext, O1S_BOOT_TX_MBOX, O1S_BOOT_SRC_CHN, O1S_BOOT_DST_CHN, tx_frame);
    o1s_build_ipc_short(ext->ipc_seq_boot++, 18U, 3U, NULL, 0U, tx_frame);
    (void)o1s_ipc_send_burst(ext, O1S_BOOT_TX_MBOX, O1S_BOOT_SRC_CHN, O1S_BOOT_DST_CHN, tx_frame);

    /* Query Accelerometer (type 1) and Gyrometer (type 4) SensorIDs on vc_id=0x40 (src_chn=0).
     * Send HyperOS 4.0 format (4-byte u32 sensor_id = 0x51, 16B ADT) first; retry loop also
     * supports HyperOS 3.0 16-byte UUID fallback if proto_ver stays 0. */
    uint32_t n = o1s_build_get_sensor_info_pkt_os4(O1S_ANDROID_SENSOR_ACCEL, adt_pkt);
    o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
    int rc_a = o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);

    n = o1s_build_get_sensor_info_pkt_os4(O1S_ANDROID_SENSOR_GYRO, adt_pkt);
    o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
    int rc_g = o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
    o1s_log_hex_kv("[o1sensor] getSensorInfo(OS4) tx rc_a/rc_g=", ((uint32_t)(rc_a & 0xFFFF) << 16) | (uint32_t)(rc_g & 0xFFFF));

    /* Wait up to 1000 ms for getSensorInfo replies (poll MBOX 7, 8, 9) */
    for (uint32_t t = 0; t < 50U && !ext->stopping; t++) {
        while (o1s_ipc_poll_rx(ext, O1S_AR_RX_MBOX, O1S_AR_SRC_CHN, rx_frame)) {
            uint16_t tag = 0U;
            o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                     O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
            o1s_record_raw_rx(ext, rx_frame, tag);
        }
        while (o1s_ipc_poll_rx(ext, 8U, 1U, rx_frame)) {
            uint16_t tag = 0U;
            o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                     O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
            o1s_record_raw_rx(ext, rx_frame, tag);
        }
        while (o1s_ipc_poll_rx(ext, O1S_BOOT_RX_MBOX, O1S_BOOT_SRC_CHN, rx_frame)) {
            uint16_t tag = 0U;
            o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                     O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
            o1s_record_raw_rx(ext, rx_frame, tag);
        }
        if (ext->proto.accel_found && ext->proto.gyro_found) break;
        LONGLONG d = -200000LL; /* 20 ms */
        (void)KeDelayExecutionThread(0, 0, &d);
    }

    /* Fallback: if HyperOS 4.0 query got no sensors, try HyperOS 3.0 16-byte UUID query */
    if (!ext->proto.accel_found && !ext->proto.gyro_found && !ext->stopping) {
        n = o1s_build_get_sensor_info_pkt(O1S_ANDROID_SENSOR_ACCEL, adt_pkt);
        o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
        (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
        n = o1s_build_get_sensor_info_pkt(O1S_ANDROID_SENSOR_GYRO, adt_pkt);
        o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
        (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
        for (uint32_t t = 0; t < 25U && !ext->stopping; t++) {
            while (o1s_ipc_poll_rx(ext, O1S_AR_RX_MBOX, O1S_AR_SRC_CHN, rx_frame)) {
                uint16_t tag = 0U;
                o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                         O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
                o1s_record_raw_rx(ext, rx_frame, tag);
            }
            if (ext->proto.accel_found && ext->proto.gyro_found) break;
            LONGLONG d = -200000LL;
            (void)KeDelayExecutionThread(0, 0, &d);
        }
    }

    /* Enable discovered sensors at 50 Hz (20 ms) */
    if (ext->proto.accel_found) {
        if (ext->proto.proto_ver == 4U) {
            n = o1s_build_sensor_enable_pkt_os4(o1s_rd32(ext->proto.accel_id), O1S_SENSOR_CMD_ENABLE,
                                                20000000ULL, 0ULL, adt_pkt);
        } else {
            n = o1s_build_sensor_enable_pkt(ext->proto.accel_id, O1S_SENSOR_CMD_ENABLE,
                                            20000000ULL, 0ULL, adt_pkt);
        }
        o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
        (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
        ext->accel_enabled = 1U;
        o1s_log_hex_kv("[o1sensor] Accelerometer discovered & enabled, id=", o1s_rd32(ext->proto.accel_id));
    }
    if (ext->proto.gyro_found) {
        if (ext->proto.proto_ver == 4U) {
            n = o1s_build_sensor_enable_pkt_os4(o1s_rd32(ext->proto.gyro_id), O1S_SENSOR_CMD_ENABLE,
                                                20000000ULL, 0ULL, adt_pkt);
        } else {
            n = o1s_build_sensor_enable_pkt(ext->proto.gyro_id, O1S_SENSOR_CMD_ENABLE,
                                            20000000ULL, 0ULL, adt_pkt);
        }
        o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
        (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
        ext->gyro_enabled = 1U;
        o1s_log_hex_kv("[o1sensor] Gyrometer discovered & enabled, id=", o1s_rd32(ext->proto.gyro_id));
    }

    if (ext->proto.accel_found || ext->proto.gyro_found) {
        ext->boot_state = O1SENSOR_STATE_ACTIVE;
    } else {
        ext->boot_state = O1SENSOR_STATE_STANDBY_DIAG;
        ext->last_error = 0x202U;
        o1s_log_str("[o1sensor] No IMU sensors replied -> STANDBY/DIAG\r\n");
        o1s_log_shub_ddr_tail(ext);
    }
}

static void o1s_worker_thread(PVOID ctx) {
    O1S_DEV_EXT *ext = (O1S_DEV_EXT *)ctx;
    uint8_t tx_frame[60];
    uint8_t rx_frame[60];
    uint8_t adt_pkt[48];
    uint8_t rep[O1S_INPUT_REPORT_LEN];
    uint32_t last_adt_ready_cnt = 0U;
    uint32_t retry_ticks = 0U;
    uint32_t retry_count = 0U;

    o1s_log_str("[o1sensor] worker started (v" O1SENSOR_DRV_VERSION_STR ")\r\n");
    o1s_shub_bringup(ext);
    last_adt_ready_cnt = ext->proto.adt_ready_count;

    while (!ext->stopping) {
        if (__atomic_exchange_n(&ext->probe_reinit_req, 0U, __ATOMIC_SEQ_CST)) {
            o1s_log_str("[o1sensor] probe/reinit requested\r\n");
            ext->proto.accel_found = 0U;
            ext->proto.gyro_found = 0U;
            ext->accel_enabled = 0U;
            ext->gyro_enabled = 0U;
            retry_count = 0U;
            retry_ticks = 0U;
            o1s_shub_bringup(ext);
            last_adt_ready_cnt = ext->proto.adt_ready_count;
        }

        /* Drain pending app_router & boot RX frames */
        uint32_t drained = 0U;
        while (drained < 16U && o1s_ipc_poll_rx(ext, O1S_AR_RX_MBOX, O1S_AR_SRC_CHN, rx_frame)) {
            uint16_t tag = 0U;
            o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                     O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
            o1s_record_raw_rx(ext, rx_frame, tag);
            drained++;
        }
        while (drained < 20U && o1s_ipc_poll_rx(ext, O1S_BOOT_RX_MBOX, O1S_BOOT_SRC_CHN, rx_frame)) {
            uint16_t tag = 0U;
            o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                     O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
            o1s_record_raw_rx(ext, rx_frame, tag);
            drained++;
        }

        /* If ADT_READY arrived asynchronously (or initial query missed it), re-query getSensorInfo */
        int need_query = 0;
        if (ext->proto.adt_ready_count != last_adt_ready_cnt) {
            last_adt_ready_cnt = ext->proto.adt_ready_count;
            o1s_log_hex_kv("[o1sensor] Async ADT_READY -> querying IMU, cnt=", last_adt_ready_cnt);
            need_query = 1;
            retry_count = 0U;
            retry_ticks = 0U;
        } else if ((!ext->proto.accel_found || !ext->proto.gyro_found) && retry_count < 5U) {
            retry_ticks++;
            if (retry_ticks >= 50U) { /* every 1.0 s */
                retry_ticks = 0U;
                retry_count++;
                need_query = 1;
            }
        }
        if (need_query) {
            int use_os3 = (ext->proto.proto_ver == 3U) || (ext->proto.proto_ver == 0U && (retry_count & 1U) != 0U);
            if (!ext->proto.accel_found) {
                uint32_t n = use_os3 ? o1s_build_get_sensor_info_pkt(O1S_ANDROID_SENSOR_ACCEL, adt_pkt)
                                     : o1s_build_get_sensor_info_pkt_os4(O1S_ANDROID_SENSOR_ACCEL, adt_pkt);
                o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
                (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
            }
            if (!ext->proto.gyro_found) {
                uint32_t n = use_os3 ? o1s_build_get_sensor_info_pkt(O1S_ANDROID_SENSOR_GYRO, adt_pkt)
                                     : o1s_build_get_sensor_info_pkt_os4(O1S_ANDROID_SENSOR_GYRO, adt_pkt);
                o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
                (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
            }
        }

        /* Enable sensors immediately upon asynchronous discovery */
        if (ext->proto.accel_found && !ext->accel_enabled) {
            uint32_t n = (ext->proto.proto_ver == 4U)
                ? o1s_build_sensor_enable_pkt_os4(o1s_rd32(ext->proto.accel_id), O1S_SENSOR_CMD_ENABLE,
                                                  20000000ULL, 0ULL, adt_pkt)
                : o1s_build_sensor_enable_pkt(ext->proto.accel_id, O1S_SENSOR_CMD_ENABLE,
                                              20000000ULL, 0ULL, adt_pkt);
            o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
            (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
            ext->accel_enabled = 1U;
            ext->boot_state = O1SENSOR_STATE_ACTIVE;
            o1s_log_hex_kv("[o1sensor] Accelerometer discovered & enabled (async), id=", o1s_rd32(ext->proto.accel_id));
        }
        if (ext->proto.gyro_found && !ext->gyro_enabled) {
            uint32_t n = (ext->proto.proto_ver == 4U)
                ? o1s_build_sensor_enable_pkt_os4(o1s_rd32(ext->proto.gyro_id), O1S_SENSOR_CMD_ENABLE,
                                                  20000000ULL, 0ULL, adt_pkt)
                : o1s_build_sensor_enable_pkt(ext->proto.gyro_id, O1S_SENSOR_CMD_ENABLE,
                                              20000000ULL, 0ULL, adt_pkt);
            o1s_build_ipc_short(ext->ipc_seq_app++, O1S_TAG_APP_ROUTER, 0U, adt_pkt, (uint16_t)n, tx_frame);
            (void)o1s_ipc_send_burst(ext, O1S_AR_TX_MBOX, O1S_AR_SRC_CHN, O1S_AR_DST_CHN, tx_frame);
            ext->gyro_enabled = 1U;
            ext->boot_state = O1SENSOR_STATE_ACTIVE;
            o1s_log_hex_kv("[o1sensor] Gyrometer discovered & enabled (async), id=", o1s_rd32(ext->proto.gyro_id));
        }

        if (!ext->inject_active) {
            if (ext->proto.new_accel_flag) {
                ext->proto.new_accel_flag = 0U;
                if (ext->accel_hid.reporting_state != O1S_REPORTING_NO_EVENTS) {
                    o1s_pack_input_report(O1S_REPORT_ID_ACCEL, O1S_SSTATE_READY,
                                          O1S_SEVENT_DATA_UPDATED,
                                          ext->proto.accel_mg[0], ext->proto.accel_mg[1],
                                          ext->proto.accel_mg[2], rep, sizeof(rep));
                    o1s_submit_hid_report(ext, rep);
                }
            }
            if (ext->proto.new_gyro_flag) {
                ext->proto.new_gyro_flag = 0U;
                if (ext->gyro_hid.reporting_state != O1S_REPORTING_NO_EVENTS) {
                    o1s_pack_input_report(O1S_REPORT_ID_GYRO, O1S_SSTATE_READY,
                                          O1S_SEVENT_DATA_UPDATED,
                                          ext->proto.gyro_mdps[0], ext->proto.gyro_mdps[1],
                                          ext->proto.gyro_mdps[2], rep, sizeof(rep));
                    o1s_submit_hid_report(ext, rep);
                }
            }
        }

        LONGLONG wait_tmo = -200000LL; /* 20 ms */
        (void)KeWaitForSingleObject(&ext->wake_event, 0U, 0, 0, &wait_tmo);
    }

    o1s_log_str("[o1sensor] worker exiting\r\n");
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* =========================================================================
 * Sideband Control Device (\Device\O1Sensor <-> \\.\O1Sensor)
 * ========================================================================= */
static NTSTATUS o1s_cdo_ioctl(PIRP irp) {
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    ULONG code    = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len  = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf     = irp->AssociatedIrp.SystemBuffer;
    O1S_DEV_EXT *ext = g_active_ext;

    if (!ext) {
        irp->IoStatus.Status = STATUS_DEVICE_NOT_READY;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, 0);
        return STATUS_DEVICE_NOT_READY;
    }

    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG info = 0U;

    if (code == IOCTL_O1SENSOR_GET_STATUS) {
        if (!buf || out_len < sizeof(O1SENSOR_STATUS)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            (void)o1s_read_sh_boot_done(ext);
            O1SENSOR_STATUS *s = (O1SENSOR_STATUS *)buf;
            o1s_memzero(s, sizeof(*s));
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
            s->abi_version           = O1SENSOR_ABI_VERSION;
            s->driver_version        = O1SENSOR_DRV_VERSION_U32;
            s->boot_state            = ext->boot_state;
            s->sh_status_raw         = ext->sh_status_raw;
            s->spmi_rail_mask        = ext->spmi_rail_mask;
            s->last_error            = ext->last_error;
            s->ipc_tx_count          = ext->ipc_tx_count;
            s->ipc_rx_count          = ext->ipc_rx_count;
            s->ipc_err_count         = ext->ipc_err_count;
            s->hid_reports_sent      = ext->hid_reports_sent;
            s->accel_found           = ext->proto.accel_found;
            s->gyro_found            = ext->proto.gyro_found;
            o1s_memcpy(s->accel_id, ext->proto.accel_id, 16U);
            o1s_memcpy(s->gyro_id, ext->proto.gyro_id, 16U);
            if (ext->inject_active) {
                s->accel_mg[0] = ext->inject_accel_mg[0];
                s->accel_mg[1] = ext->inject_accel_mg[1];
                s->accel_mg[2] = ext->inject_accel_mg[2];
                s->gyro_mdps[0] = ext->inject_gyro_mdps[0];
                s->gyro_mdps[1] = ext->inject_gyro_mdps[1];
                s->gyro_mdps[2] = ext->inject_gyro_mdps[2];
            } else {
                s->accel_mg[0] = ext->proto.accel_mg[0];
                s->accel_mg[1] = ext->proto.accel_mg[1];
                s->accel_mg[2] = ext->proto.accel_mg[2];
                s->gyro_mdps[0] = ext->proto.gyro_mdps[0];
                s->gyro_mdps[1] = ext->proto.gyro_mdps[1];
                s->gyro_mdps[2] = ext->proto.gyro_mdps[2];
            }
            s->accel_ts_ns           = ext->proto.accel_ts_ns;
            s->gyro_ts_ns            = ext->proto.gyro_ts_ns;
            s->accel_samples         = ext->proto.accel_samples;
            s->gyro_samples          = ext->proto.gyro_samples;
            s->inject_active         = ext->inject_active;
            s->hid_accel_reporting   = ext->accel_hid.reporting_state;
            s->hid_gyro_reporting    = ext->gyro_hid.reporting_state;
            s->hid_accel_interval_ms = ext->accel_hid.report_interval_ms;
            s->hid_gyro_interval_ms  = ext->gyro_hid.report_interval_ms;
            s->raw_rx_total          = ext->raw_rx_total;
            o1s_memcpy(s->raw_rx, ext->raw_rx, sizeof(s->raw_rx));
            KeReleaseSpinLock(&ext->lock, irql);
            st = STATUS_SUCCESS;
            info = (ULONG)sizeof(O1SENSOR_STATUS);
        }
    } else if (code == IOCTL_O1SENSOR_PROBE_REINIT) {
        __atomic_store_n(&ext->probe_reinit_req, 1U, __ATOMIC_SEQ_CST);
        (void)KeSetEvent(&ext->wake_event, 0, 0);
        st = STATUS_SUCCESS;
    } else if (code == IOCTL_O1SENSOR_INJECT) {
        if (!buf || in_len < sizeof(O1SENSOR_INJECT_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            const O1SENSOR_INJECT_REQ *req = (const O1SENSOR_INJECT_REQ *)buf;
            uint8_t rep[O1S_INPUT_REPORT_LEN];
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
            ext->inject_active = 1U;
            if (req->flags & O1SENSOR_INJECT_ACCEL) {
                ext->inject_accel_mg[0] = req->accel_mg[0];
                ext->inject_accel_mg[1] = req->accel_mg[1];
                ext->inject_accel_mg[2] = req->accel_mg[2];
            }
            if (req->flags & O1SENSOR_INJECT_GYRO) {
                ext->inject_gyro_mdps[0] = req->gyro_mdps[0];
                ext->inject_gyro_mdps[1] = req->gyro_mdps[1];
                ext->inject_gyro_mdps[2] = req->gyro_mdps[2];
            }
            KeReleaseSpinLock(&ext->lock, irql);

            if (req->flags & O1SENSOR_INJECT_ACCEL) {
                o1s_pack_input_report(O1S_REPORT_ID_ACCEL, O1S_SSTATE_READY,
                                      O1S_SEVENT_DATA_UPDATED,
                                      req->accel_mg[0], req->accel_mg[1], req->accel_mg[2],
                                      rep, sizeof(rep));
                o1s_submit_hid_report(ext, rep);
            }
            if (req->flags & O1SENSOR_INJECT_GYRO) {
                o1s_pack_input_report(O1S_REPORT_ID_GYRO, O1S_SSTATE_READY,
                                      O1S_SEVENT_DATA_UPDATED,
                                      req->gyro_mdps[0], req->gyro_mdps[1], req->gyro_mdps[2],
                                      rep, sizeof(rep));
                o1s_submit_hid_report(ext, rep);
            }
            st = STATUS_SUCCESS;
        }
    } else if (code == IOCTL_O1SENSOR_CLEAR_INJECT) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
        ext->inject_active = 0U;
        KeReleaseSpinLock(&ext->lock, irql);
        st = STATUS_SUCCESS;
    } else if (code == IOCTL_O1SENSOR_READ_LOG) {
        if (!buf || out_len == 0U) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            uint32_t cap = (out_len > O1SENSOR_LOG_OUT_MAX) ? O1SENSOR_LOG_OUT_MAX : out_len;
            info = o1s_ring_copy_out((char *)buf, cap);
            st = STATUS_SUCCESS;
        }
    } else if (code == IOCTL_O1SENSOR_READ_DDR_LOG) {
        if (!buf || out_len == 0U) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            uint32_t cap = (out_len > O1SENSOR_LOG_OUT_MAX) ? O1SENSOR_LOG_OUT_MAX : out_len;
            info = o1s_format_shub_ddr_snapshot(ext, (char *)buf, cap);
            st = STATUS_SUCCESS;
        }
    } else if (code == IOCTL_O1SENSOR_IPC_TX) {
        if (!buf || in_len < sizeof(O1SENSOR_IPC_TX_REQ) || out_len < sizeof(O1SENSOR_IPC_TX_RSP)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            O1SENSOR_IPC_TX_REQ req;
            o1s_memcpy(&req, buf, sizeof(req));
            O1SENSOR_IPC_TX_RSP rsp;
            o1s_memzero(&rsp, sizeof(rsp));
            uint8_t tx_frame[60];
            uint8_t rx_frame[60];
            o1s_memzero(tx_frame, sizeof(tx_frame));
            uint16_t plen = (req.payload_len <= 52U) ? req.payload_len : 52U;
            uint8_t seq = (req.src_chn == O1S_AR_SRC_CHN) ? ext->ipc_seq_app++ : ext->ipc_seq_boot++;
            if ((req.flags & O1S_IPC_FLAG_SHM) && ext->tx_shm_va) {
                uint32_t shm_len = (req.shm_pad_len >= plen) ? (uint32_t)req.shm_pad_len : (uint32_t)plen;
                if (shm_len > 1024U) shm_len = 1024U;
                /* Write 4B SHM header (0xAB55, shm_len) + payload + pad_byte into TX_SHM (0x45310000) */
                uint32_t total = (shm_len + 4U + 3U) & ~3U;
                o1s_mmio_wr32(ext->tx_shm_va, 0U, (uint32_t)O1S_IPC_SHM_MAGIC | (shm_len << 16));
                for (uint32_t off = 0U; off < shm_len; off += 4U) {
                    uint8_t b4[4];
                    for (uint32_t k = 0U; k < 4U; k++) {
                        uint32_t idx = off + k;
                        b4[k] = (idx < plen) ? req.payload[idx] : req.pad_byte;
                    }
                    o1s_mmio_wr32(ext->tx_shm_va, 4U + off, o1s_rd32(b4));
                }
                tx_frame[0] = seq;
                tx_frame[1] = req.flags;
                o1s_wr16(tx_frame + 2, req.tag);
                tx_frame[4] = req.cmd;
                tx_frame[5] = 0U;
                o1s_wr16(tx_frame + 6, 8U);
                o1s_wr32(tx_frame + 8, 0U);
                o1s_wr32(tx_frame + 12, total);
            } else {
                tx_frame[0] = seq;
                tx_frame[1] = req.flags ? req.flags : O1S_IPC_FLAG_LAST;
                o1s_wr16(tx_frame + 2, req.tag);
                tx_frame[4] = req.cmd;
                tx_frame[5] = 0U;
                o1s_wr16(tx_frame + 6, plen);
                if (plen > 0U) o1s_memcpy(tx_frame + 8, req.payload, plen);
            }
            rsp.tx_rc = o1s_ipc_send_burst(ext, req.mbox, req.src_chn, req.dst_chn, tx_frame);
            for (uint32_t t = 0U; t < 15U && !ext->stopping; t++) {
                for (uint32_t mb = 1U; mb < 16U; mb++) {
                    uint32_t sg = (mb >= 7U && mb <= 10U) ? (mb - 7U) : 0U;
                    while (o1s_ipc_poll_rx(ext, mb, sg, rx_frame)) {
                        uint16_t tag = 0U;
                        o1s_process_ipc_rx_frame(&ext->proto, rx_frame, (uint8_t *)ext->rx_shm_va,
                                                 O1S_SHUB_RX_SHM_SIZE, &tag, NULL);
                        o1s_record_raw_rx(ext, rx_frame, tag);
                        if (rsp.rx_count == 0U) {
                            rsp.rx_mbox = mb;
                            o1s_memcpy(rsp.rx_frame, rx_frame, 60U);
                        }
                        rsp.rx_count++;
                    }
                }
                LONGLONG d = -100000LL; /* 10 ms */
                (void)KeDelayExecutionThread(0, 0, &d);
            }
            if (ext->tx_shm_va) rsp.txshm0_after = o1s_mmio_rd32(ext->tx_shm_va, 0U);
            o1s_memcpy(buf, &rsp, sizeof(rsp));
            info = (ULONG)sizeof(rsp);
            st = STATUS_SUCCESS;
        }
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, 0);
    return st;
}

static NTSTATUS o1s_wrap_create(PDEVICE_OBJECT dev, PIRP irp) {
    if (dev == g_cdo) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, 0);
        return STATUS_SUCCESS;
    }
    return g_hid_orig_create ? g_hid_orig_create(dev, irp) : STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS o1s_wrap_close(PDEVICE_OBJECT dev, PIRP irp) {
    if (dev == g_cdo) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, 0);
        return STATUS_SUCCESS;
    }
    return g_hid_orig_close ? g_hid_orig_close(dev, irp) : STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS o1s_wrap_cleanup(PDEVICE_OBJECT dev, PIRP irp) {
    if (dev == g_cdo) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, 0);
        return STATUS_SUCCESS;
    }
    return g_hid_orig_cleanup ? g_hid_orig_cleanup(dev, irp) : STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS o1s_wrap_ioctl(PDEVICE_OBJECT dev, PIRP irp) {
    if (dev == g_cdo) return o1s_cdo_ioctl(irp);
    return g_hid_orig_ioctl ? g_hid_orig_ioctl(dev, irp) : STATUS_INVALID_DEVICE_REQUEST;
}

/* =========================================================================
 * HID Minidriver Internal IOCTL Dispatch
 * ========================================================================= */
static NTSTATUS o1s_internal_ioctl(PDEVICE_OBJECT dev, PIRP irp) {
    PHID_DEVICE_EXTENSION hid_ext = (PHID_DEVICE_EXTENSION)dev->DeviceExtension;
    O1S_DEV_EXT *ext = (O1S_DEV_EXT *)hid_ext->MiniDeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    ULONG code    = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st   = STATUS_NOT_SUPPORTED;
    ULONG info    = 0U;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (!irp->UserBuffer || out_len < sizeof(HID_DESCRIPTOR)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DESCRIPTOR *hd = (HID_DESCRIPTOR *)irp->UserBuffer;
            hd->bLength         = (UCHAR)sizeof(HID_DESCRIPTOR);
            hd->bDescriptorType = 0x21U;
            hd->bcdHID          = 0x0111U;
            hd->bCountry        = 0x00U;
            hd->bNumDescriptors = 1U;
            hd->bReportType     = 0x22U;
            hd->wReportLength   = (USHORT)sizeof(g_o1s_report_desc);
            info = (ULONG)sizeof(HID_DESCRIPTOR);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (!irp->UserBuffer || out_len < sizeof(g_o1s_report_desc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1s_memcpy(irp->UserBuffer, g_o1s_report_desc, sizeof(g_o1s_report_desc));
            info = (ULONG)sizeof(g_o1s_report_desc);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (!irp->UserBuffer || out_len < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DEVICE_ATTRIBUTES *a = (HID_DEVICE_ATTRIBUTES *)irp->UserBuffer;
            o1s_memzero(a, sizeof(*a));
            a->Size          = (ULONG)sizeof(HID_DEVICE_ATTRIBUTES);
            a->VendorID      = 0x2717U; /* Xiaomi */
            a->ProductID     = 0x0150U; /* O1 SensorHub IMU */
            a->VersionNumber = 0x0100U;
            info = (ULONG)sizeof(HID_DEVICE_ATTRIBUTES);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_STRING: {
        ULONG sid = (ULONG)(uintptr_t)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFU;
        const WCHAR *ws = L"XRING O1 SensorHub IMU";
        if (sid == HID_STRING_ID_IMANUFACTURER) ws = L"Xiaomi / XRING O1";
        else if (sid == HID_STRING_ID_ISERIALNUMBER) ws = L"O81A-BMI3XY-01";
        ULONG chars = 0U;
        while (ws[chars]) chars++;
        ULONG bytes = (chars + 1U) * 2U;
        if (!irp->UserBuffer || out_len < bytes) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1s_memcpy(irp->UserBuffer, ws, bytes);
            info = bytes;
            st = STATUS_SUCCESS;
        }
        break;
    }

    case IOCTL_HID_GET_FEATURE: {
        PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer || pkt->reportBufferLen < O1S_FEATURE_REPORT_LEN) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
            if (pkt->reportId == O1S_REPORT_ID_ACCEL) {
                info = o1s_pack_feature_report(O1S_REPORT_ID_ACCEL, &ext->accel_hid,
                                               pkt->reportBuffer, pkt->reportBufferLen);
                st = STATUS_SUCCESS;
            } else if (pkt->reportId == O1S_REPORT_ID_GYRO) {
                info = o1s_pack_feature_report(O1S_REPORT_ID_GYRO, &ext->gyro_hid,
                                               pkt->reportBuffer, pkt->reportBufferLen);
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_INVALID_PARAMETER;
            }
            KeReleaseSpinLock(&ext->lock, irql);
        }
        break;
    }

    case IOCTL_HID_SET_FEATURE: {
        PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer || pkt->reportBufferLen < O1S_FEATURE_REPORT_LEN) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            uint8_t push_rep[O1S_INPUT_REPORT_LEN];
            int do_push = 0;
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
            if (pkt->reportId == O1S_REPORT_ID_ACCEL) {
                uint8_t prev_rep = ext->accel_hid.reporting_state;
                o1s_apply_feature_report(&ext->accel_hid, pkt->reportBuffer, pkt->reportBufferLen);
                if (prev_rep == O1S_REPORTING_NO_EVENTS &&
                    ext->accel_hid.reporting_state != O1S_REPORTING_NO_EVENTS) {
                    int32_t ax = ext->inject_active ? ext->inject_accel_mg[0] : ext->proto.accel_mg[0];
                    int32_t ay = ext->inject_active ? ext->inject_accel_mg[1] : ext->proto.accel_mg[1];
                    int32_t az = ext->inject_active ? ext->inject_accel_mg[2] : ext->proto.accel_mg[2];
                    o1s_pack_input_report(O1S_REPORT_ID_ACCEL, O1S_SSTATE_READY,
                                          O1S_SEVENT_DATA_UPDATED, ax, ay, az,
                                          push_rep, sizeof(push_rep));
                    do_push = 1;
                }
                info = O1S_FEATURE_REPORT_LEN;
                st = STATUS_SUCCESS;
            } else if (pkt->reportId == O1S_REPORT_ID_GYRO) {
                uint8_t prev_rep = ext->gyro_hid.reporting_state;
                o1s_apply_feature_report(&ext->gyro_hid, pkt->reportBuffer, pkt->reportBufferLen);
                if (prev_rep == O1S_REPORTING_NO_EVENTS &&
                    ext->gyro_hid.reporting_state != O1S_REPORTING_NO_EVENTS) {
                    int32_t gx = ext->inject_active ? ext->inject_gyro_mdps[0] : ext->proto.gyro_mdps[0];
                    int32_t gy = ext->inject_active ? ext->inject_gyro_mdps[1] : ext->proto.gyro_mdps[1];
                    int32_t gz = ext->inject_active ? ext->inject_gyro_mdps[2] : ext->proto.gyro_mdps[2];
                    o1s_pack_input_report(O1S_REPORT_ID_GYRO, O1S_SSTATE_READY,
                                          O1S_SEVENT_DATA_UPDATED, gx, gy, gz,
                                          push_rep, sizeof(push_rep));
                    do_push = 1;
                }
                info = O1S_FEATURE_REPORT_LEN;
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_INVALID_PARAMETER;
            }
            KeReleaseSpinLock(&ext->lock, irql);
            if (do_push) {
                o1s_submit_hid_report(ext, push_rep);
            }
        }
        break;
    }

    case IOCTL_HID_GET_INPUT_REPORT: {
        PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer || pkt->reportBufferLen < O1S_INPUT_REPORT_LEN) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
            if (pkt->reportId == O1S_REPORT_ID_ACCEL) {
                int32_t ax = ext->inject_active ? ext->inject_accel_mg[0] : ext->proto.accel_mg[0];
                int32_t ay = ext->inject_active ? ext->inject_accel_mg[1] : ext->proto.accel_mg[1];
                int32_t az = ext->inject_active ? ext->inject_accel_mg[2] : ext->proto.accel_mg[2];
                info = o1s_pack_input_report(O1S_REPORT_ID_ACCEL, O1S_SSTATE_READY,
                                             O1S_SEVENT_POLL_RESPONSE, ax, ay, az,
                                             pkt->reportBuffer, pkt->reportBufferLen);
                st = STATUS_SUCCESS;
            } else if (pkt->reportId == O1S_REPORT_ID_GYRO) {
                int32_t gx = ext->inject_active ? ext->inject_gyro_mdps[0] : ext->proto.gyro_mdps[0];
                int32_t gy = ext->inject_active ? ext->inject_gyro_mdps[1] : ext->proto.gyro_mdps[1];
                int32_t gz = ext->inject_active ? ext->inject_gyro_mdps[2] : ext->proto.gyro_mdps[2];
                info = o1s_pack_input_report(O1S_REPORT_ID_GYRO, O1S_SSTATE_READY,
                                             O1S_SEVENT_POLL_RESPONSE, gx, gy, gz,
                                             pkt->reportBuffer, pkt->reportBufferLen);
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_INVALID_PARAMETER;
            }
            KeReleaseSpinLock(&ext->lock, irql);
        }
        break;
    }

    case IOCTL_HID_READ_REPORT: {
        if (!irp->UserBuffer || out_len < O1S_INPUT_REPORT_LEN) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        uint8_t queued[O1S_INPUT_REPORT_LEN];
        int has_queued = 0;

        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
        if (ext->q_count > 0U) {
            o1s_memcpy(queued, ext->report_q[ext->q_head], O1S_INPUT_REPORT_LEN);
            ext->q_head = (ext->q_head + 1U) % O1S_REPORT_Q_CAP;
            ext->q_count--;
            ext->hid_reports_sent++;
            has_queued = 1;
        } else if (!ext->stopping) {
            uint32_t slot = O1S_PENDING_IRP_CAP;
            for (uint32_t i = 0U; i < O1S_PENDING_IRP_CAP; i++) {
                if (!ext->pending_read_irps[i]) { slot = i; break; }
            }
            if (slot < O1S_PENDING_IRP_CAP) {
                IoMarkIrpPending(irp);
                __atomic_store_n(&irp->CancelRoutine, o1s_read_cancel_routine, __ATOMIC_SEQ_CST);
                if (irp->Cancel) {
                    PDRIVER_CANCEL prev = (PDRIVER_CANCEL)__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_SEQ_CST);
                    KeReleaseSpinLock(&ext->lock, irql);
                    if (prev) {
                        irp->IoStatus.Status = STATUS_CANCELLED;
                        irp->IoStatus.Information = 0;
                        IofCompleteRequest(irp, 0);
                    }
                    return STATUS_CANCELLED;
                }
                ext->pending_read_irps[slot] = irp;
                KeReleaseSpinLock(&ext->lock, irql);
                return STATUS_PENDING;
            }
            st = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            st = STATUS_DELETE_PENDING;
        }
        KeReleaseSpinLock(&ext->lock, irql);

        if (has_queued) {
            o1s_memcpy(irp->UserBuffer, queued, O1S_INPUT_REPORT_LEN);
            info = O1S_INPUT_REPORT_LEN;
            st = STATUS_SUCCESS;
        }
        break;
    }

    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, 0);
    return st;
}

/* =========================================================================
 * PnP Start / Stop / Remove & DriverEntry
 * ========================================================================= */
static void o1s_stop_hardware(O1S_DEV_EXT *ext) {
    ext->stopping = 1U;
    (void)KeSetEvent(&ext->wake_event, 0, 0);
    (void)KeSetEvent(&ext->stop_event, 0, 0);

    if (ext->worker_thread_obj) {
        (void)KeWaitForSingleObject(ext->worker_thread_obj, 0U, 0, 0, NULL);
        ObfDereferenceObject(ext->worker_thread_obj);
        ext->worker_thread_obj = NULL;
    }

    /* Cancel all pending HID read IRPs */
    PIRP pends[O1S_PENDING_IRP_CAP];
    uint32_t npends = 0U;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->lock);
    for (uint32_t i = 0U; i < O1S_PENDING_IRP_CAP; i++) {
        PIRP cand = ext->pending_read_irps[i];
        if (!cand) continue;
        PDRIVER_CANCEL prev = (PDRIVER_CANCEL)__atomic_exchange_n(
            &cand->CancelRoutine, NULL, __ATOMIC_SEQ_CST);
        if (prev) {
            pends[npends++] = cand;
            ext->pending_read_irps[i] = NULL;
        }
    }
    KeReleaseSpinLock(&ext->lock, irql);
    for (uint32_t i = 0U; i < npends; i++) {
        pends[i]->IoStatus.Status = STATUS_CANCELLED;
        pends[i]->IoStatus.Information = 0;
        IofCompleteRequest(pends[i], 0);
    }

    if (ext->ipc_va)       { MmUnmapIoSpace((PVOID)ext->ipc_va, O1S_IPC_SIZE); ext->ipc_va = NULL; }
    if (ext->sh_status_va) { MmUnmapIoSpace((PVOID)ext->sh_status_va, 0x1000U); ext->sh_status_va = NULL; }
    if (ext->spmi_va)      { MmUnmapIoSpace((PVOID)ext->spmi_va, O1S_SPMI_SIZE); ext->spmi_va = NULL; }
    if (ext->dts_va)       { MmUnmapIoSpace((PVOID)ext->dts_va, O1S_SHUB_DTS_SIZE); ext->dts_va = NULL; }
    if (ext->tx_shm_va)    { MmUnmapIoSpace((PVOID)ext->tx_shm_va, O1S_SHUB_TX_SHM_SIZE); ext->tx_shm_va = NULL; }
    if (ext->rx_shm_va)    { MmUnmapIoSpace((PVOID)ext->rx_shm_va, O1S_SHUB_RX_SHM_SIZE); ext->rx_shm_va = NULL; }
    if (ext->spmi_sync_handle) {
        (void)ZwClose(ext->spmi_sync_handle);
        ext->spmi_sync_handle = NULL;
        ext->spmi_sync_event = NULL;
    }
}

static NTSTATUS o1s_start_hardware(O1S_DEV_EXT *ext) {
    ext->stopping = 0U;
    ext->boot_state = O1SENSOR_STATE_INIT;
    /* Default stationary upright gravity vector (0, 0, -1000 mG) until live/inject updates */
    ext->proto.accel_mg[0] = 0;
    ext->proto.accel_mg[1] = 0;
    ext->proto.accel_mg[2] = -1000;

    ext->ipc_va       = (volatile uint8_t *)MmMapIoSpaceEx(O1S_IPC_BASE_PA, O1S_IPC_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    ext->sh_status_va = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SH_STATUS_PAGE_PA, 0x1000U, PAGE_READWRITE | PAGE_NOCACHE);
    ext->spmi_va      = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SPMI_BASE_PA, O1S_SPMI_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    ext->dts_va       = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SHUB_DTS_PA, O1S_SHUB_DTS_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
    ext->tx_shm_va    = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SHUB_TX_SHM_PA, O1S_SHUB_TX_SHM_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);
    ext->rx_shm_va    = (volatile uint8_t *)MmMapIoSpaceEx(O1S_SHUB_RX_SHM_PA, O1S_SHUB_RX_SHM_SIZE, PAGE_READWRITE | PAGE_WRITECOMBINE);

    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->spmi_sync_event = IoCreateSynchronizationEvent(&ev_name, &ext->spmi_sync_handle);

    HANDLE th = NULL;
    NTSTATUS st = PsCreateSystemThread(&th, 0x1FFFFFU, NULL, NULL, NULL, o1s_worker_thread, ext);
    if (NT_SUCCESS(st) && th) {
        (void)ObReferenceObjectByHandle(th, 0x1FFFFFU, NULL, 0, &ext->worker_thread_obj, NULL);
        (void)ZwClose(th);
    } else {
        ext->boot_state = O1SENSOR_STATE_STANDBY_DIAG;
        ext->last_error = 0x301U;
    }
    return STATUS_SUCCESS;
}

static inline void o1s_skip_stack(PIRP irp) {
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS o1s_pass_through(PDEVICE_OBJECT dev, PIRP irp) {
    PHID_DEVICE_EXTENSION hid_ext = (PHID_DEVICE_EXTENSION)dev->DeviceExtension;
    o1s_skip_stack(irp);
    return IofCallDriver(hid_ext->NextDeviceObject, irp);
}

static NTSTATUS o1s_sync_completion(PDEVICE_OBJECT dev, PIRP irp, PVOID ctx) {
    (void)dev;
    (void)irp;
    (void)KeSetEvent((PKEVENT)ctx, 0, 0);
    return (NTSTATUS)0xC0000016L; /* STATUS_MORE_PROCESSING_REQUIRED */
}

static NTSTATUS o1s_forward_sync(PDEVICE_OBJECT lower, PIRP irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, 0U, 0);
    PIO_STACK_LOCATION cur = irp->Tail.Overlay.CurrentStackLocation;
    PIO_STACK_LOCATION nxt = cur - 1;
    o1s_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0U;
    nxt->CompletionRoutine = (PVOID)o1s_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(&ev, 0U, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static NTSTATUS o1s_pnp_dispatch(PDEVICE_OBJECT dev, PIRP irp) {
    PHID_DEVICE_EXTENSION hid_ext = (PHID_DEVICE_EXTENSION)dev->DeviceExtension;
    O1S_DEV_EXT *ext = (O1S_DEV_EXT *)hid_ext->MiniDeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    UCHAR mn = sp->MinorFunction;

    if (mn == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1s_forward_sync(hid_ext->NextDeviceObject, irp);
        if (NT_SUCCESS(st)) {
            (void)o1s_start_hardware(ext);
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, 0);
        return st;
    }
    if (mn == IRP_MN_STOP_DEVICE || mn == IRP_MN_REMOVE_DEVICE || mn == IRP_MN_SURPRISE_REMOVAL) {
        o1s_stop_hardware(ext);
        if (mn == IRP_MN_REMOVE_DEVICE) {
            if (g_active_ext == ext) g_active_ext = NULL;
            if (g_cdo) {
                UNICODE_STRING sym;
                RtlInitUnicodeString(&sym, O1SENSOR_SYMLINK_NAME_W);
                (void)IoDeleteSymbolicLink(&sym);
                IoDeleteDevice(g_cdo);
                g_cdo = NULL;
            }
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1s_pass_through(dev, irp);
    }
    if (mn == IRP_MN_QUERY_STOP_DEVICE || mn == IRP_MN_QUERY_REMOVE_DEVICE ||
        mn == IRP_MN_CANCEL_STOP_DEVICE || mn == IRP_MN_CANCEL_REMOVE_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1s_pass_through(dev, irp);
    }

    return o1s_pass_through(dev, irp);
}

static NTSTATUS o1s_power_dispatch(PDEVICE_OBJECT dev, PIRP irp) {
    PHID_DEVICE_EXTENSION hid_ext = (PHID_DEVICE_EXTENSION)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    o1s_skip_stack(irp);
    return PoCallDriver(hid_ext->NextDeviceObject, irp);
}

static NTSTATUS o1s_add_device(PDRIVER_OBJECT drv, PDEVICE_OBJECT fdo) {
    PHID_DEVICE_EXTENSION hid_ext = (PHID_DEVICE_EXTENSION)fdo->DeviceExtension;
    O1S_DEV_EXT *ext = (O1S_DEV_EXT *)hid_ext->MiniDeviceExtension;
    o1s_memzero(ext, sizeof(*ext));
    KeInitializeSpinLock(&ext->lock);
    KeInitializeEvent(&ext->stop_event, 0U, 0);
    KeInitializeEvent(&ext->wake_event, 1U, 0);
    ext->fdo = fdo;
    o1s_hid_state_init_accel(&ext->accel_hid);
    o1s_hid_state_init_gyro(&ext->gyro_hid);
    g_active_ext = ext;
    if (!g_cdo && drv) {
        UNICODE_STRING dev_name, sym_name;
        RtlInitUnicodeString(&dev_name, O1SENSOR_CDO_NAME_W);
        RtlInitUnicodeString(&sym_name, O1SENSOR_SYMLINK_NAME_W);
        if (NT_SUCCESS(IoCreateDevice(drv, 0U, &dev_name, FILE_DEVICE_UNKNOWN, 0U, 0, &g_cdo))) {
            g_cdo->Flags |= DO_BUFFERED_IO;
            g_cdo->Flags &= ~DO_DEVICE_INITIALIZING;
            (void)IoCreateSymbolicLink(&sym_name, &dev_name);
        }
    }
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void o1s_minidriver_unload(PDRIVER_OBJECT drv) {
    (void)drv;
    if (g_cdo) {
        UNICODE_STRING sym;
        RtlInitUnicodeString(&sym, O1SENSOR_SYMLINK_NAME_W);
        (void)IoDeleteSymbolicLink(&sym);
        IoDeleteDevice(g_cdo);
        g_cdo = NULL;
    }
}

static const void * volatile g_o1s_reloc_anchor = (const void *)g_o1s_report_desc;

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    if (!g_o1s_reloc_anchor) return STATUS_UNSUCCESSFUL;
    for (uint32_t i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = o1s_pass_through;
    }
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = o1s_internal_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = o1s_pnp_dispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = o1s_power_dispatch;
    /* MUST set DriverUnload BEFORE HidRegisterMinidriver: HIDCLASS!HidpDriverUnload
     * unconditionally calls ext->MinidriverUnload (blr x15) without a NULL check! */
    DriverObject->DriverUnload                                  = o1s_minidriver_unload;

    /* Set AddDevice in DriverExtension (+0x08) */
    PDRIVER_ADD_DEVICE *add_dev_slot = (PDRIVER_ADD_DEVICE *)((uint8_t *)DriverObject->DriverExtension + 8U);
    *add_dev_slot = o1s_add_device;

    HID_MINIDRIVER_REGISTRATION reg;
    o1s_memzero(&reg, sizeof(reg));
    reg.Revision            = 1U;
    reg.DriverObject        = DriverObject;
    reg.RegistryPath        = RegistryPath;
    reg.DeviceExtensionSize = (ULONG)sizeof(O1S_DEV_EXT);
    reg.DevicesArePolled    = 0;

    NTSTATUS st = HidRegisterMinidriver(&reg);
    if (!NT_SUCCESS(st)) return st;

    /* Wrap HIDCLASS dispatch routines so sideband CDO \\.\O1Sensor works cleanly */
    g_hid_orig_create  = DriverObject->MajorFunction[IRP_MJ_CREATE];
    g_hid_orig_close   = DriverObject->MajorFunction[IRP_MJ_CLOSE];
    g_hid_orig_cleanup = DriverObject->MajorFunction[IRP_MJ_CLEANUP];
    g_hid_orig_ioctl   = DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL];

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = o1s_wrap_create;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = o1s_wrap_close;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = o1s_wrap_cleanup;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = o1s_wrap_ioctl;

    UNICODE_STRING dev_name, sym_name;
    RtlInitUnicodeString(&dev_name, O1SENSOR_CDO_NAME_W);
    RtlInitUnicodeString(&sym_name, O1SENSOR_SYMLINK_NAME_W);
    if (NT_SUCCESS(IoCreateDevice(DriverObject, 0U, &dev_name, FILE_DEVICE_UNKNOWN, 0U, 0, &g_cdo))) {
        g_cdo->Flags |= DO_BUFFERED_IO;
        g_cdo->Flags &= ~DO_DEVICE_INITIALIZING;
        (void)IoCreateSymbolicLink(&sym_name, &dev_name);
    }

    o1s_log_str("[o1sensor] DriverEntry OK (v" O1SENSOR_DRV_VERSION_STR ")\r\n");
    return STATUS_SUCCESS;
}

#endif /* !O1SENSOR_HOST_TEST */
