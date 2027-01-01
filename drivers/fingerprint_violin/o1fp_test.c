/*
 * o1fp_test.c - Live diagnostic & Windows Hello (WinBio) verification tool
 *
 * Commands:
 *   o1fp_test winbio       - Enumerate WinBio fingerprint units via WinBio.dll
 *   o1fp_test cap [bmp|frr]- Capture 2 live 132x32 frames, print ASCII preview + match score
 */

#include <stddef.h>
#include <stdint.h>
#include "o1fp_tee.h"
#include "o1fp_match.h"

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef uint32_t ULONG;
typedef int32_t  BOOL;
typedef int32_t  HRESULT;
typedef uint16_t WCHAR;

#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define WINBIO_TYPE_FINGERPRINT 0x00000008u

typedef struct _WINBIO_VERSION { DWORD Major; DWORD Minor; } WINBIO_VERSION;
typedef struct _WINBIO_UNIT_SCHEMA {
    ULONG          UnitId;
    ULONG          PoolType;
    ULONG          BiometricFactor;
    ULONG          SensorSubType;
    ULONG          Capabilities;
    WCHAR          DeviceInstanceId[256];
    WCHAR          Description[256];
    WCHAR          Manufacturer[256];
    WCHAR          Model[256];
    WCHAR          SerialNumber[256];
    WINBIO_VERSION FirmwareVersion;
} WINBIO_UNIT_SCHEMA;

__declspec(dllimport) HANDLE  GetStdHandle(DWORD n);
__declspec(dllimport) HANDLE  CreateFileA(const char *n, DWORD acc, DWORD sh, void *sa, DWORD disp, DWORD attr, HANDLE tmpl);
__declspec(dllimport) BOOL    CloseHandle(HANDLE h);
__declspec(dllimport) BOOL    WriteFile(HANDLE f, const void *b, DWORD n, DWORD *w, void *ov);
__declspec(dllimport) char   *GetCommandLineA(void);
__declspec(dllimport) void    ExitProcess(DWORD code);
__declspec(dllimport) HRESULT WinBioEnumBiometricUnits(ULONG factor, WINBIO_UNIT_SCHEMA **arr, size_t *cnt);
__declspec(dllimport) HRESULT WinBioFree(void *addr);

static void save_raw(const char *path, const uint8_t *px, DWORD n) {
    HANDLE f = CreateFileA(path, 0x40000000u, 0, NULL, 2u, 0x80u, NULL);
    if (f && f != (HANDLE)(intptr_t)-1) {
        DWORD w = 0; WriteFile(f, px, n, &w, NULL); CloseHandle(f);
    }
}

static HANDLE g_out = NULL;
static void ps(const char *s) { DWORD n=0,w=0; while(s[n]) n++; WriteFile(g_out, s, n, &w, NULL); }
static void pws(const WCHAR *s) {
    char b[256]; DWORD n=0;
    while (s[n] && n < 255u) { b[n] = (s[n] < 128u) ? (char)s[n] : '?'; n++; }
    DWORD w=0; WriteFile(g_out, b, n, &w, NULL);
}
static void pd(int64_t v) {
    char b[24]; int n=0; uint64_t u = (v<0)?(ps("-"),(uint64_t)(-v)):(uint64_t)v;
    if (!u) { ps("0"); return; }
    while (u) { b[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n--) { DWORD w=0; WriteFile(g_out, &b[n], 1, &w, NULL); }
}
static void ph(uint64_t v, unsigned d) {
    static const char hx[]="0123456789ABCDEF"; char b[16];
    for (unsigned i=0;i<d;++i) b[i]=hx[(v>>((d-1u-i)*4u))&0xFu];
    DWORD w=0; WriteFile(g_out, b, d, &w, NULL);
}
static int has_sub(const char *hay, const char *ndl) {
    for (size_t i = 0; hay[i]; ++i) {
        size_t j = 0;
        while (ndl[j] && hay[i+j] == ndl[j]) j++;
        if (!ndl[j]) return 1;
    }
    return 0;
}

static void print_frame_stats(const char *label, const O1FP_FRAME *f) {
    uint32_t mn = 255, mx = 0; uint64_t sum = 0;
    for (uint32_t i = 0; i < O1FP_IMG_PIXELS; ++i) {
        uint8_t v = f->pixels[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sum += v;
    }
    ps(label); ps(": gfe="); pd(f->gf_err);
    ps(" op="); pd(f->op_code);
    ps(" qual="); pd(f->quality);
    ps(" area="); pd(f->valid_area);
    ps(" px[min="); pd(mn); ps(" max="); pd(mx); ps(" avg="); pd((int64_t)(sum / O1FP_IMG_PIXELS));
    ps("] loc_q="); pd(o1fp_frame_quality(f->pixels)); ps("\r\n");

    /* Compact 32x16 ASCII preview (subsampled vertically by 8) */
    static const char ramp[] = " .:-=+*#%@";
    for (uint32_t y = 0; y < O1FP_IMG_H; y += 8u) {
        char row[40];
        for (uint32_t x = 0; x < O1FP_IMG_W; ++x) {
            uint8_t v = f->pixels[y * O1FP_IMG_W + x];
            uint32_t idx = (mx > mn) ? ((uint32_t)(v - mn) * 9u) / (mx - mn) : 0u;
            row[x] = ramp[idx];
        }
        row[O1FP_IMG_W] = '\r'; row[O1FP_IMG_W+1] = '\n';
        DWORD w = 0; WriteFile(g_out, row, O1FP_IMG_W + 2u, &w, NULL);
    }
}

void mainCRTStartup(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    const char *cmd = GetCommandLineA();

    if (has_sub(cmd, "cap") || has_sub(cmd, "dump")) {
        int is_dump = has_sub(cmd, "dump") ? 1 : 0;
        int use_bmp = (is_dump || has_sub(cmd, "bmp")) ? 1 : 0;
        O1FP_TEE_CTX *ctx = NULL;
        int rc = o1fp_tee_open(&ctx);
        ps("o1fp_tee_open rc="); pd(rc); ps("\r\n");
        if (rc != 0) ExitProcess(1);

        O1FP_FRAME f1, f2, f3;
        volatile long cancel = 0;
        ps("Touch SAME finger #1 (30s)...\r\n");
        int r1 = o1fp_tee_capture_frame(ctx, &f1, &cancel, 30000u, use_bmp);
        ps("cap1 rc="); pd(r1); ps("\r\n");
        if (r1 == 0) {
            print_frame_stats("FRAME1", &f1);
            save_raw("C:\\Windows\\O1Drivers\\o1fp\\cap1.raw", f1.pixels, O1FP_IMG_PIXELS);
        }

        ps("Touch SAME finger #2 (30s)...\r\n");
        int r2 = o1fp_tee_capture_frame(ctx, &f2, &cancel, 30000u, use_bmp);
        ps("cap2 rc="); pd(r2); ps("\r\n");
        if (r2 == 0) {
            print_frame_stats("FRAME2", &f2);
            save_raw("C:\\Windows\\O1Drivers\\o1fp\\cap2.raw", f2.pixels, O1FP_IMG_PIXELS);
        }

        if (is_dump) {
            ps("Touch DIFFERENT finger #3 (30s)...\r\n");
            int r3 = o1fp_tee_capture_frame(ctx, &f3, &cancel, 30000u, use_bmp);
            ps("cap3 rc="); pd(r3); ps("\r\n");
            if (r3 == 0) {
                print_frame_stats("FRAME3", &f3);
                save_raw("C:\\Windows\\O1Drivers\\o1fp\\cap3.raw", f3.pixels, O1FP_IMG_PIXELS);
            }
        }

        if (r1 == 0 && r2 == 0) {
            int score = o1fp_match_pair(f1.pixels, f2.pixels);
            ps(">>> MATCH SCORE(f1, f2) = "); pd(score); ps(" / 1000 <<<\r\n");
        }
        o1fp_tee_close(ctx);
        ExitProcess((r1 == 0 && r2 == 0) ? 0 : 2);
    }

    /* Default: WinBio enumeration test */
    WINBIO_UNIT_SCHEMA *arr = NULL;
    size_t cnt = 0;
    HRESULT hr = WinBioEnumBiometricUnits(WINBIO_TYPE_FINGERPRINT, &arr, &cnt);
    ps("WinBioEnumBiometricUnits hr=0x"); ph((uint32_t)hr, 8);
    ps(" count="); pd((int64_t)cnt); ps("\r\n");
    if (hr == 0 && arr) {
        for (size_t i = 0; i < cnt; ++i) {
            ps("  Unit["); pd((int64_t)i); ps("] id="); pd(arr[i].UnitId);
            ps(" pool="); pd(arr[i].PoolType);
            ps(" sub="); pd(arr[i].SensorSubType);
            ps(" caps=0x"); ph(arr[i].Capabilities, 4); ps("\r\n");
            ps("    DevId: "); pws(arr[i].DeviceInstanceId); ps("\r\n");
            ps("    Desc : "); pws(arr[i].Description); ps("\r\n");
            ps("    Mfg  : "); pws(arr[i].Manufacturer); ps("\r\n");
            ps("    Model: "); pws(arr[i].Model); ps("\r\n");
        }
        WinBioFree(arr);
    }
    ExitProcess((hr == 0 && cnt > 0u) ? 0 : 1);
}
