/*
 * o1hallctl.c — Freestanding ARM64 Windows CLI & Verification Tool for o1hall.sys
 *               (kernel32.dll only, 0 CRT dependencies)
 *
 * Usage:
 *   o1hallctl.exe [status]
 *   o1hallctl.exe watch
 *   o1hallctl.exe config [close=0|1|2] [wake=0|1] [ignore-table=0|1] [debounce=<ms>] [cooldown=<ms>]
 *   o1hallctl.exe sim-dry | sim-open | sim-close | reset
 */

#include <stddef.h>
#include <stdint.h>

#include "o1hall_ioctl.h"

typedef int32_t  BOOL;
typedef uint8_t  BYTE;
typedef uint16_t WCHAR;
typedef uint32_t DWORD;
typedef uint32_t UINT;
typedef void    *HANDLE;

#define INVALID_HANDLE_VALUE    ((HANDLE)(intptr_t)-1)
#define GENERIC_READ            0x80000000U
#define GENERIC_WRITE           0x40000000U
#define FILE_SHARE_READ         0x00000001U
#define FILE_SHARE_WRITE        0x00000002U
#define OPEN_EXISTING           3U
#define FILE_ATTRIBUTE_NORMAL   0x80U
#define STD_OUTPUT_HANDLE       ((DWORD)-11)

__declspec(dllimport) WCHAR *GetCommandLineW(void);
__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                                         void *lpSecurityAttributes, DWORD dwCreationDisposition,
                                         DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite,
                                       DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode,
                                             void *lpInBuffer, DWORD nInBufferSize,
                                             void *lpOutBuffer, DWORD nOutBufferSize,
                                             DWORD *lpBytesReturned, void *lpOverlapped);
__declspec(dllimport) BOOL   CloseHandle(HANDLE hObject);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) void   Sleep(DWORD dwMilliseconds);
__declspec(dllimport) void   ExitProcess(UINT uExitCode);

static HANDLE g_hOut = INVALID_HANDLE_VALUE;

static void u_zero(void *dst, size_t n)
{
    volatile BYTE *p = (volatile BYTE *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static size_t u_strlen(const char *s)
{
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void out_str(const char *s)
{
    DWORD len = (DWORD)u_strlen(s), w = 0;
    if (len > 0 && g_hOut != INVALID_HANDLE_VALUE && g_hOut != NULL) {
        WriteFile(g_hOut, s, len, &w, NULL);
    }
}

static void out_hex(uint64_t v, unsigned digits)
{
    static const char hx[] = "0123456789ABCDEF";
    char buf[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) {
        buf[i] = hx[(v >> ((digits - 1u - i) * 4u)) & 0xFu];
    }
    buf[digits] = '\0';
    out_str("0x");
    out_str(buf);
}

static void out_u64(uint64_t v)
{
    char tmp[24], buf[24];
    int n = 0;
    if (v == 0ULL) { out_str("0"); return; }
    while (v && n < 22) { tmp[n++] = (char)('0' + (v % 10ULL)); v /= 10ULL; }
    for (int i = 0; i < n; ++i) buf[i] = tmp[n - 1 - i];
    buf[n] = '\0';
    out_str(buf);
}

static void out_i32(int32_t v)
{
    if (v < 0) {
        out_str("-");
        out_u64((uint64_t)(-(int64_t)v));
    } else {
        out_u64((uint64_t)v);
    }
}

static const WCHAR *wcmd_find(const WCHAR *w, const char *needle)
{
    if (!w || !needle) return NULL;
    for (size_t i = 0; w[i] != 0; ++i) {
        size_t j = 0;
        while (needle[j] != '\0') {
            WCHAR wc = w[i + j];
            if (wc >= 'A' && wc <= 'Z') wc = (WCHAR)(wc + 32);
            char nc = needle[j];
            if (nc >= 'A' && nc <= 'Z') nc = (char)(nc + 32);
            if (wc != (WCHAR)(uint8_t)nc) break;
            ++j;
        }
        if (needle[j] == '\0') return &w[i + j];
    }
    return NULL;
}

static int wcmd_has(const WCHAR *w, const char *needle)
{
    return wcmd_find(w, needle) != NULL;
}

static int wcmd_parse_u32(const WCHAR *w, const char *prefix, uint32_t *out_val)
{
    const WCHAR *p = wcmd_find(w, prefix);
    if (!p) return 0;
    if (*p < '0' || *p > '9') return 0;
    uint32_t v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10u + (uint32_t)(*p - '0');
        ++p;
    }
    *out_val = v;
    return 1;
}

static const char *close_action_str(uint32_t act)
{
    if (act == O1HALL_CLOSE_ACTION_NONE) return "0 (NONE / monitor-only)";
    if (act == O1HALL_CLOSE_ACTION_LOCK_WIN_L) return "1 (Win+L Lock Screen)";
    if (act == O1HALL_CLOSE_ACTION_SYS_SLEEP) return "2 (HID System Sleep 0x82)";
    return "UNKNOWN";
}

static void print_status(const O1HALL_STATUS_INFO *s)
{
    out_str("=== Xiaomi Pad 7S Pro Hall Sensor Status (o1hall.sys) ===\r\n");
    out_str("  ABI Version     : "); out_hex(s->abi_version, 8);
    out_str("  GPIO Phys: "); out_hex(s->gpio_phys, 8);
    out_str("  Ready="); out_u64(s->gpio_ready);
    out_str("  PinctrlRC="); out_i32(s->pinctrl_rc);
    out_str("\r\n");
    out_str("  EXT_PORTA (+50) : "); out_hex(s->ext_porta, 8);
    out_str("  IOC(4/10)="); out_hex(s->ioc_lid_val, 4); out_str("/"); out_hex(s->ioc_table_val, 4);
    out_str("  IOM(4/10)="); out_hex(s->iom_lid_val, 4); out_str("/"); out_hex(s->iom_table_val, 4);
    out_str("\r\n");
    out_str("  Lid Hall (G004) : "); out_str(s->lid_closed ? "CLOSED" : "OPEN");
    out_str(" (raw="); out_u64(s->lid_raw);
    out_str(", boot_suppressed="); out_u64(s->boot_suppressed); out_str(")\r\n");
    out_str("  TableHall(G010) : "); out_str(s->table_active ? "ACTIVE (folded behind)" : "NORMAL");
    out_str(" (raw="); out_u64(s->table_raw); out_str(")\r\n");
    out_str("  Policy          : CloseAction="); out_str(close_action_str(s->close_action));
    out_str("\r\n");
    out_str("                    WakeOnOpen="); out_u64(s->wake_on_open);
    out_str("  IgnoreWhenTable="); out_u64(s->ignore_when_table);
    out_str("  Debounce="); out_u64(s->debounce_ms);
    out_str("ms  Cooldown="); out_u64(s->cooldown_ms);
    out_str("ms  Poll="); out_u64(s->poll_interval_ms); out_str("ms\r\n");
    out_str("  Edge Counters   : Close="); out_u64(s->close_count);
    out_str("  Open="); out_u64(s->open_count);
    out_str("  Table="); out_u64(s->table_count);
    out_str("  SupTbl="); out_u64(s->close_suppressed_table_cnt);
    out_str("  SupCool="); out_u64(s->close_suppressed_cooldown_cnt);
    out_str("\r\n");
    out_str("  HIDClass Stats  : desc="); out_u64(s->hid_desc_cnt);
    out_str("  rdesc="); out_u64(s->hid_rdesc_cnt);
    out_str("  read_irps="); out_u64(s->hid_read_irp_cnt);
    out_str("  delivered="); out_u64(s->hid_deliver_cnt);
    out_str("  queued="); out_u64(s->hid_queue_cnt);
    out_str("  sim="); out_u64(s->sim_cnt);
    out_str("\r\n");
}

void o1hallctl_entry(void)
{
    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR *cmd = GetCommandLineW();

    if (wcmd_has(cmd, "--help") || wcmd_has(cmd, "-h") || wcmd_has(cmd, "help")) {
        out_str("Usage: o1hallctl.exe [status | watch | config <opts> | sim-dry | sim-open | sim-close | reset]\r\n"
                "  config opts: close=0|1|2  wake=0|1  ignore-table=0|1  debounce=<ms>  cooldown=<ms>  poll=<ms>\r\n");
        ExitProcess(0);
    }

    HANDLE h = CreateFileW(L"\\\\.\\O1Hall", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        out_str("[ERR] Failed to open \\\\.\\O1Hall, GetLastError=");
        out_u64(GetLastError());
        out_str("\r\n");
        ExitProcess(1);
    }

    DWORD ret = 0;

    if (wcmd_has(cmd, "config")) {
        O1HALL_CONFIG_REQ cfg;
        u_zero(&cfg, sizeof(cfg));
        uint32_t v = 0;
        if (wcmd_parse_u32(cmd, "close=", &v)) {
            cfg.flags |= O1HALL_CFG_FLAG_CLOSE_ACTION;
            cfg.close_action = v;
        }
        if (wcmd_parse_u32(cmd, "wake=", &v)) {
            cfg.flags |= O1HALL_CFG_FLAG_WAKE_ON_OPEN;
            cfg.wake_on_open = v;
        }
        if (wcmd_parse_u32(cmd, "ignore-table=", &v)) {
            cfg.flags |= O1HALL_CFG_FLAG_IGNORE_WHEN_TABLE;
            cfg.ignore_when_table = v;
        }
        if (wcmd_parse_u32(cmd, "debounce=", &v)) {
            cfg.flags |= O1HALL_CFG_FLAG_DEBOUNCE_MS;
            cfg.debounce_ms = v;
        }
        if (wcmd_parse_u32(cmd, "cooldown=", &v)) {
            cfg.flags |= O1HALL_CFG_FLAG_COOLDOWN_MS;
            cfg.cooldown_ms = v;
        }
        if (wcmd_parse_u32(cmd, "poll=", &v)) {
            cfg.flags |= O1HALL_CFG_FLAG_POLL_MS;
            cfg.poll_interval_ms = v;
        }
        if (cfg.flags == 0u) {
            out_str("[ERR] config requires at least one option (close=, wake=, ignore-table=, debounce=, cooldown=, poll=)\r\n");
            CloseHandle(h);
            ExitProcess(2);
        }
        if (!DeviceIoControl(h, IOCTL_O1HALL_SET_CONFIG, &cfg, sizeof(cfg), NULL, 0, &ret, NULL)) {
            out_str("[ERR] IOCTL_O1HALL_SET_CONFIG failed err="); out_u64(GetLastError()); out_str("\r\n");
            CloseHandle(h);
            ExitProcess(2);
        }
        out_str("[OK] Updated configuration (flags="); out_hex(cfg.flags, 2); out_str(").\r\n");
    }

    if (wcmd_has(cmd, "reset")) {
        O1HALL_SIM_REQ req;
        O1HALL_SIM_RESP resp;
        u_zero(&req, sizeof(req)); u_zero(&resp, sizeof(resp));
        req.action = O1HALL_SIM_ACTION_RESET_COUNTS;
        (void)DeviceIoControl(h, IOCTL_O1HALL_SIMULATE, &req, sizeof(req), &resp, sizeof(resp), &ret, NULL);
        out_str("[OK] Counters reset.\r\n");
    } else if (wcmd_has(cmd, "sim-dry") || wcmd_has(cmd, "sim-close") || wcmd_has(cmd, "sim-open")) {
        O1HALL_SIM_REQ req;
        O1HALL_SIM_RESP resp;
        u_zero(&req, sizeof(req)); u_zero(&resp, sizeof(resp));
        if (wcmd_has(cmd, "sim-dry")) {
            req.action = O1HALL_SIM_ACTION_QUERY;
            req.dry_run = 1u;
        } else if (wcmd_has(cmd, "sim-close")) {
            req.action = O1HALL_SIM_ACTION_LID_CLOSE;
            req.dry_run = 0u;
        } else {
            req.action = O1HALL_SIM_ACTION_LID_OPEN;
            req.dry_run = 0u;
        }
        if (!DeviceIoControl(h, IOCTL_O1HALL_SIMULATE, &req, sizeof(req), &resp, sizeof(resp), &ret, NULL)) {
            out_str("[ERR] IOCTL_O1HALL_SIMULATE failed err="); out_u64(GetLastError()); out_str("\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        out_str("[OK] SIM report_id="); out_u64(resp.report_id);
        out_str(" code="); out_hex(resp.code, 4);
        out_str(" executed="); out_u64(resp.executed); out_str("\r\n");
    }

    if (wcmd_has(cmd, "watch")) {
        out_str("[WATCH] Polling Hall sensors for 15s (Ctrl+C to stop)...\r\n");
        uint32_t prev_state = 0xFFFFFFFFu;
        for (uint32_t t = 0u; t < 300u; ++t) {
            O1HALL_STATUS_INFO st;
            u_zero(&st, sizeof(st));
            if (DeviceIoControl(h, IOCTL_O1HALL_GET_STATUS, NULL, 0, &st, sizeof(st), &ret, NULL)) {
                uint32_t cur = (st.lid_closed & 1u) | ((st.table_active & 1u) << 1) |
                               ((st.lid_raw & 1u) << 2) | ((st.table_raw & 1u) << 3);
                if (cur != prev_state) {
                    prev_state = cur;
                    out_str("  t="); out_u64((uint64_t)t * 50ULL);
                    out_str("ms ext="); out_hex(st.ext_porta, 8);
                    out_str(" lid="); out_str(st.lid_closed ? "CLOSED" : "OPEN  ");
                    out_str(" (raw="); out_u64(st.lid_raw);
                    out_str(") table="); out_str(st.table_active ? "ACTIVE" : "NORMAL");
                    out_str(" (raw="); out_u64(st.table_raw);
                    out_str(") cnt(C/O/T)="); out_u64(st.close_count);
                    out_str("/"); out_u64(st.open_count);
                    out_str("/"); out_u64(st.table_count);
                    out_str("\r\n");
                }
            }
            Sleep(50);
        }
    }

    O1HALL_STATUS_INFO st;
    u_zero(&st, sizeof(st));
    if (!DeviceIoControl(h, IOCTL_O1HALL_GET_STATUS, NULL, 0, &st, sizeof(st), &ret, NULL)) {
        out_str("[ERR] IOCTL_O1HALL_GET_STATUS failed err="); out_u64(GetLastError()); out_str("\r\n");
        CloseHandle(h);
        ExitProcess(4);
    }
    print_status(&st);
    CloseHandle(h);
    ExitProcess(0);
}
