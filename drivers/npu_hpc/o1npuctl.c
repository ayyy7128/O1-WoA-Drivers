/*
 * o1npuctl.c - Native ARM64 Windows CLI & Silicon Verifier for o1npu.sys (v1.0.1.1)
 *              Dual-device: Xiaomi Pad 7 Ultra (jinghu) & Xiaomi 15S Pro (dijun)
 *
 * Usage:
 *   o1npuctl.exe [--info]           Query board, power mask, SMMU IDR0/1/3/5, 5 OPPs, MBOX RIS
 *   o1npuctl.exe --telemetry        Live BL31 0xC3002501 profile + VoteMng M2 + SMMU + counters
 *   o1npuctl.exe --selftest         Run hardware & VirtIO vring self-test suite (0-SEA safe)
 *   o1npuctl.exe --power-probe      Explicit gated VoteMng M3 ON + SMC 0xC3002300/0xC3002501 check + SMMU/MBOX probe
 *   o1npuctl.exe --power on|off     Toggle npu_subsys power domain safely via gated VoteMng M3
 *   o1npuctl.exe --freq <min> <max> Vote npu_freq (MHz in {177, 355, 538, 855, 1200})
 *   o1npuctl.exe --vdsp-stat        Query VDSP status register via CPU0-pinned BL31 0xC3000406
 *   o1npuctl.exe --task-ping        Submit VirtIO vring loopback task + check FNV-1a checksum
 */

#include <stddef.h>
#include <stdint.h>

#include "o1npu_regs.h"
#include "o1npu_ioctl.h"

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
static HANDLE g_hLog = INVALID_HANDLE_VALUE;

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
    if (len == 0U) return;
    if (g_hOut != INVALID_HANDLE_VALUE && g_hOut != NULL) {
        WriteFile(g_hOut, s, len, &w, NULL);
    }
    if (g_hLog != INVALID_HANDLE_VALUE && g_hLog != NULL) {
        WriteFile(g_hLog, s, len, &w, NULL);
    }
}

static void out_hex(uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789ABCDEF";
    char buf[20];
    if (digits > 16U) digits = 16U;
    for (unsigned i = 0U; i < digits; ++i) {
        buf[i] = hx[(v >> ((digits - 1U - i) * 4U)) & 0xFU];
    }
    buf[digits] = '\0';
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

static int wcmd_contains(const WCHAR *w, const char *needle) {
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

static int parse_two_u32_after(const WCHAR *w, const char *flag, uint32_t *a, uint32_t *b) {
    if (!w || !flag || !a || !b) return 0;
    for (size_t i = 0; w[i] != 0; ++i) {
        size_t j = 0;
        while (flag[j] != '\0') {
            WCHAR wc = w[i + j];
            if (wc >= 'A' && wc <= 'Z') wc = (WCHAR)(wc + 32);
            char nc = flag[j];
            if (nc >= 'A' && nc <= 'Z') nc = (char)(nc + 32);
            if (wc != (WCHAR)(uint8_t)nc) break;
            ++j;
        }
        if (flag[j] == '\0') {
            size_t p = i + j;
            while (w[p] == ' ' || w[p] == '\t') ++p;
            uint32_t v1 = 0U, v2 = 0U;
            int d1 = 0, d2 = 0;
            while (w[p] >= '0' && w[p] <= '9') { v1 = v1 * 10U + (uint32_t)(w[p] - '0'); d1 = 1; ++p; }
            while (w[p] == ' ' || w[p] == '\t') ++p;
            while (w[p] >= '0' && w[p] <= '9') { v2 = v2 * 10U + (uint32_t)(w[p] - '0'); d2 = 1; ++p; }
            if (d1 && d2) { *a = v1; *b = v2; return 1; }
        }
    }
    return 0;
}

static HANDLE open_npu_wait(void) {
    for (int i = 0; i < 40; ++i) {
        HANDLE h = CreateFileW(L"\\\\.\\O1Npu", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) return h;
        Sleep(250U);
    }
    return INVALID_HANDLE_VALUE;
}

static void print_info(HANDLE h) {
    O1NPU_INFO info;
    DWORD ret = 0U;
    u_zero(&info, sizeof(info));
    if (!DeviceIoControl(h, IOCTL_O1NPU_GET_INFO, NULL, 0U, &info, (DWORD)sizeof(info), &ret, NULL)) {
        out_str("[FAIL] IOCTL_O1NPU_GET_INFO err="); out_u64(GetLastError()); out_str("\r\n");
        return;
    }
    out_str("=== O1NPU Device Info ===\r\n");
    out_str("  Board      : ");
    out_str((info.board_id == O1NPU_BOARD_DIJUN) ? "dijun (Xiaomi 15S Pro)" : "jinghu (Xiaomi Pad 7 Ultra)");
    out_str("\r\n  Stage      : "); out_u64(info.stage);
    out_str("  HwReady="); out_u64(info.hw_ready);
    out_str("  BootRc="); out_u64(info.boot_rc);
    out_str("  BringupUs="); out_u64(info.bringup_us);
    out_str("\r\n  Caps       : 0x"); out_hex(info.capabilities, 8U);
    out_str("  PowerMask=0x"); out_hex(info.power_mask, 2U);
    out_str("  Usage="); out_u64(info.npu_usage_status);
    out_str("\r\n  SMMU IDRs  : IDR0=0x"); out_hex(info.smmu_idr0, 8U);
    out_str(" IDR1=0x"); out_hex(info.smmu_idr1, 8U);
    out_str(" IDR3=0x"); out_hex(info.smmu_idr3, 8U);
    out_str(" IDR5=0x"); out_hex(info.smmu_idr5, 8U);
    out_str(info.smmu_idr_match ? " [MATCH]" : " [MISMATCH]");
    out_str("\r\n  MBOX RIS   : RIS2=0x"); out_hex(info.mbox_ris_rpmsg, 8U);
    out_str(" RIS3=0x"); out_hex(info.mbox_ris_resv0, 8U);
    out_str(" RIS4=0x"); out_hex(info.mbox_ris_resv1, 8U);
    out_str("\r\n  OPPs (MHz) : ");
    for (uint32_t i = 0U; i < info.opp_count && i < XRING_NPU_OPP_COUNT; ++i) {
        if (i) out_str(", ");
        out_u64(info.opp_mhz[i]);
    }
    out_str("\r\n");
}

static void print_telemetry(HANDLE h) {
    O1NPU_TELEMETRY t;
    DWORD ret = 0U;
    u_zero(&t, sizeof(t));
    if (!DeviceIoControl(h, IOCTL_O1NPU_GET_TELEMETRY, NULL, 0U, &t, (DWORD)sizeof(t), &ret, NULL)) {
        out_str("[FAIL] IOCTL_O1NPU_GET_TELEMETRY err="); out_u64(GetLastError()); out_str("\r\n");
        return;
    }
    out_str("=== O1NPU Live Telemetry ===\r\n");
    out_str("  BL31 0xC3002501: rc=0x"); out_hex(t.bl31_profile_rc, 8U);
    out_str(" freq0="); out_u64(t.bl31_freq0_khz); out_str(" kHz");
    out_str(" freq1="); out_u64(t.bl31_freq1_khz); out_str(" kHz");
    out_str(" volt="); out_u64(t.bl31_volt_raw);
    out_str(" active=0x"); out_hex(t.bl31_active_flag, 4U);
    out_str("\r\n  VoteMng M2 arb5: min="); out_u64(t.vm_min_mhz);
    out_str(" MHz  max="); out_u64(t.vm_max_mhz);
    out_str(" MHz  dmd="); out_u64(t.vm_dmd_mhz); out_str(" MHz");
    out_str("\r\n  LPIS_ACTRL+7B8 : 0x"); out_hex(t.lpis_usage_raw, 8U);
    out_str("  PowerMask=0x"); out_hex(t.power_mask, 2U);
    out_str("\r\n  SMMU CR0/GERR  : CR0=0x"); out_hex(t.smmu_cr0, 8U);
    out_str("  GERROR=0x"); out_hex(t.smmu_gerror, 8U);
    out_str("\r\n  Counters       : tasks_sub="); out_u64(t.tasks_submitted);
    out_str(" tasks_cmp="); out_u64(t.tasks_completed);
    out_str(" mbox_tx="); out_u64(t.mbox_tx_count);
    out_str("\r\n");
}

static void out_i32(int32_t v) {
    if (v < 0) {
        out_str("-");
        out_u64((uint64_t)(-(int64_t)v));
    } else {
        out_u64((uint64_t)v);
    }
}

static const char *gate_rc_name(int32_t rc) {
    switch (rc) {
        case O1NPU_GATE_ALLOW:                 return "ALLOW";
        case O1NPU_GATE_ERR_NO_VOTE_IDLE:      return "NO_VOTE_IDLE";
        case O1NPU_GATE_ERR_ACK_STALE_IDLE:    return "ACK_STALE_IDLE_FALSE_POSITIVE";
        case O1NPU_GATE_ERR_ACK_TIMEOUT:       return "ACK_TIMEOUT";
        case O1NPU_GATE_ERR_XCTRL_SMC_FAIL:    return "XCTRL_0xC3002300_SMC_FAIL";
        case O1NPU_GATE_ERR_XCTRL_NOT_POWERED: return "XCTRL_0xC3002300_NOT_POWERED";
        case O1NPU_GATE_ERR_PROFILE_SMC_FAIL:  return "PROFILE_0xC3002501_SMC_FAIL";
        case O1NPU_GATE_ERR_NPU_CLK_VOLT_OFF:  return "NPU_CLK_VOLT_OFF";
        case O1NPU_GATE_ERR_USAGE_CONFLICT:    return "LPIS_USAGE_CONFLICT";
        case O1NPU_GATE_ERR_BOOT_POLICY_BLOCK: return "BOOT_POLICY_BLOCK";
        default:                               return "UNKNOWN_ERR";
    }
}

static int run_power_probe(HANDLE h) {
    O1NPU_POWER_PROBE_REPLY rep;
    DWORD ret = 0U;
    u_zero(&rep, sizeof(rep));
    if (!DeviceIoControl(h, IOCTL_O1NPU_POWER_PROBE, NULL, 0U, &rep, (DWORD)sizeof(rep), &ret, NULL)) {
        out_str("[FAIL] IOCTL_O1NPU_POWER_PROBE err="); out_u64(GetLastError()); out_str("\r\n");
        return 1;
    }
    out_str("=== O1NPU Explicit Gated Power-Probe ===\r\n");
    out_str("  Gate RC        : "); out_i32(rep.gate_rc);
    out_str(" ("); out_str(gate_rc_name(rep.gate_rc)); out_str(")\r\n");
    out_str("  Probe Allowed  : "); out_str(rep.probe_allowed ? "YES" : "NO (HARD-BLOCKED)");
    out_str("  PowerMask=0x"); out_hex(rep.power_mask, 2U);
    out_str("\r\n  VoteMng M3 ACK : pre="); out_u64(rep.ack_before);
    out_str(" saw_busy="); out_u64(rep.ack_saw_busy);
    out_str(" post="); out_u64(rep.ack_after);
    out_str(" spin="); out_u64(rep.ack_spin_count);
    out_str("\r\n  SMC 0xC3002300 : rc=0x"); out_hex(rep.xctrl_smc_rc, 8U);
    out_str(" powered="); out_u64(rep.xctrl_powered);
    out_str("\r\n  SMC 0xC3002501 : rc=0x"); out_hex(rep.profile_smc_rc, 8U);
    out_str(" freq0="); out_u64(rep.profile_freq0_khz); out_str(" kHz");
    out_str(" volt="); out_u64(rep.profile_volt_raw);
    out_str(" active=0x"); out_hex(rep.profile_active, 4U);
    out_str("\r\n  Subsys Probe   : smmu="); out_u64(rep.smmu_probed);
    out_str(" idr_match="); out_u64(rep.smmu_idr_match);
    out_str(" mbox="); out_u64(rep.mbox_probed);
    out_str("\r\n");
    return (rep.gate_rc == O1NPU_GATE_ALLOW && rep.probe_allowed != 0U) ? 0 : 1;
}

static int run_selftest(HANDLE h) {
    O1NPU_SELFTEST_REPLY st;
    DWORD ret = 0U;
    u_zero(&st, sizeof(st));
    if (!DeviceIoControl(h, IOCTL_O1NPU_SELFTEST, NULL, 0U, &st, (DWORD)sizeof(st), &ret, NULL)) {
        out_str("[FAIL] IOCTL_O1NPU_SELFTEST err="); out_u64(GetLastError()); out_str("\r\n");
        return 1;
    }
    out_str("=== O1NPU Hardware Self-Test ===\r\n");
    out_str("  run_mask=0x"); out_hex(st.run_mask, 4U);
    out_str("  pass_mask=0x"); out_hex(st.pass_mask, 4U);
    out_str("  vring_csum=0x"); out_hex(st.vring_checksum, 8U);
    out_str("\r\n  [0] PRJ-060 Firewall Guard : "); out_str((st.pass_mask & O1NPU_ST_PRJ060_GUARD)     ? "PASS" : "FAIL");
    out_str("\r\n  [1] BL31 Profile SMC       : "); out_str((st.pass_mask & O1NPU_ST_BL31_PROFILE_SMC) ? "PASS" : "WARN");
    out_str("\r\n  [2] LPIS_ACTRL Usage Read  : "); out_str((st.pass_mask & O1NPU_ST_LPIS_ACTRL_READ)  ? "PASS" : "FAIL");
    out_str("\r\n  [3] VoteMng M2 Freq Read   : "); out_str((st.pass_mask & O1NPU_ST_VOTEMNG_FREQ_READ)? "PASS" : "FAIL");
    out_str("\r\n  [4] VoteMng M3 Subsys Pwr  : ");
    out_str(!(st.run_mask & O1NPU_ST_SUBSYS_POWER) ? "SKIP (run --power-probe)" : ((st.pass_mask & O1NPU_ST_SUBSYS_POWER) ? "PASS" : "FAIL"));
    out_str("\r\n  [5] ARM SMMUv3 IDR Match   : ");
    out_str(!(st.run_mask & O1NPU_ST_SMMU_IDR_MATCH) ? "SKIP (run --power-probe)" : ((st.pass_mask & O1NPU_ST_SMMU_IDR_MATCH) ? "PASS" : "FAIL"));
    out_str("\r\n  [6] HPC Mailbox Probe      : ");
    out_str(!(st.run_mask & O1NPU_ST_MBOX_PROBE) ? "SKIP (run --power-probe)" : ((st.pass_mask & O1NPU_ST_MBOX_PROBE) ? "PASS" : "FAIL"));
    out_str("\r\n  [7] VirtIO vring Loopback  : "); out_str((st.pass_mask & O1NPU_ST_VRING_LOOPBACK)   ? "PASS" : "FAIL");
    out_str("\r\n  OVERALL                    : "); out_str(st.overall_pass ? "PASS\r\n" : "FAIL\r\n");
    return st.overall_pass ? 0 : 1;
}

void mainCRTStartup(void) {
    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    g_hLog = CreateFileW(L"C:\\Windows\\O1Drivers\\o1npuctl.log",
                         GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    const WCHAR *cmd = GetCommandLineW();
    HANDLE h = open_npu_wait();
    if (h == INVALID_HANDLE_VALUE) {
        out_str("[FAIL] Unable to open \\\\.\\O1Npu (err="); out_u64(GetLastError()); out_str(")\r\n");
        if (g_hLog != INVALID_HANDLE_VALUE) CloseHandle(g_hLog);
        ExitProcess(2U);
    }

    int rc = 0;
    uint32_t fmin = 0U, fmax = 0U;
    if (wcmd_contains(cmd, "--power-probe")) {
        rc = run_power_probe(h);
        print_info(h);
    } else if (wcmd_contains(cmd, "--selftest")) {
        print_info(h);
        print_telemetry(h);
        rc = run_selftest(h);
    } else if (wcmd_contains(cmd, "--telemetry")) {
        print_telemetry(h);
    } else if (wcmd_contains(cmd, "--power on")) {
        O1NPU_POWER_REQ req = { O1NPU_PWR_DOMAIN_SUBSYS, 1U, 0U, 0U };
        O1NPU_POWER_REPLY rep;
        DWORD ret = 0U;
        u_zero(&rep, sizeof(rep));
        BOOL ok = DeviceIoControl(h, IOCTL_O1NPU_POWER_CTRL, &req, (DWORD)sizeof(req), &rep, (DWORD)sizeof(rep), &ret, NULL);
        out_str(ok ? "[PASS] npu_subsys ON" : "[FAIL] npu_subsys ON");
        out_str(" power_mask=0x"); out_hex(rep.power_mask, 2U); out_str("\r\n");
        rc = ok ? 0 : 1;
    } else if (wcmd_contains(cmd, "--power off")) {
        O1NPU_POWER_REQ req = { O1NPU_PWR_DOMAIN_SUBSYS, 0U, 0U, 0U };
        O1NPU_POWER_REPLY rep;
        DWORD ret = 0U;
        u_zero(&rep, sizeof(rep));
        BOOL ok = DeviceIoControl(h, IOCTL_O1NPU_POWER_CTRL, &req, (DWORD)sizeof(req), &rep, (DWORD)sizeof(rep), &ret, NULL);
        out_str(ok ? "[PASS] npu_subsys OFF" : "[FAIL] npu_subsys OFF");
        out_str(" power_mask=0x"); out_hex(rep.power_mask, 2U); out_str("\r\n");
        rc = ok ? 0 : 1;
    } else if (parse_two_u32_after(cmd, "--freq", &fmin, &fmax)) {
        O1NPU_FREQ_REQ req = { fmin, fmax, 0U, 0U };
        O1NPU_FREQ_REPLY rep;
        DWORD ret = 0U;
        u_zero(&rep, sizeof(rep));
        BOOL ok = DeviceIoControl(h, IOCTL_O1NPU_SET_FREQ, &req, (DWORD)sizeof(req), &rep, (DWORD)sizeof(rep), &ret, NULL);
        out_str(ok ? "[PASS] SET_FREQ" : "[FAIL] SET_FREQ");
        out_str(" applied="); out_u64(rep.applied_min_mhz); out_str(".."); out_u64(rep.applied_max_mhz);
        out_str(" MHz readback="); out_u64(rep.readback_min_mhz); out_str(".."); out_u64(rep.readback_max_mhz);
        out_str(" MHz\r\n");
        rc = ok ? 0 : 1;
    } else if (wcmd_contains(cmd, "--vdsp-stat")) {
        O1NPU_VDSP_REQ req = { O1NPU_VDSP_OP_READ_STAT, 0U, 0U, 0U };
        O1NPU_VDSP_REPLY rep;
        DWORD ret = 0U;
        u_zero(&rep, sizeof(rep));
        BOOL ok = DeviceIoControl(h, IOCTL_O1NPU_VDSP_CTRL, &req, (DWORD)sizeof(req), &rep, (DWORD)sizeof(rep), &ret, NULL);
        out_str(ok ? "[PASS] VDSP READREG" : "[FAIL] VDSP READREG");
        out_str(" a0=0x"); out_hex(rep.smc_a0, 16U);
        out_str(" a1=0x"); out_hex(rep.smc_a1, 16U); out_str("\r\n");
        rc = ok ? 0 : 1;
    } else if (wcmd_contains(cmd, "--task-ping")) {
        O1NPU_TASK_SUBMIT req;
        O1NPU_TASK_REPLY  rep;
        DWORD ret = 0U;
        u_zero(&req, sizeof(req));
        u_zero(&rep, sizeof(rep));
        req.op            = O1NPU_TASK_OP_VRING_LOOPBACK;
        req.priority      = 0U;
        req.payload_bytes = 12U;
        req.client_tag    = 0x014E505500000001ULL;
        const char msg[12] = "O1NPU_PING!";
        for (int i = 0; i < 12; ++i) req.payload[i] = (uint8_t)msg[i];
        BOOL ok = DeviceIoControl(h, IOCTL_O1NPU_SUBMIT_TASK, &req, (DWORD)sizeof(req), &rep, (DWORD)sizeof(rep), &ret, NULL);
        out_str((ok && rep.status == O1NPU_TASK_STATUS_OK) ? "[PASS] TASK_PING" : "[FAIL] TASK_PING");
        out_str(" task_id="); out_u64(rep.task_id);
        out_str(" vring_idx="); out_u64(rep.vring_idx);
        out_str(" csum=0x"); out_hex(rep.checksum, 8U); out_str("\r\n");
        rc = (ok && rep.status == O1NPU_TASK_STATUS_OK) ? 0 : 1;
    } else {
        print_info(h);
        print_telemetry(h);
    }

    CloseHandle(h);
    if (g_hLog != INVALID_HANDLE_VALUE) CloseHandle(g_hLog);
    ExitProcess((UINT)rc);
}
