/*
 * o1sensorctl.c - Freestanding ARM64 diagnostic & injection CLI for o1sensor.sys
 *
 * Commands:
 *   o1sensorctl status
 *   o1sensorctl probe | reinit
 *   o1sensorctl watch [count]
 *   o1sensorctl inject <ax_mg> <ay_mg> <az_mg> [gx_mdps gy_mdps gz_mdps]
 *   o1sensorctl clear
 *   o1sensorctl log
 *   o1sensorctl ddrlog
 */

#include <stdint.h>
#include <stddef.h>
#include "o1sensor_ioctl.h"

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WCHAR;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE    ((DWORD)-11)
#define GENERIC_READ         0x80000000U
#define GENERIC_WRITE        0x40000000U
#define FILE_SHARE_READ      0x00000001U
#define FILE_SHARE_WRITE     0x00000002U
#define OPEN_EXISTING        3U

__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite, DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) const char *GetCommandLineA(void);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, void *lpSec, DWORD dwCreationDisposition, DWORD dwFlags, HANDLE hTemplate);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode, void *lpInBuffer, DWORD nInBufferSize, void *lpOutBuffer, DWORD nOutBufferSize, DWORD *lpBytesReturned, void *lpOverlapped);
__declspec(dllimport) BOOL   CloseHandle(HANDLE hObject);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) void   Sleep(DWORD dwMilliseconds);
__declspec(dllimport) void   ExitProcess(uint32_t uExitCode);

static HANDLE g_out = NULL;

static void out_str(const char *s) {
    DWORD n = 0;
    while (s[n]) n++;
    if (n && g_out) {
        DWORD w = 0;
        WriteFile(g_out, s, n, &w, NULL);
    }
}

static void out_i32(int32_t v) {
    char buf[16];
    int pos = 0;
    uint32_t u;
    if (v < 0) {
        out_str("-");
        u = (uint32_t)(-(v + 1)) + 1U;
    } else {
        u = (uint32_t)v;
    }
    if (u == 0U) {
        out_str("0");
        return;
    }
    while (u > 0U) {
        buf[pos++] = (char)('0' + (u % 10U));
        u /= 10U;
    }
    char rev[16];
    for (int i = 0; i < pos; i++) rev[i] = buf[pos - 1 - i];
    rev[pos] = '\0';
    out_str(rev);
}

static void out_u32(uint32_t u) {
    char buf[16];
    int pos = 0;
    if (u == 0U) {
        out_str("0");
        return;
    }
    while (u > 0U) {
        buf[pos++] = (char)('0' + (u % 10U));
        u /= 10U;
    }
    char rev[16];
    for (int i = 0; i < pos; i++) rev[i] = buf[pos - 1 - i];
    rev[pos] = '\0';
    out_str(rev);
}

static void out_hex32(uint32_t v) {
    static const char hx[] = "0123456789ABCDEF";
    char buf[11];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 8; i++) buf[2 + i] = hx[(v >> (28 - i * 4)) & 0xFU];
    buf[10] = '\0';
    out_str(buf);
}

static void out_hex_bytes(const uint8_t *p, uint32_t n) {
    static const char hx[] = "0123456789ABCDEF";
    char b[4];
    for (uint32_t i = 0; i < n; i++) {
        b[0] = hx[p[i] >> 4];
        b[1] = hx[p[i] & 0xFU];
        b[2] = (i + 1U < n) ? ' ' : '\0';
        b[3] = '\0';
        out_str(b);
    }
}

static int str_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int32_t parse_i32(const char *s) {
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }
    int32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return neg ? -v : v;
}

static const char *state_name(uint32_t s) {
    switch (s) {
    case O1SENSOR_STATE_INIT:           return "INIT";
    case O1SENSOR_STATE_ALREADY_BOOTED: return "ALREADY_BOOTED";
    case O1SENSOR_STATE_BOOTED_BY_DRV:  return "BOOTED_BY_DRV";
    case O1SENSOR_STATE_ACTIVE:         return "ACTIVE";
    case O1SENSOR_STATE_STANDBY_DIAG:   return "STANDBY_DIAG";
    default:                            return "UNKNOWN";
    }
}

static void print_status(const O1SENSOR_STATUS *st, int verbose) {
    out_str("o1sensor status (v"); out_hex32(st->driver_version); out_str("): state=");
    out_str(state_name(st->boot_state));
    out_str(" sh_status="); out_hex32(st->sh_status_raw);
    out_str(" spmi_rails="); out_hex32(st->spmi_rail_mask);
    out_str(" last_err="); out_hex32(st->last_error);
    out_str("\r\n");

    out_str("  IPC: tx="); out_u32(st->ipc_tx_count);
    out_str(" rx="); out_u32(st->ipc_rx_count);
    out_str(" err="); out_u32(st->ipc_err_count);
    out_str(" hid_sent="); out_u32(st->hid_reports_sent);
    out_str(" inject="); out_u32(st->inject_active);
    out_str("\r\n");

    out_str("  Accel (mG): X="); out_i32(st->accel_mg[0]);
    out_str(" Y="); out_i32(st->accel_mg[1]);
    out_str(" Z="); out_i32(st->accel_mg[2]);
    out_str(" (found="); out_u32(st->accel_found);
    out_str(" samples="); out_u32(st->accel_samples);
    out_str(" hid_rep="); out_u32(st->hid_accel_reporting);
    out_str(" iv="); out_u32(st->hid_accel_interval_ms); out_str("ms)\r\n");

    out_str("  Gyro (mdps): X="); out_i32(st->gyro_mdps[0]);
    out_str(" Y="); out_i32(st->gyro_mdps[1]);
    out_str(" Z="); out_i32(st->gyro_mdps[2]);
    out_str(" (found="); out_u32(st->gyro_found);
    out_str(" samples="); out_u32(st->gyro_samples);
    out_str(" hid_rep="); out_u32(st->hid_gyro_reporting);
    out_str(" iv="); out_u32(st->hid_gyro_interval_ms); out_str("ms)\r\n");

    if (verbose && st->raw_rx_total > 0U) {
        uint32_t cnt = (st->raw_rx_total < O1SENSOR_RAW_RING_COUNT) ? st->raw_rx_total : O1SENSOR_RAW_RING_COUNT;
        out_str("  Last RX packets (total="); out_u32(st->raw_rx_total); out_str("):\r\n");
        for (uint32_t i = 0; i < cnt; i++) {
            out_str("    ["); out_u32(i); out_str("] tag="); out_u32(st->raw_rx[i].tag);
            out_str(" len="); out_u32(st->raw_rx[i].length); out_str(": ");
            uint32_t show = (st->raw_rx[i].length > O1SENSOR_RAW_PKT_MAX) ? O1SENSOR_RAW_PKT_MAX : st->raw_rx[i].length;
            out_hex_bytes(st->raw_rx[i].data, show);
            out_str("\r\n");
        }
    }
}

static uint32_t parse_u32_auto(const char *s) {
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        uint32_t v = 0;
        s += 2;
        while (*s) {
            uint32_t d;
            if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
            else if (*s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
            else if (*s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
            else break;
            v = (v << 4) | d;
            s++;
        }
        return v;
    }
    return (uint32_t)parse_i32(s);
}

static uint32_t parse_hex_bytes(const char *s, uint8_t *out, uint32_t max_len) {
    uint32_t n = 0;
    while (*s && *(s + 1) && n < max_len) {
        int hi = -1, lo = -1;
        char c0 = s[0], c1 = s[1];
        if (c0 >= '0' && c0 <= '9') hi = c0 - '0';
        else if (c0 >= 'a' && c0 <= 'f') hi = c0 - 'a' + 10;
        else if (c0 >= 'A' && c0 <= 'F') hi = c0 - 'A' + 10;
        if (c1 >= '0' && c1 <= '9') lo = c1 - '0';
        else if (c1 >= 'a' && c1 <= 'f') lo = c1 - 'a' + 10;
        else if (c1 >= 'A' && c1 <= 'F') lo = c1 - 'A' + 10;
        if (hi < 0 || lo < 0) break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    return n;
}

static int parse_args(const char *cmd, char tokens[12][160]) {
    int argc = 0;
    const char *p = cmd;
    while (*p && argc < 12) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        int len = 0;
        if (*p == '"') {
            p++;
            while (*p && *p != '"' && len < 159) tokens[argc][len++] = *p++;
            if (*p == '"') p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && len < 159) tokens[argc][len++] = *p++;
        }
        tokens[argc][len] = '\0';
        argc++;
    }
    return argc;
}

static char g_log_buf[O1SENSOR_LOG_OUT_MAX];

void mainCRTStartup(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    char argv[12][160];
    int argc = parse_args(GetCommandLineA(), argv);

    if (argc < 2) {
        out_str("Usage: o1sensorctl <status | probe | reinit | watch [n] | inject ax ay az [gx gy gz] | clear | log | ddrlog>\r\n");
        ExitProcess(1);
    }

    HANDLE h = CreateFileW(O1SENSOR_USER_PATH_W, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        out_str("ERROR: cannot open \\\\.\\O1Sensor (err=");
        out_u32(GetLastError());
        out_str(")\r\n");
        ExitProcess(2);
    }

    O1SENSOR_STATUS st;
    DWORD br = 0;

    if (str_eq(argv[1], "status")) {
        if (!DeviceIoControl(h, IOCTL_O1SENSOR_GET_STATUS, NULL, 0, &st, sizeof(st), &br, NULL)) {
            out_str("ERROR: GET_STATUS failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        print_status(&st, 1);
    } else if (str_eq(argv[1], "probe") || str_eq(argv[1], "reinit")) {
        if (!DeviceIoControl(h, IOCTL_O1SENSOR_PROBE_REINIT, NULL, 0, NULL, 0, &br, NULL)) {
            out_str("ERROR: PROBE_REINIT failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        out_str("SensorHub probe/reinit triggered.\r\n");
    } else if (str_eq(argv[1], "watch")) {
        int count = (argc >= 3) ? parse_i32(argv[2]) : 20;
        if (count <= 0) count = 20;
        for (int i = 0; i < count; i++) {
            if (DeviceIoControl(h, IOCTL_O1SENSOR_GET_STATUS, NULL, 0, &st, sizeof(st), &br, NULL)) {
                out_str("["); out_i32(i); out_str("] A=(");
                out_i32(st.accel_mg[0]); out_str(",");
                out_i32(st.accel_mg[1]); out_str(",");
                out_i32(st.accel_mg[2]); out_str(")mG G=(");
                out_i32(st.gyro_mdps[0]); out_str(",");
                out_i32(st.gyro_mdps[1]); out_str(",");
                out_i32(st.gyro_mdps[2]); out_str(")mdps rx=");
                out_u32(st.ipc_rx_count); out_str(" hid=");
                out_u32(st.hid_reports_sent); out_str("\r\n");
            }
            Sleep(250);
        }
    } else if (str_eq(argv[1], "inject")) {
        if (argc < 5) {
            out_str("Usage: o1sensorctl inject <ax_mg> <ay_mg> <az_mg> [gx_mdps gy_mdps gz_mdps]\r\n");
            CloseHandle(h);
            ExitProcess(1);
        }
        O1SENSOR_INJECT_REQ req;
        req.accel_mg[0] = parse_i32(argv[2]);
        req.accel_mg[1] = parse_i32(argv[3]);
        req.accel_mg[2] = parse_i32(argv[4]);
        req.gyro_mdps[0] = 0; req.gyro_mdps[1] = 0; req.gyro_mdps[2] = 0;
        req.flags = O1SENSOR_INJECT_ACCEL;
        if (argc >= 8) {
            req.gyro_mdps[0] = parse_i32(argv[5]);
            req.gyro_mdps[1] = parse_i32(argv[6]);
            req.gyro_mdps[2] = parse_i32(argv[7]);
            req.flags |= O1SENSOR_INJECT_GYRO;
        }
        if (!DeviceIoControl(h, IOCTL_O1SENSOR_INJECT, &req, sizeof(req), NULL, 0, &br, NULL)) {
            out_str("ERROR: INJECT failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        out_str("Injected Accel=("); out_i32(req.accel_mg[0]); out_str(",");
        out_i32(req.accel_mg[1]); out_str(","); out_i32(req.accel_mg[2]); out_str(") mG\r\n");
    } else if (str_eq(argv[1], "clear")) {
        if (!DeviceIoControl(h, IOCTL_O1SENSOR_CLEAR_INJECT, NULL, 0, NULL, 0, &br, NULL)) {
            out_str("ERROR: CLEAR_INJECT failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        out_str("Inject override cleared; live SensorHub feed restored.\r\n");
    } else if (str_eq(argv[1], "log")) {
        if (!DeviceIoControl(h, IOCTL_O1SENSOR_READ_LOG, NULL, 0, g_log_buf, sizeof(g_log_buf), &br, NULL)) {
            out_str("ERROR: READ_LOG failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        if (br > 0U && g_out) {
            DWORD w = 0;
            WriteFile(g_out, g_log_buf, br, &w, NULL);
        } else {
            out_str("(driver ring log empty)\r\n");
        }
    } else if (str_eq(argv[1], "ddrlog")) {
        if (!DeviceIoControl(h, IOCTL_O1SENSOR_READ_DDR_LOG, NULL, 0, g_log_buf, sizeof(g_log_buf), &br, NULL)) {
            out_str("ERROR: READ_DDR_LOG failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        if (br > 0U && g_out) {
            DWORD w = 0;
            WriteFile(g_out, g_log_buf, br, &w, NULL);
        } else {
            out_str("(SensorHub DDR log empty)\r\n");
        }
    } else if (str_eq(argv[1], "tx") || str_eq(argv[1], "txshm")) {
        /* tx <src_chn> <tag> <cmd> [hex_payload]
         * txshm <src_chn> <tag> <cmd> <shm_pad_len> <pad_byte> <hex_payload> */
        int is_shm = str_eq(argv[1], "txshm");
        if ((!is_shm && argc < 5) || (is_shm && argc < 8)) {
            out_str("Usage: o1sensorctl tx <src> <tag> <cmd> [hex] | txshm <src> <tag> <cmd> <pad_len> <pad_byte> <hex>\r\n");
            CloseHandle(h);
            ExitProcess(1);
        }
        O1SENSOR_IPC_TX_REQ req;
        O1SENSOR_IPC_TX_RSP rsp;
        for (uint32_t i = 0; i < sizeof(req); i++) ((uint8_t *)&req)[i] = 0;
        for (uint32_t i = 0; i < sizeof(rsp); i++) ((uint8_t *)&rsp)[i] = 0;
        req.mbox = 0U;
        req.src_chn = parse_u32_auto(argv[2]);
        req.dst_chn = 7U;
        req.tag = (uint16_t)parse_u32_auto(argv[3]);
        req.cmd = (uint8_t)parse_u32_auto(argv[4]);
        if (is_shm) {
            req.flags = 0x90U;
            req.shm_pad_len = (uint16_t)parse_u32_auto(argv[5]);
            req.pad_byte = (uint8_t)parse_u32_auto(argv[6]);
            req.payload_len = (uint16_t)parse_hex_bytes(argv[7], req.payload, 52U);
        } else {
            req.flags = 0x10U;
            if (argc >= 6) req.payload_len = (uint16_t)parse_hex_bytes(argv[5], req.payload, 52U);
        }
        if (!DeviceIoControl(h, IOCTL_O1SENSOR_IPC_TX, &req, sizeof(req), &rsp, sizeof(rsp), &br, NULL)) {
            out_str("ERROR: IPC_TX failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(h);
            ExitProcess(3);
        }
        out_str("IPC_TX rc="); out_i32(rsp.tx_rc);
        out_str(" txshm0="); out_hex32(rsp.txshm0_after);
        out_str(" rx_cnt="); out_u32(rsp.rx_count);
        if (rsp.rx_count > 0U) {
            out_str(" mb="); out_u32(rsp.rx_mbox); out_str(" data=");
            out_hex_bytes(rsp.rx_frame, 60U);
        }
        out_str("\r\n");
    } else {
        out_str("Unknown command.\r\n");
        CloseHandle(h);
        ExitProcess(1);
    }

    CloseHandle(h);
    ExitProcess(0);
}
