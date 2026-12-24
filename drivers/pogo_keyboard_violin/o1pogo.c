/*
 * o1pogo.sys - Xiaomi Pad 7S Pro (violin / O81A, XRING O1) Nanosic WN8030
 *              I2C10 Magnetic POGO Keyboard & Precision Touchpad HID Minidriver
 *
 * Hardware verified against live FDT & stock nanosic_driver.ko / xr_regulator.ko / pinctrl-xr.ko:
 *   - ACPI: Device (POG0) _HID = "XRNG8030"
 *   - I2C10: DW APB I2C @ 0xEC10A000, PERI_CRG @ 0xEC001000 bit 10 (0x400), slave 0x4C, 400 kHz
 *   - Power:
 *       1) vdd  = hldo3 (3.30V) via NS SPMI Ch1 (0xE0001000 SID=15: VSEL 0x0A2B=0x18, EN 0x0A28=0x01)
 *       2) dvdd = mldo5 (1.80V) via CPU0-pinned FF-A Direct Request to xsp1 (0x8001):
 *                 0xC3001C03(0x19, 1800) + 0xC3001C00(0x19) [NEVER touch via NS SPMI: reg >= 0x2000!]
 *   - GPIOs:
 *       I2C10_SCL = GPIO136 / I2C10_SDA = GPIO137 (PERI_IOM +0x24/+0x28 func 1)
 *       i2c_ls_en = GPIO88  (GPIO_PERI_0 0xEC128000 bit 7, DR0)
 *       irq_pin   = GPIO50  (GPIO_LPIS_1 0xE000C080 bit 18, rising-edge latch; pinctrl +0x834 is SECURE, do NOT touch)
 *       sleep_pin = GPIO51  (GPIO_LPIS_1 0xE000C080 bit 19, DR1 bit 3)
 *       reset_pin = GPIO56  (GPIO_LPIS_1 0xE000C080 bit 24, DR1 bit 8)
 *       status_pin= GPIO57  (GPIO_LPIS_1 0xE000C080 bit 25, input)
 *   - Wire protocol:
 *       Write 66B cmd -> 67B I2C write [0x4C, cmd[0..65]]
 *       Read  68B pkt -> Write [0x4C] + ReSTART Read 68B
 *       RX header: (buf[0] & 0x7F) == 0x57, buf[2] in {0x39, 0x4A, 0x5B, 0x6C}
 *       Sub-packets: 0x05 Keyboard (9B), 0x06 Consumer (5B->3B), 0x19 Touchpad (27B->29B PTP),
 *                    0x02 Mouse (8B), 0x22/0x23/0x24/0x26 Vendor status/FW/attach.
 */

#include <stddef.h>
#include <stdint.h>

/* ---------- Report IDs & Sizes ---------- */

#define POGO_RID_MOUSE      0x02u
#define POGO_RID_KEYBOARD   0x05u
#define POGO_RID_CONSUMER   0x06u
#define POGO_RID_TOUCHPAD   0x19u
#define POGO_RID_FEAT_MAX   0x1Au
#define POGO_RID_FEAT_MODE  0x1Bu
#define POGO_RID_FEAT_CERT  0x1Cu
#define POGO_RID_FEAT_SEL   0x1Du

#define POGO_LEN_MOUSE      8u
#define POGO_LEN_KEYBOARD   9u
#define POGO_LEN_CONSUMER   3u
#define POGO_LEN_TOUCHPAD   29u /* 27B wire + 2B ScanTime */
#define POGO_MAX_IN_BYTES   32u

#define POGO_TP_MAX_X       3683u
#define POGO_TP_MAX_Y       2175u

static void o1_memzero(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void o1_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

/* ---------- Composite 4-TLC HID Report Descriptor ---------- */
/* TLC 1: Keyboard (ID 0x05, 9B in / 2B out)
 * TLC 2: Consumer Control (ID 0x06, 3B in)
 * TLC 3: Windows 11 Precision Touchpad (ID 0x19, 29B in + Feature IDs 0x1A, 0x1C)
 * TLC 4: Touchpad Configuration (Feature IDs 0x1B Input Mode, 0x1D Selective Reporting)
 * TLC 5: Relative Mouse (ID 0x02, 8B in)
 */
#define POGO_TP_FINGER_DESC \
    0x05, 0x0D,                   /*   Usage Page (Digitizers) */ \
    0x09, 0x22,                   /*   Usage (Finger) */ \
    0xA1, 0x02,                   /*   Collection (Logical) */ \
    0x09, 0x42,                   /*     Usage (Tip Switch) */ \
    0x15, 0x00,                   /*     Logical Min (0) */ \
    0x25, 0x01,                   /*     Logical Max (1) */ \
    0x75, 0x01,                   /*     Report Size (1) */ \
    0x95, 0x01,                   /*     Report Count (1) */ \
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */ \
    0x09, 0x32,                   /*     Usage (In Range) */ \
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */ \
    0x09, 0x47,                   /*     Usage (Confidence) */ \
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */ \
    0x95, 0x05,                   /*     Report Count (5) */ \
    0x81, 0x03,                   /*     Input (Const,Var,Abs) */ \
    0x75, 0x08,                   /*     Report Size (8) */ \
    0x09, 0x51,                   /*     Usage (Contact Identifier) */ \
    0x95, 0x01,                   /*     Report Count (1) */ \
    0x26, 0xFF, 0x00,             /*     Logical Max (255) */ \
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */ \
    0x15, 0x00,                   /*     Logical Min (0) */ \
    0x26, 0xFF, 0xFF,             /*     Logical Max (65535) */ \
    0x75, 0x10,                   /*     Report Size (16) */ \
    0x09, 0x30,                   /*     Usage (Tip Pressure) */ \
    0x95, 0x01,                   /*     Report Count (1) */ \
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */ \
    0x05, 0x01,                   /*     Usage Page (Generic Desktop) */ \
    0x15, 0x00,                   /*     Logical Min (0) */ \
    0x26, 0x63, 0x0E,             /*     Logical Max (3683) */ \
    0x75, 0x10,                   /*     Report Size (16) */ \
    0x55, 0x0E,                   /*     Unit Exponent (-2: 0.01 cm = 0.1 mm) */ \
    0x65, 0x11,                   /*     Unit (SI Lin: cm) */ \
    0x09, 0x30,                   /*     Usage (X) */ \
    0x35, 0x00,                   /*     Physical Min (0) */ \
    0x46, 0x4C, 0x04,             /*     Physical Max (1100 = 110.0 mm) */ \
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */ \
    0x09, 0x31,                   /*     Usage (Y) */ \
    0x26, 0x7F, 0x08,             /*     Logical Max (2175) */ \
    0x46, 0xF4, 0x01,             /*     Physical Max (500 = 50.0 mm) */ \
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */ \
    0x55, 0x00,                   /*     Unit Exponent (0) */ \
    0x65, 0x00,                   /*     Unit (None) */ \
    0x35, 0x00,                   /*     Physical Min (0) */ \
    0x45, 0x00,                   /*     Physical Max (0: revert to Logical) */ \
    0xC0,                         /*   End Collection */

static const uint8_t g_o1pogo_report_desc[] = {
    /* --- TLC 1: Keyboard (ID 0x05) --- */
    0x05, 0x01,                   /* Usage Page (Generic Desktop) */
    0x09, 0x06,                   /* Usage (Keyboard) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, POGO_RID_KEYBOARD,      /*   Report ID (5) */
    0x05, 0x07,                   /*   Usage Page (Keyboard/Keypad) */
    0x19, 0xE0,                   /*   Usage Min (Left Control) */
    0x29, 0xE7,                   /*   Usage Max (Right GUI) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x25, 0x01,                   /*   Logical Max (1) */
    0x75, 0x01,                   /*   Report Size (1) */
    0x95, 0x08,                   /*   Report Count (8) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) — Modifiers */
    0x95, 0x01,                   /*   Report Count (1) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x81, 0x03,                   /*   Input (Const,Var,Abs) — Reserved */
    0x95, 0x05,                   /*   Report Count (5) */
    0x75, 0x01,                   /*   Report Size (1) */
    0x05, 0x08,                   /*   Usage Page (LEDs) */
    0x19, 0x01,                   /*   Usage Min (Num Lock) */
    0x29, 0x05,                   /*   Usage Max (Kana) */
    0x91, 0x02,                   /*   Output (Data,Var,Abs) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x75, 0x03,                   /*   Report Size (3) */
    0x91, 0x01,                   /*   Output (Const) */
    0x95, 0x06,                   /*   Report Count (6) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x26, 0xA4, 0x00,             /*   Logical Max (164) */
    0x05, 0x07,                   /*   Usage Page (Keyboard/Keypad) */
    0x19, 0x00,                   /*   Usage Min (0) */
    0x2A, 0xA4, 0x00,             /*   Usage Max (164) */
    0x81, 0x00,                   /*   Input (Data,Array) — 6 keys */
    0xC0,                         /* End Collection */

    /* --- TLC 2: Consumer Control (ID 0x06) --- */
    0x05, 0x0C,                   /* Usage Page (Consumer) */
    0x09, 0x01,                   /* Usage (Consumer Control) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, POGO_RID_CONSUMER,      /*   Report ID (6) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x26, 0x80, 0x03,             /*   Logical Max (0x0380) */
    0x19, 0x00,                   /*   Usage Min (0) */
    0x2A, 0x80, 0x03,             /*   Usage Max (0x0380) */
    0x75, 0x10,                   /*   Report Size (16) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x81, 0x00,                   /*   Input (Data,Array) */
    0xC0,                         /* End Collection */

    /* --- TLC 3: Windows 11 Precision Touchpad (ID 0x19) --- */
    0x05, 0x0D,                   /* Usage Page (Digitizers) */
    0x09, 0x05,                   /* Usage (Touch Pad) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, POGO_RID_TOUCHPAD,      /*   Report ID (0x19) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x25, 0x01,                   /*   Logical Max (1) */
    0x75, 0x01,                   /*   Report Size (1) */
    0x95, 0x01,                   /*   Report Count (1) — Clickpad requires Button 1 only */
    0x05, 0x09,                   /*   Usage Page (Button) */
    0x09, 0x01,                   /*   Usage (Button 1 / Clickpad) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */
    0x95, 0x07,                   /*   Report Count (7) */
    0x81, 0x03,                   /*   Input (Const,Var,Abs) */
    POGO_TP_FINGER_DESC
    POGO_TP_FINGER_DESC
    POGO_TP_FINGER_DESC
    0x05, 0x0D,                   /*   Usage Page (Digitizers) */
    0x09, 0x54,                   /*   Usage (Contact Count) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x25, 0x08,                   /*   Logical Max (8) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */
    0x09, 0x56,                   /*   Usage (Scan Time) */
    0x55, 0x0C,                   /*   Unit Exponent (-4: 100 us) */
    0x66, 0x01, 0x10,             /*   Unit (SI Time: Seconds) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x27, 0xFF, 0xFF, 0x00, 0x00, /*   Logical Max (65535) */
    0x75, 0x10,                   /*   Report Size (16) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */
    0x55, 0x00,                   /*   Unit Exponent (0) */
    0x65, 0x00,                   /*   Unit (None) */
    /* Feature ID 0x1A: Contact Count Maximum (4b) + Pad Type (4b) */
    0x85, POGO_RID_FEAT_MAX,      /*   Report ID (0x1A) */
    0x09, 0x55,                   /*   Usage (Contact Count Maximum) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x25, 0x0F,                   /*   Logical Max (15) */
    0x75, 0x04,                   /*   Report Size (4) */
    0x95, 0x01,                   /*   Report Count (1) */
    0xB1, 0x02,                   /*   Feature (Data,Var,Abs) */
    0x09, 0x59,                   /*   Usage (Pad Type: 0=Clickpad) */
    0xB1, 0x02,                   /*   Feature (Data,Var,Abs) */
    /* Feature ID 0x1C: Microsoft PTP Certification Blob (256B) */
    0x85, POGO_RID_FEAT_CERT,     /*   Report ID (0x1C) */
    0x06, 0x00, 0xFF,             /*   Usage Page (Vendor 0xFF00) */
    0x09, 0xC5,                   /*   Usage (0xC5) */
    0x15, 0x00,                   /*   Logical Min (0) */
    0x26, 0xFF, 0x00,             /*   Logical Max (255) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x96, 0x00, 0x01,             /*   Report Count (256) */
    0xB1, 0x02,                   /*   Feature (Data,Var,Abs) */
    0xC0,                         /* End Collection */

    /* --- TLC 4: Touchpad Configuration (Feature IDs 0x1B, 0x1D) --- */
    0x05, 0x0D,                   /* Usage Page (Digitizers) */
    0x09, 0x0E,                   /* Usage (Configuration) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, POGO_RID_FEAT_MODE,     /*   Report ID (0x1B) */
    0x09, 0x22,                   /*   Usage (Finger) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x09, 0x52,                   /*     Usage (Input Mode) */
    0x15, 0x00,                   /*     Logical Min (0) */
    0x25, 0x0A,                   /*     Logical Max (10) */
    0x75, 0x08,                   /*     Report Size (8) */
    0x95, 0x01,                   /*     Report Count (1) */
    0xB1, 0x02,                   /*     Feature (Data,Var,Abs) */
    0xC0,                         /*   End Collection */
    0x85, POGO_RID_FEAT_SEL,      /*   Report ID (0x1D) */
    0x09, 0x22,                   /*   Usage (Finger) */
    0xA1, 0x02,                   /*   Collection (Logical) */
    0x09, 0x57,                   /*     Usage (Surface Switch) */
    0x09, 0x58,                   /*     Usage (Button Switch) */
    0x15, 0x00,                   /*     Logical Min (0) */
    0x25, 0x01,                   /*     Logical Max (1) */
    0x75, 0x01,                   /*     Report Size (1) */
    0x95, 0x02,                   /*     Report Count (2) */
    0xB1, 0x02,                   /*     Feature (Data,Var,Abs) */
    0x95, 0x06,                   /*     Report Count (6) */
    0xB1, 0x03,                   /*     Feature (Const,Var,Abs) */
    0xC0,                         /*   End Collection */
    0xC0,                         /* End Collection */

    /* --- TLC 5: Relative Mouse (ID 0x02) --- */
    0x05, 0x01,                   /* Usage Page (Generic Desktop) */
    0x09, 0x02,                   /* Usage (Mouse) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, POGO_RID_MOUSE,         /*   Report ID (2) */
    0x09, 0x01,                   /*   Usage (Pointer) */
    0xA1, 0x00,                   /*   Collection (Physical) */
    0x05, 0x09,                   /*     Usage Page (Button) */
    0x19, 0x01,                   /*     Usage Min (1) */
    0x29, 0x05,                   /*     Usage Max (5) */
    0x15, 0x00,                   /*     Logical Min (0) */
    0x25, 0x01,                   /*     Logical Max (1) */
    0x95, 0x05,                   /*     Report Count (5) */
    0x75, 0x01,                   /*     Report Size (1) */
    0x81, 0x02,                   /*     Input (Data,Var,Abs) */
    0x95, 0x01,                   /*     Report Count (1) */
    0x75, 0x03,                   /*     Report Size (3) */
    0x81, 0x01,                   /*     Input (Const) */
    0x05, 0x01,                   /*     Usage Page (Generic Desktop) */
    0x09, 0x30,                   /*     Usage (X) */
    0x09, 0x31,                   /*     Usage (Y) */
    0x09, 0x38,                   /*     Usage (Wheel) */
    0x16, 0x00, 0x80,             /*     Logical Min (-32768) */
    0x26, 0xFF, 0x7F,             /*     Logical Max (32767) */
    0x75, 0x10,                   /*     Report Size (16) */
    0x95, 0x03,                   /*     Report Count (3) */
    0x81, 0x06,                   /*     Input (Data,Var,Rel) */
    0xC0,                         /*   End Collection */
    0xC0,                         /* End Collection */
};

/* ---------- Pure Nanosic WN8030 68-Byte Packet Parser (Host-Testable) ---------- */

typedef struct _POGO_REPORT {
    uint8_t len;
    uint8_t data[POGO_MAX_IN_BYTES];
} POGO_REPORT;

typedef struct _POGO_PARSE_OUT {
    POGO_REPORT reports[10];
    uint32_t    report_count;
    int         got_fw_ver;
    char        fw_ver[24];
    int         got_attach;
    uint8_t     attach_byte;
    int         detached_event;
    int         got_tp_raw;
    uint8_t     tp_raw[27];
} POGO_PARSE_OUT;

static void pogo_push_rep(POGO_PARSE_OUT *out, const uint8_t *data, uint8_t len)
{
    if (out->report_count >= 10u || len == 0u || len > POGO_MAX_IN_BYTES) return;
    POGO_REPORT *r = &out->reports[out->report_count++];
    r->len = len;
    o1_memzero(r->data, sizeof(r->data));
    o1_memcpy(r->data, data, len);
}

static void pogo_build_cmd_checksum(uint8_t cmd[66], uint32_t csum_pos)
{
    uint32_t sum = 0u;
    for (uint32_t i = 2u; i < csum_pos && i < 65u; ++i) sum += cmd[i];
    if (csum_pos < 66u) cmd[csum_pos] = (uint8_t)(sum & 0xFFu);
}

/*
 * Parse a 68-byte Nanosic I2C RX frame (matches stock nanosic_driver.ko Nanosic_i2c_parse):
 *   Header: (buf[0] & 0x7F) == 0x57, buf[2] in {0x39, 0x4A, 0x5B, 0x6C}.
 *   Concatenated sub-packets start at buf[3] (65 bytes max).
 *   Returns 1 if valid header, 0 if idle/invalid.
 */
static int pogo_parse_rx68(const uint8_t buf[68], uint16_t scan_time_100us,
                           int *prev_connected, POGO_PARSE_OUT *out)
{
    o1_memzero(out, sizeof(*out));
    if ((buf[0] & 0x7Fu) != 0x57u) return 0;
    if (buf[2] != 0x39u && buf[2] != 0x4Au && buf[2] != 0x5Bu && buf[2] != 0x6Cu) return 0;

    const uint8_t *p = buf + 3u;
    uint32_t rem = 65u;
    while (rem > 0u && p[0] != 0u) {
        uint8_t rid = p[0];
        if (rid == POGO_RID_MOUSE) {
            if (rem < 8u) break;
            pogo_push_rep(out, p, POGO_LEN_MOUSE);
            p += 8u; rem -= 8u;
        } else if (rid == POGO_RID_KEYBOARD) {
            if (rem < 9u) break;
            pogo_push_rep(out, p, POGO_LEN_KEYBOARD);
            p += 9u; rem -= 9u;
        } else if (rid == POGO_RID_CONSUMER) {
            if (rem < 5u) break;
            uint8_t rep[3] = { POGO_RID_CONSUMER, p[1], p[2] };
            pogo_push_rep(out, rep, POGO_LEN_CONSUMER);
            p += 5u; rem -= 5u;
        } else if (rid == POGO_RID_TOUCHPAD) {
            if (rem < 27u) break;
            if (!out->got_tp_raw) {
                o1_memcpy(out->tp_raw, p, 27u);
                out->got_tp_raw = 1;
            }
            uint8_t rep[POGO_LEN_TOUCHPAD];
            o1_memcpy(rep, p, 27u);
            /* Ensure In Range (bit 1) & Confidence (bit 2) are set whenever Tip Switch (bit 0) is active */
            for (unsigned f = 0; f < 3u; ++f) {
                uint8_t *fl = &rep[2u + f * 8u];
                if (*fl & 0x01u) *fl |= 0x06u;
            }
            rep[27] = (uint8_t)(scan_time_100us & 0xFFu);
            rep[28] = (uint8_t)((scan_time_100us >> 8) & 0xFFu);
            pogo_push_rep(out, rep, POGO_LEN_TOUCHPAD);
            p += 27u; rem -= 27u;
        } else if (rid == 0x22u || rid == 0x23u || rid == 0x24u || rid == 0x26u) {
            uint32_t sz = (rid == 0x22u) ? 16u : ((rid == 0x23u) ? 32u : rem);
            if (sz > rem) sz = rem;
            if (sz >= 10u) {
                const uint8_t *v = p + 2u;
                if (v[0] == 0x18u && v[1] == 0x80u && v[2] == 0x01u) {
                    /* WN8030 FW version string at v[5..24] */
                    out->got_fw_ver = 1;
                    uint32_t maxlen = (sz > 7u) ? (sz - 7u) : 0u;
                    if (maxlen > 20u) maxlen = 20u;
                    uint32_t oi = 0u;
                    for (uint32_t k = 0; k < maxlen; ++k) {
                        uint8_t ch = v[5u + k];
                        if (ch == 0u) break;
                        if (ch >= 0x20u && ch < 0x7Fu) out->fw_ver[oi++] = (char)ch;
                    }
                    out->fw_ver[oi] = '\0';
                } else if (v[0] == 0x38u && v[1] == 0x80u && v[2] == 0xA2u) {
                    /* Keyboard attach/power status at v[7]: bit0=connected */
                    out->got_attach = 1;
                    out->attach_byte = v[7];
                    int now_conn = (v[7] & 0x01u) ? 1 : 0;
                    if (prev_connected && *prev_connected && !now_conn) {
                        /* Detach transition -> release all keys/buttons/touches */
                        out->detached_event = 1;
                        uint8_t zkb[POGO_LEN_KEYBOARD]; o1_memzero(zkb, sizeof(zkb)); zkb[0] = POGO_RID_KEYBOARD;
                        uint8_t zcs[POGO_LEN_CONSUMER]; o1_memzero(zcs, sizeof(zcs)); zcs[0] = POGO_RID_CONSUMER;
                        uint8_t zms[POGO_LEN_MOUSE];    o1_memzero(zms, sizeof(zms)); zms[0] = POGO_RID_MOUSE;
                        uint8_t ztp[POGO_LEN_TOUCHPAD]; o1_memzero(ztp, sizeof(ztp)); ztp[0] = POGO_RID_TOUCHPAD;
                        ztp[27] = (uint8_t)(scan_time_100us & 0xFFu);
                        ztp[28] = (uint8_t)((scan_time_100us >> 8) & 0xFFu);
                        pogo_push_rep(out, zkb, POGO_LEN_KEYBOARD);
                        pogo_push_rep(out, zcs, POGO_LEN_CONSUMER);
                        pogo_push_rep(out, zms, POGO_LEN_MOUSE);
                        pogo_push_rep(out, ztp, POGO_LEN_TOUCHPAD);
                    }
                    if (prev_connected) *prev_connected = now_conn;
                }
            }
            if (rid == 0x24u || rid == 0x26u) break;
            p += sz; rem -= sz;
        } else {
            break;
        }
    }
    return 1;
}

/* ---------- Nanosic WN8030 RAM-Boot Firmware Protocol Helpers (Host-Testable) ---------- */

#define POGO_FW_BOOT_REG     0x5Cu
#define POGO_FW_BOOT_ID      0xC8u
#define POGO_FW_FILE_OFF     0x7FC0u
#define POGO_FW_HDR_LEN      64u
#define POGO_FW_CHUNK_MAX    503u

static uint32_t pogo_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t pogo_fw_checksum32(const uint8_t *data, uint32_t len)
{
    if (!data || len < 4u) return 0u;
    uint32_t words = len >> 2;
    uint32_t sum = 0u;
    for (uint32_t i = 0; i < words; ++i) sum += pogo_le32(data + i * 4u);
    return sum;
}

/* Matches nanosic_driver.ko Nanosic_firmware_write_header (0xe3a8) byte-for-byte. */
static int pogo_fw_build_header_pkt(const uint8_t *hdr64, uint32_t rem_len,
                                    uint8_t pkt[65], uint32_t *out_ram_size, uint32_t *out_ram_sum)
{
    if (!hdr64 || !pkt || rem_len < POGO_FW_HDR_LEN) return -1;
    uint32_t ram_size = pogo_le32(hdr64 + 48u);
    if (ram_size < 4u || ram_size > rem_len - POGO_FW_HDR_LEN) return -2;

    o1_memzero(pkt, 65u);
    pkt[0] = 0x06u;
    o1_memcpy(&pkt[1], hdr64, 7u);
    pkt[8]  = 0x40u; pkt[9]  = 0x81u;                             /* 0x8140 LE */
    pkt[10] = 0x45u; pkt[11] = 0x23u; pkt[12] = 0x00u; pkt[13] = 0x00u; /* 0x2345 LE */
    pkt[14] = 0x40u; pkt[15] = 0x00u; pkt[16] = 0x00u; pkt[17] = 0x00u; /* 0x0040 LE */
    o1_memcpy(&pkt[18], hdr64 + 48u, 4u);                         /* RamCodeSize */
    o1_memcpy(&pkt[22], hdr64 + 21u, 4u);                         /* RamCodeDest */
    o1_memcpy(&pkt[26], hdr64 + 25u, 2u);                         /* VID */
    o1_memcpy(&pkt[28], hdr64 + 27u, 2u);                         /* PID */
    o1_memcpy(&pkt[30], hdr64 + 29u, 2u);                         /* Version */

    uint32_t ram_sum = pogo_fw_checksum32(hdr64 + POGO_FW_HDR_LEN, ram_size);
    pkt[53] = (uint8_t)(ram_sum & 0xFFu);
    pkt[54] = (uint8_t)((ram_sum >> 8) & 0xFFu);
    pkt[55] = (uint8_t)((ram_sum >> 16) & 0xFFu);
    pkt[56] = (uint8_t)((ram_sum >> 24) & 0xFFu);

    uint8_t hsum = 0u;
    for (uint32_t i = 1u; i < 64u; ++i) hsum = (uint8_t)(hsum + pkt[i]);
    pkt[64] = hsum;

    if (out_ram_size) *out_ram_size = ram_size;
    if (out_ram_sum)  *out_ram_sum  = ram_sum;
    return 0;
}

/* Matches nanosic_driver.ko Nanosic_firmware_write_bin (0xf0f0) byte-for-byte. */
static uint32_t pogo_fw_build_bin_chunk(const uint8_t *bin, uint32_t bin_len,
                                        uint32_t offset, uint8_t pkt[512])
{
    if (!bin || !pkt || offset >= bin_len) return 0u;
    uint32_t chunk = bin_len - offset;
    if (chunk > POGO_FW_CHUNK_MAX) chunk = POGO_FW_CHUNK_MAX;
    o1_memzero(pkt, 512u);
    pkt[0] = 0x07u;
    pkt[1] = (uint8_t)((offset >> 24) & 0xFFu);
    pkt[2] = (uint8_t)((offset >> 16) & 0xFFu);
    pkt[3] = (uint8_t)((offset >> 8)  & 0xFFu);
    pkt[4] = (uint8_t)(offset & 0xFFu);
    pkt[5] = (uint8_t)((chunk >> 24) & 0xFFu);
    pkt[6] = (uint8_t)((chunk >> 16) & 0xFFu);
    pkt[7] = (uint8_t)((chunk >> 8)  & 0xFFu);
    pkt[8] = (uint8_t)(chunk & 0xFFu);
    o1_memcpy(&pkt[9], bin + offset, chunk);
    return chunk;
}

#ifndef O1POGO_HOST_TEST

/* ---------- Minimal ARM64 WDM & HIDClass ABI (verified on Build 26100/26300) ---------- */

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN;
typedef uint8_t  UCHAR;
typedef uint8_t  KIRQL;
typedef uint16_t USHORT;
typedef uint16_t WCHAR;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef int64_t  LONGLONG;
typedef uint64_t ULONGLONG;
typedef uint64_t ULONG_PTR;
typedef void    *PVOID;
typedef void    *HANDLE;

#define STATUS_SUCCESS                ((NTSTATUS)0x00000000)
#define STATUS_PENDING                ((NTSTATUS)0x00000103)
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000D)
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_NOT_SUPPORTED          ((NTSTATUS)0xC00000BB)
#define STATUS_CANCELLED              ((NTSTATUS)0xC0000120)
#define NT_SUCCESS(s)                 ((NTSTATUS)(s) >= 0)

#define IRP_MJ_INTERNAL_DEVICE_CONTROL 0x0F
#define IRP_MJ_POWER                   0x16
#define IRP_MJ_SYSTEM_CONTROL          0x17
#define IRP_MJ_PNP                     0x1B
#define IRP_MJ_MAXIMUM_FUNCTION        0x1B

#define IRP_MN_START_DEVICE            0x00
#define IRP_MN_QUERY_REMOVE_DEVICE     0x01
#define IRP_MN_REMOVE_DEVICE           0x02
#define IRP_MN_CANCEL_REMOVE_DEVICE    0x03
#define IRP_MN_STOP_DEVICE             0x04
#define IRP_MN_QUERY_STOP_DEVICE       0x05
#define IRP_MN_CANCEL_STOP_DEVICE      0x06
#define IRP_MN_SURPRISE_REMOVAL        0x17

#define DO_DEVICE_INITIALIZING         0x00000080u
#define POOL_FLAG_NON_PAGED            0x0000000000000040ULL
#define IO_NO_INCREMENT                0
#define IO_KEYBOARD_INCREMENT          6

#define IOCTL_HID_GET_DEVICE_DESCRIPTOR     0x000B0003u
#define IOCTL_HID_GET_REPORT_DESCRIPTOR     0x000B0007u
#define IOCTL_HID_READ_REPORT               0x000B000Bu
#define IOCTL_HID_WRITE_REPORT              0x000B000Fu
#define IOCTL_HID_GET_STRING                0x000B0013u
#define IOCTL_HID_ACTIVATE_DEVICE           0x000B001Fu
#define IOCTL_HID_DEACTIVATE_DEVICE         0x000B0023u
#define IOCTL_HID_GET_DEVICE_ATTRIBUTES     0x000B0027u
#define IOCTL_HID_SET_FEATURE               0x000B0191u
#define IOCTL_HID_GET_FEATURE               0x000B0192u
#define IOCTL_HID_SET_OUTPUT_REPORT         0x000B0195u

#define HID_STRING_ID_IMANUFACTURER  0x0Eu
#define HID_STRING_ID_IPRODUCT       0x0Fu
#define HID_STRING_ID_ISERIALNUMBER  0x10u

typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY;
typedef struct _UNICODE_STRING { USHORT Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length; HANDLE RootDirectory; PUNICODE_STRING ObjectName;
    ULONG Attributes; PVOID SecurityDescriptor; PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;
typedef struct _IO_STATUS_BLOCK { union { NTSTATUS Status; PVOID Pointer; }; ULONG_PTR Information; } IO_STATUS_BLOCK;
typedef struct _DISPATCHER_HEADER { UCHAR Type, Signalling, Size, Reserved; LONG SignalState; LIST_ENTRY WaitListHead; } DISPATCHER_HEADER;
typedef struct _KEVENT { DISPATCHER_HEADER Header; } KEVENT;
typedef struct _GROUP_AFFINITY { ULONG_PTR Mask; USHORT Group; USHORT Reserved[3]; } GROUP_AFFINITY;

struct _DEVICE_OBJECT; struct _DRIVER_OBJECT; struct _IRP;
typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *, struct _DEVICE_OBJECT *);
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
typedef void (*PDRIVER_CANCEL)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *, struct _IRP *, PVOID);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject; PDRIVER_ADD_DEVICE AddDevice;
    ULONG Count; UNICODE_STRING ServiceKeyName;
} DRIVER_EXTENSION;

typedef struct _DRIVER_OBJECT {
    int16_t Type, Size; struct _DEVICE_OBJECT *DeviceObject; ULONG Flags;
    PVOID DriverStart; ULONG DriverSize; PVOID DriverSection;
    DRIVER_EXTENSION *DriverExtension; UNICODE_STRING DriverName;
    PUNICODE_STRING HardwareDatabase; PVOID FastIoDispatch; PVOID DriverInit;
    PVOID DriverStartIo; PDRIVER_UNLOAD DriverUnload;
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
} DRIVER_OBJECT;

typedef struct _DEVICE_OBJECT {
    int16_t Type; uint16_t Size; LONG ReferenceCount;
    DRIVER_OBJECT *DriverObject; struct _DEVICE_OBJECT *NextDevice, *AttachedDevice;
    struct _IRP *CurrentIrp; PVOID Timer; ULONG Flags, Characteristics;
    PVOID Vpb, DeviceExtension; ULONG DeviceType; char StackSize; UCHAR _pad[256];
} DEVICE_OBJECT;

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction, MinorFunction, Flags, Control;
    ULONG _pad0;
    union {
        struct { ULONG OutputBufferLength; ULONG _p1; ULONG InputBufferLength; ULONG _p2; ULONG IoControlCode; ULONG _p3; PVOID Type3InputBuffer; } DeviceIoControl;
        struct { PVOID Arg1, Arg2, Arg3, Arg4; } Others;
    } Parameters;
    DEVICE_OBJECT *DeviceObject; PVOID FileObject;
    PIO_COMPLETION_ROUTINE CompletionRoutine; PVOID Context;
} IO_STACK_LOCATION;

typedef struct _IRP {
    int16_t Type; uint16_t Size; ULONG _pad0; PVOID MdlAddress; ULONG Flags; ULONG _pad1;
    union { struct _IRP *MasterIrp; PVOID SystemBuffer; } AssociatedIrp;
    LIST_ENTRY ThreadListEntry; IO_STATUS_BLOCK IoStatus;
    char RequestorMode; BOOLEAN PendingReturned; char StackCount, CurrentLocation;
    BOOLEAN Cancel; KIRQL CancelIrql; char ApcEnvironment; UCHAR AllocationFlags;
    IO_STATUS_BLOCK *UserIosb; PVOID UserEvent; ULONGLONG Overlay[2];
    PDRIVER_CANCEL CancelRoutine; PVOID UserBuffer;
    union {
        struct { PVOID DriverContext[4]; PVOID Thread; char *AuxiliaryBuffer; LIST_ENTRY ListEntry; IO_STACK_LOCATION *CurrentStackLocation; PVOID OriginalFileObject; } Overlay;
    } Tail;
} IRP;

typedef struct _HID_MINIDRIVER_REGISTRATION {
    ULONG Revision; DRIVER_OBJECT *DriverObject; PUNICODE_STRING RegistryPath;
    ULONG DeviceExtensionSize; BOOLEAN DevicesArePolled; UCHAR Reserved[3];
} HID_MINIDRIVER_REGISTRATION;

typedef struct _HID_DEVICE_EXTENSION {
    DEVICE_OBJECT *PhysicalDeviceObject, *NextDeviceObject; PVOID MiniDeviceExtension;
} HID_DEVICE_EXTENSION;

#pragma pack(push, 1)
typedef struct _HID_DESCRIPTOR_ENTRY { UCHAR bReportType; USHORT wReportLength; } HID_DESCRIPTOR_ENTRY;
typedef struct _HID_DESCRIPTOR {
    UCHAR bLength, bDescriptorType; USHORT bcdHID; UCHAR bCountry, bNumDescriptors;
    HID_DESCRIPTOR_ENTRY DescriptorList[1];
} HID_DESCRIPTOR;
#pragma pack(pop)

typedef struct _HID_DEVICE_ATTRIBUTES { ULONG Size; USHORT VendorID, ProductID, VersionNumber; USHORT Reserved[11]; } HID_DEVICE_ATTRIBUTES;
typedef struct _HID_XFER_PACKET { UCHAR *reportBuffer; ULONG reportBufferLen; UCHAR reportId; } HID_XFER_PACKET;

__declspec(dllimport) NTSTATUS HidRegisterMinidriver(HID_MINIDRIVER_REGISTRATION *Reg);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING Dst, const WCHAR *Src);
__declspec(dllimport) PVOID    MmMapIoSpace(LONGLONG PhysAddr, size_t NumBytes, ULONG CacheType);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddr, size_t NumBytes);
__declspec(dllimport) void     KeInitializeSpinLock(ULONG_PTR *Lock);
__declspec(dllimport) KIRQL    KeAcquireSpinLockRaiseToDpc(ULONG_PTR *Lock);
__declspec(dllimport) void     KeReleaseSpinLock(ULONG_PTR *Lock, KIRQL OldIrql);
__declspec(dllimport) void     KeInitializeEvent(KEVENT *Ev, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG     KeSetEvent(KEVENT *Ev, LONG Inc, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Obj, ULONG Reason, char Mode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char Mode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) LONGLONG KeQueryPerformanceCounter(LONGLONG *Freq);
__declspec(dllimport) void     KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *Prev);
__declspec(dllimport) void     KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *Prev);
__declspec(dllimport) KEVENT  *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) void     IoReleaseCancelSpinLock(KIRQL Irql);
__declspec(dllimport) NTSTATUS IofCallDriver(DEVICE_OBJECT *Dev, IRP *Irp);
__declspec(dllimport) void     IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) void     PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) NTSTATUS PoCallDriver(DEVICE_OBJECT *Dev, IRP *Irp);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG Access, PVOID ObjAttr, HANDLE Proc, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartCtx);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG Access, PVOID ObjType, char Mode, PVOID *Obj, PVOID HandleInfo);
__declspec(dllimport) void     ObDereferenceObject(PVOID Obj);
__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, size_t NumberOfBytes, ULONG Tag);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG Access, OBJECT_ATTRIBUTES *ObjAttr, IO_STATUS_BLOCK *Iosb, LONGLONG *AllocSize, ULONG FileAttr, ULONG Share, ULONG Disp, ULONG Opts, PVOID EaBuf, ULONG EaLen);
__declspec(dllimport) NTSTATUS ZwQueryInformationFile(HANDLE FileHandle, IO_STATUS_BLOCK *Iosb, PVOID FileInfo, ULONG Length, ULONG FileInfoClass);
__declspec(dllimport) NTSTATUS ZwReadFile(HANDLE FileHandle, HANDLE Event, PVOID Apc, PVOID ApcCtx, IO_STATUS_BLOCK *Iosb, PVOID Buf, ULONG Len, LONGLONG *ByteOff, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID Apc, PVOID ApcCtx, IO_STATUS_BLOCK *Iosb, PVOID Buf, ULONG Len, LONGLONG *ByteOff, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);

/* ---------- Hardware MMIO Constants (violin / O81A) ---------- */

#define O1_SPMI_PHYS          0xE0001000ULL
#define O1_LPIS_GPIO_PAGE     0xE000C000ULL
#define O1_LPIS_GPIO1_OFF     0x080u /* GPIO_032..063: irq=50(b18), sleep=51(b19), reset=56(b24), status=57(b25) */
#define O1_LPIS_IOC_PHYS      0xE000D000ULL /* NS-safe < 0x800 ONLY: GPIO51=0x0E0, GPIO56=0x0F0, GPIO57=0x0F4 */
#define O1_LPIS_IOM_PHYS      0xE1506000ULL /* NS-safe < 0x800 ONLY: GPIO51=0x0E0, GPIO56=0x0F0, GPIO57=0x0F4 */
#define O1_PERI_CRG_PHYS      0xEC001000ULL
#define O1_I2C10_PHYS         0xEC10A000ULL
#define O1_PERI_GPIO_PAGE     0xEC128000ULL /* GPIO_081..112: i2c_ls_en=88(b7); +0x80=GPIO_113..144: SCL136(b23), SDA137(b24) */
#define O1_PERI_IOM_PHYS      0xEC130000ULL
#define O1_PERIL_IOC_PHYS     0xEC138000ULL
#define O1_PERIR_IOC_PHYS     0xEC139000ULL

#define DW_GPIO_DDR           0x04u
#define DW_GPIO_DR0           0x08u
#define DW_GPIO_DR1           0x0Cu
#define DW_GPIO_INTEN         0x30u
#define DW_GPIO_INTMASK       0x34u
#define DW_GPIO_INTTYPE_LEVEL 0x38u
#define DW_GPIO_INT_POLARITY  0x3Cu
#define DW_GPIO_RAW_INTSTATUS 0x44u
#define DW_GPIO_PORTA_EOI     0x4Cu
#define DW_GPIO_EXT           0x50u

#define POGO_IRQ_BIT          18u /* GPIO_050 on LPIS_GPIO1 */
#define POGO_SLEEP_BIT        19u /* GPIO_051 on LPIS_GPIO1 */
#define POGO_RESET_BIT        24u /* GPIO_056 on LPIS_GPIO1 */
#define POGO_STATUS_BIT       25u /* GPIO_057 on LPIS_GPIO1 */
#define POGO_LS_EN_BIT        7u  /* GPIO_088 on PERI_GPIO0 */

/* DW APB I2C registers */
#define IC_CON                0x00u
#define IC_TAR                0x04u
#define IC_DATA_CMD           0x10u
#define IC_FS_SCL_HCNT        0x1Cu
#define IC_FS_SCL_LCNT        0x20u
#define IC_INTR_MASK          0x30u
#define IC_RAW_INTR_STAT      0x34u
#define IC_CLR_INTR           0x40u
#define IC_CLR_TX_ABRT        0x54u
#define IC_ENABLE             0x6Cu
#define IC_STATUS             0x70u
#define IC_TXFLR              0x74u
#define IC_RXFLR              0x78u
#define IC_TX_ABRT_SOURCE     0x80u
#define IC_ENABLE_STATUS      0x9Cu
#define IC_COMP_PARAM_1       0xF4u

#define POGO_I2C_ADDR         0x4Cu

/* SPMI Ch1 & PMIC hldo3 (3.30V, Non-Secure) */
#define SPMI_CH1_DATA         0x1A0u
#define SPMI_CH1_ENTRY        0x1B0u
#define SPMI_SID              15u
#define SPMI_EXT_WRITEL       0x30u
#define SPMI_EXT_READL        0x38u
#define SPMI_END              (1u << 29)
#define SPMI_ERR              (1u << 30)
#define PMIC_HLDO3_EN         0x0A28u
#define PMIC_HLDO3_VSEL_CFG   0x0A2Au
#define PMIC_HLDO3_VSEL       0x0A2Bu
#define PMIC_HLDO3_3V30       0x18u /* (3300 - 2700) / 25 */

/* FF-A xsp1 Secure PMIC & LPIS pinctrl */
#define FFA_SUCCESS_32        0x84000061ULL
#define FFA_INTERRUPT_32      0x84000062ULL
#define FFA_VERSION_32        0x84000063ULL
#define FFA_ID_GET_32         0x84000069ULL
#define FFA_RUN_32            0x8400006DULL
#define FFA_DIRECT_REQ_64     0xC400006FULL
#define FFA_DIRECT_RESP_64    0xC4000070ULL
#define FFA_XSP1_ID           0x8001u
#define FFA_FID_REG_ENABLE    0xC3001C00ULL
#define FFA_FID_REG_IS_EN     0xC3001C02ULL
#define FFA_FID_REG_SET_VOLT  0xC3001C03ULL
#define FFA_FID_IOC_CFG_GET   0xC3001D00ULL
#define FFA_FID_IOC_CFG_SET   0xC3001D01ULL
#define FFA_FID_IOC_FUNC_GET  0xC3001D02ULL
#define FFA_FID_IOC_FUNC_SET  0xC3001D03ULL
#define PMIC_REG_ID_MLDO5     0x19ULL
#define PMIC_REG_ID_HLDO3     0x1FULL

#define POGO_REPORT_Q_SIZE    32u
#define POGO_PENDING_IRP_MAX  8u

typedef struct _O1_POGO_EXT {
    ULONG_PTR Lock;
    DEVICE_OBJECT *Fdo;
    DEVICE_OBJECT *LowerDevice;
    volatile LONG StopFlag;
    PVOID WorkerThreadObj;

    HANDLE SpmiFfaEventHandle;
    KEVENT *SpmiFfaEvent;

    volatile uint32_t *SpmiRegs;
    PVOID LpisGpioBase;
    volatile uint32_t *LpisGpio1;
    volatile uint32_t *LpisIoc;
    volatile uint32_t *LpisIom;
    volatile uint32_t *PeriCrg;
    volatile uint32_t *I2cRegs;
    volatile uint32_t *PeriGpio0;
    volatile uint32_t *PeriIom;
    volatile uint32_t *PerilIoc;
    volatile uint32_t *PerirIoc;

    uint16_t FfaHostId;
    uint32_t I2cFifoDepth;
    uint32_t I2cReadMode; /* 0=ReSTART(0x4C+RD68), 1=STOP(0x4C+STOP then RD68), 2=Plain RD68 */
    uint32_t LastAbrtSrc;
    uint32_t LastI2cSt;
    uint32_t LastI2cRaw;
    uint32_t LastI2cFlr;
    LONGLONG QpcFreq;
    LONGLONG QpcStart;

    IRP *PendingIrps[POGO_PENDING_IRP_MAX];
    uint32_t PendingCount;
    POGO_REPORT Ring[POGO_REPORT_Q_SIZE];
    uint32_t RingHead;
    uint32_t RingTail;
    uint32_t RingCount;

    uint8_t InputMode;
    uint8_t SelRepFlags;
    int     Connected;

    volatile uint32_t HidDescCnt;
    volatile uint32_t HidRdescCnt;
    volatile uint32_t HidFeatCnt;
    volatile uint32_t HidReadIrpCnt;
    volatile uint32_t HidDeliverCnt;
    volatile uint32_t HidQueueCnt;

    char     LogBuf[4096];
    uint32_t LogLen;
    uint32_t LogTotalBytes;
    uint32_t LogTruncDone;
} O1_POGO_EXT;

/* ---------- Write-through Diagnostic Logger -> C:\Windows\O1Drivers\o1pogo.log ---------- */

static void pogo_log_str(O1_POGO_EXT *ext, const char *s)
{
    if (!ext || !s) return;
    while (*s && ext->LogLen + 1u < sizeof(ext->LogBuf)) ext->LogBuf[ext->LogLen++] = *s++;
}

static void pogo_log_hex(O1_POGO_EXT *ext, uint64_t v, unsigned digits)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) tmp[digits - 1u - i] = hx[(v >> (i * 4u)) & 0xFu];
    tmp[digits] = '\0';
    pogo_log_str(ext, "0x");
    pogo_log_str(ext, tmp);
}

static void pogo_log_dec(O1_POGO_EXT *ext, int64_t v)
{
    char tmp[24];
    int p = 0;
    uint64_t u;
    if (v < 0) { pogo_log_str(ext, "-"); u = (uint64_t)(-v); } else { u = (uint64_t)v; }
    if (u == 0u) tmp[p++] = '0';
    while (u > 0u && p < 22) { tmp[p++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (p > 0 && ext->LogLen + 1u < sizeof(ext->LogBuf)) ext->LogBuf[ext->LogLen++] = tmp[--p];
}

static void pogo_log_flush(O1_POGO_EXT *ext)
{
    if (!ext || ext->LogLen == 0u) return;
    if (ext->LogTotalBytes >= 32768u) { ext->LogLen = 0u; return; }
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1pogo.log");
    OBJECT_ATTRIBUTES oa;
    o1_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240u;
    IO_STATUS_BLOCK iosb;
    o1_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    ULONG access = ext->LogTruncDone ? 0x00100004u : 0x40100000u;
    ULONG disp   = ext->LogTruncDone ? 3u : 5u;
    if (NT_SUCCESS(ZwCreateFile(&hf, access, &oa, &iosb, NULL, 0x80u, 1u, disp, 0x22u, NULL, 0u))) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, ext->LogBuf, ext->LogLen, NULL, NULL);
        ZwClose(hf);
        ext->LogTruncDone = 1u;
        ext->LogTotalBytes += ext->LogLen;
    }
    ext->LogLen = 0u;
}

static void pogo_sleep_ms(uint32_t ms)
{
    LONGLONG iv = -((LONGLONG)ms * 10000LL);
    (void)KeDelayExecutionThread(0, 0, &iv);
}

static uint64_t pogo_now_ms(O1_POGO_EXT *ext)
{
    LONGLONG now = KeQueryPerformanceCounter(NULL);
    if (ext->QpcFreq <= 0) return 0;
    return (uint64_t)(((now - ext->QpcStart) * 1000LL) / ext->QpcFreq);
}

static uint16_t pogo_scan_time_100us(O1_POGO_EXT *ext)
{
    LONGLONG now = KeQueryPerformanceCounter(NULL);
    if (ext->QpcFreq <= 0) return 0;
    return (uint16_t)((((now - ext->QpcStart) * 10000LL) / ext->QpcFreq) & 0xFFFFu);
}

/* ---------- Shared SPMI/FF-A Sync + CPU0-Pinned FF-A Direct Request ---------- */

static void pogo_lock_spmi_ffa(O1_POGO_EXT *ext)
{
    if (!ext->SpmiFfaEvent) return;
    LONGLONG to = -50000000LL;
    (void)KeWaitForSingleObject(ext->SpmiFfaEvent, 0, 0, 0, &to);
}

static void pogo_unlock_spmi_ffa(O1_POGO_EXT *ext)
{
    if (ext->SpmiFfaEvent) (void)KeSetEvent(ext->SpmiFfaEvent, 0, 0);
}

static void pogo_smc_cpu0(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t out[8])
{
    GROUP_AFFINITY ga, prev;
    o1_memzero(&ga, sizeof(ga));
    o1_memzero(&prev, sizeof(prev));
    ga.Mask = 1ULL;
    KeSetSystemGroupAffinityThread(&ga, &prev);
    register uint64_t x0 __asm__("x0") = a0, x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2, x3 __asm__("x3") = a3;
    register uint64_t x4 __asm__("x4") = a4, x5 __asm__("x5") = a5;
    register uint64_t x6 __asm__("x6") = a6, x7 __asm__("x7") = a7;
    __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7) :: "memory");
    KeRevertToUserGroupAffinityThread(&prev);
    out[0]=x0; out[1]=x1; out[2]=x2; out[3]=x3; out[4]=x4; out[5]=x5; out[6]=x6; out[7]=x7;
}

static int pogo_ffa_init(O1_POGO_EXT *ext)
{
    uint64_t out[8];
    pogo_smc_cpu0(FFA_VERSION_32, 0x00010001ULL, 0, 0, 0, 0, 0, 0, out);
    if ((int32_t)(uint32_t)out[0] < 0) return -1;
    pogo_smc_cpu0(FFA_ID_GET_32, 0, 0, 0, 0, 0, 0, 0, out);
    if ((uint32_t)out[0] != (uint32_t)FFA_SUCCESS_32) return -2;
    ext->FfaHostId = (uint16_t)(out[2] & 0xFFFFu);
    return 0;
}

static int pogo_ffa_req(O1_POGO_EXT *ext, uint64_t fid, uint64_t d0, uint64_t d1,
                        uint64_t d2, uint64_t d3, uint64_t *r0, uint64_t *r1)
{
    uint64_t out[8];
    uint64_t route = ((uint64_t)ext->FfaHostId << 16) | (uint64_t)FFA_XSP1_ID;
    pogo_smc_cpu0(FFA_DIRECT_REQ_64, route, 0, fid, d0, d1, d2, d3, out);
    for (unsigned i = 0; i < 16u && (uint32_t)out[0] == (uint32_t)FFA_INTERRUPT_32; ++i)
        pogo_smc_cpu0(FFA_RUN_32, (uint64_t)FFA_XSP1_ID << 16, 0, 0, 0, 0, 0, 0, out);
    if (out[0] != FFA_DIRECT_RESP_64) return -1;
    if (r0) *r0 = out[4];
    if (r1) *r1 = out[5];
    return 0;
}

static int pogo_spmi_xfer(O1_POGO_EXT *ext, uint16_t reg, uint8_t *val, int is_write)
{
    if (!ext->SpmiRegs || !val) return -1;
    volatile uint32_t *ch_data  = ext->SpmiRegs + (SPMI_CH1_DATA / 4u);
    volatile uint32_t *ch_entry = ext->SpmiRegs + (SPMI_CH1_ENTRY / 4u);
    /* XRING O1 SPMI CH1 command format (verified in o1touch.c & o1wifi.c):
     *   bit 31     = 1 (trigger/valid)
     *   bits 27:24 = SID (15)
     *   bits 23:8  = 16-bit PMIC register address
     *   bits 7:0   = opcode (0x30 = EXT_WRITEL, 0x38 = EXT_READL) */
    uint32_t cmd = 0x80000000u |
                   ((uint32_t)SPMI_SID << 24) |
                   ((uint32_t)reg << 8) |
                   (is_write ? SPMI_EXT_WRITEL : SPMI_EXT_READL);
    if (is_write) {
        __asm__ volatile("dsb st" ::: "memory");
        *ch_data = (uint32_t)(*val);
    }
    __asm__ volatile("dsb st" ::: "memory");
    *ch_entry = cmd;
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned t = 0; t < 2000u; ++t) {
        uint32_t st = *ch_entry;
        __asm__ volatile("dsb ld" ::: "memory");
        if (st & SPMI_ERR) return -2;
        if (st & SPMI_END) {
            if (!is_write) { *val = (uint8_t)(*ch_data & 0xFFu); __asm__ volatile("dsb ld" ::: "memory"); }
            return 0;
        }
        KeStallExecutionProcessor(5);
    }
    return -3;
}

/* ---------- DW GPIO Hiword-Masked Helpers ---------- */

static void dw_gpio_set_out(volatile uint32_t *bank, uint32_t bit, int high)
{
    uint32_t off = (bit < 16u) ? DW_GPIO_DR0 : DW_GPIO_DR1;
    uint32_t b   = (bit < 16u) ? bit : (bit - 16u);
    __asm__ volatile("dsb st" ::: "memory");
    bank[off / 4u] = (1u << (b + 16u)) | ((high ? 1u : 0u) << b);
    bank[DW_GPIO_DDR / 4u] |= (1u << bit);
    __asm__ volatile("dsb sy" ::: "memory");
}

static void dw_gpio_set_in(volatile uint32_t *bank, uint32_t bit)
{
    bank[DW_GPIO_DDR / 4u] &= ~(1u << bit);
    __asm__ volatile("dsb sy" ::: "memory");
}

static int pogo_irq_pending(O1_POGO_EXT *ext)
{
    uint32_t mask = (1u << POGO_IRQ_BIT);
    uint32_t raw = ext->LpisGpio1[DW_GPIO_RAW_INTSTATUS / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    if (raw & mask) {
        ext->LpisGpio1[DW_GPIO_PORTA_EOI / 4u] = mask;
        __asm__ volatile("dsb sy" ::: "memory");
        return 1;
    }
    uint32_t lv = ext->LpisGpio1[DW_GPIO_EXT / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    return (lv & mask) ? 2 : 0;
}

/* ---------- DW APB I2C10 FIFO-Streamed Master (400 kHz, Slave 0x4C) ---------- */

static uint32_t i2c_rd(O1_POGO_EXT *ext, uint32_t off)
{
    uint32_t v = ext->I2cRegs[off / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static void i2c_wr(O1_POGO_EXT *ext, uint32_t off, uint32_t v)
{
    __asm__ volatile("dsb st" ::: "memory");
    ext->I2cRegs[off / 4u] = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int i2c_set_enable(O1_POGO_EXT *ext, uint32_t en)
{
    i2c_wr(ext, IC_ENABLE, en);
    for (unsigned t = 0; t < 200u; ++t) {
        if ((i2c_rd(ext, IC_ENABLE_STATUS) & 1u) == (en & 1u)) return 0;
        KeStallExecutionProcessor(10);
    }
    return -1;
}

static int pogo_i2c10_init(O1_POGO_EXT *ext)
{
    /* Ungate PERI_CRG I2C10 (bit 10 = 0x400) */
    ext->PeriCrg[0x010u / 4u] = 0x400u; /* CLKGT1_W1S */
    ext->PeriCrg[0x020u / 4u] = 0x400u; /* CLKGT2_W1S */
    ext->PeriCrg[0x110u / 4u] = 0x400u; /* RST1_W1S */
    ext->PeriCrg[0x120u / 4u] = 0x400u; /* RST2_W1S */
    __asm__ volatile("dsb sy" ::: "memory");
    KeStallExecutionProcessor(100);

    /* Mux GPIO136/137 -> func 1 (I2C10), GPIO88 -> func 0 (GPIO) (all NS-safe < 0x800) */
    ext->PeriIom[0x24u / 4u] = (ext->PeriIom[0x24u / 4u] & ~7u) | 1u;
    ext->PeriIom[0x28u / 4u] = (ext->PeriIom[0x28u / 4u] & ~7u) | 1u;
    ext->PeriIom[0x84u / 4u] = (ext->PeriIom[0x84u / 4u] & ~7u) | 0u;
    /* Clear UEFI bias-pull-down on GPIO136/137 (PERIL_IOC +0x24/+0x28) & GPIO88 (PERIR_IOC +0x18), set DS=2 */
    if (ext->PerilIoc) {
        ext->PerilIoc[0x24u / 4u] = (ext->PerilIoc[0x24u / 4u] & ~0xFCu) | (2u << 4);
        ext->PerilIoc[0x28u / 4u] = (ext->PerilIoc[0x28u / 4u] & ~0xFCu) | (2u << 4);
    }
    if (ext->PerirIoc) {
        ext->PerirIoc[0x18u / 4u] = (ext->PerirIoc[0x18u / 4u] & ~0xFCu) | (2u << 4);
    }
    __asm__ volatile("dsb sy" ::: "memory");

    uint32_t cp1 = i2c_rd(ext, IC_COMP_PARAM_1);
    uint32_t rxd = ((cp1 >> 8) & 0xFFu) + 1u;
    uint32_t txd = ((cp1 >> 16) & 0xFFu) + 1u;
    uint32_t dep = (rxd < txd) ? rxd : txd;
    if (dep < 8u || dep > 256u) dep = 16u;
    ext->I2cFifoDepth = dep;

    if (i2c_set_enable(ext, 0u) != 0) return -1;
    i2c_wr(ext, IC_INTR_MASK, 0u);
    /* MASTER_MODE(0x01) | SPEED_FAST(0x04) | RESTART_EN(0x20) | SLAVE_DISABLE(0x40) = 0x65 */
    i2c_wr(ext, IC_CON, 0x65u);
    /* Explicitly program safe Fast-Mode SCL counts (<=400 kHz even at 192 MHz i2c_clk) */
    i2c_wr(ext, IC_FS_SCL_HCNT, 180u);
    i2c_wr(ext, IC_FS_SCL_LCNT, 300u);
    i2c_wr(ext, IC_TAR, POGO_I2C_ADDR);
    (void)i2c_rd(ext, IC_CLR_INTR);
    if (i2c_set_enable(ext, 1u) != 0) return -2;
    for (unsigned d = 0; d < 64u && i2c_rd(ext, IC_RXFLR) > 0u; ++d) (void)i2c_rd(ext, IC_DATA_CMD);
    return 0;
}

static int pogo_i2c_wait_idle(O1_POGO_EXT *ext)
{
    for (unsigned t = 0; t < 2000u; ++t) {
        uint32_t st = i2c_rd(ext, IC_STATUS);
        if ((st & 0x21u) == 0u) return 0; /* !MST_ACTIVITY && !ACTIVITY */
        KeStallExecutionProcessor(10);
    }
    return -1;
}

static void pogo_i2c_recover(O1_POGO_EXT *ext)
{
    ext->LastI2cSt  = i2c_rd(ext, IC_STATUS);
    ext->LastI2cRaw = i2c_rd(ext, IC_RAW_INTR_STAT);
    ext->LastI2cFlr = (i2c_rd(ext, IC_TXFLR) & 0xFFFFu) | ((i2c_rd(ext, IC_RXFLR) & 0xFFFFu) << 16);
    i2c_wr(ext, IC_ENABLE, 0x03u); /* ENABLE | ABORT */
    for (unsigned t = 0; t < 200u; ++t) {
        if ((i2c_rd(ext, IC_ENABLE) & 0x02u) == 0u) break;
        KeStallExecutionProcessor(10);
    }
    (void)i2c_set_enable(ext, 0u);
    (void)i2c_rd(ext, IC_CLR_INTR);
    (void)i2c_set_enable(ext, 1u);
    for (unsigned d = 0; d < 64u && i2c_rd(ext, IC_RXFLR) > 0u; ++d) (void)i2c_rd(ext, IC_DATA_CMD);
}

static int pogo_i2c_write66(O1_POGO_EXT *ext, const uint8_t cmd[66])
{
    (void)pogo_i2c_wait_idle(ext);
    (void)i2c_rd(ext, IC_CLR_INTR);
    for (unsigned d = 0; d < 64u && i2c_rd(ext, IC_RXFLR) > 0u; ++d) (void)i2c_rd(ext, IC_DATA_CMD);

    /* Wire: [0x4C, cmd[0..65]] = 67 bytes, STOP on index 66 */
    for (uint32_t i = 0; i < 67u; ++i) {
        uint32_t b = (i == 0u) ? (uint32_t)POGO_I2C_ADDR : (uint32_t)cmd[i - 1u];
        if (i == 66u) b |= 0x200u; /* STOP */
        unsigned wait = 0u;
        while ((i2c_rd(ext, IC_STATUS) & (1u << 1)) == 0u) { /* TFNF */
            if (i2c_rd(ext, IC_RAW_INTR_STAT) & (1u << 6)) {
                ext->LastAbrtSrc = i2c_rd(ext, IC_TX_ABRT_SOURCE);
                (void)i2c_rd(ext, IC_CLR_TX_ABRT);
                return -1;
            }
            if (++wait > 4000u) { pogo_i2c_recover(ext); return -2; }
            KeStallExecutionProcessor(5);
        }
        i2c_wr(ext, IC_DATA_CMD, b);
    }
    for (unsigned t = 0; t < 4000u; ++t) {
        if (i2c_rd(ext, IC_RAW_INTR_STAT) & (1u << 6)) {
            ext->LastAbrtSrc = i2c_rd(ext, IC_TX_ABRT_SOURCE);
            (void)i2c_rd(ext, IC_CLR_TX_ABRT);
            return -3;
        }
        uint32_t st = i2c_rd(ext, IC_STATUS);
        if ((st & (1u << 2)) && !(st & 0x21u)) { /* TFE && idle */
            (void)i2c_rd(ext, IC_CLR_INTR);
            return 0;
        }
        KeStallExecutionProcessor(10);
    }
    pogo_i2c_recover(ext);
    return -4;
}

static int pogo_i2c_read68_mode(O1_POGO_EXT *ext, uint8_t out[68], uint32_t mode)
{
    (void)pogo_i2c_wait_idle(ext);
    (void)i2c_rd(ext, IC_CLR_INTR);
    for (unsigned d = 0; d < 64u && i2c_rd(ext, IC_RXFLR) > 0u; ++d) (void)i2c_rd(ext, IC_DATA_CMD);

    if (mode == 0u) {
        /* Mode 0: write 0x4C (no STOP), then DW auto-ReSTART + 68 reads */
        i2c_wr(ext, IC_DATA_CMD, (uint32_t)POGO_I2C_ADDR);
    } else if (mode == 1u) {
        /* Mode 1: write 0x4C + STOP, wait idle, then separate 68-byte read */
        i2c_wr(ext, IC_DATA_CMD, (uint32_t)POGO_I2C_ADDR | 0x200u);
        for (unsigned t = 0; t < 2000u; ++t) {
            if (i2c_rd(ext, IC_RAW_INTR_STAT) & (1u << 6)) {
                ext->LastAbrtSrc = i2c_rd(ext, IC_TX_ABRT_SOURCE);
                (void)i2c_rd(ext, IC_CLR_TX_ABRT);
                pogo_i2c_recover(ext);
                return -11;
            }
            uint32_t st = i2c_rd(ext, IC_STATUS);
            if ((st & (1u << 2)) && !(st & 0x21u)) break;
            KeStallExecutionProcessor(5);
        }
        (void)i2c_rd(ext, IC_CLR_INTR);
    }
    /* Mode 2: plain 68-byte read without 0x4C prefix */

    uint32_t max_inflight = (ext->I2cFifoDepth > 4u) ? (ext->I2cFifoDepth - 4u) : 8u;
    if (max_inflight > 16u) max_inflight = 16u;
    uint32_t issued = 0u, recvd = 0u;
    unsigned stalls = 0u;
    while (recvd < 68u) {
        int prog = 0;
        if (i2c_rd(ext, IC_RAW_INTR_STAT) & (1u << 6)) {
            ext->LastAbrtSrc = i2c_rd(ext, IC_TX_ABRT_SOURCE);
            (void)i2c_rd(ext, IC_CLR_TX_ABRT);
            pogo_i2c_recover(ext);
            return -1;
        }
        while (issued < 68u && (issued - recvd) < max_inflight && (i2c_rd(ext, IC_STATUS) & (1u << 1))) {
            uint32_t c = 0x100u; /* READ */
            if (issued == 67u) c |= 0x200u; /* STOP */
            i2c_wr(ext, IC_DATA_CMD, c);
            issued++;
            prog = 1;
        }
        while (recvd < 68u && (i2c_rd(ext, IC_STATUS) & (1u << 3))) { /* RFNE */
            out[recvd++] = (uint8_t)(i2c_rd(ext, IC_DATA_CMD) & 0xFFu);
            prog = 1;
        }
        if (prog) {
            stalls = 0u;
        } else {
            if (++stalls > 4000u) {
                pogo_i2c_recover(ext);
                return -2;
            }
            KeStallExecutionProcessor(5);
        }
    }
    (void)pogo_i2c_wait_idle(ext);
    (void)i2c_rd(ext, IC_CLR_INTR);
    return 0;
}

static int pogo_i2c_read68(O1_POGO_EXT *ext, uint8_t out[68])
{
    return pogo_i2c_read68_mode(ext, out, ext->I2cReadMode);
}

/* ---------- Nanosic WN8030 I2C Bootloader (reg 0x5C) & RAM-Boot Firmware Loader ---------- */

static int pogo_i2c_fw_write(O1_POGO_EXT *ext, uint8_t reg, const uint8_t *buf, uint32_t len)
{
    if (!buf || len == 0u || len > 512u) return -10;
    (void)pogo_i2c_wait_idle(ext);
    (void)i2c_rd(ext, IC_CLR_INTR);
    for (unsigned d = 0; d < 64u && i2c_rd(ext, IC_RXFLR) > 0u; ++d) (void)i2c_rd(ext, IC_DATA_CMD);

    /* Wire: [reg, buf[0..len-1]] = (len + 1) bytes, STOP on last byte */
    uint32_t total = len + 1u;
    for (uint32_t i = 0; i < total; ++i) {
        uint32_t b = (i == 0u) ? (uint32_t)reg : (uint32_t)buf[i - 1u];
        if (i == total - 1u) b |= 0x200u; /* STOP */
        unsigned wait = 0u;
        while ((i2c_rd(ext, IC_STATUS) & (1u << 1)) == 0u) { /* TFNF */
            if (i2c_rd(ext, IC_RAW_INTR_STAT) & (1u << 6)) {
                ext->LastAbrtSrc = i2c_rd(ext, IC_TX_ABRT_SOURCE);
                (void)i2c_rd(ext, IC_CLR_TX_ABRT);
                pogo_i2c_recover(ext);
                return -1;
            }
            if (++wait > 20000u) { pogo_i2c_recover(ext); return -2; }
            KeStallExecutionProcessor(5);
        }
        i2c_wr(ext, IC_DATA_CMD, b);
    }
    for (unsigned t = 0; t < 20000u; ++t) {
        if (i2c_rd(ext, IC_RAW_INTR_STAT) & (1u << 6)) {
            ext->LastAbrtSrc = i2c_rd(ext, IC_TX_ABRT_SOURCE);
            (void)i2c_rd(ext, IC_CLR_TX_ABRT);
            pogo_i2c_recover(ext);
            return -3;
        }
        uint32_t st = i2c_rd(ext, IC_STATUS);
        if ((st & (1u << 2)) && !(st & 0x21u)) {
            (void)i2c_rd(ext, IC_CLR_INTR);
            pogo_sleep_ms(3); /* matches nanosic_driver.ko Nanosic_firmware_write msleep(3) */
            return 0;
        }
        KeStallExecutionProcessor(10);
    }
    pogo_i2c_recover(ext);
    return -4;
}

static int pogo_i2c_fw_read(O1_POGO_EXT *ext, uint8_t reg, uint8_t *out, uint32_t len)
{
    if (!out || len == 0u || len > 64u) return -10;
    (void)pogo_i2c_wait_idle(ext);
    (void)i2c_rd(ext, IC_CLR_INTR);
    for (unsigned d = 0; d < 64u && i2c_rd(ext, IC_RXFLR) > 0u; ++d) (void)i2c_rd(ext, IC_DATA_CMD);

    /* 2-msg i2c_transfer: write [reg] (no STOP), then DW auto-ReSTART + len READs */
    i2c_wr(ext, IC_DATA_CMD, (uint32_t)reg);
    uint32_t issued = 0u, recvd = 0u;
    unsigned stalls = 0u;
    while (recvd < len) {
        int prog = 0;
        if (i2c_rd(ext, IC_RAW_INTR_STAT) & (1u << 6)) {
            ext->LastAbrtSrc = i2c_rd(ext, IC_TX_ABRT_SOURCE);
            (void)i2c_rd(ext, IC_CLR_TX_ABRT);
            pogo_i2c_recover(ext);
            return -1;
        }
        while (issued < len && (issued - recvd) < 8u && (i2c_rd(ext, IC_STATUS) & (1u << 1))) {
            uint32_t c = 0x100u;
            if (issued == len - 1u) c |= 0x200u; /* STOP */
            i2c_wr(ext, IC_DATA_CMD, c);
            issued++;
            prog = 1;
        }
        while (recvd < len && (i2c_rd(ext, IC_STATUS) & (1u << 3))) {
            out[recvd++] = (uint8_t)(i2c_rd(ext, IC_DATA_CMD) & 0xFFu);
            prog = 1;
        }
        if (prog) {
            stalls = 0u;
        } else {
            if (++stalls > 8000u) { pogo_i2c_recover(ext); return -2; }
            KeStallExecutionProcessor(5);
        }
    }
    (void)pogo_i2c_wait_idle(ext);
    (void)i2c_rd(ext, IC_CLR_INTR);
    return 0;
}

static int pogo_fw_read_reg_cmd(O1_POGO_EXT *ext, uint8_t cmd_byte, uint8_t *out_val)
{
    int rc = pogo_i2c_fw_write(ext, POGO_FW_BOOT_REG, &cmd_byte, 1u);
    if (rc != 0) return rc;
    return pogo_i2c_fw_read(ext, POGO_FW_BOOT_REG, out_val, 1u);
}

static int pogo_fw_load_file_one(const WCHAR *wpath, uint8_t **out_buf, uint32_t *out_sz)
{
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, wpath);
    OBJECT_ATTRIBUTES oa;
    o1_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240u;
    IO_STATUS_BLOCK iosb;
    o1_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    if (!NT_SUCCESS(ZwCreateFile(&hf, 0x80100000u, &oa, &iosb, NULL, 0x80u, 1u, 1u, 0x60u, NULL, 0u)))
        return -1;

    struct { LONGLONG alloc; LONGLONG eof; ULONG links; BOOLEAN del; BOOLEAN dir; } fsi;
    o1_memzero(&fsi, sizeof(fsi));
    if (!NT_SUCCESS(ZwQueryInformationFile(hf, &iosb, &fsi, sizeof(fsi), 5u))) {
        ZwClose(hf);
        return -2;
    }
    if (fsi.eof < 0x8040LL || fsi.eof > 0x400000LL) {
        ZwClose(hf);
        return -3;
    }
    uint32_t sz = (uint32_t)fsi.eof;
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, 0x57464750u); /* 'PGFW' */
    if (!buf) {
        ZwClose(hf);
        return -4;
    }
    LONGLONG off = 0;
    if (!NT_SUCCESS(ZwReadFile(hf, NULL, NULL, NULL, &iosb, buf, sz, &off, NULL))) {
        ExFreePoolWithTag(buf, 0x57464750u);
        ZwClose(hf);
        return -5;
    }
    ZwClose(hf);
    *out_buf = buf;
    *out_sz  = sz;
    return 0;
}

static void pogo_hard_reset(O1_POGO_EXT *ext);

static int pogo_fw_upload(O1_POGO_EXT *ext)
{
    uint8_t *fw = NULL;
    uint32_t fw_sz = 0u;
    int lrc = pogo_fw_load_file_one(L"\\??\\C:\\Windows\\System32\\drivers\\o1pogo_fw.bin", &fw, &fw_sz);
    if (lrc != 0)
        lrc = pogo_fw_load_file_one(L"\\??\\C:\\Windows\\O1Drivers\\o1pogo\\o1pogo_fw.bin", &fw, &fw_sz);
    if (lrc != 0) {
        pogo_log_str(ext, "fw_load FAIL rc="); pogo_log_dec(ext, lrc); pogo_log_str(ext, "\r\n");
        pogo_log_flush(ext);
        return lrc;
    }

    uint8_t hdr_pkt[65];
    uint32_t ram_size = 0u, ram_sum = 0u;
    int hrc = pogo_fw_build_header_pkt(fw + POGO_FW_FILE_OFF, fw_sz - POGO_FW_FILE_OFF,
                                       hdr_pkt, &ram_size, &ram_sum);
    pogo_log_str(ext, "fw_file sz="); pogo_log_dec(ext, (int64_t)fw_sz);
    pogo_log_str(ext, " ram_sz="); pogo_log_dec(ext, (int64_t)ram_size);
    pogo_log_str(ext, " ram_sum="); pogo_log_hex(ext, ram_sum, 8);
    pogo_log_str(ext, " hsum="); pogo_log_hex(ext, hdr_pkt[64], 2);
    pogo_log_str(ext, " hrc="); pogo_log_dec(ext, hrc); pogo_log_str(ext, "\r\n");
    pogo_log_flush(ext);
    if (hrc != 0) {
        ExFreePoolWithTag(fw, 0x57464750u);
        return -10;
    }

    int final_rc = -1;
    for (unsigned attempt = 0; attempt < 3u && !__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE); ++attempt) {
        if (attempt > 0u) pogo_hard_reset(ext);

        uint8_t boot_id = 0u;
        int idrc = pogo_fw_read_reg_cmd(ext, 0x04u, &boot_id);
        pogo_log_str(ext, "fw_try="); pogo_log_dec(ext, (int64_t)attempt);
        pogo_log_str(ext, " idrc="); pogo_log_dec(ext, idrc);
        pogo_log_str(ext, " bootID="); pogo_log_hex(ext, boot_id, 2);
        if (idrc != 0 || boot_id != POGO_FW_BOOT_ID) {
            pogo_log_str(ext, " abrt="); pogo_log_hex(ext, ext->LastAbrtSrc, 4);
            pogo_log_str(ext, " st="); pogo_log_hex(ext, ext->LastI2cSt, 4);
            pogo_log_str(ext, "\r\n"); pogo_log_flush(ext);
            continue;
        }

        uint8_t st0 = 0u, st1 = 0u, st2 = 0u;
        (void)pogo_fw_read_reg_cmd(ext, 0x05u, &st0);
        int wrc = pogo_i2c_fw_write(ext, POGO_FW_BOOT_REG, hdr_pkt, 65u);
        if (wrc != 0) {
            pogo_log_str(ext, " hdr_wrc="); pogo_log_dec(ext, wrc); pogo_log_str(ext, "\r\n");
            pogo_log_flush(ext);
            continue;
        }
        (void)pogo_fw_read_reg_cmd(ext, 0x05u, &st1);

        const uint8_t *bin_ptr = fw + POGO_FW_FILE_OFF + POGO_FW_HDR_LEN;
        uint8_t bin_pkt[512];
        uint32_t off = 0u, chunks = 0u;
        int brc = 0;
        while (off < ram_size && !__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) {
            uint32_t clen = pogo_fw_build_bin_chunk(bin_ptr, ram_size, off, bin_pkt);
            if (clen == 0u) break;
            brc = pogo_i2c_fw_write(ext, POGO_FW_BOOT_REG, bin_pkt, 512u);
            if (brc != 0) break;
            off += clen;
            chunks++;
        }
        if (brc != 0) {
            pogo_log_str(ext, " bin_brc="); pogo_log_dec(ext, brc);
            pogo_log_str(ext, " at_chunk="); pogo_log_dec(ext, (int64_t)chunks);
            pogo_log_str(ext, " off="); pogo_log_dec(ext, (int64_t)off);
            pogo_log_str(ext, "\r\n"); pogo_log_flush(ext);
            continue;
        }

        uint8_t c8 = 0x08u, c9 = 0x09u;
        int s8 = pogo_i2c_fw_write(ext, POGO_FW_BOOT_REG, &c8, 1u);
        (void)pogo_fw_read_reg_cmd(ext, 0x05u, &st2);
        int s9 = pogo_i2c_fw_write(ext, POGO_FW_BOOT_REG, &c9, 1u);
        pogo_sleep_ms(200); /* matches Nanosic_i2c_register 200ms post-boot wait */

        pogo_log_str(ext, " st=("); pogo_log_hex(ext, st0, 2);
        pogo_log_str(ext, ","); pogo_log_hex(ext, st1, 2);
        pogo_log_str(ext, ","); pogo_log_hex(ext, st2, 2);
        pogo_log_str(ext, ") chunks="); pogo_log_dec(ext, (int64_t)chunks);
        pogo_log_str(ext, " start=("); pogo_log_dec(ext, s8);
        pogo_log_str(ext, ","); pogo_log_dec(ext, s9);
        pogo_log_str(ext, ") OK!\r\n");
        pogo_log_flush(ext);
        final_rc = 0;
        break;
    }

    ExFreePoolWithTag(fw, 0x57464750u);
    return final_rc;
}

/* ---------- Pending HID Read-Report Queue & Delivery ---------- */

static void pogo_cancel_read_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_POGO_EXT *ext = (O1_POGO_EXT *)hde->MiniDeviceExtension;
    IoReleaseCancelSpinLock(irp->CancelIrql);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    for (uint32_t i = 0; i < ext->PendingCount; ++i) {
        if (ext->PendingIrps[i] == irp) {
            for (uint32_t j = i + 1u; j < ext->PendingCount; ++j) ext->PendingIrps[j - 1u] = ext->PendingIrps[j];
            ext->PendingCount--;
            break;
        }
    }
    KeReleaseSpinLock(&ext->Lock, irql);
    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
}

static void pogo_deliver_report(O1_POGO_EXT *ext, const POGO_REPORT *rep)
{
    IRP *complete_irp = NULL;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    while (ext->PendingCount > 0u) {
        IRP *cand = ext->PendingIrps[0];
        for (uint32_t j = 1u; j < ext->PendingCount; ++j) ext->PendingIrps[j - 1u] = ext->PendingIrps[j];
        ext->PendingCount--;
        if (__atomic_exchange_n(&cand->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            complete_irp = cand;
            break;
        }
    }
    if (!complete_irp) {
        if (ext->RingCount == POGO_REPORT_Q_SIZE) {
            ext->RingHead = (ext->RingHead + 1u) % POGO_REPORT_Q_SIZE;
            ext->RingCount--;
        }
        ext->Ring[ext->RingTail] = *rep;
        ext->RingTail = (ext->RingTail + 1u) % POGO_REPORT_Q_SIZE;
        ext->RingCount++;
        __atomic_fetch_add(&ext->HidQueueCnt, 1u, __ATOMIC_RELAXED);
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    if (complete_irp) {
        IO_STACK_LOCATION *sp = complete_irp->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (complete_irp->UserBuffer && out_len >= rep->len) {
            o1_memcpy(complete_irp->UserBuffer, rep->data, rep->len);
            complete_irp->IoStatus.Status = STATUS_SUCCESS;
            complete_irp->IoStatus.Information = rep->len;
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
        } else {
            complete_irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            complete_irp->IoStatus.Information = 0;
        }
        IofCompleteRequest(complete_irp, IO_KEYBOARD_INCREMENT);
    }
}

/* ---------- Nanosic WN8030 Worker Thread ---------- */

static void pogo_send_screen_on(O1_POGO_EXT *ext)
{
    uint8_t cmd[66];
    o1_memzero(cmd, sizeof(cmd));
    /* Screen ON: 32 00 4E 31 80 38 25 01 01 5E 00 ... */
    cmd[0]=0x32u; cmd[1]=0x00u; cmd[2]=0x4Eu; cmd[3]=0x31u; cmd[4]=0x80u;
    cmd[5]=0x38u; cmd[6]=0x25u; cmd[7]=0x01u; cmd[8]=0x01u;
    pogo_build_cmd_checksum(cmd, 9u);
    int rc = pogo_i2c_write66(ext, cmd);
    pogo_log_str(ext, "screen_on rc="); pogo_log_dec(ext, rc); pogo_log_str(ext, "\r\n");
    pogo_log_flush(ext);
}

static void pogo_send_backlight(O1_POGO_EXT *ext, uint8_t level)
{
    uint8_t cmd[66];
    o1_memzero(cmd, sizeof(cmd));
    /* Keyboard Backlight (0..100): 32 00 4E 31 80 38 23 01 <level> <csum> */
    cmd[0]=0x32u; cmd[1]=0x00u; cmd[2]=0x4Eu; cmd[3]=0x31u; cmd[4]=0x80u;
    cmd[5]=0x38u; cmd[6]=0x23u; cmd[7]=0x01u; cmd[8]=level;
    pogo_build_cmd_checksum(cmd, 9u);
    int rc = pogo_i2c_write66(ext, cmd);
    pogo_log_str(ext, "backlight lv="); pogo_log_dec(ext, level);
    pogo_log_str(ext, " rc="); pogo_log_dec(ext, rc); pogo_log_str(ext, "\r\n");
    pogo_log_flush(ext);
}

static void pogo_hard_reset(O1_POGO_EXT *ext)
{
    dw_gpio_set_out(ext->LpisGpio1, POGO_RESET_BIT, 0);
    pogo_sleep_ms(100);
    dw_gpio_set_out(ext->LpisGpio1, POGO_RESET_BIT, 1);
    pogo_sleep_ms(500);
    dw_gpio_set_out(ext->LpisGpio1, POGO_SLEEP_BIT, 1);
    pogo_sleep_ms(50);
}

static void o1_pogo_worker(PVOID ctx)
{
    O1_POGO_EXT *ext = (O1_POGO_EXT *)ctx;
    pogo_log_str(ext, "o1pogo violin Nanosic WN8030 v8 (Clickpad PTP + FeatTrace) start\r\n");
    pogo_log_flush(ext);

    pogo_sleep_ms(600);
    if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) goto done;

    ext->SpmiRegs     = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_SPMI_PHYS, 0x1000u, 0);
    ext->LpisGpioBase = MmMapIoSpace((LONGLONG)O1_LPIS_GPIO_PAGE, 0x1000u, 0);
    ext->LpisIoc      = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_LPIS_IOC_PHYS, 0x1000u, 0);
    ext->LpisIom      = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_LPIS_IOM_PHYS, 0x1000u, 0);
    ext->PeriCrg      = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_PERI_CRG_PHYS, 0x1000u, 0);
    ext->I2cRegs      = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_I2C10_PHYS, 0x1000u, 0);
    ext->PeriGpio0    = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_PERI_GPIO_PAGE, 0x1000u, 0);
    ext->PeriIom      = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_PERI_IOM_PHYS, 0x1000u, 0);
    ext->PerilIoc     = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_PERIL_IOC_PHYS, 0x1000u, 0);
    ext->PerirIoc     = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_PERIR_IOC_PHYS, 0x1000u, 0);
    if (!ext->SpmiRegs || !ext->LpisGpioBase || !ext->LpisIoc || !ext->LpisIom ||
        !ext->PeriCrg || !ext->I2cRegs || !ext->PeriGpio0 || !ext->PeriIom) {
        pogo_log_str(ext, "ERR: MmMapIoSpace failed\r\n");
        pogo_log_flush(ext);
        goto done;
    }
    ext->LpisGpio1 = (volatile uint32_t *)((UCHAR *)ext->LpisGpioBase + O1_LPIS_GPIO1_OFF);

    /* 1. Power Rails + LPIS Pinmux:
     *    a) hldo3 (3.30V NS SPMI) FIRST
     *    b) mldo5 (1.80V FF-A xsp1 reg-id 0x19) SECOND
     *    c) LPIS GPIO 50 (+0x834 >= 0x800 SECURE) via FF-A xsp1 ONLY
     *    d) LPIS GPIO 51 (+0x0E0), 56 (+0x0F0), 57 (+0x0F4) (< 0x800 NS!) via direct LPIS_IOM/LPIS_IOC! */
    pogo_lock_spmi_ffa(ext);
    int ffa_rc = pogo_ffa_init(ext);
    uint8_t h3_pre = 0, h3_post = 0;
    int spmi_rc = pogo_spmi_xfer(ext, PMIC_HLDO3_EN, &h3_pre, 0);
    if (spmi_rc == 0 && (h3_pre & 0x80u) == 0u) {
        uint8_t v = PMIC_HLDO3_3V30;
        (void)pogo_spmi_xfer(ext, PMIC_HLDO3_VSEL_CFG, &v, 1);
        (void)pogo_spmi_xfer(ext, PMIC_HLDO3_VSEL, &v, 1);
        v = 0x01u;
        (void)pogo_spmi_xfer(ext, PMIC_HLDO3_EN, &v, 1);
        KeStallExecutionProcessor(1000);
    }
    (void)pogo_spmi_xfer(ext, PMIC_HLDO3_EN, &h3_post, 0);

    uint64_t r0 = 0, m5_en = 0;
    int m5_rc = -1;
    uint32_t f50_pre = 0xFFu;
    if (ffa_rc == 0) {
        (void)pogo_ffa_req(ext, FFA_FID_REG_SET_VOLT, PMIC_REG_ID_MLDO5, 1800ULL, 0, 0, &r0, NULL);
        m5_rc = pogo_ffa_req(ext, FFA_FID_REG_ENABLE, PMIC_REG_ID_MLDO5, 0, 0, 0, &r0, NULL);
        KeStallExecutionProcessor(1000);
        (void)pogo_ffa_req(ext, FFA_FID_REG_IS_EN, PMIC_REG_ID_MLDO5, 0, 0, 0, &r0, &m5_en);

        /* Secure pin GPIO_050 (+0x834) via FF-A xsp1 */
        uint64_t r = 0, val = 0;
        if (pogo_ffa_req(ext, FFA_FID_IOC_FUNC_GET, 50u, 0, 0, 0, &r, &val) == 0 && r == 0) {
            f50_pre = (uint32_t)val;
            uint32_t nv = ((uint32_t)val & ~7u) | 0u;
            (void)pogo_ffa_req(ext, FFA_FID_IOC_FUNC_SET, 50u, nv, 0, 0, &r, NULL);
        }
        if (pogo_ffa_req(ext, FFA_FID_IOC_CFG_GET, 50u, 0, 0, 0, &r, &val) == 0 && r == 0) {
            uint32_t nv = ((uint32_t)val & ~0xFCu) | (2u << 4);
            (void)pogo_ffa_req(ext, FFA_FID_IOC_CFG_SET, 50u, nv, 0, 0, &r, NULL);
        }
    }
    pogo_unlock_spmi_ffa(ext);

    /* Non-secure LPIS pins (< 0x800): switch GPIO_051 (was SYS_STATUS!), GPIO_056, GPIO_057 -> func 0 (GPIO) */
    uint32_t f51_pre  = ext->LpisIom[0x0E0u / 4u];
    ext->LpisIom[0x0E0u / 4u] = (f51_pre & ~7u) | 0u;
    ext->LpisIom[0x0F0u / 4u] = (ext->LpisIom[0x0F0u / 4u] & ~7u) | 0u;
    ext->LpisIom[0x0F4u / 4u] = (ext->LpisIom[0x0F4u / 4u] & ~7u) | 0u;
    ext->LpisIoc[0x0E0u / 4u] = (ext->LpisIoc[0x0E0u / 4u] & ~0xFCu) | (2u << 4);
    ext->LpisIoc[0x0F0u / 4u] = (ext->LpisIoc[0x0F0u / 4u] & ~0xFCu) | (2u << 4);
    ext->LpisIoc[0x0F4u / 4u] = (ext->LpisIoc[0x0F4u / 4u] & ~0xFCu) | (2u << 4);
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t f51_post = ext->LpisIom[0x0E0u / 4u];

    pogo_sleep_ms(20);
    pogo_log_str(ext, "pwr ffa="); pogo_log_dec(ext, ffa_rc);
    pogo_log_str(ext, " spmi="); pogo_log_dec(ext, spmi_rc);
    pogo_log_str(ext, " h3="); pogo_log_hex(ext, h3_pre, 2); pogo_log_str(ext, "->"); pogo_log_hex(ext, h3_post, 2);
    pogo_log_str(ext, " m5="); pogo_log_dec(ext, m5_rc); pogo_log_str(ext, "/"); pogo_log_hex(ext, m5_en, 2);
    pogo_log_str(ext, " f50="); pogo_log_hex(ext, f50_pre, 2);
    pogo_log_str(ext, " f51="); pogo_log_hex(ext, f51_pre, 2); pogo_log_str(ext, "->"); pogo_log_hex(ext, f51_post, 2);
    pogo_log_str(ext, "\r\n");
    pogo_log_flush(ext);

    /* 2. Inspect idle I2C10 SCL(GPIO136=b23)/SDA(GPIO137=b24) on PERI_GPIO1 (+0x80) BEFORE muxing to I2C10 */
    volatile uint32_t *peri_gpio1 = (volatile uint32_t *)((UCHAR *)ext->PeriGpio0 + 0x80u);
    dw_gpio_set_in(peri_gpio1, 23u);
    dw_gpio_set_in(peri_gpio1, 24u);
    ext->PeriIom[0x24u / 4u] = (ext->PeriIom[0x24u / 4u] & ~7u) | 0u;
    ext->PeriIom[0x28u / 4u] = (ext->PeriIom[0x28u / 4u] & ~7u) | 0u;
    ext->PeriIom[0x84u / 4u] = (ext->PeriIom[0x84u / 4u] & ~7u) | 0u;
    if (ext->PerilIoc) {
        ext->PerilIoc[0x24u / 4u] = (ext->PerilIoc[0x24u / 4u] & ~0xFCu) | (2u << 4);
        ext->PerilIoc[0x28u / 4u] = (ext->PerilIoc[0x28u / 4u] & ~0xFCu) | (2u << 4);
    }
    if (ext->PerirIoc) {
        ext->PerirIoc[0x18u / 4u] = (ext->PerirIoc[0x18u / 4u] & ~0xFCu) | (2u << 4);
    }
    __asm__ volatile("dsb sy" ::: "memory");

    dw_gpio_set_in(ext->LpisGpio1, POGO_IRQ_BIT);
    dw_gpio_set_in(ext->LpisGpio1, POGO_STATUS_BIT);
    /* Rising-edge hardware latch on GPIO_050 (bit 18), masked from GIC */
    ext->LpisGpio1[DW_GPIO_INTMASK / 4u]       |= (1u << POGO_IRQ_BIT);
    ext->LpisGpio1[DW_GPIO_INTTYPE_LEVEL / 4u] |= (1u << POGO_IRQ_BIT);
    ext->LpisGpio1[DW_GPIO_INT_POLARITY / 4u]  |= (1u << POGO_IRQ_BIT);
    ext->LpisGpio1[DW_GPIO_PORTA_EOI / 4u]      = (1u << POGO_IRQ_BIT);
    ext->LpisGpio1[DW_GPIO_INTEN / 4u]         |= (1u << POGO_IRQ_BIT);
    __asm__ volatile("dsb sy" ::: "memory");

    dw_gpio_set_out(ext->LpisGpio1, POGO_RESET_BIT, 0);
    dw_gpio_set_out(ext->LpisGpio1, POGO_SLEEP_BIT, 0);
    dw_gpio_set_out(ext->PeriGpio0, POGO_LS_EN_BIT, 0);
    pogo_sleep_ms(10);
    uint32_t g1_pre = peri_gpio1[DW_GPIO_EXT / 4u];
    dw_gpio_set_out(ext->PeriGpio0, POGO_LS_EN_BIT, 1);
    pogo_sleep_ms(10);
    dw_gpio_set_out(ext->LpisGpio1, POGO_RESET_BIT, 1);
    pogo_sleep_ms(500);
    dw_gpio_set_out(ext->LpisGpio1, POGO_SLEEP_BIT, 1);
    pogo_sleep_ms(50);
    uint32_t g1_post = peri_gpio1[DW_GPIO_EXT / 4u];

    int i2c_rc = pogo_i2c10_init(ext);

    pogo_log_str(ext, "i2c10 rc="); pogo_log_dec(ext, i2c_rc);
    pogo_log_str(ext, " fifo="); pogo_log_dec(ext, (int64_t)ext->I2cFifoDepth);
    pogo_log_str(ext, " scl_sda=(");
    pogo_log_dec(ext, (g1_pre >> 23) & 1u); pogo_log_str(ext, ","); pogo_log_dec(ext, (g1_pre >> 24) & 1u);
    pogo_log_str(ext, "->");
    pogo_log_dec(ext, (g1_post >> 23) & 1u); pogo_log_str(ext, ","); pogo_log_dec(ext, (g1_post >> 24) & 1u);
    pogo_log_str(ext, ") lpis_ext="); pogo_log_hex(ext, ext->LpisGpio1[DW_GPIO_EXT / 4u], 8);
    pogo_log_str(ext, " peri_ext="); pogo_log_hex(ext, ext->PeriGpio0[DW_GPIO_EXT / 4u], 8);
    pogo_log_str(ext, "\r\n");
    pogo_log_str(ext, "crg=(");
    pogo_log_hex(ext, ext->PeriCrg[0x018u / 4u], 8); pogo_log_str(ext, ",");
    pogo_log_hex(ext, ext->PeriCrg[0x028u / 4u], 8); pogo_log_str(ext, ",");
    pogo_log_hex(ext, ext->PeriCrg[0x118u / 4u], 8); pogo_log_str(ext, ",");
    pogo_log_hex(ext, ext->PeriCrg[0x128u / 4u], 8); pogo_log_str(ext, ") iom3/10=(");
    pogo_log_hex(ext, ext->PeriIom[0x1Cu / 4u], 2); pogo_log_str(ext, ",");
    pogo_log_hex(ext, ext->PeriIom[0x24u / 4u], 2); pogo_log_str(ext, ") ioc3/10=(");
    pogo_log_hex(ext, ext->PerilIoc ? ext->PerilIoc[0x1Cu / 4u] : 0u, 4); pogo_log_str(ext, ",");
    pogo_log_hex(ext, ext->PerilIoc ? ext->PerilIoc[0x24u / 4u] : 0u, 4); pogo_log_str(ext, ")\r\n");
    pogo_log_flush(ext);
    if (i2c_rc != 0) goto done;

    /* 2b. RAM-Boot Firmware Upload (WN8030 cold-boots in I2C ROM bootloader 0x4C reg 0x5C) */
    int fw_rc = pogo_fw_upload(ext);
    pogo_log_str(ext, "fw_upload rc="); pogo_log_dec(ext, fw_rc); pogo_log_str(ext, "\r\n");
    pogo_log_flush(ext);

    /* 3. Probe WN8030 FW version (Mode 0 = stock ReSTART first, then Mode 1, Mode 2) */
    uint8_t ver_cmd[66];
    o1_memzero(ver_cmd, sizeof(ver_cmd));
    ver_cmd[0]=0x32u; ver_cmd[1]=0x00u; ver_cmd[2]=0x4Fu; ver_cmd[3]=0x30u;
    ver_cmd[4]=0x80u; ver_cmd[5]=0x18u; ver_cmd[6]=0x01u; ver_cmd[7]=0x00u;
    pogo_build_cmd_checksum(ver_cmd, 8u);

    static const uint32_t kModes[3] = { 0u, 1u, 2u };
    int probed = 0;
    for (unsigned attempt = 0; attempt < 6u && !__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE); ++attempt) {
        uint32_t mode = kModes[attempt % 3u];
        int wrc = pogo_i2c_write66(ext, ver_cmd);
        if (wrc == 0) {
            /* Wait up to 40ms for IRQ pulse or firmware response ready */
            for (unsigned w = 0; w < 20u; ++w) {
                if (pogo_irq_pending(ext) != 0) break;
                pogo_sleep_ms(2);
            }
            uint8_t rx[68];
            o1_memzero(rx, sizeof(rx));
            int rrc = pogo_i2c_read68_mode(ext, rx, mode);
            if (rrc == 0) {
                POGO_PARSE_OUT po;
                if (pogo_parse_rx68(rx, pogo_scan_time_100us(ext), &ext->Connected, &po)) {
                    probed = 1;
                    ext->I2cReadMode = mode;
                    pogo_log_str(ext, "probe OK try="); pogo_log_dec(ext, (int64_t)attempt);
                    pogo_log_str(ext, " mode="); pogo_log_dec(ext, (int64_t)mode);
                    if (po.got_fw_ver) { pogo_log_str(ext, " fw="); pogo_log_str(ext, po.fw_ver); }
                    pogo_log_str(ext, " hdr="); pogo_log_hex(ext, rx[0], 2);
                    pogo_log_str(ext, ","); pogo_log_hex(ext, rx[2], 2);
                    pogo_log_str(ext, ","); pogo_log_hex(ext, rx[3], 2);
                    pogo_log_str(ext, "\r\n");
                    pogo_log_flush(ext);
                    break;
                }
            }
            pogo_log_str(ext, "probe try="); pogo_log_dec(ext, (int64_t)attempt);
            pogo_log_str(ext, " mode="); pogo_log_dec(ext, (int64_t)mode);
            pogo_log_str(ext, " wrc="); pogo_log_dec(ext, wrc);
            pogo_log_str(ext, " rrc="); pogo_log_dec(ext, rrc);
            pogo_log_str(ext, " abrt="); pogo_log_hex(ext, ext->LastAbrtSrc, 4);
            pogo_log_str(ext, " st="); pogo_log_hex(ext, ext->LastI2cSt, 4);
            pogo_log_str(ext, " flr="); pogo_log_hex(ext, ext->LastI2cFlr, 8);
            pogo_log_str(ext, " b0..3="); pogo_log_hex(ext, rx[0], 2); pogo_log_str(ext, ",");
            pogo_log_hex(ext, rx[1], 2); pogo_log_str(ext, ",");
            pogo_log_hex(ext, rx[2], 2); pogo_log_str(ext, ",");
            pogo_log_hex(ext, rx[3], 2); pogo_log_str(ext, "\r\n");
            pogo_log_flush(ext);
        } else {
            pogo_log_str(ext, "probe try="); pogo_log_dec(ext, (int64_t)attempt);
            pogo_log_str(ext, " mode="); pogo_log_dec(ext, (int64_t)mode);
            pogo_log_str(ext, " wrc="); pogo_log_dec(ext, wrc);
            pogo_log_str(ext, " abrt="); pogo_log_hex(ext, ext->LastAbrtSrc, 4);
            pogo_log_str(ext, " st="); pogo_log_hex(ext, ext->LastI2cSt, 4);
            pogo_log_str(ext, "\r\n");
            pogo_log_flush(ext);
        }
        pogo_sleep_ms(100);
    }
    pogo_send_screen_on(ext);
    pogo_sleep_ms(20);
    pogo_send_backlight(ext, 60u);

    /* 4. Main Event Loop: poll rising-edge IRQ (plus fallback 16ms poll when idle) */
    uint64_t last_stat_ms = pogo_now_ms(ext);
    uint64_t last_act_ms  = last_stat_ms;
    uint32_t pkt_ok = 0u, kb_cnt = 0u, tp_cnt = 0u, ms_cnt = 0u, err_cnt = 0u, consec_err = 0u;
    uint32_t logged_tp = 0u, logged_kb = 0u;
    while (!__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) {
        uint64_t now = pogo_now_ms(ext);
        int irq = pogo_irq_pending(ext);
        if (irq != 0) {
            uint8_t rx[68];
            o1_memzero(rx, sizeof(rx));
            int rrc = pogo_i2c_read68(ext, rx);
            if (rrc == 0) {
                consec_err = 0u;
                POGO_PARSE_OUT po;
                if (pogo_parse_rx68(rx, pogo_scan_time_100us(ext), &ext->Connected, &po)) {
                    pkt_ok++;
                    last_act_ms = now;
                    for (uint32_t i = 0; i < po.report_count; ++i) {
                        uint8_t rid = po.reports[i].data[0];
                        if (rid == POGO_RID_KEYBOARD) {
                            kb_cnt++;
                            if (logged_kb < 6u) {
                                pogo_log_str(ext, "KB mod="); pogo_log_hex(ext, po.reports[i].data[1], 2);
                                pogo_log_str(ext, " k0="); pogo_log_hex(ext, po.reports[i].data[3], 2);
                                pogo_log_str(ext, "\r\n"); pogo_log_flush(ext); logged_kb++;
                            }
                        } else if (rid == POGO_RID_TOUCHPAD) {
                            tp_cnt++;
                        } else if (rid == POGO_RID_MOUSE) {
                            ms_cnt++;
                        }
                        pogo_deliver_report(ext, &po.reports[i]);
                    }
                    if (po.got_tp_raw && logged_tp < 4u) {
                        pogo_log_str(ext, "TP_RAW btn="); pogo_log_hex(ext, po.tp_raw[1], 2);
                        pogo_log_str(ext, " f0="); pogo_log_hex(ext, po.tp_raw[2], 2);
                        pogo_log_str(ext, " id="); pogo_log_dec(ext, po.tp_raw[3]);
                        uint16_t tx = (uint16_t)(po.tp_raw[6] | ((uint16_t)po.tp_raw[7] << 8));
                        uint16_t ty = (uint16_t)(po.tp_raw[8] | ((uint16_t)po.tp_raw[9] << 8));
                        pogo_log_str(ext, " xy=("); pogo_log_dec(ext, tx);
                        pogo_log_str(ext, ","); pogo_log_dec(ext, ty);
                        pogo_log_str(ext, ") cnt="); pogo_log_dec(ext, po.tp_raw[26]);
                        pogo_log_str(ext, "\r\n"); pogo_log_flush(ext); logged_tp++;
                    }
                    if (po.got_attach) {
                        pogo_log_str(ext, "ATTACH st="); pogo_log_hex(ext, po.attach_byte, 2);
                        pogo_log_str(ext, " conn="); pogo_log_dec(ext, ext->Connected);
                        pogo_log_str(ext, "\r\n"); pogo_log_flush(ext);
                        if (ext->Connected) {
                            pogo_send_screen_on(ext);
                            pogo_send_backlight(ext, 60u);
                        }
                    }
                }
            } else {
                err_cnt++;
                if (++consec_err >= 8u) {
                    consec_err = 0u;
                    pogo_log_str(ext, "I2C err burst -> reset\r\n"); pogo_log_flush(ext);
                    pogo_hard_reset(ext);
                    pogo_send_screen_on(ext);
    pogo_sleep_ms(20);
    pogo_send_backlight(ext, 60u);
                }
            }
        } else {
            pogo_sleep_ms((now < last_act_ms + 500ULL) ? 1u : 4u);
        }

        if (now >= last_stat_ms + 10000ULL) {
            last_stat_ms = now;
            pogo_log_str(ext, "STAT probed="); pogo_log_dec(ext, probed);
            pogo_log_str(ext, " conn="); pogo_log_dec(ext, ext->Connected);
            pogo_log_str(ext, " pkt="); pogo_log_dec(ext, (int64_t)pkt_ok);
            pogo_log_str(ext, " kb="); pogo_log_dec(ext, (int64_t)kb_cnt);
            pogo_log_str(ext, " tp="); pogo_log_dec(ext, (int64_t)tp_cnt);
            pogo_log_str(ext, " ms="); pogo_log_dec(ext, (int64_t)ms_cnt);
            pogo_log_str(ext, " err="); pogo_log_dec(ext, (int64_t)err_cnt);
            pogo_log_str(ext, " hid=(rd="); pogo_log_dec(ext, (int64_t)ext->HidReadIrpCnt);
            pogo_log_str(ext, ",dlv="); pogo_log_dec(ext, (int64_t)ext->HidDeliverCnt);
            pogo_log_str(ext, ",feat="); pogo_log_dec(ext, (int64_t)ext->HidFeatCnt);
            pogo_log_str(ext, ")\r\n");
            pogo_log_flush(ext);
        }
    }

done:
    if (ext->SpmiRegs)     { MmUnmapIoSpace((PVOID)ext->SpmiRegs, 0x1000u);     ext->SpmiRegs = NULL; }
    if (ext->LpisGpioBase) { MmUnmapIoSpace(ext->LpisGpioBase, 0x1000u);        ext->LpisGpioBase = NULL; ext->LpisGpio1 = NULL; }
    if (ext->LpisIoc)      { MmUnmapIoSpace((PVOID)ext->LpisIoc, 0x1000u);      ext->LpisIoc = NULL; }
    if (ext->LpisIom)      { MmUnmapIoSpace((PVOID)ext->LpisIom, 0x1000u);      ext->LpisIom = NULL; }
    if (ext->PeriCrg)      { MmUnmapIoSpace((PVOID)ext->PeriCrg, 0x1000u);      ext->PeriCrg = NULL; }
    if (ext->I2cRegs)      { MmUnmapIoSpace((PVOID)ext->I2cRegs, 0x1000u);      ext->I2cRegs = NULL; }
    if (ext->PeriGpio0)    { MmUnmapIoSpace((PVOID)ext->PeriGpio0, 0x1000u);    ext->PeriGpio0 = NULL; }
    if (ext->PeriIom)      { MmUnmapIoSpace((PVOID)ext->PeriIom, 0x1000u);      ext->PeriIom = NULL; }
    if (ext->PerilIoc)     { MmUnmapIoSpace((PVOID)ext->PerilIoc, 0x1000u);     ext->PerilIoc = NULL; }
    if (ext->PerirIoc)     { MmUnmapIoSpace((PVOID)ext->PerirIoc, 0x1000u);     ext->PerirIoc = NULL; }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------- WDM / HIDClass Dispatch ---------- */

static void pogo_skip_and_pass(DEVICE_OBJECT *dev, IRP *irp)
{
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
    (void)dev;
}

static NTSTATUS pogo_pass_through(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    pogo_skip_and_pass(dev, irp);
    return IofCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS pogo_dispatch_power(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    pogo_skip_and_pass(dev, irp);
    return PoCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS pogo_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx)
{
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return (NTSTATUS)0xC0000016;
}

static NTSTATUS pogo_forward_sync(DEVICE_OBJECT *lower, IRP *irp)
{
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0u;
    nxt->CompletionRoutine = pogo_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void pogo_stop_worker(O1_POGO_EXT *ext)
{
    __atomic_store_n(&ext->StopFlag, 1, __ATOMIC_RELEASE);
    if (ext->WorkerThreadObj) {
        KeWaitForSingleObject(ext->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(ext->WorkerThreadObj);
        ext->WorkerThreadObj = NULL;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    IRP *to_cancel[POGO_PENDING_IRP_MAX];
    uint32_t n = 0u;
    for (uint32_t i = 0; i < ext->PendingCount; ++i) {
        IRP *irp = ext->PendingIrps[i];
        if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) to_cancel[n++] = irp;
    }
    ext->PendingCount = 0u;
    KeReleaseSpinLock(&ext->Lock, irql);
    for (uint32_t i = 0; i < n; ++i) {
        to_cancel[i]->IoStatus.Status = STATUS_CANCELLED;
        to_cancel[i]->IoStatus.Information = 0;
        IofCompleteRequest(to_cancel[i], IO_NO_INCREMENT);
    }
}

static NTSTATUS pogo_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_POGO_EXT *ext = (O1_POGO_EXT *)hde->MiniDeviceExtension;
    UCHAR minor = irp->Tail.Overlay.CurrentStackLocation->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = pogo_forward_sync(hde->NextDeviceObject, irp);
        if (NT_SUCCESS(st) && !ext->WorkerThreadObj) {
            __atomic_store_n(&ext->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            st = PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, o1_pogo_worker, ext);
            if (NT_SUCCESS(st)) {
                (void)ObReferenceObjectByHandle(th, 0x001F03FFu, NULL, 0, &ext->WorkerThreadObj, NULL);
                ZwClose(th);
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_REMOVE_DEVICE) {
        pogo_stop_worker(ext);
        if (minor == IRP_MN_REMOVE_DEVICE && ext->SpmiFfaEventHandle) {
            ZwClose(ext->SpmiFfaEventHandle);
            ext->SpmiFfaEventHandle = NULL;
            ext->SpmiFfaEvent = NULL;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        return pogo_pass_through(dev, irp);
    }
    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        return pogo_pass_through(dev, irp);
    }
    return pogo_pass_through(dev, irp);
}

static NTSTATUS pogo_dispatch_internal_ioctl(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_POGO_EXT *ext = (O1_POGO_EXT *)hde->MiniDeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        __atomic_fetch_add(&ext->HidDescCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < sizeof(HID_DESCRIPTOR)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DESCRIPTOR hd;
            o1_memzero(&hd, sizeof(hd));
            hd.bLength = sizeof(HID_DESCRIPTOR);
            hd.bDescriptorType = 0x21u;
            hd.bcdHID = 0x0111u;
            hd.bNumDescriptors = 1u;
            hd.DescriptorList[0].bReportType = 0x22u;
            hd.DescriptorList[0].wReportLength = (USHORT)sizeof(g_o1pogo_report_desc);
            o1_memcpy(irp->UserBuffer, &hd, sizeof(hd));
            info = sizeof(hd);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        __atomic_fetch_add(&ext->HidRdescCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < sizeof(g_o1pogo_report_desc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1_memcpy(irp->UserBuffer, g_o1pogo_report_desc, sizeof(g_o1pogo_report_desc));
            info = sizeof(g_o1pogo_report_desc);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (!irp->UserBuffer || out_len < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DEVICE_ATTRIBUTES attr;
            o1_memzero(&attr, sizeof(attr));
            attr.Size = sizeof(attr);
            attr.VendorID = 0x15D9u;  /* Xiaomi / Nanosic */
            attr.ProductID = 0x8030u; /* WN8030 */
            attr.VersionNumber = 0x0100u;
            o1_memcpy(irp->UserBuffer, &attr, sizeof(attr));
            info = sizeof(attr);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_STRING: {
        ULONG sid = (ULONG)((ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFu);
        const WCHAR *ws = L"Xiaomi Pad 7S Pro POGO Keyboard";
        if (sid == HID_STRING_ID_IMANUFACTURER) ws = L"Xiaomi / Nanosic";
        else if (sid == HID_STRING_ID_IPRODUCT) ws = L"Xiaomi Pad 7S Pro Magnetic Keyboard & Touchpad";
        else if (sid == HID_STRING_ID_ISERIALNUMBER) ws = L"XRNG8030-0001";
        size_t wlen = 0; while (ws[wlen]) ++wlen;
        size_t bytes = (wlen + 1u) * sizeof(WCHAR);
        if (!irp->UserBuffer || out_len < bytes) st = STATUS_BUFFER_TOO_SMALL;
        else { o1_memcpy(irp->UserBuffer, ws, bytes); info = bytes; st = STATUS_SUCCESS; }
        break;
    }

    case IOCTL_HID_GET_FEATURE: {
        __atomic_fetch_add(&ext->HidFeatCnt, 1u, __ATOMIC_RELAXED);
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer) { st = STATUS_INVALID_PARAMETER; break; }
        pogo_log_str(ext, "GET_FEAT rid="); pogo_log_hex(ext, pkt->reportId, 2);
        pogo_log_str(ext, " len="); pogo_log_dec(ext, pkt->reportBufferLen); pogo_log_str(ext, "\r\n");
        if (pkt->reportId == POGO_RID_FEAT_MAX && pkt->reportBufferLen >= 2u) {
            pkt->reportBuffer[0] = POGO_RID_FEAT_MAX;
            pkt->reportBuffer[1] = 0x03u; /* Contact Count Max=3, Pad Type=0 (Clickpad) */
            info = 2u; st = STATUS_SUCCESS;
        } else if (pkt->reportId == POGO_RID_FEAT_MODE && pkt->reportBufferLen >= 2u) {
            pkt->reportBuffer[0] = POGO_RID_FEAT_MODE;
            pkt->reportBuffer[1] = ext->InputMode;
            info = 2u; st = STATUS_SUCCESS;
        } else if (pkt->reportId == POGO_RID_FEAT_SEL && pkt->reportBufferLen >= 2u) {
            pkt->reportBuffer[0] = POGO_RID_FEAT_SEL;
            pkt->reportBuffer[1] = ext->SelRepFlags;
            info = 2u; st = STATUS_SUCCESS;
        } else if (pkt->reportId == POGO_RID_FEAT_CERT && pkt->reportBufferLen >= 257u) {
            /* Full 256-byte Microsoft Precision Touchpad default THQA certification blob */
            static const uint8_t kPtpThqaBlob[256] = {
                0xFC,0x28,0xFE,0x84,0x40,0xCB,0x9A,0x87,0x0D,0xBE,0x57,0x3C,0xB6,0x70,0x09,0x88,
                0x07,0x97,0x2D,0x2B,0xE3,0x38,0x34,0xB6,0x6C,0xED,0xB0,0xF7,0xE5,0x9C,0xF6,0xC2,
                0x2E,0x84,0x1B,0xE8,0xB4,0x51,0x78,0x43,0x1F,0x28,0x4B,0x7C,0x2D,0x53,0xAF,0xFC,
                0x47,0x70,0x61,0x58,0x43,0xEC,0x7C,0x16,0xCC,0xDF,0x98,0xC1,0xED,0x3D,0xE7,0x8A,
                0xA7,0x9B,0x40,0x55,0x75,0x36,0xBD,0xAD,0xAD,0xF5,0xF5,0x8B,0x41,0x09,0x2C,0x2B,
                0xD5,0xE3,0xA3,0x44,0x12,0xF7,0xFF,0x41,0x6C,0x74,0x35,0x74,0x36,0x5B,0x32,0xB7,
                0x66,0x18,0xE1,0x6C,0xA1,0xA3,0xE4,0xDA,0x8E,0x44,0x84,0x36,0x59,0xF9,0x38,0xAD,
                0x78,0x2B,0xDC,0x57,0xE9,0x5C,0x57,0x73,0xAD,0xFA,0xFD,0x41,0xDD,0xAD,0xDF,0x6F,
                0x7B,0x97,0xD4,0x7B,0xA1,0x9D,0xE9,0xBD,0x65,0x60,0x87,0x8B,0x9B,0xBD,0xFB,0x3C,
                0x5B,0xD6,0x14,0x6B,0xFA,0x3E,0xDA,0xCC,0xD2,0xE8,0xCB,0x20,0xFA,0xAA,0x5E,0x33,
                0x5F,0x6A,0xBB,0x38,0xE9,0xFC,0x9E,0x66,0xFA,0x97,0x2F,0xE3,0x87,0xCB,0xAA,0xFA,
                0x9F,0x7C,0xA5,0xD8,0xE8,0xCC,0xF6,0x18,0x88,0x8B,0xFB,0xB6,0x4C,0xFA,0xDF,0x36,
                0xBC,0x5A,0x9E,0xE4,0x53,0xDD,0xA9,0xBC,0x6C,0x56,0x2F,0xEC,0x8B,0xAE,0x7A,0x47,
                0xB3,0xC3,0xCA,0x7E,0x42,0x34,0x3D,0xAB,0x6E,0x2A,0xD5,0xD4,0xE5,0x6E,0x3F,0x79,
                0xB2,0x8A,0xC7,0xEA,0xD6,0xDD,0xBC,0x75,0x43,0xB8,0x3A,0xDD,0x06,0xFA,0x2E,0xF9,
                0xFA,0xCC,0x37,0x02,0x3F,0xAC,0x59,0x6D,0xE0,0x37,0x71,0xB2,0x1B,0x34,0xF4,0xD1
            };
            pkt->reportBuffer[0] = POGO_RID_FEAT_CERT;
            o1_memcpy(pkt->reportBuffer + 1u, kPtpThqaBlob, sizeof(kPtpThqaBlob));
            info = 257u; st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }

    case IOCTL_HID_SET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (pkt && pkt->reportBuffer && pkt->reportBufferLen >= 2u) {
            pogo_log_str(ext, "SET_FEAT rid="); pogo_log_hex(ext, pkt->reportId, 2);
            pogo_log_str(ext, " val="); pogo_log_hex(ext, pkt->reportBuffer[1], 2); pogo_log_str(ext, "\r\n");
            if (pkt->reportId == POGO_RID_FEAT_MODE) ext->InputMode = pkt->reportBuffer[1];
            else if (pkt->reportId == POGO_RID_FEAT_SEL) ext->SelRepFlags = pkt->reportBuffer[1];
            info = pkt->reportBufferLen;
        }
        st = STATUS_SUCCESS;
        break;
    }

    case IOCTL_HID_WRITE_REPORT:
    case IOCTL_HID_SET_OUTPUT_REPORT:
    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    case IOCTL_HID_READ_REPORT: {
        __atomic_fetch_add(&ext->HidReadIrpCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < POGO_LEN_TOUCHPAD) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        if (ext->RingCount > 0u) {
            POGO_REPORT rep = ext->Ring[ext->RingHead];
            ext->RingHead = (ext->RingHead + 1u) % POGO_REPORT_Q_SIZE;
            ext->RingCount--;
            KeReleaseSpinLock(&ext->Lock, irql);
            o1_memcpy(irp->UserBuffer, rep.data, rep.len);
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
            info = rep.len;
            st = STATUS_SUCCESS;
            break;
        }
        if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE) || ext->PendingCount >= POGO_PENDING_IRP_MAX) {
            KeReleaseSpinLock(&ext->Lock, irql);
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        sp->Control |= 0x01u;
        __atomic_store_n(&irp->CancelRoutine, pogo_cancel_read_irp, __ATOMIC_RELEASE);
        if (irp->Cancel) {
            if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
                KeReleaseSpinLock(&ext->Lock, irql);
                st = STATUS_CANCELLED;
                break;
            }
        }
        ext->PendingIrps[ext->PendingCount++] = irp;
        KeReleaseSpinLock(&ext->Lock, irql);
        return STATUS_PENDING;
    }

    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS pogo_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *fdo)
{
    (void)drv;
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)fdo->DeviceExtension;
    O1_POGO_EXT *ext = (O1_POGO_EXT *)hde->MiniDeviceExtension;
    o1_memzero(ext, sizeof(*ext));
    KeInitializeSpinLock(&ext->Lock);
    ext->Fdo = fdo;
    ext->LowerDevice = hde->NextDeviceObject;
    ext->InputMode = 3u;   /* PTP */
    ext->SelRepFlags = 3u; /* Surface + Button enabled */
    ext->QpcStart = KeQueryPerformanceCounter(&ext->QpcFreq);

    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->SpmiFfaEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SpmiFfaEventHandle);

    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void pogo_unload(DRIVER_OBJECT *drv) { (void)drv; }

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) DriverObject->MajorFunction[i] = pogo_pass_through;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = pogo_dispatch_internal_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = pogo_dispatch_pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = pogo_dispatch_power;
    DriverObject->DriverExtension->AddDevice                    = pogo_add_device;
    DriverObject->DriverUnload                                  = pogo_unload;

    HID_MINIDRIVER_REGISTRATION reg;
    o1_memzero(&reg, sizeof(reg));
    reg.Revision            = 1u;
    reg.DriverObject        = DriverObject;
    reg.RegistryPath        = RegistryPath;
    reg.DeviceExtensionSize = sizeof(O1_POGO_EXT);
    reg.DevicesArePolled    = 0u;
    return HidRegisterMinidriver(&reg);
}

#endif /* O1POGO_HOST_TEST */
