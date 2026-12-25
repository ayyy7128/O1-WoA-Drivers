/*
 * o1audioctl.c — Native ARM64 Windows CLI & Hardware Self-Test Tool for o1audio.sys (v1.0.1.0)
 */

#include <stddef.h>
#include <stdint.h>

#include "o1audio_ioctl.h"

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
    for (unsigned i = 0; i < digits; ++i) buf[i] = hx[(v >> ((digits - 1u - i) * 4u)) & 0xFu];
    buf[digits] = '\0';
    out_str("0x");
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

static void print_status(const O1AUDIO_STATUS_INFO *s) {
    out_str("=== XRING O1 Audio Pipeline Status (o1audio.sys v1.0.1.0) ===\r\n");
    out_str("  ABI="); out_hex(s->abi_version, 8);
    out_str("  Target="); out_str(s->target_id == O1AUDIO_TARGET_ID_DIJUN ? "dijun (15S Pro, 2x CS35L43)" : "jinghu (Pad 7 Ultra, 4x CS35L43 + 4x CS35L45)");
    out_str("\r\n");
    out_str("  PMIC MLDO7 (1.8V VA): ok="); out_i64(s->va_en_ok);
    out_str(" pwr="); out_hex(s->va_pwr_reg, 2);
    out_str(" vset="); out_hex(s->va_vset_reg, 2);
    out_str("  I2C Clks="); out_hex(s->i2c_clk_mask, 4);
    out_str("\r\n");
    out_str("  HW Mapped="); out_i64(s->hw_mapped);
    out_str("  Route="); out_i64(s->active_route);
    out_str("  Mic="); out_i64(s->active_mic);
    out_str("  MasterMuted="); out_i64(s->master_muted);
    out_str("  Vol(1/8dB)="); out_i64(s->master_vol_eighth_db);
    out_str("\r\n");
    out_str("  Safety Guards: clamp_hits="); out_i64(s->safety_clamp_hits);
    out_str("  fault_auto_mutes="); out_i64(s->fault_auto_mute_cnt);
    out_str("  dc_blocks="); out_i64(s->dc_blocked_blocks);
    out_str("  peak_clamps="); out_i64(s->peak_clamped_samples);
    out_str("\r\n");
    out_str("  SmartPA Array (count="); out_i64(s->pa_count);
    out_str(", present_mask="); out_hex(s->pa_present_mask, 2); out_str("):\r\n");
    for (uint32_t i = 0u; i < s->pa_count && i < O1AUDIO_MAX_SMARTPA; ++i) {
        const O1AUDIO_PA_STATUS *p = &s->pa[i];
        out_str("    ["); out_i64(i); out_str("] "); out_str(p->label);
        out_str(" i2c"); out_i64(p->bus_id); out_str("@"); out_hex(p->addr7, 2);
        out_str(p->chip_type == O1AUDIO_PA_CS35L45_TWEETER ? " CS35L45(TWT)" : " CS35L43(WFR)");
        out_str(" pres="); out_i64(p->present);
        out_str(" id="); out_hex(p->devid, 8);
        out_str(" rev="); out_hex(p->revid, 4);
        out_str(" bootCtrl="); out_hex(p->boot_amp_ctrl, 6);
        out_str(" mute="); out_i64(p->muted);
        out_str(" en="); out_i64(p->amp_enabled);
        out_str(" gain="); out_i64(p->analog_gain);
        out_str(" vol="); out_i64(p->dig_vol_eighth_db);
        out_str("\r\n");
    }
    out_str("  CS47L92 Codec (I2C2@0x1A): present="); out_i64(s->codec_present);
    out_str(" devid="); out_hex(s->codec_devid, 4);
    out_str(" rev="); out_hex(s->codec_revid, 4);
    out_str("\r\n");
    out_str("  ADSP/IPC: img="); out_hex(s->adsp_shmem_magic, 8);
    out_str(" booted="); out_i64(s->adsp_booted);
    out_str(" pwr_st="); out_hex(s->adsp_power_state, 2);
    out_str(" vote_rc="); out_hex(s->adsp_vote_rc, 4);
    out_str(" ipc_cfg="); out_hex(s->ipc_status_word, 8);
    out_str(" tx="); out_i64(s->adsp_ipc_tx_cnt);
    out_str(" rx="); out_i64(s->adsp_ipc_rx_cnt);
    out_str(" last="); out_hex(s->adsp_last_rsp_cmd, 4);
    out_str("/"); out_hex(s->adsp_last_rsp_res, 2);
    out_str(" r/w="); out_i64(s->adsp_smem_r_off); out_str("/"); out_i64(s->adsp_smem_w_off);
    out_str("\r\n");
    out_str("  PCM Rings: render="); out_i64(s->render_avail_bytes); out_str("/"); out_i64(s->render_ring_bytes);
    out_str("B frames="); out_i64(s->render_written_frames);
    out_str(" xruns="); out_i64(s->render_xruns);
    out_str("\r\n");
}

void o1audioctl_entry(void) {
    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR *cmd = GetCommandLineW();

    if (wcmd_has(cmd, "--help") || wcmd_has(cmd, "-h")) {
        out_str("Usage: o1audioctl.exe [--status | --probe | --adsp-boot | --selftest-tone |\r\n"
                "                       --mute | --emergency-mute | --route-speaker |\r\n"
                "                       --route-headset-cc1 | --route-headset-cc2 | --route-usb |\r\n"
                "                       --mic-main | --mic-array | --mic-off | --wavert]\r\n");
        ExitProcess(0);
    }

    HANDLE h = CreateFileW(L"\\\\.\\O1Audio", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        out_str("[ERR] Failed to open \\\\.\\O1Audio, GetLastError=");
        out_i64(GetLastError());
        out_str("\r\n");
        ExitProcess(1);
    }

    DWORD ret = 0;
    if (wcmd_has(cmd, "--emergency-mute")) {
        (void)DeviceIoControl(h, IOCTL_O1AUDIO_EMERGENCY_MUTE, NULL, 0, NULL, 0, &ret, NULL);
        out_str("[OK] Emergency mute applied.\r\n");
    } else if (wcmd_has(cmd, "--mute")) {
        O1AUDIO_VOLUME_REQ vr = { -1024, 0xFFFFFFFFu, 1u };
        (void)DeviceIoControl(h, IOCTL_O1AUDIO_SET_VOLUME, &vr, sizeof(vr), NULL, 0, &ret, NULL);
        out_str("[OK] SmartPAs muted.\r\n");
    }

    if (wcmd_has(cmd, "--selftest-tone")) {
        O1AUDIO_TONE_REQ tr = { 440u, 800u, O1AUDIO_SAFE_PCM_PEAK_SELFTEST, O1AUDIO_ROUTE_SPEAKER };
        O1AUDIO_TONE_REPLY rep;
        u_zero(&rep, sizeof(rep));
        if (!DeviceIoControl(h, IOCTL_O1AUDIO_SELFTEST_TONE, &tr, sizeof(tr), &rep, sizeof(rep), &ret, NULL)) {
            out_str("[ERR] IOCTL_O1AUDIO_SELFTEST_TONE failed err="); out_i64(GetLastError()); out_str("\r\n");
        } else {
            out_str("[SELFTEST] frames="); out_i64(rep.frames_generated);
            out_str(" max_abs="); out_i64(rep.max_sample_abs);
            out_str(" dc_mean="); out_i64(rep.dc_mean_sample);
            out_str(" auto_muted="); out_i64(rep.auto_muted_after);
            out_str(" hw_rc="); out_i64(rep.hw_rc);
            out_str(" startup_rsp="); out_hex(rep.adsp_startup_rsp, 2);
            out_str(" r_off_delta="); out_i64(rep.adsp_r_off_delta);
            out_str("\r\n");
        }
    }

    if (wcmd_has(cmd, "--wavert")) {
        O1AUDIO_WAVERT_INFO wi;
        u_zero(&wi, sizeof(wi));
        if (DeviceIoControl(h, IOCTL_O1AUDIO_GET_WAVERT_INFO, NULL, 0, &wi, sizeof(wi), &ret, NULL)) {
            out_str("[WAVERT] portcls_bound="); out_i64(wi.portcls_bound);
            out_str(" render_pa="); out_hex(wi.render_dma_pa, 12);
            out_str(" ("); out_i64(wi.render_dma_bytes); out_str("B)\r\n");
        }
    }

    O1AUDIO_STATUS_INFO st;
    u_zero(&st, sizeof(st));
    DWORD qcode = wcmd_has(cmd, "--adsp-boot") ? IOCTL_O1AUDIO_ADSP_BOOT :
                  wcmd_has(cmd, "--probe")     ? IOCTL_O1AUDIO_PROBE_HW : IOCTL_O1AUDIO_GET_STATUS;
    if (!DeviceIoControl(h, qcode, NULL, 0, &st, sizeof(st), &ret, NULL)) {
        out_str("[ERR] Status query failed err="); out_i64(GetLastError()); out_str("\r\n");
        CloseHandle(h);
        ExitProcess(2);
    }
    print_status(&st);
    CloseHandle(h);
    ExitProcess(0);
}
