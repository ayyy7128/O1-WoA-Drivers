/*
 * o1sensor_install.c - Freestanding ARM64 ROOT\O1SENSOR device node installer
 *
 * Creates ROOT\O1SENSOR (HIDClass) via SetupDiCreateDeviceInfoW + DIF_REGISTERDEVICE
 * if not already present, and installs the INF via UpdateDriverForPlugAndPlayDevicesW.
 * Eliminates any need for WDK devcon.exe on Windows 11 ARM64.
 *
 * Usage:
 *   o1sensor_install.exe <path-to-o1sensor.inf>
 */

#include <stdint.h>
#include <stddef.h>

typedef void    *HANDLE;
typedef void    *HDEVINFO;
typedef void    *HWND;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WCHAR;

#define INVALID_HANDLE_VALUE  ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE     ((DWORD)-11)
#define DIGCF_ALLCLASSES      0x00000004U
#define DICD_GENERATE_ID      0x00000001U
#define SPDRP_HARDWAREID      0x00000001U
#define DIF_REGISTERDEVICE    0x00000019U
#define INSTALLFLAG_FORCE     0x00000001U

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

/* {745a17a0-74d3-11d0-b6fe-00a0c90f57da} GUID_DEVCLASS_HIDCLASS */
static const GUID g_hid_class_guid = {
    0x745a17a0U, 0x74d3U, 0x11d0U,
    { 0xb6U, 0xfeU, 0x00U, 0xa0U, 0xc9U, 0x0fU, 0x57U, 0xdaU }
};

__declspec(dllimport) HANDLE   GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL     WriteFile(HANDLE hFile, const void *buf, DWORD len, DWORD *written, void *ov);
__declspec(dllimport) const WCHAR *GetCommandLineW(void);
__declspec(dllimport) DWORD    GetLastError(void);
__declspec(dllimport) void     ExitProcess(uint32_t code);

__declspec(dllimport) HDEVINFO SetupDiCreateDeviceInfoList(const GUID *ClassGuid, HWND hwndParent);
__declspec(dllimport) HDEVINFO SetupDiGetClassDevsW(const GUID *ClassGuid, const WCHAR *Enumerator, HWND hwndParent, DWORD Flags);
__declspec(dllimport) BOOL     SetupDiEnumDeviceInfo(HDEVINFO DeviceInfoSet, DWORD MemberIndex, SP_DEVINFO_DATA *DeviceInfoData);
__declspec(dllimport) BOOL     SetupDiGetDeviceRegistryPropertyW(HDEVINFO DeviceInfoSet, SP_DEVINFO_DATA *DeviceInfoData, DWORD Property, DWORD *PropertyRegDataType, uint8_t *PropertyBuffer, DWORD PropertyBufferSize, DWORD *RequiredSize);
__declspec(dllimport) BOOL     SetupDiCreateDeviceInfoW(HDEVINFO DeviceInfoSet, const WCHAR *DeviceName, const GUID *ClassGuid, const WCHAR *DeviceDescription, HWND hwndParent, DWORD CreationFlags, SP_DEVINFO_DATA *DeviceInfoData);
__declspec(dllimport) BOOL     SetupDiSetDeviceRegistryPropertyW(HDEVINFO DeviceInfoSet, SP_DEVINFO_DATA *DeviceInfoData, DWORD Property, const uint8_t *PropertyBuffer, DWORD PropertyBufferSize);
__declspec(dllimport) BOOL     SetupDiCallClassInstaller(DWORD InstallFunction, HDEVINFO DeviceInfoSet, SP_DEVINFO_DATA *DeviceInfoData);
__declspec(dllimport) BOOL     SetupDiDestroyDeviceInfoList(HDEVINFO DeviceInfoSet);

__declspec(dllimport) BOOL     UpdateDriverForPlugAndPlayDevicesW(HWND hwndParent, const WCHAR *HardwareId, const WCHAR *FullInfPath, DWORD InstallFlags, BOOL *bRebootRequired);

static HANDLE g_out = NULL;

static void out_str(const char *s) {
    DWORD n = 0;
    while (s[n]) n++;
    if (n && g_out) {
        DWORD w = 0;
        WriteFile(g_out, s, n, &w, NULL);
    }
}

static void out_u32(uint32_t u) {
    char buf[16], rev[16];
    int pos = 0;
    if (u == 0U) { out_str("0"); return; }
    while (u > 0U) { buf[pos++] = (char)('0' + (u % 10U)); u /= 10U; }
    for (int i = 0; i < pos; i++) rev[i] = buf[pos - 1 - i];
    rev[pos] = '\0';
    out_str(rev);
}

static int wstr_ieq(const WCHAR *a, const WCHAR *b) {
    while (*a && *b) {
        WCHAR ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = (WCHAR)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (WCHAR)(cb - 32);
        if (ca != cb) return 0;
        a++; b++;
    }
    return (*a == 0 && *b == 0);
}

static int root_o1sensor_exists(void) {
    HDEVINFO set = SetupDiGetClassDevsW(&g_hid_class_guid, L"ROOT", NULL, 0U);
    if (set == INVALID_HANDLE_VALUE) return 0;

    SP_DEVINFO_DATA did;
    WCHAR hwid[256];
    int found = 0;

    for (DWORD idx = 0; ; idx++) {
        did.cbSize = (DWORD)sizeof(did);
        if (!SetupDiEnumDeviceInfo(set, idx, &did)) break;
        DWORD req = 0, reg_type = 0;
        if (SetupDiGetDeviceRegistryPropertyW(set, &did, SPDRP_HARDWAREID, &reg_type,
                                              (uint8_t *)hwid, (DWORD)sizeof(hwid), &req)) {
            if (wstr_ieq(hwid, L"ROOT\\O1SENSOR")) {
                found = 1;
                break;
            }
        }
    }

    SetupDiDestroyDeviceInfoList(set);
    return found;
}

static int extract_second_arg(const WCHAR *cmd, WCHAR out_path[512]) {
    const WCHAR *p = cmd;
    /* Skip argv[0] */
    while (*p == L' ' || *p == L'\t') p++;
    if (*p == L'"') {
        p++;
        while (*p && *p != L'"') p++;
        if (*p == L'"') p++;
    } else {
        while (*p && *p != L' ' && *p != L'\t') p++;
    }
    while (*p == L' ' || *p == L'\t') p++;
    if (!*p) return 0;

    int len = 0;
    if (*p == L'"') {
        p++;
        while (*p && *p != L'"' && len < 511) out_path[len++] = *p++;
    } else {
        while (*p && *p != L' ' && *p != L'\t' && len < 511) out_path[len++] = *p++;
    }
    out_path[len] = 0;
    return len > 0;
}

void mainCRTStartup(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);

    WCHAR inf_path[512];
    int has_inf = extract_second_arg(GetCommandLineW(), inf_path);

    if (root_o1sensor_exists()) {
        out_str("[o1sensor_install] ROOT\\O1SENSOR already exists.\r\n");
    } else {
        out_str("[o1sensor_install] Creating ROOT\\O1SENSOR device node...\r\n");
        HDEVINFO set = SetupDiCreateDeviceInfoList(&g_hid_class_guid, NULL);
        if (set == INVALID_HANDLE_VALUE) {
            out_str("ERROR: SetupDiCreateDeviceInfoList failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            ExitProcess(1);
        }

        SP_DEVINFO_DATA did;
        did.cbSize = (DWORD)sizeof(did);
        if (!SetupDiCreateDeviceInfoW(set, L"HIDClass", &g_hid_class_guid,
                                      L"XRING O1 SensorHub HID Sensors", NULL,
                                      DICD_GENERATE_ID, &did)) {
            out_str("ERROR: SetupDiCreateDeviceInfoW failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            SetupDiDestroyDeviceInfoList(set);
            ExitProcess(2);
        }

        /* Double-NUL terminated REG_MULTI_SZ HardwareID */
        static const WCHAR hwid_multi[] = L"ROOT\\O1SENSOR\0";
        if (!SetupDiSetDeviceRegistryPropertyW(set, &did, SPDRP_HARDWAREID,
                                               (const uint8_t *)hwid_multi,
                                               (DWORD)sizeof(hwid_multi))) {
            out_str("ERROR: SetupDiSetDeviceRegistryPropertyW failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            SetupDiDestroyDeviceInfoList(set);
            ExitProcess(3);
        }

        if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, &did)) {
            out_str("ERROR: DIF_REGISTERDEVICE failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            SetupDiDestroyDeviceInfoList(set);
            ExitProcess(4);
        }

        SetupDiDestroyDeviceInfoList(set);
        out_str("[o1sensor_install] ROOT\\O1SENSOR registered.\r\n");
    }

    if (has_inf) {
        BOOL reboot = 0;
        out_str("[o1sensor_install] Installing driver via UpdateDriverForPlugAndPlayDevicesW...\r\n");
        if (!UpdateDriverForPlugAndPlayDevicesW(NULL, L"ROOT\\O1SENSOR", inf_path, INSTALLFLAG_FORCE, &reboot)) {
            out_str("ERROR: UpdateDriverForPlugAndPlayDevicesW failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            ExitProcess(5);
        }
        out_str("[o1sensor_install] Driver installed OK (reboot="); out_u32((uint32_t)reboot); out_str(")\r\n");
    }

    ExitProcess(0);
}
