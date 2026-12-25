/*
 * o1btctl.c — Freestanding ARM64 Windows CLI utility for o1bt.sys
 *             (XRING O1 MT6639 Bluetooth control, HCI passthrough, BTHX probe,
 *              BLE/Classic scanning & pairing preparation).
 *
 * Imports ONLY from kernel32.dll (zero CRT / zero WinSDK dependency).
 */

#include <stddef.h>
#include <stdint.h>
#include "o1bt_ioctl.h"

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WCHAR;

#define INVALID_HANDLE_VALUE    ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE       ((DWORD)-11)
#define GENERIC_READ            0x80000000u
#define GENERIC_WRITE           0x40000000u
#define FILE_SHARE_READ         0x00000001u
#define FILE_SHARE_WRITE        0x00000002u
#define OPEN_EXISTING           3u
#define FILE_ATTRIBUTE_NORMAL   0x00000080u

__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite, DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, void *lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode, void *lpInBuffer, DWORD nInBufferSize, void *lpOutBuffer, DWORD nOutBufferSize, DWORD *lpBytesReturned, void *lpOverlapped);
__declspec(dllimport) BOOL   CloseHandle(HANDLE hObject);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) void   Sleep(DWORD dwMilliseconds);
__declspec(dllimport) const char *GetCommandLineA(void);
__declspec(dllimport) void   ExitProcess(uint32_t uExitCode);

void *memset(void *dst, int c, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)c;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

static HANDLE g_stdout = NULL;

static size_t c_strlen(const char *s)
{
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

static int c_streq(const char *a, const char *b)
{
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a; ++b;
    }
    return (*a == '\0' && *b == '\0');
}

static void put_str(const char *s)
{
    if (!g_stdout || !s) return;
    DWORD written = 0;
    WriteFile(g_stdout, s, (DWORD)c_strlen(s), &written, NULL);
}

static void put_char(char c)
{
    if (!g_stdout) return;
    DWORD written = 0;
    WriteFile(g_stdout, &c, 1u, &written, NULL);
}

static void put_u32(uint32_t v)
{
    char buf[16];
    int n = 0;
    if (v == 0u) buf[n++] = '0';
    else { while (v > 0u) { buf[n++] = (char)('0' + (v % 10u)); v /= 10u; } }
    while (n > 0) put_char(buf[--n]);
}

static void put_i32(int32_t v)
{
    if (v < 0) { put_char('-'); put_u32((uint32_t)(-(int64_t)v)); }
    else put_u32((uint32_t)v);
}

static void put_hex2(uint8_t b)
{
    static const char hx[] = "0123456789ABCDEF";
    put_char(hx[(b >> 4) & 0xFu]);
    put_char(hx[b & 0xFu]);
}

static void put_hex32(uint32_t v)
{
    put_str("0x");
    for (int s = 28; s >= 0; s -= 4) {
        static const char hx[] = "0123456789ABCDEF";
        put_char(hx[(v >> s) & 0xFu]);
    }
}

static void put_bdaddr(const uint8_t a[6])
{
    for (int i = 5; i >= 0; --i) {
        put_hex2(a[i]);
        if (i > 0) put_char(':');
    }
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static uint32_t parse_u32(const char *s, uint32_t def_val)
{
    if (!s || !*s) return def_val;
    uint32_t v = 0u;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint32_t)(*s - '0');
        ++s;
    }
    return v;
}

static size_t parse_hex_bytes(const char *hex, uint8_t *out, size_t cap)
{
    size_t n = 0u;
    while (*hex && n < cap) {
        while (*hex == ' ' || *hex == ':' || *hex == '-' || *hex == ',') ++hex;
        if (!*hex) break;
        int hi = hex_nibble(hex[0]);
        int lo = hex[1] ? hex_nibble(hex[1]) : -1;
        if (hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

static const char *state_name(uint32_t st)
{
    switch (st) {
    case O1BT_STATE_OFF:        return "OFF";
    case O1BT_STATE_CONNV3_ON:  return "CONNV3_ON";
    case O1BT_STATE_UART_READY: return "UART_READY";
    case O1BT_STATE_FW_LOADING: return "FW_LOADING";
    case O1BT_STATE_READY:      return "READY";
    case O1BT_STATE_SCANNING:   return "SCANNING";
    case O1BT_STATE_PAIRABLE:   return "PAIRABLE";
    case O1BT_STATE_ERROR:      return "ERROR";
    default:                    return "UNKNOWN";
    }
}

static HANDLE open_bt_device(void)
{
    HANDLE h = CreateFileW(O1BT_DEVICE_PATH_W, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        put_str("[ERR] Failed to open \\\\.\\O1Bt (GetLastError=");
        put_u32(GetLastError());
        put_str(")\r\n");
    }
    return h;
}

static int cmd_status(HANDLE h)
{
    O1BT_STATUS s;
    memset(&s, 0, sizeof(s));
    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_O1BT_GET_STATUS, NULL, 0, &s, sizeof(s), &got, NULL)) {
        put_str("[ERR] IOCTL_O1BT_GET_STATUS failed err=");
        put_u32(GetLastError()); put_str("\r\n");
        return 1;
    }
    put_str("O1BT Status (ABI v"); put_u32(s.abi_version); put_str("):\r\n");
    put_str("  Target Device : ");
    put_str(s.target_device == O1BT_TARGET_ID_DIJUN ? "dijun (Xiaomi 15S Pro)" : "jinghu (Xiaomi Pad 7 Ultra)");
    put_str("\r\n  State         : "); put_str(state_name(s.state));
    put_str(" ("); put_str(s.detail); put_str(")\r\n");
    put_str("  Connsys v3    : powered="); put_u32(s.connv3_powered);
    put_str(" shared_wifi="); put_u32(s.connv3_shared_wifi);
    put_str(" host_wake(GPIO37)="); put_u32(s.host_wake_level); put_str("\r\n");
    put_str("  UART3         : ready="); put_u32(s.uart_ready);
    put_str(" baud="); put_u32(s.uart_baudrate);
    put_str(" hw_flow="); put_u32(s.uart_hw_flow); put_str("\r\n");
    put_str("  MT6639 FW     : loaded="); put_u32(s.fw_loaded);
    put_str(" sections="); put_u32(s.fw_sections_loaded);
    put_str(" build="); put_str(s.fw_build_date[0] ? s.fw_build_date : "(none)"); put_str("\r\n");
    put_str("  HCI / BTHX    : hci_ver="); put_u32(s.hci_version);
    put_str(" mfg="); put_hex32(s.manufacturer_id);
    put_str(" bthx_active="); put_u32(s.bthx_active);
    put_str(" pairable="); put_u32(s.pairable); put_str("\r\n");
    put_str("  BD_ADDR       : ");
    if (s.bd_addr_valid) put_bdaddr(s.bd_addr); else put_str("(unread)");
    put_str("\r\n  Scan / Stats  : scan_mode="); put_u32(s.scan_active);
    put_str(" devices="); put_u32(s.discovered_count);
    put_str(" tx="); put_u32(s.tx_packets);
    put_str(" rx="); put_u32(s.rx_packets);
    put_str(" err="); put_u32(s.rx_errors); put_str("\r\n");
    return 0;
}

static int cmd_hci_raw(HANDLE h, const uint8_t *tx, uint32_t tx_len, uint8_t expect_evt, uint16_t timeout_ms)
{
    O1BT_HCI_XFER_REQ req;
    O1BT_HCI_XFER_RESP resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.pkt_type   = HCI_H4_TYPE_CMD;
    req.expect_evt = expect_evt;
    req.timeout_ms = timeout_ms;
    req.tx_len     = tx_len;
    memcpy(req.tx_data, tx, tx_len);

    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_O1BT_HCI_XFER, &req, sizeof(req), &resp, sizeof(resp), &got, NULL)) {
        put_str("[ERR] IOCTL_O1BT_HCI_XFER failed err="); put_u32(GetLastError()); put_str("\r\n");
        return 1;
    }
    put_str("HCI_XFER status="); put_u32(resp.status);
    put_str(" type="); put_hex2(resp.pkt_type);
    put_str(" evt="); put_hex2(resp.evt_code);
    put_str(" len="); put_u32(resp.rx_len); put_str(" data=");
    for (uint16_t i = 0; i < resp.rx_len; ++i) {
        put_hex2(resp.rx_data[i]);
        if (i + 1u < resp.rx_len) put_char(' ');
    }
    put_str("\r\n");
    return (resp.status == 0u) ? 0 : 1;
}

static int cmd_devices(HANDLE h)
{
    O1BT_DEVICE_LIST dl;
    memset(&dl, 0, sizeof(dl));
    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_O1BT_GET_DEVICES, NULL, 0, &dl, sizeof(dl), &got, NULL)) {
        put_str("[ERR] IOCTL_O1BT_GET_DEVICES failed err="); put_u32(GetLastError()); put_str("\r\n");
        return 1;
    }
    put_str("Discovered Bluetooth Devices: "); put_u32(dl.count); put_str("\r\n");
    for (uint32_t i = 0; i < dl.count && i < O1BT_MAX_DISCOVERED_DEVS; ++i) {
        const O1BT_DEVICE_ENTRY *e = &dl.items[i];
        put_str("  ["); put_u32(i); put_str("] ");
        put_bdaddr(e->addr);
        put_str(e->addr_type == 0xFFu ? " [BR/EDR]" : (e->addr_type ? " [BLE-RND]" : " [BLE-PUB]"));
        put_str(" RSSI="); put_i32((int32_t)e->rssi); put_str("dBm");
        put_str(" seen="); put_u32(e->seen_count);
        if (e->name_len > 0u) {
            put_str(" name=\""); put_str(e->name); put_str("\"");
        }
        put_str("\r\n");
    }
    return 0;
}

static int cmd_bthx_test(HANDLE h)
{
    O1BT_BTHX_VERSION ver;
    O1BT_BTHX_CAPABILITIES cap;
    memset(&ver, 0, sizeof(ver));
    memset(&cap, 0, sizeof(cap));
    DWORD got = 0;
    if (!DeviceIoControl(h, IOCTL_BTHX_GET_VERSION, NULL, 0, &ver, sizeof(ver), &got, NULL)) {
        put_str("[ERR] IOCTL_BTHX_GET_VERSION failed err="); put_u32(GetLastError()); put_str("\r\n");
        return 1;
    }
    if (!DeviceIoControl(h, IOCTL_BTHX_SET_VERSION, &ver, sizeof(ver), NULL, 0, &got, NULL)) {
        put_str("[ERR] IOCTL_BTHX_SET_VERSION failed err="); put_u32(GetLastError()); put_str("\r\n");
        return 1;
    }
    if (!DeviceIoControl(h, IOCTL_BTHX_QUERY_CAPABILITIES, NULL, 0, &cap, sizeof(cap), &got, NULL)) {
        put_str("[ERR] IOCTL_BTHX_QUERY_CAPABILITIES failed err="); put_u32(GetLastError()); put_str("\r\n");
        return 1;
    }
    put_str("[OK] BTHX Transport Negotiated: ver="); put_hex32(ver.Version);
    put_str(" max_acl="); put_u32(cap.MaxAclTransferInSize);
    put_str(" sco="); put_u32(cap.ScoSupport);
    put_str(" sco_ch="); put_u32(cap.MaxScoChannels);
    put_str(" idle="); put_u32(cap.IsDeviceIdleCapable);
    put_str(" wake="); put_u32(cap.IsDeviceWakeCapable); put_str("\r\n");
    return 0;
}

static void print_usage(void)
{
    put_str(
        "o1btctl — XRING O1 MT6639 Bluetooth Control Utility\r\n"
        "Usage: o1btctl <command> [args]\r\n"
        "  --status                Show Connsys v3 / UART3 / MT6639 FW / HCI / BTHX status\r\n"
        "  --power-on              Power on Connsys v3 (Wi-Fi safe) & init DW-APB UART3\r\n"
        "  --power-off             Hold BT_RST_N low (preserves shared Wi-Fi Connsys rail)\r\n"
        "  --load-fw               Load BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin & init HCI\r\n"
        "  --cold-cycle            Opt-in diag: Android connv3 cold PMIC_EN cycle + load-fw (drops Wi-Fi)\r\n"
        "  --reset                 Send HCI_Reset (0x0C03)\r\n"
        "  --bdaddr                Send HCI_Read_BD_ADDR (0x1009)\r\n"
        "  --scan [ble|classic|dual] [wait_ms]\r\n"
        "                          Start discovery scan (default: ble, 3000ms wait)\r\n"
        "  --stop-scan             Stop active discovery scan\r\n"
        "  --devices               List discovered BT/BLE devices\r\n"
        "  --pairable [on|off]     Enable/disable SSP + Inquiry/Page scan for pairing\r\n"
        "  --hci <hex_bytes>       Send raw HCI command bytes (e.g. 030C00 for HCI_Reset)\r\n"
        "  --bthx-test             Verify Windows IOCTL_BTHX_* transport negotiation\r\n"
        "  --selftest              Run status + BTHX + HCI_Reset + Read_BD_ADDR check\r\n"
    );
}

static int parse_args(char *cmdline, char *argv[], int max_args)
{
    int argc = 0;
    char *p = cmdline;
    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '"') {
            ++p;
            argv[argc++] = p;
            while (*p && *p != '"') ++p;
            if (*p == '"') *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') ++p;
            if (*p) *p++ = '\0';
        }
    }
    return argc;
}

void o1btctl_main(void)
{
    g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);

    static char cmd_copy[1024];
    const char *raw = GetCommandLineA();
    size_t rlen = c_strlen(raw);
    if (rlen >= sizeof(cmd_copy)) rlen = sizeof(cmd_copy) - 1u;
    memcpy(cmd_copy, raw, rlen);
    cmd_copy[rlen] = '\0';

    char *argv[16];
    int argc = parse_args(cmd_copy, argv, 16);
    if (argc < 2 || c_streq(argv[1], "--help") || c_streq(argv[1], "-h")) {
        print_usage();
        ExitProcess(0);
    }

    HANDLE h = open_bt_device();
    if (h == INVALID_HANDLE_VALUE) ExitProcess(2);

    int rc = 0;
    DWORD got = 0;
    if (c_streq(argv[1], "--status")) {
        rc = cmd_status(h);
    } else if (c_streq(argv[1], "--power-on")) {
        rc = DeviceIoControl(h, IOCTL_O1BT_POWER_ON, NULL, 0, NULL, 0, &got, NULL) ? 0 : 1;
        put_str(rc == 0 ? "[OK] Power-on complete\r\n" : "[ERR] Power-on failed\r\n");
    } else if (c_streq(argv[1], "--power-off")) {
        rc = DeviceIoControl(h, IOCTL_O1BT_POWER_OFF, NULL, 0, NULL, 0, &got, NULL) ? 0 : 1;
        put_str(rc == 0 ? "[OK] BT powered off (Wi-Fi Connsys rail preserved)\r\n" : "[ERR] Power-off failed\r\n");
    } else if (c_streq(argv[1], "--load-fw")) {
        rc = DeviceIoControl(h, IOCTL_O1BT_LOAD_FW, NULL, 0, NULL, 0, &got, NULL) ? 0 : 1;
        put_str(rc == 0 ? "[OK] MT6639 firmware loaded & HCI initialized\r\n" : "[ERR] FW load failed\r\n");
        (void)cmd_status(h);
    } else if (c_streq(argv[1], "--cold-cycle")) {
        rc = DeviceIoControl(h, IOCTL_O1BT_COLD_CYCLE, NULL, 0, NULL, 0, &got, NULL) ? 0 : 1;
        put_str(rc == 0 ? "[OK] Cold-cycle MT6639 FW loaded & HCI initialized\r\n" : "[ERR] Cold-cycle FW load failed\r\n");
        (void)cmd_status(h);
    } else if (c_streq(argv[1], "--reset")) {
        uint8_t cmd[3] = { 0x03u, 0x0Cu, 0x00u };
        rc = cmd_hci_raw(h, cmd, 3u, 0x0Eu, 1000u);
    } else if (c_streq(argv[1], "--bdaddr")) {
        uint8_t cmd[3] = { 0x09u, 0x10u, 0x00u };
        rc = cmd_hci_raw(h, cmd, 3u, 0x0Eu, 1000u);
    } else if (c_streq(argv[1], "--scan")) {
        O1BT_SCAN_REQ sr;
        memset(&sr, 0, sizeof(sr));
        sr.mode = O1BT_SCAN_MODE_BLE;
        sr.active_scan = 1u;
        sr.filter_duplicates = 1u;
        if (argc >= 3) {
            if (c_streq(argv[2], "classic"))   sr.mode = O1BT_SCAN_MODE_CLASSIC;
            else if (c_streq(argv[2], "dual")) sr.mode = O1BT_SCAN_MODE_DUAL;
        }
        uint32_t wait_ms = (argc >= 4) ? parse_u32(argv[3], 3000u) : 3000u;
        if (!DeviceIoControl(h, IOCTL_O1BT_START_SCAN, &sr, sizeof(sr), NULL, 0, &got, NULL)) {
            put_str("[ERR] START_SCAN failed\r\n");
            rc = 1;
        } else {
            put_str("[OK] Scanning for "); put_u32(wait_ms); put_str(" ms...\r\n");
            if (wait_ms > 0u) Sleep(wait_ms);
            (void)DeviceIoControl(h, IOCTL_O1BT_STOP_SCAN, NULL, 0, NULL, 0, &got, NULL);
            rc = cmd_devices(h);
        }
    } else if (c_streq(argv[1], "--stop-scan")) {
        rc = DeviceIoControl(h, IOCTL_O1BT_STOP_SCAN, NULL, 0, NULL, 0, &got, NULL) ? 0 : 1;
    } else if (c_streq(argv[1], "--devices")) {
        rc = cmd_devices(h);
    } else if (c_streq(argv[1], "--pairable")) {
        O1BT_PAIRABLE_REQ pr;
        pr.enable = (argc >= 3 && c_streq(argv[2], "off")) ? 0u : 1u;
        rc = DeviceIoControl(h, IOCTL_O1BT_SET_PAIRABLE, &pr, sizeof(pr), NULL, 0, &got, NULL) ? 0 : 1;
        put_str(rc == 0 ? "[OK] Pairable mode updated\r\n" : "[ERR] SET_PAIRABLE failed\r\n");
    } else if (c_streq(argv[1], "--hci") && argc >= 3) {
        uint8_t raw_tx[260];
        size_t n = parse_hex_bytes(argv[2], raw_tx, sizeof(raw_tx));
        if (n < 3u) {
            put_str("[ERR] Provide at least 3 hex bytes (opcode_lo opcode_hi plen)\r\n");
            rc = 1;
        } else {
            rc = cmd_hci_raw(h, raw_tx, (uint32_t)n, 0x0Eu, 1000u);
        }
    } else if (c_streq(argv[1], "--bthx-test")) {
        rc = cmd_bthx_test(h);
    } else if (c_streq(argv[1], "--selftest")) {
        rc |= cmd_status(h);
        rc |= cmd_bthx_test(h);
        uint8_t rst[3] = { 0x03u, 0x0Cu, 0x00u };
        uint8_t bda[3] = { 0x09u, 0x10u, 0x00u };
        rc |= cmd_hci_raw(h, rst, 3u, 0x0Eu, 1000u);
        rc |= cmd_hci_raw(h, bda, 3u, 0x0Eu, 1000u);
    } else {
        print_usage();
        rc = 1;
    }

    CloseHandle(h);
    ExitProcess((uint32_t)rc);
}
