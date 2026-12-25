/*
 * o1btnctl.c — Native ARM64 Windows CLI & Verification Tool for o1btn.sys
 *
 * Modes:
 *   o1btnctl.exe [--status]           Print live PMIC PCTRL_STATUS3, debouncer, HID stats & policy
 *   o1btnctl.exe --test-volup         Inject Volume Up (0xE9) -> verify Win11 native Volume OSD popup
 *   o1btnctl.exe --test-voldown       Inject Volume Down (0xEA) -> verify Win11 native Volume OSD popup
 *   o1btnctl.exe --test-mute          Inject Mute (0xE2)
 *   o1btnctl.exe --test-sleep         Inject Safe System Sleep (0x82)
 *   o1btnctl.exe --pwr-safe-sleep     Set Power Key policy = SAFE_SLEEP (default, zero accidental shutdown)
 *   o1btnctl.exe --pwr-power-down     Set Power Key policy = ALLOW_POWER_DOWN (long press >=1.2s -> 0x81)
 *   o1btnctl.exe --pwr-disabled       Set Power Key policy = DISABLED (telemetry only)
 *   o1btnctl.exe --monitor            Live poll button transitions for 15 seconds
 *   o1btnctl.exe --reset-counters     Zero event counters
 */

#include <stddef.h>
#include <stdint.h>

#include "o1btn_ioctl.h"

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
#define OPEN_EXISTING          3U
#define FILE_ATTRIBUTE_NORMAL  0x80U
#define STD_OUTPUT_HANDLE      ((DWORD)-11)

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

static void u_zero(void *dst, size_t n) {
    volatile BYTE *p = (volatile BYTE *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

static size_t u_strlen(const char *s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void out_str(const char *s) {
    DWORD len = (DWORD)u_strlen(s), w = 0;
    if (len > 0 && g_hOut != INVALID_HANDLE_VALUE && g_hOut != NULL) {
        WriteFile(g_hOut, s, len, &w, NULL);
    }
}

static void out_hex(uint64_t v, unsigned digits) {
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

static void out_u64(uint64_t v) {
    char tmp[24], buf[24];
    int n = 0;
    if (v == 0ULL) { out_str("0"); return; }
    while (v && n < 22) { tmp[n++] = (char)('0' + (v % 10ULL)); v /= 10ULL; }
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

static const char *pwr_mode_str(uint32_t m) {
    if (m == O1BTN_PWR_MODE_NATIVE_POWER_BTN) return "NATIVE_POWER_BTN (direct HID Power Button 0x81 press/release)";
    if (m == O1BTN_PWR_MODE_SAFE_SLEEP) return "SAFE_SLEEP (legacy short->Sleep 0x82 pulse)";
    if (m == O1BTN_PWR_MODE_DISABLED) return "DISABLED (telemetry only)";
    return "UNKNOWN";
}

static void print_status(const O1BTN_STATUS_INFO *s) {
    out_str("=== XRING O1 Physical Buttons Status (o1btn.sys) ===\r\n");
    out_str("  ABI Version    : "); out_hex(s->abi_version, 8);
    out_str("  Target: "); out_str(s->target_id == O1BTN_TARGET_ID_DIJUN ? "dijun (15S Pro)" : "jinghu (Pad 7 Ultra)");
    out_str("\r\n");
    out_str("  SPMI Ch1 Ready : "); out_u64(s->spmi_ready);
    out_str("  O1SpmiFfaSync Mutex: "); out_u64(s->spmi_mutex_ready);
    out_str("\r\n");
    out_str("  PCTRL_STATUS3  : "); out_hex(s->last_status3, 2);
    out_str("  RawMask="); out_hex(s->raw_key_mask, 2);
    out_str("  StableMask="); out_hex(s->stable_key_mask, 2);
    out_str("  CHG_DET="); out_u64(s->chg_det);
    out_str("\r\n");
    out_str("  PMIC RTC Epoch : "); out_u64(s->pmic_rtc_epoch);
    out_str("  SPMI OK="); out_u64(s->spmi_read_ok_cnt);
    out_str("  Err="); out_u64(s->spmi_read_err_cnt);
    out_str("  Glitches="); out_u64(s->glitch_reject_cnt);
    out_str("\r\n");
    out_str("  Power Policy   : "); out_str(pwr_mode_str(s->pwr_mode)); out_str("\r\n");
    out_str("  Timing         : poll="); out_u64(s->poll_interval_ms);
    out_str("ms  long_press="); out_u64(s->long_press_ms);
    out_str("ms  chord_mute="); out_u64(s->chord_mute_enable);
    out_str("\r\n");
    out_str("  Key Counters   : VolUp="); out_u64(s->vol_up_press_cnt);
    out_str("  VolDn="); out_u64(s->vol_dn_press_cnt);
    out_str("  MuteChord="); out_u64(s->mute_chord_cnt);
    out_str("  PwrShort="); out_u64(s->pwr_short_cnt);
    out_str("  PwrLong="); out_u64(s->pwr_long_cnt);
    out_str("  PwrStuck="); out_u64(s->pwr_stuck_suppressed_cnt);
    out_str("\r\n");
    out_str("  HIDClass Stats : desc="); out_u64(s->hid_desc_cnt);
    out_str("  rdesc="); out_u64(s->hid_rdesc_cnt);
    out_str("  read_irps="); out_u64(s->hid_read_irp_cnt);
    out_str("  delivered="); out_u64(s->hid_deliver_cnt);
    out_str("  queued="); out_u64(s->hid_queue_cnt);
    out_str("  injected="); out_u64(s->inject_cnt);
    out_str("\r\n");
}

void o1btnctl_entry(void) {
    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR *cmd = GetCommandLineW();

    if (wcmd_has(cmd, "--help") || wcmd_has(cmd, "-h")) {
        out_str("Usage: o1btnctl.exe [--status | --test-volup | --test-voldown | --test-mute |\r\n"
                "                     --test-sleep | --pwr-safe-sleep | --pwr-power-down |\r\n"
                "                     --pwr-disabled | --monitor | --reset-counters]\r\n");
        ExitProcess(0);
    }

    HANDLE h = CreateFileW(L"\\\\.\\O1Btn", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        out_str("[ERR] Failed to open \\\\.\\O1Btn, GetLastError=");
        out_u64(GetLastError());
        out_str("\r\n");
        ExitProcess(1);
    }

    DWORD ret = 0;
    if (wcmd_has(cmd, "--pwr-native") || wcmd_has(cmd, "--pwr-power-down") || wcmd_has(cmd, "--pwr-safe-sleep") || wcmd_has(cmd, "--pwr-disabled")) {
        O1BTN_CONFIG_REQ cfg;
        u_zero(&cfg, sizeof(cfg));
        cfg.flags = O1BTN_CFG_FLAG_PWR_MODE;
        if (wcmd_has(cmd, "--pwr-safe-sleep")) cfg.pwr_mode = O1BTN_PWR_MODE_SAFE_SLEEP;
        else if (wcmd_has(cmd, "--pwr-disabled")) cfg.pwr_mode = O1BTN_PWR_MODE_DISABLED;
        else cfg.pwr_mode = O1BTN_PWR_MODE_NATIVE_POWER_BTN;

        if (!DeviceIoControl(h, IOCTL_O1BTN_SET_CONFIG, &cfg, sizeof(cfg), NULL, 0, &ret, NULL)) {
            out_str("[ERR] IOCTL_O1BTN_SET_CONFIG failed err="); out_u64(GetLastError()); out_str("\r\n");
            CloseHandle(h);
            ExitProcess(2);
        }
        out_str("[OK] Updated PowerKeyMode -> "); out_str(pwr_mode_str(cfg.pwr_mode)); out_str("\r\n");
    }

    if (wcmd_has(cmd, "--reset-counters")) {
        (void)DeviceIoControl(h, IOCTL_O1BTN_RESET_COUNTERS, NULL, 0, NULL, 0, &ret, NULL);
        out_str("[OK] Counters reset.\r\n");
    }

    uint32_t inj_id = 0u;
    if (wcmd_has(cmd, "--test-volup"))        inj_id = O1BTN_INJECT_VOL_UP;
    else if (wcmd_has(cmd, "--test-voldown")) inj_id = O1BTN_INJECT_VOL_DOWN;
    else if (wcmd_has(cmd, "--test-mute"))    inj_id = O1BTN_INJECT_MUTE;
    else if (wcmd_has(cmd, "--test-sleep"))   inj_id = O1BTN_INJECT_SYS_SLEEP;

    if (inj_id != 0u) {
        O1BTN_INJECT_REQ req;
        u_zero(&req, sizeof(req));
        req.key_id = inj_id;
        req.hold_ms = 60u;
        if (!DeviceIoControl(h, IOCTL_O1BTN_INJECT_KEY, &req, sizeof(req), NULL, 0, &ret, NULL)) {
            out_str("[ERR] IOCTL_O1BTN_INJECT_KEY failed err="); out_u64(GetLastError()); out_str("\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        out_str("[OK] Synthetic HID key injected (id="); out_u64(inj_id); out_str(").\r\n");
    }

    if (wcmd_has(cmd, "--monitor")) {
        out_str("[MON] Monitoring physical buttons for 15s...\r\n");
        uint8_t prev = 0xFFu;
        for (uint32_t t = 0u; t < 300u; ++t) {
            O1BTN_STATUS_INFO st;
            u_zero(&st, sizeof(st));
            if (DeviceIoControl(h, IOCTL_O1BTN_GET_STATUS, NULL, 0, &st, sizeof(st), &ret, NULL)) {
                if (st.stable_key_mask != prev) {
                    prev = st.stable_key_mask;
                    out_str("  t="); out_u64((uint64_t)t * 50ULL);
                    out_str("ms status3="); out_hex(st.last_status3, 2);
                    out_str(" stable="); out_hex(st.stable_key_mask, 2);
                    out_str(" [");
                    if (prev & O1BTN_MASK_VOL_UP) out_str("VOL+ ");
                    if (prev & O1BTN_MASK_VOL_DOWN) out_str("VOL- ");
                    if (prev & O1BTN_MASK_POWER) out_str("PWR ");
                    if (prev == 0u) out_str("NONE");
                    out_str("]\r\n");
                }
            }
            Sleep(50);
        }
    }

    O1BTN_STATUS_INFO st;
    u_zero(&st, sizeof(st));
    if (!DeviceIoControl(h, IOCTL_O1BTN_GET_STATUS, NULL, 0, &st, sizeof(st), &ret, NULL)) {
        out_str("[ERR] IOCTL_O1BTN_GET_STATUS failed err="); out_u64(GetLastError()); out_str("\r\n");
        CloseHandle(h);
        ExitProcess(4);
    }
    print_status(&st);
    CloseHandle(h);
    ExitProcess(0);
}
