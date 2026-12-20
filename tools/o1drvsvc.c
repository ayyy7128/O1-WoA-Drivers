/*
 * o1drvsvc.c — Native ARM64 Windows Service (SYSTEM) for one-shot P0 driver installation:
 *   1. Imports O1TestSign.cer into LocalMachine\Root & TrustedPublisher (if present)
 *   2. Runs pnputil.exe /add-driver C:\Windows\O1Drivers\o1touch\o1touch.inf /install
 *   3. Runs pnputil.exe /add-driver C:\Windows\O1Drivers\o1wifi\o1wifi.inf /install
 *   4. Writes detailed output to C:\Windows\O1Drivers\install.log and stamps p0_v1.installed
 *   5. Optionally auto-connects saved Wi-Fi profile via o1wifictl.exe --autoconnect
 */

#include <stddef.h>
#include <stdint.h>

typedef int32_t BOOL;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint16_t WCHAR;
typedef uint32_t DWORD;
typedef uint64_t ULONG_PTR;
typedef void *HANDLE;
typedef void *LPVOID;
typedef void *SERVICE_STATUS_HANDLE;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_WRITE        0x40000000u
#define FILE_SHARE_READ      0x00000001u
#define CREATE_ALWAYS        2u
#define OPEN_ALWAYS          4u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define FILE_END             2u
#define STARTF_USESTDHANDLES 0x00000100u
#define HANDLE_FLAG_INHERIT  0x00000001u
#define INFINITE             0xFFFFFFFFu

#define SERVICE_WIN32_OWN_PROCESS 0x00000010u
#define SERVICE_START_PENDING     0x00000002u
#define SERVICE_RUNNING           0x00000004u
#define SERVICE_STOP_PENDING      0x00000003u
#define SERVICE_STOPPED           0x00000001u
#define SERVICE_ACCEPT_STOP       0x00000001u
#define SERVICE_CONTROL_STOP      0x00000001u

typedef struct _SECURITY_ATTRIBUTES {
    DWORD nLength;
    LPVOID lpSecurityDescriptor;
    BOOL bInheritHandle;
} SECURITY_ATTRIBUTES;

typedef struct _STARTUPINFOW {
    DWORD cb;
    WCHAR *lpReserved;
    WCHAR *lpDesktop;
    WCHAR *lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize;
    DWORD dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
    WORD wShowWindow, cbReserved2;
    BYTE *lpReserved2;
    HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOW;

typedef struct _PROCESS_INFORMATION {
    HANDLE hProcess, hThread;
    DWORD dwProcessId, dwThreadId;
} PROCESS_INFORMATION;

typedef struct _SERVICE_STATUS {
    DWORD dwServiceType;
    DWORD dwCurrentState;
    DWORD dwControlsAccepted;
    DWORD dwWin32ExitCode;
    DWORD dwServiceSpecificExitCode;
    DWORD dwCheckPoint;
    DWORD dwWaitHint;
} SERVICE_STATUS;

typedef void (*LPSERVICE_MAIN_FUNCTIONW)(DWORD, WCHAR **);
typedef void (*LPHANDLER_FUNCTION)(DWORD);

typedef struct _SERVICE_TABLE_ENTRYW {
    WCHAR *lpServiceName;
    LPSERVICE_MAIN_FUNCTIONW lpServiceProc;
} SERVICE_TABLE_ENTRYW;

__declspec(dllimport) HANDLE CreateFileW(const WCHAR *, DWORD, DWORD, SECURITY_ATTRIBUTES *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) DWORD SetFilePointer(HANDLE, int32_t, int32_t *, DWORD);
__declspec(dllimport) BOOL CloseHandle(HANDLE);
__declspec(dllimport) DWORD GetFileAttributesW(const WCHAR *);
__declspec(dllimport) void Sleep(DWORD);
__declspec(dllimport) BOOL CreateProcessW(const WCHAR *, WCHAR *, void *, void *, BOOL, DWORD, void *, const WCHAR *, STARTUPINFOW *, PROCESS_INFORMATION *);
__declspec(dllimport) DWORD WaitForSingleObject(HANDLE, DWORD);
__declspec(dllimport) BOOL GetExitCodeProcess(HANDLE, DWORD *);
__declspec(dllimport) void ExitProcess(DWORD);
__declspec(dllimport) DWORD GetLastError(void);

__declspec(dllimport) BOOL StartServiceCtrlDispatcherW(const SERVICE_TABLE_ENTRYW *);
__declspec(dllimport) SERVICE_STATUS_HANDLE RegisterServiceCtrlHandlerW(const WCHAR *, LPHANDLER_FUNCTION);
__declspec(dllimport) BOOL SetServiceStatus(SERVICE_STATUS_HANDLE, SERVICE_STATUS *);

static SERVICE_STATUS_HANDLE g_ssh = NULL;
static SERVICE_STATUS g_ss;

static void o1_zero(void *p, size_t n)
{
    volatile BYTE *b = (volatile BYTE *)p;
    for (size_t i = 0; i < n; ++i) b[i] = 0;
}

static size_t o1_strlen(const char *s)
{
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static void log_write(HANDLE hlog, const char *msg)
{
    if (hlog == INVALID_HANDLE_VALUE) return;
    DWORD w = 0;
    SetFilePointer(hlog, 0, NULL, FILE_END);
    WriteFile(hlog, msg, (DWORD)o1_strlen(msg), &w, NULL);
}

static void log_hex(HANDLE hlog, const char *prefix, DWORD val)
{
    char buf[64];
    size_t p = 0;
    while (prefix[p] && p < 48) { buf[p] = prefix[p]; ++p; }
    buf[p++] = '0'; buf[p++] = 'x';
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 7; i >= 0; --i) buf[p++] = hex[(val >> (i * 4)) & 0xFu];
    buf[p++] = '\r'; buf[p++] = '\n'; buf[p] = '\0';
    log_write(hlog, buf);
}

static DWORD run_cmd_logged(HANDLE hlog, const char *label, const WCHAR *cmdline_const)
{
    WCHAR cmd[512];
    size_t i = 0;
    while (cmdline_const[i] && i < 511) { cmd[i] = cmdline_const[i]; ++i; }
    cmd[i] = 0;

    log_write(hlog, "\r\n=== RUN: ");
    log_write(hlog, label);
    log_write(hlog, " ===\r\n");

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    o1_zero(&si, sizeof(si));
    o1_zero(&pi, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hlog;
    si.hStdError  = hlog;
    si.hStdInput  = NULL;

    if (!CreateProcessW(NULL, cmd, NULL, NULL, 1, 0x08000000u /* CREATE_NO_WINDOW */, NULL, NULL, &si, &pi)) {
        DWORD err = GetLastError();
        log_hex(hlog, "CreateProcessW failed err=", err);
        return err ? err : 1u;
    }
    WaitForSingleObject(pi.hProcess, 60000u);
    DWORD ec = 0xFFFFFFFFu;
    GetExitCodeProcess(pi.hProcess, &ec);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    log_hex(hlog, "ExitCode=", ec);
    return ec;
}

static void do_p0_work(void)
{
    SECURITY_ATTRIBUTES sa;
    o1_zero(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = 1;

    HANDLE hlog = CreateFileW(L"C:\\Windows\\O1Drivers\\install.log",
                              GENERIC_WRITE, FILE_SHARE_READ, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    log_write(hlog, "\r\n--- O1DrvSvc P0 boot start ---\r\n");

    if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\p0_v1.installed") == 0xFFFFFFFFu) {
        Sleep(2000);
        if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1testsign.cer") != 0xFFFFFFFFu) {
            run_cmd_logged(hlog, "certutil ROOT",
                L"C:\\Windows\\System32\\certutil.exe -addstore -f ROOT C:\\Windows\\O1Drivers\\o1testsign.cer");
            run_cmd_logged(hlog, "certutil TrustedPublisher",
                L"C:\\Windows\\System32\\certutil.exe -addstore -f TrustedPublisher C:\\Windows\\O1Drivers\\o1testsign.cer");
        }
        DWORD rc1 = run_cmd_logged(hlog, "pnputil o1touch.inf",
            L"C:\\Windows\\System32\\pnputil.exe /add-driver C:\\Windows\\O1Drivers\\o1touch\\o1touch.inf /install");
        DWORD rc2 = run_cmd_logged(hlog, "pnputil o1wifi.inf",
            L"C:\\Windows\\System32\\pnputil.exe /add-driver C:\\Windows\\O1Drivers\\o1wifi\\o1wifi.inf /install");
        /* 0 = success, 259 = already installed/no matching device, 3010 = reboot required */
        if ((rc1 == 0 || rc1 == 259u || rc1 == 3010u) && (rc2 == 0 || rc2 == 259u || rc2 == 3010u)) {
            HANDLE hmark = CreateFileW(L"C:\\Windows\\O1Drivers\\p0_v1.installed",
                                       GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hmark != INVALID_HANDLE_VALUE) {
                DWORD w = 0;
                WriteFile(hmark, "P0_V1_OK\r\n", 10, &w, NULL);
                CloseHandle(hmark);
            }
        }
    } else {
        log_write(hlog, "p0_v1.installed already present, skipping P0 pnputil.\r\n");
    }

    /* P1 driver installation: upgraded 120Hz o1touch v1.0.0.8 + P1-A o1disp + P1-C o1gpu */
    if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\p1_v1.installed") == 0xFFFFFFFFu &&
        (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1disp\\o1disp.inf") != 0xFFFFFFFFu ||
         GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1gpu\\o1gpu.inf") != 0xFFFFFFFFu)) {
        Sleep(2000);
        if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1testsign.cer") != 0xFFFFFFFFu) {
            run_cmd_logged(hlog, "certutil ROOT (P1)",
                L"C:\\Windows\\System32\\certutil.exe -addstore -f ROOT C:\\Windows\\O1Drivers\\o1testsign.cer");
            run_cmd_logged(hlog, "certutil TrustedPublisher (P1)",
                L"C:\\Windows\\System32\\certutil.exe -addstore -f TrustedPublisher C:\\Windows\\O1Drivers\\o1testsign.cer");
        }
        DWORD rct = 0, rcd = 0, rcg = 0;
        if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1touch\\o1touch.inf") != 0xFFFFFFFFu) {
            rct = run_cmd_logged(hlog, "pnputil o1touch.inf (v1.0.0.8)",
                L"C:\\Windows\\System32\\pnputil.exe /add-driver C:\\Windows\\O1Drivers\\o1touch\\o1touch.inf /install");
        }
        if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1disp\\o1disp.inf") != 0xFFFFFFFFu) {
            rcd = run_cmd_logged(hlog, "pnputil o1disp.inf (P1-A 120Hz KMDOD)",
                L"C:\\Windows\\System32\\pnputil.exe /add-driver C:\\Windows\\O1Drivers\\o1disp\\o1disp.inf /install");
        }
        if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1gpu\\o1gpu.inf") != 0xFFFFFFFFu) {
            rcg = run_cmd_logged(hlog, "pnputil o1gpu.inf (P1-C Mali G925)",
                L"C:\\Windows\\System32\\pnputil.exe /add-driver C:\\Windows\\O1Drivers\\o1gpu\\o1gpu.inf /install");
        }
        if ((rct == 0 || rct == 259u || rct == 3010u) &&
            (rcd == 0 || rcd == 259u || rcd == 3010u) &&
            (rcg == 0 || rcg == 259u || rcg == 3010u)) {
            HANDLE hmark = CreateFileW(L"C:\\Windows\\O1Drivers\\p1_v1.installed",
                                       GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hmark != INVALID_HANDLE_VALUE) {
                DWORD w = 0;
                WriteFile(hmark, "P1_V1_OK\r\n", 10, &w, NULL);
                CloseHandle(hmark);
            }
        }
    } else {
        log_write(hlog, "p1_v1.installed already present or no P1 packages.\r\n");
    }

    /* P1-A USB-C DisplayPort Alt-Mode kernel driver (auto-create & start O1Dp service on boot) */
    if (GetFileAttributesW(L"C:\\Windows\\System32\\drivers\\o1dp.sys") != 0xFFFFFFFFu) {
        run_cmd_logged(hlog, "sc create O1Dp",
            L"C:\\Windows\\System32\\sc.exe create O1Dp type= kernel start= demand binPath= C:\\Windows\\System32\\drivers\\o1dp.sys");
        run_cmd_logged(hlog, "sc start O1Dp",
            L"C:\\Windows\\System32\\sc.exe start O1Dp");
    }

    /* P1-C Stage G2+G3 GPU userspace hardware verifier (auto-run once after deploy) */
    if (GetFileAttributesW(L"C:\\Windows\\System32\\o1gpuctl.exe") != 0xFFFFFFFFu &&
        GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1gpuctl.log") == 0xFFFFFFFFu) {
        Sleep(3500);
        run_cmd_logged(hlog, "o1gpuctl --selftest (P1-C Stage G2+G3)",
            L"C:\\Windows\\System32\\o1gpuctl.exe --selftest");
    }

    /* Auto-connect saved Wi-Fi profile if present */
    if (GetFileAttributesW(L"C:\\Windows\\O1Drivers\\o1wifi_auto.conf") != 0xFFFFFFFFu &&
        GetFileAttributesW(L"C:\\Windows\\System32\\o1wifictl.exe") != 0xFFFFFFFFu) {
        Sleep(4000);
        run_cmd_logged(hlog, "o1wifictl autoconnect",
            L"C:\\Windows\\System32\\o1wifictl.exe --autoconnect");
    }

    log_write(hlog, "--- O1DrvSvc finished cleanly ---\r\n");
    if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
}

static void svc_ctrl_handler(DWORD ctrl)
{
    if (ctrl == SERVICE_CONTROL_STOP) {
        g_ss.dwCurrentState = SERVICE_STOPPED;
        SetServiceStatus(g_ssh, &g_ss);
    }
}

static void svc_main(DWORD argc, WCHAR **argv)
{
    (void)argc; (void)argv;
    g_ssh = RegisterServiceCtrlHandlerW(L"O1DrvSvc", svc_ctrl_handler);
    if (!g_ssh) return;
    o1_zero(&g_ss, sizeof(g_ss));
    g_ss.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_ss.dwCurrentState = SERVICE_RUNNING;
    g_ss.dwControlsAccepted = SERVICE_ACCEPT_STOP;
    SetServiceStatus(g_ssh, &g_ss);

    do_p0_work();

    g_ss.dwCurrentState = SERVICE_STOPPED;
    g_ss.dwControlsAccepted = 0;
    g_ss.dwWin32ExitCode = 0;
    SetServiceStatus(g_ssh, &g_ss);
}

void o1drvsvc_entry(void)
{
    static WCHAR name[] = L"O1DrvSvc";
    SERVICE_TABLE_ENTRYW tbl[2] = {
        { name, svc_main },
        { NULL, NULL }
    };
    if (!StartServiceCtrlDispatcherW(tbl)) {
        /* Fallback when invoked manually from console for testing */
        do_p0_work();
    }
    ExitProcess(0);
}
