/*
 * o1fp_install.c - Creates ROOT\O1FP Biometric PnP device node (if absent)
 *                  so pnputil /add-driver o1fp.inf /install binds o1fp.sys + o1fp_adapter.dll.
 */

#include <stddef.h>
#include <stdint.h>

typedef void    *HANDLE;
typedef void    *HDEVINFO;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WCHAR;

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID;

typedef struct _SP_DEVINFO_DATA {
    DWORD     cbSize;
    GUID      ClassGuid;
    DWORD     DevInst;
    uintptr_t Reserved;
} SP_DEVINFO_DATA;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE    ((DWORD)-11)
#define DIGCF_ALLCLASSES     0x00000004u
#define SPDRP_HARDWAREID     0x00000001u
#define DICD_GENERATE_ID     0x00000001u
#define DIF_REGISTERDEVICE   0x00000019u

/* ClassGuid = Biometric {53D29EF7-377C-4D14-864B-EB3A85769123} */
static const GUID g_BiometricClassGuid = {
    0x53D29EF7u, 0x377Cu, 0x4D14u,
    { 0x86u, 0x4Bu, 0xEBu, 0x3Au, 0x85u, 0x76u, 0x91u, 0x23u }
};

__declspec(dllimport) HANDLE   GetStdHandle(DWORD n);
__declspec(dllimport) BOOL     WriteFile(HANDLE f, const void *b, DWORD n, DWORD *w, void *ov);
__declspec(dllimport) DWORD    GetLastError(void);
__declspec(dllimport) void     ExitProcess(DWORD code);

__declspec(dllimport) HDEVINFO SetupDiGetClassDevsW(const GUID *cls, const WCHAR *en, HANDLE hwnd, DWORD flags);
__declspec(dllimport) BOOL     SetupDiEnumDeviceInfo(HDEVINFO h, DWORD idx, SP_DEVINFO_DATA *d);
__declspec(dllimport) BOOL     SetupDiGetDeviceRegistryPropertyW(HDEVINFO h, SP_DEVINFO_DATA *d, DWORD prop, DWORD *rt, uint8_t *buf, DWORD sz, DWORD *req);
__declspec(dllimport) HDEVINFO SetupDiCreateDeviceInfoList(const GUID *cls, HANDLE hwnd);
__declspec(dllimport) BOOL     SetupDiCreateDeviceInfoW(HDEVINFO h, const WCHAR *name, const GUID *cls, const WCHAR *desc, HANDLE hwnd, DWORD flags, SP_DEVINFO_DATA *d);
__declspec(dllimport) BOOL     SetupDiSetDeviceRegistryPropertyW(HDEVINFO h, SP_DEVINFO_DATA *d, DWORD prop, const uint8_t *buf, DWORD sz);
__declspec(dllimport) BOOL     SetupDiCallClassInstaller(DWORD func, HDEVINFO h, SP_DEVINFO_DATA *d);
__declspec(dllimport) BOOL     SetupDiDestroyDeviceInfoList(HDEVINFO h);

static HANDLE g_out = NULL;
static void put_s(const char *s) { DWORD n=0,w=0; while(s[n]) n++; WriteFile(g_out, s, n, &w, NULL); }
static void put_d(int64_t v) {
    char b[24]; int n=0; uint64_t u = (v<0)?(put_s("-"),(uint64_t)(-v)):(uint64_t)v;
    if (!u) { put_s("0"); return; }
    while (u) { b[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n--) { DWORD w=0; WriteFile(g_out, &b[n], 1, &w, NULL); }
}

static int w_contains_o1fp(const WCHAR *s, DWORD chars) {
    static const WCHAR pat[] = { 'R','O','O','T','\\','O','1','F','P', 0 };
    for (DWORD i = 0; i + 9u <= chars; ++i) {
        int ok = 1;
        for (DWORD j = 0; j < 9u; ++j) {
            WCHAR c = s[i + j];
            if (c >= 'a' && c <= 'z') c = (WCHAR)(c - 'a' + 'A');
            if (c != pat[j]) { ok = 0; break; }
        }
        if (ok) return 1;
    }
    return 0;
}

void mainCRTStartup(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);

    /* Check if ROOT\O1FP already exists */
    HDEVINFO existing = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES);
    if (existing != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA did;
        for (DWORD idx = 0; ; ++idx) {
            for (size_t k = 0; k < sizeof(did); ++k) ((uint8_t *)&did)[k] = 0;
            did.cbSize = (DWORD)sizeof(did);
            if (!SetupDiEnumDeviceInfo(existing, idx, &did)) break;
            WCHAR hwid[256];
            DWORD req = 0, rt = 0;
            for (size_t k = 0; k < sizeof(hwid); ++k) ((uint8_t *)hwid)[k] = 0;
            if (SetupDiGetDeviceRegistryPropertyW(existing, &did, SPDRP_HARDWAREID, &rt,
                                                  (uint8_t *)hwid, sizeof(hwid) - 2u, &req)) {
                if (w_contains_o1fp(hwid, req / 2u)) {
                    put_s("ROOT\\O1FP already exists.\r\n");
                    SetupDiDestroyDeviceInfoList(existing);
                    ExitProcess(0);
                }
            }
        }
        SetupDiDestroyDeviceInfoList(existing);
    }

    HDEVINFO list = SetupDiCreateDeviceInfoList(&g_BiometricClassGuid, NULL);
    if (list == INVALID_HANDLE_VALUE) {
        put_s("SetupDiCreateDeviceInfoList failed err="); put_d((int64_t)GetLastError()); put_s("\r\n");
        ExitProcess(1);
    }

    static const WCHAR dev_name[] = { 'B','i','o','m','e','t','r','i','c', 0 };
    static const WCHAR dev_desc[] = { 'G','o','o','d','i','x',' ','M','i','l','a','n',' ','D','u','b','a','i',' ','F','i','n','g','e','r','p','r','i','n','t', 0 };
    static const WCHAR hwid[]     = { 'R','O','O','T','\\','O','1','F','P', 0, 0 };

    SP_DEVINFO_DATA did;
    for (size_t k = 0; k < sizeof(did); ++k) ((uint8_t *)&did)[k] = 0;
    did.cbSize = (DWORD)sizeof(did);

    if (!SetupDiCreateDeviceInfoW(list, dev_name, &g_BiometricClassGuid, dev_desc, NULL, DICD_GENERATE_ID, &did)) {
        put_s("SetupDiCreateDeviceInfoW failed err="); put_d((int64_t)GetLastError()); put_s("\r\n");
        SetupDiDestroyDeviceInfoList(list);
        ExitProcess(2);
    }
    if (!SetupDiSetDeviceRegistryPropertyW(list, &did, SPDRP_HARDWAREID, (const uint8_t *)hwid, (DWORD)sizeof(hwid))) {
        put_s("SetupDiSetDeviceRegistryPropertyW failed err="); put_d((int64_t)GetLastError()); put_s("\r\n");
        SetupDiDestroyDeviceInfoList(list);
        ExitProcess(3);
    }
    if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, list, &did)) {
        put_s("SetupDiCallClassInstaller(DIF_REGISTERDEVICE) failed err="); put_d((int64_t)GetLastError()); put_s("\r\n");
        SetupDiDestroyDeviceInfoList(list);
        ExitProcess(4);
    }

    put_s("Created ROOT\\O1FP Biometric device node successfully.\r\n");
    SetupDiDestroyDeviceInfoList(list);
    ExitProcess(0);
}
