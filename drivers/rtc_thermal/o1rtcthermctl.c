/*
 * o1rtcthermctl.c - Freestanding Windows 11 ARM64 CLI for XRING O1 PMIC RTC Sync,
 *                   22-ch tsensor Thermal Telemetry & 4-Cluster CPU OPP / VoteMng.
 *
 * Links ONLY kernel32.dll + advapi32.dll (zero CRT, zero floating-point).
 *
 * Commands:
 *   o1rtcthermctl [--status | --poll]
 *   o1rtcthermctl --thermal
 *   o1rtcthermctl --opp
 *   o1rtcthermctl --read-rtc
 *   o1rtcthermctl --sync-rtc [from-pmic | to-pmic]
 *   o1rtcthermctl --write-rtc <unix_epoch>
 *   o1rtcthermctl --thresholds <warm_c> <hot_c> <crit_c>
 */

#include <stddef.h>
#include <stdint.h>
#include "o1rtctherm_ioctl.h"
#include "o1rtctherm_core.h"

/* Minimal Win32 ABI */
typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WORD;
typedef uint16_t WCHAR;

#define INVALID_HANDLE_VALUE        ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE           ((DWORD)-11)
#define GENERIC_READ                0x80000000U
#define GENERIC_WRITE               0x40000000U
#define FILE_SHARE_READ             0x00000001U
#define FILE_SHARE_WRITE            0x00000002U
#define OPEN_EXISTING               3U
#define FILE_ATTRIBUTE_NORMAL       0x00000080U
#define TOKEN_ADJUST_PRIVILEGES     0x0020U
#define TOKEN_QUERY                 0x0008U
#define SE_PRIVILEGE_ENABLED        0x00000002U

typedef struct _FILETIME {
    DWORD dwLowDateTime;
    DWORD dwHighDateTime;
} FILETIME;

typedef struct _SYSTEMTIME {
    WORD wYear;
    WORD wMonth;
    WORD wDayOfWeek;
    WORD wDay;
    WORD wHour;
    WORD wMinute;
    WORD wSecond;
    WORD wMilliseconds;
} SYSTEMTIME;

typedef struct _LUID {
    DWORD LowPart;
    int32_t HighPart;
} LUID;

typedef struct _LUID_AND_ATTRIBUTES {
    LUID  Luid;
    DWORD Attributes;
} LUID_AND_ATTRIBUTES;

typedef struct _TOKEN_PRIVILEGES {
    DWORD               PrivilegeCount;
    LUID_AND_ATTRIBUTES Privileges[1];
} TOKEN_PRIVILEGES;

/* kernel32.dll */
__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) HANDLE GetCurrentProcess(void);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite, DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, void *lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode, void *lpInBuffer, DWORD nInBufferSize, void *lpOutBuffer, DWORD nOutBufferSize, DWORD *lpBytesReturned, void *lpOverlapped);
__declspec(dllimport) BOOL   CloseHandle(HANDLE hObject);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) const WCHAR *GetCommandLineW(void);
__declspec(dllimport) void   GetSystemTimeAsFileTime(FILETIME *lpSystemTimeAsFileTime);
__declspec(dllimport) BOOL   SetSystemTime(const SYSTEMTIME *lpSystemTime);
__declspec(dllimport) void   ExitProcess(DWORD uExitCode);

/* advapi32.dll */
__declspec(dllimport) BOOL   OpenProcessToken(HANDLE ProcessHandle, DWORD DesiredAccess, HANDLE *TokenHandle);
__declspec(dllimport) BOOL   LookupPrivilegeValueW(const WCHAR *lpSystemName, const WCHAR *lpName, LUID *lpLuid);
__declspec(dllimport) BOOL   AdjustTokenPrivileges(HANDLE TokenHandle, BOOL DisableAllPrivileges, TOKEN_PRIVILEGES *NewState, DWORD BufferLength, TOKEN_PRIVILEGES *PreviousState, DWORD *ReturnLength);

void *memset(void *dst, int c, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i;
    for (i = 0U; i < n; i++) p[i] = (uint8_t)c;
    return dst;
}

static HANDLE g_stdout = NULL;

static void out_raw(const char *s, DWORD n) {
    DWORD w = 0U;
    if (!g_stdout) g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);
    if (g_stdout && g_stdout != INVALID_HANDLE_VALUE && n > 0U) {
        (void)WriteFile(g_stdout, s, n, &w, NULL);
    }
}

static void out_str(const char *s) {
    DWORD n = 0U;
    while (s[n] != '\0') n++;
    out_raw(s, n);
}

static void out_u32(uint32_t v) {
    char buf[16], rev[16];
    DWORD n = 0U, i;
    if (v == 0U) { out_raw("0", 1U); return; }
    while (v > 0U && n < 15U) { rev[n++] = (char)('0' + (v % 10U)); v /= 10U; }
    for (i = 0U; i < n; i++) buf[i] = rev[n - 1U - i];
    out_raw(buf, n);
}

static void out_u32_pad2(uint32_t v) {
    if (v < 10U) out_raw("0", 1U);
    out_u32(v);
}

static void out_i32(int32_t v) {
    if (v < 0) {
        out_raw("-", 1U);
        out_u32((uint32_t)(-(int64_t)v));
    } else {
        out_u32((uint32_t)v);
    }
}

static void out_i64(int64_t v) {
    char buf[24], rev[24];
    uint64_t uv;
    DWORD n = 0U, i;
    if (v < 0) {
        out_raw("-", 1U);
        uv = (uint64_t)(-v);
    } else {
        uv = (uint64_t)v;
    }
    if (uv == 0ULL) { out_raw("0", 1U); return; }
    while (uv > 0ULL && n < 23U) { rev[n++] = (char)('0' + (uv % 10ULL)); uv /= 10ULL; }
    for (i = 0U; i < n; i++) buf[i] = rev[n - 1U - i];
    out_raw(buf, n);
}

static void out_temp_mc(int32_t mc) {
    if (mc == O1RT_TEMP_INVALID_MC) {
        out_str("N/A");
        return;
    }
    out_i32(mc / 1000);
    out_str(" C");
}

static void out_utc(uint64_t epoch) {
    O1RT_UTC_TIME t;
    o1rt_epoch_to_utc(epoch, &t);
    out_u32(t.year); out_str("-"); out_u32_pad2(t.month); out_str("-"); out_u32_pad2(t.day);
    out_str(" "); out_u32_pad2(t.hour); out_str(":"); out_u32_pad2(t.minute); out_str(":"); out_u32_pad2(t.second);
    out_str(" UTC");
}

static int wstr_eq(const WCHAR *ws, const char *as) {
    size_t i = 0U;
    while (ws[i] != 0U && as[i] != '\0') {
        WCHAR c1 = ws[i], c2 = (WCHAR)(uint8_t)as[i];
        if (c1 >= 'A' && c1 <= 'Z') c1 = (WCHAR)(c1 - 'A' + 'a');
        if (c2 >= 'A' && c2 <= 'Z') c2 = (WCHAR)(c2 - 'A' + 'a');
        if (c1 != c2) return 0;
        i++;
    }
    return (ws[i] == 0U && as[i] == '\0');
}

static uint32_t wstr_u32(const WCHAR *ws) {
    uint32_t v = 0U;
    size_t i = 0U;
    while (ws[i] >= '0' && ws[i] <= '9') {
        v = v * 10U + (uint32_t)(ws[i] - '0');
        i++;
    }
    return v;
}

static int parse_args(const WCHAR *cmd, WCHAR args[12][48]) {
    int argc = 0;
    size_t i = 0U;
    while (cmd[i] != 0U && argc < 12) {
        int in_q = 0;
        size_t o = 0U;
        while (cmd[i] == ' ' || cmd[i] == '\t') i++;
        if (cmd[i] == 0U) break;
        while (cmd[i] != 0U) {
            if (cmd[i] == '"') { in_q = !in_q; i++; continue; }
            if (!in_q && (cmd[i] == ' ' || cmd[i] == '\t')) break;
            if (o + 1U < 48U) args[argc][o++] = cmd[i];
            i++;
        }
        args[argc][o] = 0U;
        argc++;
    }
    return argc;
}

static uint64_t get_win_utc_epoch(void) {
    FILETIME ft;
    uint64_t ft64;
    GetSystemTimeAsFileTime(&ft);
    ft64 = ((uint64_t)ft.dwHighDateTime << 32) | (uint64_t)ft.dwLowDateTime;
    return o1rt_filetime_to_epoch(ft64);
}

static int enable_systemtime_privilege(void) {
    HANDLE tok = NULL;
    TOKEN_PRIVILEGES tp;
    LUID luid;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        return 0;
    }
    if (!LookupPrivilegeValueW(NULL, L"SeSystemtimePrivilege", &luid)) {
        CloseHandle(tok);
        return 0;
    }
    tp.PrivilegeCount           = 1U;
    tp.Privileges[0].Luid       = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    (void)AdjustTokenPrivileges(tok, 0, &tp, (DWORD)sizeof(tp), NULL, NULL);
    CloseHandle(tok);
    return 1;
}

static const char *g_tsens_names[O1RT_TSENS_COUNT] = {
    "CPU_SUBCHIP(L)", "CPU_B_CORE8", "CPU_B_CORE9", "CPU_M_CORE5",
    "CPU_LP_CORE3",   "L3_BUS4",     "TOP_BUS5",    "M2_BUS6",
    "M1_BUS7",        "M1_BUS8",     "NPU",         "L3_BUS0",
    "CPU_M_CORE6",    "NPU_BUS2",    "NPU_BUS3",    "NPU_BUS4",
    "GPU_HUB2",       "PERI_SUBSYS", "GPU_BUS1",    "GPU_BUS2",
    "GPU_BUS3",       "GPU_BUS4"
};

static const char *g_cpu_names[O1RT_CPU_DOMAIN_COUNT] = {
    "CL0_CPUL(2xA520)", "CL1_LP(2xA725L)", "CL2_CPUM(4xA725H)", "CL3_CPUB(2xX925)", "L3/DSU"
};

static const char *g_vm_names[O1RT_VOTEMNG_DOMAIN_COUNT] = {
    "CPUL", "CPUM_LP", "CPUM", "CPUB", "L3", "NPU", "GPU"
};

static const char *therm_lvl_name(uint32_t lvl) {
    if (lvl == O1RT_THERM_LEVEL_WARM)     return "WARM";
    if (lvl == O1RT_THERM_LEVEL_HOT)      return "HOT";
    if (lvl == O1RT_THERM_LEVEL_CRITICAL) return "CRITICAL";
    return "NORMAL";
}

static void print_opp(const O1RT_STATUS_INFO *s) {
    uint32_t i;
    out_str("--- BL31 0xC3002400 CPU 4-Cluster + L3 Live Profile ---\r\n");
    for (i = 0U; i < O1RT_CPU_DOMAIN_COUNT; i++) {
        const O1RT_CPU_DOMAIN_INFO *d = &s->cpu_domains[i];
        out_str("  "); out_str(g_cpu_names[i]); out_str(" : ");
        if (d->valid) {
            out_u32(d->freq_mhz); out_str(" MHz (logic=");
            out_u32(d->logic_volt_mv); out_str("mV, mem=");
            out_u32(d->mem_volt_mv); out_str("mV)");
        } else {
            out_str("N/A");
        }
        out_str(" [OPP "); out_u32(d->opp_min_mhz); out_str("..");
        out_u32(d->opp_max_mhz); out_str(" MHz @ "); out_u32(d->opp_max_mv); out_str("mV]\r\n");
    }
    out_str("--- VoteMng (0xEB010000) 7-Domain Read-Only Votes ---\r\n");
    for (i = 0U; i < O1RT_VOTEMNG_DOMAIN_COUNT; i++) {
        const O1RT_VOTEMNG_DOMAIN_INFO *v = &s->votemng_domains[i];
        out_str("  arb"); out_u32(i); out_str(" ("); out_str(g_vm_names[i]);
        out_str(") : DMD="); out_u32(v->dmd_mhz);
        out_str(" MIN="); out_u32(v->min_mhz);
        out_str(" MAX="); out_u32(v->max_mhz); out_str(" MHz\r\n");
    }
}

static void print_thermal_full(const O1RT_STATUS_INFO *s) {
    uint32_t i;
    out_str("--- SoC tsensor@0xEB008000 (22 Channels, Read-Only) ---\r\n");
    out_str("  Alert Level : "); out_str(therm_lvl_name(s->thermal_level));
    out_str(" (warm="); out_i32(s->thresh_warm_mc / 1000);
    out_str("C hot="); out_i32(s->thresh_hot_mc / 1000);
    out_str("C crit="); out_i32(s->thresh_critical_mc / 1000);
    out_str("C alerts="); out_u32(s->thermal_alert_events); out_str(")\r\n");
    out_str("  Subsystems  : SOC_MAX="); out_temp_mc(s->soc_max_temp_mc);
    out_str(" CPUB="); out_temp_mc(s->cpub_max_mc);
    out_str(" CPUM="); out_temp_mc(s->cpum_max_mc);
    out_str(" CPUL="); out_temp_mc(s->cpul_max_mc);
    out_str(" GPU=");  out_temp_mc(s->gpu_max_mc);
    out_str(" NPU=");  out_temp_mc(s->npu_max_mc); out_str("\r\n");
    for (i = 0U; i < O1RT_TSENS_COUNT; i++) {
        out_str("  ch"); out_u32_pad2(i); out_str(" ");
        out_str(g_tsens_names[i]); out_str(" : ");
        out_temp_mc(s->tsens_temp_mc[i]); out_str("\r\n");
    }
}

static void print_status(const O1RT_STATUS_INFO *s) {
    uint64_t win_ep = get_win_utc_epoch();
    out_str("=== XRING O1 PMIC RTC, Thermal & CPU OPP Telemetry ===\r\n");
    out_str("  Board       : ");
    out_str((s->board_id == O1RT_BOARD_DIJUN) ? "dijun (Xiaomi 15S Pro, 3.90GHz)" : "jinghu (Xiaomi Pad 7 Ultra, 3.70GHz)");
    out_str("  polls="); out_u32(s->poll_count); out_str("\r\n");
    out_str("  PMIC RTC    : ");
    if (s->rtc.valid) {
        out_u32(s->rtc.epoch_sec); out_str(" ("); out_utc(s->rtc.epoch_sec);
        out_str(")  drift="); out_i64((int64_t)win_ep - (int64_t)s->rtc.epoch_sec); out_str("s\r\n");
    } else {
        out_str("UNAVAILABLE (rc="); out_u32(s->rtc.status_code); out_str(")\r\n");
    }
    out_str("  Thermal     : "); out_str(therm_lvl_name(s->thermal_level));
    out_str("  SOC_MAX="); out_temp_mc(s->soc_max_temp_mc);
    out_str(" CPUB="); out_temp_mc(s->cpub_max_mc);
    out_str(" GPU=");  out_temp_mc(s->gpu_max_mc);
    out_str(" NPU=");  out_temp_mc(s->npu_max_mc); out_str("\r\n");
    print_opp(s);
    out_str("  Guards      : smc="); out_u32(s->smc_calls);
    out_str(" spmi_to="); out_u32(s->spmi_lock_timeouts);
    out_str(" spmi_err="); out_u32(s->spmi_errors);
    out_str(" fence_blk="); out_u32(s->spmi_fence_blocked); out_str("\r\n");
}

static void print_usage(void) {
    out_str("Usage: o1rtcthermctl [command]\r\n"
            "  --status                               Summary (RTC, Thermal, 4-Cluster OPP, VoteMng)\r\n"
            "  --poll                                 Force immediate refresh & show summary\r\n"
            "  --thermal                              Show all 22 tsensor channels\r\n"
            "  --opp                                  Show BL31 CPU/L3 profiles & VoteMng 7-domain votes\r\n"
            "  --read-rtc                             Read PMIC hardware RTC & compare with Windows UTC\r\n"
            "  --sync-rtc [from-pmic|to-pmic]         Sync Windows UTC <-> PMIC RTC (default: from-pmic)\r\n"
            "  --write-rtc <unix_epoch>               Write UNIX epoch directly to PMIC RTC\r\n"
            "  --thresholds <warm_c> <hot_c> <crit_c> Set safe thermal alert thresholds (degC)\r\n");
}

void mainCRTStartup(void) {
    WCHAR argv[12][48];
    int argc = parse_args(GetCommandLineW(), argv);
    HANDLE hdev;
    DWORD ret = 0U;

    if (argc >= 2 && (wstr_eq(argv[1], "--help") || wstr_eq(argv[1], "-h"))) {
        print_usage();
        ExitProcess(0U);
    }

    hdev = CreateFileW(
        O1RT_USER_PATH, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL
    );
    if (hdev == INVALID_HANDLE_VALUE) {
        out_str("ERROR: Failed to open \\\\.\\O1RtcTherm (Win32 err=");
        out_u32(GetLastError()); out_str(")\r\n");
        ExitProcess(1U);
    }

    if (argc < 2 || wstr_eq(argv[1], "--status") || wstr_eq(argv[1], "--poll") ||
        wstr_eq(argv[1], "--thermal") || wstr_eq(argv[1], "--opp")) {
        O1RT_STATUS_INFO st;
        DWORD code = (argc >= 2 && wstr_eq(argv[1], "--poll"))
                     ? IOCTL_O1RTCTHERM_FORCE_POLL : IOCTL_O1RTCTHERM_GET_STATUS;
        memset(&st, 0, sizeof(st));
        if (!DeviceIoControl(hdev, code, NULL, 0U, &st, (DWORD)sizeof(st), &ret, NULL)) {
            out_str("ERROR: Status IOCTL failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        if (argc >= 2 && wstr_eq(argv[1], "--thermal")) print_thermal_full(&st);
        else if (argc >= 2 && wstr_eq(argv[1], "--opp")) print_opp(&st);
        else print_status(&st);
    } else if (wstr_eq(argv[1], "--read-rtc")) {
        O1RT_RTC_DATA rtc;
        uint64_t win_ep = get_win_utc_epoch();
        memset(&rtc, 0, sizeof(rtc));
        if (!DeviceIoControl(hdev, IOCTL_O1RTCTHERM_RTC_READ, NULL, 0U, &rtc, (DWORD)sizeof(rtc), &ret, NULL)) {
            out_str("ERROR: RTC read failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        out_str("PMIC RTC    : "); out_u32(rtc.epoch_sec); out_str(" ("); out_utc(rtc.epoch_sec); out_str(")\r\n");
        out_str("Windows UTC : "); out_i64((int64_t)win_ep); out_str(" ("); out_utc(win_ep); out_str(")\r\n");
        out_str("Drift (W-P) : "); out_i64((int64_t)win_ep - (int64_t)rtc.epoch_sec); out_str(" s\r\n");
    } else if (wstr_eq(argv[1], "--sync-rtc")) {
        int to_pmic = (argc >= 3 && wstr_eq(argv[2], "to-pmic")) ? 1 : 0;
        if (to_pmic) {
            uint64_t win_ep = get_win_utc_epoch();
            O1RT_RTC_WRITE_REQ req;
            O1RT_RTC_DATA ver;
            memset(&req, 0, sizeof(req));
            memset(&ver, 0, sizeof(ver));
            req.abi_version      = O1RT_ABI_VERSION;
            req.target_epoch_sec = (uint32_t)win_ep;
            req.ensure_cnt_en    = 1U;
            if (!DeviceIoControl(hdev, IOCTL_O1RTCTHERM_RTC_WRITE, &req, (DWORD)sizeof(req), &ver, (DWORD)sizeof(ver), &ret, NULL)) {
                out_str("ERROR: Sync Windows->PMIC RTC failed (err="); out_u32(GetLastError()); out_str(")\r\n");
                CloseHandle(hdev);
                ExitProcess(2U);
            }
            out_str("Synced Windows UTC -> PMIC RTC: "); out_u32(ver.epoch_sec);
            out_str(" ("); out_utc(ver.epoch_sec); out_str(")\r\n");
        } else {
            O1RT_RTC_DATA rtc;
            O1RT_UTC_TIME t;
            SYSTEMTIME st;
            memset(&rtc, 0, sizeof(rtc));
            if (!DeviceIoControl(hdev, IOCTL_O1RTCTHERM_RTC_READ, NULL, 0U, &rtc, (DWORD)sizeof(rtc), &ret, NULL) || !rtc.valid) {
                out_str("ERROR: PMIC RTC read failed (err="); out_u32(GetLastError()); out_str(")\r\n");
                CloseHandle(hdev);
                ExitProcess(2U);
            }
            o1rt_epoch_to_utc(rtc.epoch_sec, &t);
            st.wYear = t.year; st.wMonth = t.month; st.wDayOfWeek = t.day_of_week; st.wDay = t.day;
            st.wHour = t.hour; st.wMinute = t.minute; st.wSecond = t.second; st.wMilliseconds = 0U;
            (void)enable_systemtime_privilege();
            if (!SetSystemTime(&st)) {
                out_str("ERROR: SetSystemTime failed (run elevated Administrator! err=");
                out_u32(GetLastError()); out_str(")\r\n");
                CloseHandle(hdev);
                ExitProcess(3U);
            }
            out_str("Synced PMIC RTC -> Windows UTC: "); out_u32(rtc.epoch_sec);
            out_str(" ("); out_utc(rtc.epoch_sec); out_str(")\r\n");
        }
    } else if (wstr_eq(argv[1], "--write-rtc") && argc >= 3) {
        O1RT_RTC_WRITE_REQ req;
        O1RT_RTC_DATA ver;
        memset(&req, 0, sizeof(req));
        memset(&ver, 0, sizeof(ver));
        req.abi_version      = O1RT_ABI_VERSION;
        req.target_epoch_sec = wstr_u32(argv[2]);
        req.ensure_cnt_en    = 1U;
        if (!DeviceIoControl(hdev, IOCTL_O1RTCTHERM_RTC_WRITE, &req, (DWORD)sizeof(req), &ver, (DWORD)sizeof(ver), &ret, NULL)) {
            out_str("ERROR: RTC write failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        out_str("PMIC RTC reloaded & verified: "); out_u32(ver.epoch_sec);
        out_str(" ("); out_utc(ver.epoch_sec); out_str(")\r\n");
    } else if (wstr_eq(argv[1], "--thresholds") && argc >= 5) {
        O1RT_THRESHOLDS_REQ req;
        memset(&req, 0, sizeof(req));
        req.abi_version = O1RT_ABI_VERSION;
        req.warm_mc     = (int32_t)wstr_u32(argv[2]) * 1000;
        req.hot_mc      = (int32_t)wstr_u32(argv[3]) * 1000;
        req.critical_mc = (int32_t)wstr_u32(argv[4]) * 1000;
        if (!DeviceIoControl(hdev, IOCTL_O1RTCTHERM_SET_THRESHOLDS, &req, (DWORD)sizeof(req), &req, (DWORD)sizeof(req), &ret, NULL)) {
            out_str("ERROR: Set thresholds failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        out_str("Thermal Thresholds Applied (clamped): warm="); out_i32(req.warm_mc / 1000);
        out_str("C hot="); out_i32(req.hot_mc / 1000);
        out_str("C crit="); out_i32(req.critical_mc / 1000); out_str("C\r\n");
    } else {
        print_usage();
        CloseHandle(hdev);
        ExitProcess(3U);
    }

    CloseHandle(hdev);
    ExitProcess(0U);
}
