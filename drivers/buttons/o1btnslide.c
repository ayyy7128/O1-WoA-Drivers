/*
 * o1btnslide.c — Zero-CPU Invisible ARM64 Helper for XRING O1 Physical Power Button
 *
 * Launched automatically from:
 *   C:\ProgramData\Microsoft\Windows\Start Menu\Programs\Startup\o1btnslide.exe
 *
 * Blocks inside kernel mode on \\.\O1Btn (IOCTL_O1BTN_WAIT_EVENT) at 0.00% CPU.
 * On physical power button long-press (>= 1.2s), immediately invokes native Windows 11
 * C:\Windows\System32\SlideToShutDown.exe ("Slide to shut down your PC")!
 *
 * Pure freestanding C11, ZERO CRT, /subsystem:windows (zero console window).
 */

#include <stddef.h>
#include <stdint.h>

#include "o1btn_ioctl.h"

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WCHAR;
typedef uint16_t WORD;

#define INVALID_HANDLE_VALUE    ((HANDLE)(intptr_t)-1)
#define GENERIC_READ            0x80000000u
#define FILE_SHARE_READ         0x00000001u
#define FILE_SHARE_WRITE        0x00000002u
#define OPEN_EXISTING           3u
#define ERROR_ALREADY_EXISTS    183u

typedef struct _STARTUPINFOW {
    DWORD  cb;
    WCHAR *lpReserved;
    WCHAR *lpDesktop;
    WCHAR *lpTitle;
    DWORD  dwX;
    DWORD  dwY;
    DWORD  dwXSize;
    DWORD  dwYSize;
    DWORD  dwXCountChars;
    DWORD  dwYCountChars;
    DWORD  dwFillAttribute;
    DWORD  dwFlags;
    WORD   wShowWindow;
    WORD   cbReserved2;
    uint8_t *lpReserved2;
    HANDLE hStdInput;
    HANDLE hStdOutput;
    HANDLE hStdError;
} STARTUPINFOW;

typedef struct _PROCESS_INFORMATION {
    HANDLE hProcess;
    HANDLE hThread;
    DWORD  dwProcessId;
    DWORD  dwThreadId;
} PROCESS_INFORMATION;

__declspec(dllimport) HANDLE CreateMutexW(void *sa, BOOL initialOwner, const WCHAR *name);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE, DWORD, void *, DWORD, void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL   CreateProcessW(const WCHAR *, WCHAR *, void *, void *, BOOL, DWORD, void *, const WCHAR *, STARTUPINFOW *, PROCESS_INFORMATION *);
__declspec(dllimport) BOOL   CloseHandle(HANDLE);
__declspec(dllimport) void   Sleep(DWORD ms);
__declspec(dllimport) void   ExitProcess(DWORD code);

static void slide_memzero(void *dst, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void launch_slide_to_shutdown(void)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    slide_memzero(&si, sizeof(si));
    slide_memzero(&pi, sizeof(pi));
    si.cb = (DWORD)sizeof(si);

    if (CreateProcessW(
            L"C:\\Windows\\System32\\SlideToShutDown.exe",
            NULL, NULL, NULL, 0, 0u, NULL, NULL, &si, &pi)) {
        if (pi.hThread)  CloseHandle(pi.hThread);
        if (pi.hProcess) CloseHandle(pi.hProcess);
    }
}

void o1btnslide_entry(void)
{
    HANDLE hMutex = CreateMutexW(NULL, 1, L"Local\\O1BtnSlideDaemon");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        ExitProcess(0u);
    }

    for (;;) {
        /* Try zero-access open first (works at any IL because IOCTL uses FILE_ANY_ACCESS),
         * falling back to GENERIC_READ if needed. */
        HANDLE hDev = CreateFileW(L"\\\\.\\O1Btn", 0u,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  NULL, OPEN_EXISTING, 0u, NULL);
        if (hDev == INVALID_HANDLE_VALUE) {
            hDev = CreateFileW(L"\\\\.\\O1Btn", GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, 0u, NULL);
        }
        if (hDev == INVALID_HANDLE_VALUE) {
            Sleep(1500u);
            continue;
        }

        for (;;) {
            O1BTN_EVENT_OUT ev;
            DWORD bytes = 0u;
            slide_memzero(&ev, sizeof(ev));
            BOOL ok = DeviceIoControl(hDev, IOCTL_O1BTN_WAIT_EVENT,
                                      NULL, 0u, &ev, (DWORD)sizeof(ev),
                                      &bytes, NULL);
            if (!ok) {
                break;
            }
            if (bytes >= (DWORD)sizeof(ev) && ev.event_id == O1BTN_EVENT_SLIDE_SHUTDOWN) {
                launch_slide_to_shutdown();
                Sleep(500u); /* Cooldown to prevent duplicate launches */
            }
        }

        CloseHandle(hDev);
        Sleep(1000u);
    }
}
