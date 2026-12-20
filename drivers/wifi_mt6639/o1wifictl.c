/*
 * o1wifictl.c (WiFi连接器.exe) — Native ARM64 Win32 GUI + CLI Wi-Fi Manager & Touch Quick-Helper
 * for Xiaomi Pad 7 Ultra (jinghu / XRING O1) Windows 11 ARM64.
 *
 * Features:
 *   - High-DPI aware Chinese Win32 GUI (font Segoe UI / Microsoft YaHei UI)
 *   - Live status: MT6639 PCIe/FW state, connection state, SSID (full UTF-8), channel, RSSI, TX/RX packets
 *   - Scan button -> lists SSIDs with 2.4G/5G band, channel, RSSI (dBm), security (WPA2 / OPEN)
 *   - Password input + Connect / Disconnect + Save auto-connect (C:\Windows\O1Drivers\o1wifi_auto.conf)
 *   - Touch screen orientation quick toggle (writes Services\o1touch\Parameters\Rotation 0/1/2/3)
 *   - CLI modes: --autoconnect | --status | --scan | --connect <ssid> [psk] | --disconnect
 */

#include <stddef.h>
#include <stdint.h>
#include "o1wifi_ioctl.h"

typedef int32_t BOOL;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint16_t WCHAR;
typedef uint32_t DWORD;
typedef uint32_t UINT;
typedef int32_t INT;
typedef int32_t LONG;
typedef intptr_t LRESULT;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef void *HANDLE;
typedef void *HWND;
typedef void *HINSTANCE;
typedef void *HMENU;
typedef void *HFONT;
typedef void *HBRUSH;
typedef void *HICON;
typedef void *HCURSOR;
typedef void *HKEY;
typedef void *LPVOID;
typedef LRESULT (*WNDPROC)(HWND, UINT, WPARAM, LPARAM);

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_READ         0x80000000u
#define GENERIC_WRITE        0x40000000u
#define FILE_SHARE_READ      0x00000001u
#define FILE_SHARE_WRITE     0x00000002u
#define OPEN_EXISTING        3u
#define CREATE_ALWAYS        2u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define CP_UTF8              65001u
#define STD_OUTPUT_HANDLE    ((DWORD)-11)

#define WS_OVERLAPPEDWINDOW  0x00CF0000u
#define WS_VISIBLE           0x10000000u
#define WS_CHILD             0x40000000u
#define WS_BORDER            0x00800000u
#define WS_VSCROLL           0x00200000u
#define WS_TABSTOP           0x00010000u
#define ES_AUTOHSCROLL       0x0080u
#define ES_PASSWORD          0x0020u
#define LBS_NOTIFY           0x0001u
#define LBS_NOINTEGRALHEIGHT 0x0100u
#define BS_PUSHBUTTON        0x0000u
#define BS_AUTOCHECKBOX      0x0003u
#define BM_GETCHECK          0x00F0u
#define BM_SETCHECK          0x00F1u
#define BST_CHECKED          1u

#define WM_CREATE            0x0001u
#define WM_DESTROY           0x0002u
#define WM_SETFONT           0x0030u
#define WM_COMMAND           0x0111u
#define WM_TIMER             0x0113u
#define LB_ADDSTRING         0x0180u
#define LB_RESETCONTENT      0x0184u
#define LB_GETCURSEL         0x0188u
#define LBN_SELCHANGE        1u

#define HKEY_LOCAL_MACHINE   ((HKEY)(uintptr_t)0x80000002ULL)
#define KEY_SET_VALUE        0x0002u
#define KEY_QUERY_VALUE      0x0001u
#define REG_DWORD            4u

typedef struct _WNDCLASSEXW {
    UINT cbSize, style;
    WNDPROC lpfnWndProc;
    int cbClsExtra, cbWndExtra;
    HINSTANCE hInstance;
    HICON hIcon;
    HCURSOR hCursor;
    HBRUSH hbrBackground;
    const WCHAR *lpszMenuName;
    const WCHAR *lpszClassName;
    HICON hIconSm;
} WNDCLASSEXW;

typedef struct _MSG {
    HWND hwnd;
    UINT message;
    WPARAM wParam;
    LPARAM lParam;
    DWORD time;
    LONG pt_x, pt_y;
} MSG;

__declspec(dllimport) HINSTANCE GetModuleHandleW(const WCHAR *);
__declspec(dllimport) WCHAR *GetCommandLineW(void);
__declspec(dllimport) HANDLE GetStdHandle(DWORD);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL ReadFile(HANDLE, void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL DeviceIoControl(HANDLE, DWORD, void *, DWORD, void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL CloseHandle(HANDLE);
__declspec(dllimport) void Sleep(DWORD);
__declspec(dllimport) void ExitProcess(UINT);
__declspec(dllimport) int MultiByteToWideChar(UINT, DWORD, const char *, int, WCHAR *, int);
__declspec(dllimport) int WideCharToMultiByte(UINT, DWORD, const WCHAR *, int, char *, int, const char *, BOOL *);

__declspec(dllimport) BOOL SetProcessDPIAware(void);
__declspec(dllimport) WORD RegisterClassExW(const WNDCLASSEXW *);
__declspec(dllimport) HWND CreateWindowExW(DWORD, const WCHAR *, const WCHAR *, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, void *);
__declspec(dllimport) BOOL ShowWindow(HWND, int);
__declspec(dllimport) BOOL UpdateWindow(HWND);
__declspec(dllimport) BOOL GetMessageW(MSG *, HWND, UINT, UINT);
__declspec(dllimport) BOOL TranslateMessage(const MSG *);
__declspec(dllimport) LRESULT DispatchMessageW(const MSG *);
__declspec(dllimport) void PostQuitMessage(int);
__declspec(dllimport) LRESULT DefWindowProcW(HWND, UINT, WPARAM, LPARAM);
__declspec(dllimport) LRESULT SendMessageW(HWND, UINT, WPARAM, LPARAM);
__declspec(dllimport) BOOL SetWindowTextW(HWND, const WCHAR *);
__declspec(dllimport) int GetWindowTextW(HWND, WCHAR *, int);
__declspec(dllimport) uintptr_t SetTimer(HWND, uintptr_t, UINT, void *);
__declspec(dllimport) BOOL KillTimer(HWND, uintptr_t);
__declspec(dllimport) int MessageBoxW(HWND, const WCHAR *, const WCHAR *, UINT);
__declspec(dllimport) HCURSOR LoadCursorW(HINSTANCE, const WCHAR *);
__declspec(dllimport) HFONT CreateFontW(int, int, int, int, int, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, const WCHAR *);

__declspec(dllimport) LONG RegOpenKeyExW(HKEY, const WCHAR *, DWORD, DWORD, HKEY *);
__declspec(dllimport) LONG RegQueryValueExW(HKEY, const WCHAR *, DWORD *, DWORD *, BYTE *, DWORD *);
__declspec(dllimport) LONG RegSetValueExW(HKEY, const WCHAR *, DWORD, DWORD, const BYTE *, DWORD);
__declspec(dllimport) LONG RegCloseKey(HKEY);

void *memcpy(void *d, const void *s, size_t n)
{
    volatile BYTE *bd = (volatile BYTE *)d;
    const volatile BYTE *bs = (const volatile BYTE *)s;
    for (size_t i = 0; i < n; ++i) bd[i] = bs[i];
    return d;
}
void *memset(void *d, int v, size_t n)
{
    volatile BYTE *bd = (volatile BYTE *)d;
    for (size_t i = 0; i < n; ++i) bd[i] = (BYTE)v;
    return d;
}

static size_t wlen(const WCHAR *s) { size_t n = 0; while (s[n]) ++n; return n; }
static size_t slen(const char *s) { size_t n = 0; while (s[n]) ++n; return n; }
static void wcat(WCHAR *dst, size_t cap, const WCHAR *src)
{
    size_t d = wlen(dst), i = 0;
    while (src[i] && d + 1 < cap) dst[d++] = src[i++];
    dst[d] = 0;
}
static void wcat_int(WCHAR *dst, size_t cap, int32_t v)
{
    WCHAR tmp[16]; int p = 0;
    if (v < 0) { wcat(dst, cap, L"-"); v = -v; }
    if (v == 0) { wcat(dst, cap, L"0"); return; }
    while (v > 0 && p < 15) { tmp[p++] = (WCHAR)(L'0' + (v % 10)); v /= 10; }
    size_t d = wlen(dst);
    while (p > 0 && d + 1 < cap) dst[d++] = tmp[--p];
    dst[d] = 0;
}
static void wcat_utf8(WCHAR *dst, size_t cap, const char *u8, int u8len)
{
    WCHAR tmp[128];
    int n = MultiByteToWideChar(CP_UTF8, 0, u8, u8len, tmp, 127);
    if (n < 0) n = 0;
    tmp[n] = 0;
    wcat(dst, cap, tmp);
}
static void wcat_mac(WCHAR *dst, size_t cap, const uint8_t m[6])
{
    static const WCHAR hx[] = L"0123456789ABCDEF";
    WCHAR tmp[18];
    for (int i = 0; i < 6; ++i) {
        tmp[i * 3 + 0] = hx[m[i] >> 4];
        tmp[i * 3 + 1] = hx[m[i] & 0xFu];
        tmp[i * 3 + 2] = (i < 5) ? L':' : 0;
    }
    wcat(dst, cap, tmp);
}

static int wstr_contains(const WCHAR *hay, const WCHAR *needle)
{
    size_t nl = wlen(needle);
    if (!nl) return 1;
    for (size_t i = 0; hay[i]; ++i) {
        size_t j = 0;
        while (j < nl && hay[i + j] == needle[j]) ++j;
        if (j == nl) return 1;
    }
    return 0;
}

/* ---------- Driver IOCTL Helpers ---------- */

static HANDLE open_wifi_dev(void)
{
    return CreateFileW(O1WIFI_DEVICE_PATH_W, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static BOOL wifi_get_status(O1WIFI_STATUS *st)
{
    HANDLE h = open_wifi_dev();
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_O1WIFI_GET_STATUS, NULL, 0, st, sizeof(*st), &ret, NULL);
    CloseHandle(h);
    return ok && ret >= sizeof(*st);
}

static BOOL wifi_trigger_scan(void)
{
    HANDLE h = open_wifi_dev();
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_O1WIFI_SCAN, NULL, 0, NULL, 0, &ret, NULL);
    CloseHandle(h);
    return ok;
}

static BOOL wifi_get_scan_list(O1WIFI_SCAN_LIST *lst)
{
    HANDLE h = open_wifi_dev();
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_O1WIFI_GET_SCAN_LIST, NULL, 0, lst, sizeof(*lst), &ret, NULL);
    CloseHandle(h);
    return ok && ret >= sizeof(uint32_t);
}

static BOOL wifi_connect_req(const char *ssid, uint32_t ssid_len, const char *psk, uint32_t psk_len)
{
    if (ssid_len == 0 || ssid_len > 32u || psk_len > 63u) return 0;
    O1WIFI_CONNECT_REQ req;
    memset(&req, 0, sizeof(req));
    req.ssid_len = ssid_len;
    req.psk_len = psk_len;
    memcpy(req.ssid, ssid, ssid_len);
    if (psk_len) memcpy(req.psk, psk, psk_len);
    HANDLE h = open_wifi_dev();
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_O1WIFI_CONNECT, &req, sizeof(req), NULL, 0, &ret, NULL);
    CloseHandle(h);
    memset(&req, 0, sizeof(req));
    return ok;
}

static BOOL wifi_disconnect_req(void)
{
    HANDLE h = open_wifi_dev();
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_O1WIFI_DISCONNECT, NULL, 0, NULL, 0, &ret, NULL);
    CloseHandle(h);
    return ok;
}

static void save_auto_conf(const char *ssid, const char *psk)
{
    HANDLE hf = CreateFileW(L"C:\\Windows\\O1Drivers\\o1wifi_auto.conf",
                            GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return;
    char buf[128];
    size_t p = 0;
    for (size_t i = 0; ssid[i] && p < 60; ++i) buf[p++] = ssid[i];
    buf[p++] = '\n';
    for (size_t i = 0; psk[i] && p < 125; ++i) buf[p++] = psk[i];
    buf[p++] = '\n';
    DWORD w = 0;
    WriteFile(hf, buf, (DWORD)p, &w, NULL);
    CloseHandle(hf);
    memset(buf, 0, sizeof(buf));
}

static int run_autoconnect(void)
{
    HANDLE hf = CreateFileW(L"C:\\Windows\\O1Drivers\\o1wifi_auto.conf",
                            GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return 1;
    char buf[128]; DWORD rd = 0;
    memset(buf, 0, sizeof(buf));
    BOOL ok = ReadFile(hf, buf, sizeof(buf) - 1u, &rd, NULL);
    CloseHandle(hf);
    if (!ok || rd == 0) return 2;
    char ssid[33], psk[65];
    memset(ssid, 0, sizeof(ssid)); memset(psk, 0, sizeof(psk));
    DWORD i = 0, s = 0, p = 0;
    while (i < rd && buf[i] != '\r' && buf[i] != '\n' && s < 32u) ssid[s++] = buf[i++];
    while (i < rd && (buf[i] == '\r' || buf[i] == '\n')) ++i;
    while (i < rd && buf[i] != '\r' && buf[i] != '\n' && p < 63u) psk[p++] = buf[i++];
    memset(buf, 0, sizeof(buf));
    if (s == 0) return 3;
    BOOL res = wifi_connect_req(ssid, s, psk, p);
    memset(psk, 0, sizeof(psk));
    return res ? 0 : 4;
}

/* ---------- GUI State & Controls ---------- */

#define IDC_STATUS      101
#define IDC_LIST        102
#define IDC_SSID_EDIT   103
#define IDC_PSK_EDIT    104
#define IDC_AUTOCONN    105
#define IDC_BTN_SCAN    201
#define IDC_BTN_CONN    202
#define IDC_BTN_DISC    203
#define IDC_BTN_ROTATE  204
#define IDT_REFRESH     1u

static HWND g_hStatus, g_hList, g_hSsid, g_hPsk, g_hAuto;
static O1WIFI_SCAN_LIST g_scan_cache;
static uint32_t g_last_scan_cnt = 0xFFFFFFFFu;

static const WCHAR *state_text(uint32_t st)
{
    switch (st) {
    case O1WIFI_STATE_IDLE:      return L"空闲就绪";
    case O1WIFI_STATE_INIT:      return L"正在初始化 MT6639 / 加载固件...";
    case O1WIFI_STATE_SCANNING:  return L"正在扫描 2.4G / 5G 频段...";
    case O1WIFI_STATE_JOINING:   return L"正在发起连接...";
    case O1WIFI_STATE_AUTH:      return L"802.11 认证中...";
    case O1WIFI_STATE_ASSOC:     return L"802.11 关联中...";
    case O1WIFI_STATE_EAPOL:     return L"WPA2-PSK 四次握手中...";
    case O1WIFI_STATE_CONNECTED: return L"已连接";
    case O1WIFI_STATE_FAILED:    return L"连接/初始化失败";
    default:                     return L"未知状态";
    }
}

static void refresh_scan_listbox(void)
{
    if (!wifi_get_scan_list(&g_scan_cache)) return;
    SendMessageW(g_hList, LB_RESETCONTENT, 0, 0);
    for (uint32_t i = 0; i < g_scan_cache.count && i < O1WIFI_MAX_SCAN_ITEMS; ++i) {
        const O1WIFI_SCAN_ITEM *it = &g_scan_cache.items[i];
        WCHAR line[256]; line[0] = 0;
        if (it->ssid_len > 0) wcat_utf8(line, 256, it->ssid, (int)it->ssid_len);
        else wcat(line, 256, L"<隐藏网络>");
        wcat(line, 256, (it->channel > 14u) ? L"   [5G CH" : L"   [2.4G CH");
        wcat_int(line, 256, (int32_t)it->channel);
        wcat(line, 256, L" | ");
        wcat_int(line, 256, (int32_t)it->rssi);
        wcat(line, 256, L"dBm | ");
        if (!it->has_rsn) wcat(line, 256, L"开放]");
        else if (it->has_psk) wcat(line, 256, L"WPA2]");
        else if (it->has_sae) wcat(line, 256, L"WPA3(仅SAE)]");
        else wcat(line, 256, L"加密]");
        SendMessageW(g_hList, LB_ADDSTRING, 0, (LPARAM)line);
    }
    g_last_scan_cnt = g_scan_cache.count;
}

static void refresh_status_ui(void)
{
    O1WIFI_STATUS st;
    WCHAR txt[512]; txt[0] = 0;
    if (!wifi_get_status(&st)) {
        wcat(txt, 512, L"状态：未检测到 o1wifi 驱动设备 (\\\\.\\O1Wifi)\r\n请检查设备管理器中 MT6639 网卡状态或查看 C:\\Windows\\O1Drivers\\install.log");
        SetWindowTextW(g_hStatus, txt);
        return;
    }
    wcat(txt, 512, L"状态：");
    wcat(txt, 512, state_text(st.state));
    if (st.link_up && st.ssid_len > 0) {
        wcat(txt, 512, L" — ");
        wcat_utf8(txt, 512, st.ssid, (int)st.ssid_len);
        wcat(txt, 512, L" (CH");
        wcat_int(txt, 512, (int32_t)st.channel);
        wcat(txt, 512, L", ");
        wcat_int(txt, 512, (int32_t)st.link_speed_mbps);
        wcat(txt, 512, L"Mbps)");
    }
    wcat(txt, 512, L"\r\n硬件：PCIe=");
    wcat(txt, 512, st.pcie_link_up ? L"就绪" : L"未建链");
    wcat(txt, 512, L"  固件=");
    wcat(txt, 512, st.fw_ready ? L"已加载" : L"未就绪");
    wcat(txt, 512, L"  MAC=");
    wcat_mac(txt, 512, st.mac);
    wcat(txt, 512, L"\r\n统计：收包=");
    wcat_int(txt, 512, (int32_t)st.rx_packets);
    wcat(txt, 512, L"  发包=");
    wcat_int(txt, 512, (int32_t)st.tx_packets);
    wcat(txt, 512, L"  详情=");
    wcat_utf8(txt, 512, st.detail, (int)slen(st.detail));
    SetWindowTextW(g_hStatus, txt);

    if (st.scan_count != g_last_scan_cnt && st.state != O1WIFI_STATE_SCANNING) {
        refresh_scan_listbox();
    }
}

static void cycle_touch_rotation(HWND hwnd)
{
    HKEY hk = NULL;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\o1touch\\Parameters",
                      0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hk) != 0) {
        MessageBoxW(hwnd, L"未找到 o1touch 参数注册表项（需以管理员身份运行）。", L"触控旋转", 0x30u);
        return;
    }
    DWORD rot = 0, sz = sizeof(rot), ty = 0;
    RegQueryValueExW(hk, L"Rotation", NULL, &ty, (BYTE *)&rot, &sz);
    rot = (rot + 1u) & 3u;
    RegSetValueExW(hk, L"Rotation", 0, REG_DWORD, (const BYTE *)&rot, sizeof(rot));
    RegCloseKey(hk);
    WCHAR msg[128]; msg[0] = 0;
    wcat(msg, 128, L"已将触控旋转参数 Rotation 切换为 ");
    wcat_int(msg, 128, (int32_t)(rot * 90u));
    wcat(msg, 128, L" 度（在设备管理器重启触控设备或重启系统后生效）。");
    MessageBoxW(hwnd, msg, L"触控方向设置", 0x40u);
}

static LRESULT wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        HFONT hf = CreateFontW(-20, 0, 0, 0, 400, 0, 0, 0, 1, 0, 0, 0, 0, L"Microsoft YaHei UI");
        g_hStatus = CreateWindowExW(0, L"STATIC", L"正在读取 MT6639 Wi-Fi 状态...",
            WS_CHILD | WS_VISIBLE, 20, 16, 640, 86, hwnd, (HMENU)IDC_STATUS, NULL, NULL);
        g_hList = CreateWindowExW(0x200u, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            20, 110, 640, 260, hwnd, (HMENU)IDC_LIST, NULL, NULL);
        HWND hL1 = CreateWindowExW(0, L"STATIC", L"Wi-Fi 名称 (SSID)：",
            WS_CHILD | WS_VISIBLE, 20, 386, 170, 30, hwnd, NULL, NULL, NULL);
        g_hSsid = CreateWindowExW(0x200u, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
            195, 382, 465, 34, hwnd, (HMENU)IDC_SSID_EDIT, NULL, NULL);
        HWND hL2 = CreateWindowExW(0, L"STATIC", L"WPA2 密码：",
            WS_CHILD | WS_VISIBLE, 20, 430, 170, 30, hwnd, NULL, NULL, NULL);
        g_hPsk = CreateWindowExW(0x200u, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
            195, 426, 465, 34, hwnd, (HMENU)IDC_PSK_EDIT, NULL, NULL);
        g_hAuto = CreateWindowExW(0, L"BUTTON", L"保存并在下次开机自动连接",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            195, 468, 320, 30, hwnd, (HMENU)IDC_AUTOCONN, NULL, NULL);
        SendMessageW(g_hAuto, BM_SETCHECK, BST_CHECKED, 0);

        HWND bScan = CreateWindowExW(0, L"BUTTON", L"扫描网络",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 20, 512, 145, 44, hwnd, (HMENU)IDC_BTN_SCAN, NULL, NULL);
        HWND bConn = CreateWindowExW(0, L"BUTTON", L"连接",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 180, 512, 145, 44, hwnd, (HMENU)IDC_BTN_CONN, NULL, NULL);
        HWND bDisc = CreateWindowExW(0, L"BUTTON", L"断开",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 340, 512, 145, 44, hwnd, (HMENU)IDC_BTN_DISC, NULL, NULL);
        HWND bRot  = CreateWindowExW(0, L"BUTTON", L"触控方向微调",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 500, 512, 160, 44, hwnd, (HMENU)IDC_BTN_ROTATE, NULL, NULL);

        HWND ctrls[11] = { g_hStatus, g_hList, hL1, g_hSsid, hL2, g_hPsk, g_hAuto, bScan, bConn, bDisc, bRot };
        for (int i = 0; i < 11; ++i) SendMessageW(ctrls[i], WM_SETFONT, (WPARAM)hf, 1);

        refresh_status_ui();
        refresh_scan_listbox();
        SetTimer(hwnd, IDT_REFRESH, 1500u, NULL);
        return 0;
    }
    case WM_TIMER:
        if (wp == IDT_REFRESH) refresh_status_ui();
        return 0;
    case WM_COMMAND: {
        WORD id = (WORD)(wp & 0xFFFFu);
        WORD code = (WORD)((wp >> 16) & 0xFFFFu);
        if (id == IDC_LIST && code == LBN_SELCHANGE) {
            LRESULT sel = SendMessageW(g_hList, LB_GETCURSEL, 0, 0);
            if (sel >= 0 && (uint32_t)sel < g_scan_cache.count) {
                WCHAR wssid[64]; wssid[0] = 0;
                wcat_utf8(wssid, 64, g_scan_cache.items[sel].ssid, (int)g_scan_cache.items[sel].ssid_len);
                SetWindowTextW(g_hSsid, wssid);
            }
        } else if (id == IDC_BTN_SCAN) {
            g_last_scan_cnt = 0xFFFFFFFFu;
            wifi_trigger_scan();
            refresh_status_ui();
        } else if (id == IDC_BTN_CONN) {
            WCHAR ws[64], wpbuf[96];
            GetWindowTextW(g_hSsid, ws, 64);
            GetWindowTextW(g_hPsk, wpbuf, 96);
            char u8s[64], u8p[96];
            int sl = WideCharToMultiByte(CP_UTF8, 0, ws, -1, u8s, sizeof(u8s), NULL, NULL);
            int pl = WideCharToMultiByte(CP_UTF8, 0, wpbuf, -1, u8p, sizeof(u8p), NULL, NULL);
            if (sl > 0) --sl;
            if (pl > 0) --pl;
            if (sl <= 0 || sl > 32) {
                MessageBoxW(hwnd, L"请先选择或输入有效的 Wi-Fi 名称 (SSID)。", L"提示", 0x30u);
            } else {
                if (SendMessageW(g_hAuto, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                    save_auto_conf(u8s, u8p);
                }
                wifi_connect_req(u8s, (uint32_t)sl, u8p, (uint32_t)pl);
                refresh_status_ui();
            }
            memset(wpbuf, 0, sizeof(wpbuf));
            memset(u8p, 0, sizeof(u8p));
        } else if (id == IDC_BTN_DISC) {
            wifi_disconnect_req();
            refresh_status_ui();
        } else if (id == IDC_BTN_ROTATE) {
            cycle_touch_rotation(hwnd);
        }
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, IDT_REFRESH);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void o1wifictl_entry(void)
{
    const WCHAR *cmd = GetCommandLineW();
    if (cmd && wstr_contains(cmd, L"--autoconnect")) {
        ExitProcess((UINT)run_autoconnect());
    }
    if (cmd && wstr_contains(cmd, L"--scan")) {
        ExitProcess(wifi_trigger_scan() ? 0u : 1u);
    }
    if (cmd && wstr_contains(cmd, L"--disconnect")) {
        ExitProcess(wifi_disconnect_req() ? 0u : 1u);
    }

    SetProcessDPIAware();
    HINSTANCE hInst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(NULL, (const WCHAR *)(uintptr_t)32512u);
    wc.hbrBackground = (HBRUSH)(uintptr_t)6u; /* COLOR_WINDOW + 1 */
    wc.lpszClassName = L"O1WifiCtlWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, L"O1WifiCtlWnd", L"小米 Pad 7 Ultra Wi-Fi 7 连接器 (MT6639)",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                120, 120, 700, 620, NULL, NULL, hInst, NULL);
    ShowWindow(hwnd, 1);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ExitProcess(0);
}
