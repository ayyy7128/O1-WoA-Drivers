/*
 * o1dpctl.c - Native ARM64 Windows CLI for o1dp.sys (Xiaomi Pad 7 Ultra DisplayPort Alt-Mode)
 *
 * Usage:
 *   o1dpctl.exe [--probe]              Read-only HW status probe (SC6601A, HL5281, PS5169, ComboPHY)
 *   o1dpctl.exe --auto [--4k]          Negotiate USB-PD DP Alt-Mode + EDID + Link Train + Colorbar
 *   o1dpctl.exe --force0 | --force1    Manual bypass-PD DP bringup (orient 0=CC1 / 1=CC2, 4-lane)
 *   o1dpctl.exe --pat0..3              Switch live VG pattern (0=Colorbar, 1=Red, 2=Green, 3=Blue)
 *   o1dpctl.exe --stop                 Stop live DP output and restore HL5281/UART mux
 *   o1dpctl.exe --status               Print current cached status without re-probing
 */

#include <stddef.h>
#include <stdint.h>
#include "o1dp_ioctl.h"

typedef int32_t  BOOL;
typedef uint8_t  BYTE;
typedef uint16_t WCHAR;
typedef uint32_t DWORD;
typedef uint32_t UINT;
typedef void    *HANDLE;

#define INVALID_HANDLE_VALUE   ((HANDLE)(intptr_t)-1)
#define GENERIC_READ           0x80000000U
#define GENERIC_WRITE          0x40000000U
#define FILE_SHARE_READ        0x00000001U
#define FILE_SHARE_WRITE       0x00000002U
#define CREATE_ALWAYS          2U
#define OPEN_EXISTING          3U
#define FILE_ATTRIBUTE_NORMAL  0x80U
#define STD_OUTPUT_HANDLE      ((DWORD)-11)

__declspec(dllimport) WCHAR *GetCommandLineW(void);
__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL   WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE, DWORD, void *, DWORD, void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL   CloseHandle(HANDLE);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) void   Sleep(DWORD);
__declspec(dllimport) void   ExitProcess(UINT);

static HANDLE g_hOut = INVALID_HANDLE_VALUE;
static HANDLE g_hLog = INVALID_HANDLE_VALUE;

static void u_zero(void *dst, size_t n) {
    volatile BYTE *p = (volatile BYTE *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static size_t u_strlen(const char *s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void out_str(const char *s) {
    DWORD len = (DWORD)u_strlen(s), w = 0;
    if (len == 0u) return;
    if (g_hOut != INVALID_HANDLE_VALUE && g_hOut != NULL) WriteFile(g_hOut, s, len, &w, NULL);
    if (g_hLog != INVALID_HANDLE_VALUE && g_hLog != NULL) WriteFile(g_hLog, s, len, &w, NULL);
}

static void out_hex(uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789abcdef";
    char buf[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) buf[i] = hx[(v >> ((digits - 1u - i) * 4u)) & 0xFu];
    buf[digits] = '\0';
    out_str(buf);
}

static void out_i64(int64_t v) {
    char tmp[24], buf[24];
    int n = 0;
    if (v < 0) { out_str("-"); v = -v; }
    uint64_t u = (uint64_t)v;
    if (u == 0ULL) { out_str("0"); return; }
    while (u && n < 22) { tmp[n++] = (char)('0' + (u % 10ULL)); u /= 10ULL; }
    for (int i = 0; i < n; ++i) buf[i] = tmp[n - 1 - i];
    buf[n] = '\0';
    out_str(buf);
}

static int wcmd_has(const WCHAR *w, const char *needle) {
    if (!w || !needle) return 0;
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
        if (needle[j] == '\0') return 1;
    }
    return 0;
}

static void print_status(const O1DP_STATUS_INFO *s) {
    out_str("STATUS active="); out_i64(s->active);
    out_str(" last_rc="); out_i64(s->last_rc);
    out_str(" stage_mask=0x"); out_hex(s->stage_mask, 4);
    out_str("\r\n");

    out_str("HW_IDS sc6601a=0x"); out_hex(s->sc6601a_vid, 4);
    out_str("/0x"); out_hex(s->sc6601a_pid, 4);
    out_str(" ps5169=0x"); out_hex(s->ps5169_chip_id, 4);
    out_str("(rev 0x"); out_hex(s->ps5169_rev, 2);
    out_str(") hl5281=0x"); out_hex(s->hl5281_dev_id, 2);
    out_str(" sw07=0x"); out_hex(s->hl5281_sw_status, 2);
    out_str(" bypass=0x"); out_hex(s->usb_sctrl_bypass, 2);
    out_str("\r\n");

    out_str("TYPEC  cc=0x"); out_hex(s->cc_status, 2);
    out_str(" pwr=0x"); out_hex(s->pwr_status, 2);
    out_str(" orient="); out_i64(s->orientation);
    out_str(" pr="); out_i64(s->pd_power_role);
    out_str(" dr="); out_i64(s->pd_data_role);
    out_str(" dp_pin=0x"); out_hex(s->pd_dp_pin, 2);
    out_str(" hpd="); out_i64(s->pd_hpd_high);
    out_str("\r\n");

    out_str("LINK   dp_pll="); out_i64(s->dp_pll_rate_hz);
    out_str("Hz lock="); out_i64(s->dp_pll_locked);
    out_str(" dpcd=0x"); out_hex(s->dpcd_rev, 2);
    out_str(" max_bw=0x"); out_hex(s->dpcd_max_bw, 2);
    out_str(" max_lanes="); out_i64(s->dpcd_max_lanes);
    out_str(" trained="); out_i64(s->trained_rate);
    out_str("/"); out_i64(s->trained_lanes); out_str("L");
    out_str(" pat="); out_i64(s->pattern);
    out_str("\r\n");

    if (s->edid_valid) {
        out_str("EDID   mfr="); out_str(s->edid_mfr);
        out_str(" name=\""); out_str(s->edid_name); out_str("\" pref=");
        out_i64(s->edid_pref_w); out_str("x"); out_i64(s->edid_pref_h);
        out_str(" pclk="); out_i64(s->edid_pref_pclk_khz); out_str("kHz\r\n");
    } else {
        out_str("EDID   (not read / none)\r\n");
    }
}

void o1dpctl_entry(void) {
    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR *cmd = GetCommandLineW();
    int doAuto   = wcmd_has(cmd, "--auto");
    int doForce0 = wcmd_has(cmd, "--force0");
    int doForce1 = wcmd_has(cmd, "--force1");
    int doStop   = wcmd_has(cmd, "--stop");
    int doStatus = wcmd_has(cmd, "--status");
    int do4k     = wcmd_has(cmd, "--4k");
    int doLog    = wcmd_has(cmd, "--log");
    int patIdx   = -1;
    if (wcmd_has(cmd, "--pat0")) patIdx = 0;
    else if (wcmd_has(cmd, "--pat1")) patIdx = 1;
    else if (wcmd_has(cmd, "--pat2")) patIdx = 2;
    else if (wcmd_has(cmd, "--pat3")) patIdx = 3;

    if (doLog || doAuto) {
        g_hLog = CreateFileW(L"C:\\Windows\\O1Drivers\\o1dpctl.log",
                             GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    }

    out_str("=== o1dpctl v1.0 (Xiaomi Pad 7 Ultra / XRING O1 DisplayPort Alt-Mode) ===\r\n");

    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 40; ++i) {
        h = CreateFileW(L"\\\\.\\O1Dp", GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) break;
        Sleep(250);
    }
    if (h == INVALID_HANDLE_VALUE) {
        out_str("FAIL: Cannot open \\\\.\\O1Dp err="); out_i64(GetLastError()); out_str("\r\n");
        if (g_hLog != INVALID_HANDLE_VALUE) CloseHandle(g_hLog);
        ExitProcess(10);
    }

    O1DP_STATUS_INFO st;
    u_zero(&st, sizeof(st));
    DWORD br = 0;
    int rc = 0;

    if (doStop) {
        BOOL ok = DeviceIoControl(h, IOCTL_O1DP_STOP, NULL, 0, NULL, 0, &br, NULL);
        out_str(ok ? "DP_STOP OK\r\n" : "DP_STOP FAIL\r\n");
        rc = ok ? 0 : 1;
    } else if (patIdx >= 0) {
        O1DP_PATTERN_REQ req;
        req.pattern = (uint32_t)patIdx;
        req.bpc = 8u;
        BOOL ok = DeviceIoControl(h, IOCTL_O1DP_SET_PATTERN, &req, sizeof(req), NULL, 0, &br, NULL);
        out_str(ok ? "SET_PATTERN OK\r\n" : "SET_PATTERN FAIL (DP not active?)\r\n");
        rc = ok ? 0 : 1;
    } else if (doAuto || doForce0 || doForce1) {
        O1DP_START_REQ req;
        u_zero(&req, sizeof(req));
        req.mode_id      = do4k ? 1u : 0u;
        req.pattern      = 0u;
        req.force_orient = doForce1 ? 1u : 0u;
        req.force_lanes  = wcmd_has(cmd, "--2lane") ? 2u : 4u;
        req.prefer_4lane = 1u;
        DWORD ioctl = doAuto ? IOCTL_O1DP_AUTO_START : IOCTL_O1DP_FORCE_START;
        BOOL ok = DeviceIoControl(h, ioctl, &req, sizeof(req), &st, sizeof(st), &br, NULL);
        if (ok) {
            print_status(&st);
            rc = (st.active != 0u) ? 0 : 2;
        } else {
            out_str("FAIL: IOCTL err="); out_i64(GetLastError()); out_str("\r\n");
            rc = 3;
        }
    } else if (doStatus) {
        if (DeviceIoControl(h, IOCTL_O1DP_GET_STATUS, NULL, 0, &st, sizeof(st), &br, NULL)) {
            print_status(&st);
        } else {
            out_str("FAIL: GET_STATUS err="); out_i64(GetLastError()); out_str("\r\n");
            rc = 4;
        }
    } else {
        if (DeviceIoControl(h, IOCTL_O1DP_PROBE_HW, NULL, 0, &st, sizeof(st), &br, NULL)) {
            print_status(&st);
        } else {
            out_str("FAIL: PROBE_HW err="); out_i64(GetLastError()); out_str("\r\n");
            rc = 5;
        }
    }

    CloseHandle(h);
    if (g_hLog != INVALID_HANDLE_VALUE) CloseHandle(g_hLog);
    ExitProcess((UINT)rc);
}
