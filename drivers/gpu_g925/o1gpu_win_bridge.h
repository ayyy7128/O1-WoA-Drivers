/*
 * o1gpu_win_bridge.h - Dual-Transport Win32 User-Mode Bridge for o1gpu.sys
 *
 * Transparently supports BOTH:
 *   1) WDM transport  (\\.\O1Gpu via DeviceIoControl, Stage A o1gpu v2.2)
 *   2) WDDM transport (gdi32.dll D3DKMTEnumAdapters2 + D3DKMTCreateDevice + D3DKMTEscape,
 *                      Stage B o1gpu_wddm v3.0 Render-Only)
 *
 * Freestanding Win32 ARM64 C11 (zero CRT, zero WDK headers required).
 */

#ifndef O1GPU_WIN_BRIDGE_H
#define O1GPU_WIN_BRIDGE_H

#include <stddef.h>
#include <stdint.h>
#include "o1gpu_ioctl.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef O1GPU_BRIDGE_HOST_TEST

typedef int32_t   O1B_BOOL;
typedef uint32_t  O1B_DWORD;
typedef uint16_t  O1B_WCHAR;
typedef void     *O1B_HANDLE;
typedef void     *O1B_HMODULE;
typedef int32_t   O1B_NTSTATUS;

#define O1B_INVALID_HANDLE  ((O1B_HANDLE)(intptr_t)-1)
#define O1B_GENERIC_READ    0x80000000U
#define O1B_GENERIC_WRITE   0x40000000U
#define O1B_FILE_SHARE_RW   0x00000003U
#define O1B_OPEN_EXISTING   3U
#define O1B_FILE_ATTR_NORM  0x80U

#if defined(_WIN32) && !defined(_WIN64)
#define O1B_API __stdcall
#else
#define O1B_API
#endif

__declspec(dllimport) O1B_HANDLE  O1B_API CreateFileW(const O1B_WCHAR *, O1B_DWORD, O1B_DWORD, void *, O1B_DWORD, O1B_DWORD, O1B_HANDLE);
__declspec(dllimport) O1B_HANDLE  O1B_API CreateEventW(void *, O1B_BOOL, O1B_BOOL, const O1B_WCHAR *);
__declspec(dllimport) O1B_BOOL    O1B_API ResetEvent(O1B_HANDLE);
__declspec(dllimport) O1B_DWORD   O1B_API WaitForSingleObject(O1B_HANDLE, O1B_DWORD);
__declspec(dllimport) O1B_BOOL    O1B_API DeviceIoControl(O1B_HANDLE, O1B_DWORD, void *, O1B_DWORD, void *, O1B_DWORD, O1B_DWORD *, void *);
__declspec(dllimport) O1B_BOOL    O1B_API CloseHandle(O1B_HANDLE);
__declspec(dllimport) O1B_DWORD   O1B_API GetLastError(void);
__declspec(dllimport) O1B_HMODULE O1B_API LoadLibraryA(const char *);
__declspec(dllimport) void       *O1B_API GetProcAddress(O1B_HMODULE, const char *);
__declspec(dllimport) O1B_BOOL    O1B_API FreeLibrary(O1B_HMODULE);

/* ---- Minimal D3DKMT ABI (Windows 10/11 ARM64 / x64 / WOW64 x86 gdi32.dll) ---- */
typedef struct _O1B_LUID { uint32_t LowPart; int32_t HighPart; } O1B_LUID;

typedef struct _O1B_ADAPTERINFO {
    uint32_t hAdapter;
    O1B_LUID AdapterLuid;
    uint32_t NumOfSources;
    O1B_BOOL bPresentMoveRegionsPreferred;
} O1B_ADAPTERINFO;

typedef struct _O1B_ENUMADAPTERS2 {
    uint32_t         NumAdapters;
#ifdef _WIN64
    uint32_t         Pad0;
#endif
    O1B_ADAPTERINFO *pAdapters;
} O1B_ENUMADAPTERS2;

typedef struct _O1B_CLOSEADAPTER {
    uint32_t hAdapter;
} O1B_CLOSEADAPTER;

typedef struct _O1B_CREATEDEVICE {
    union {
        uint32_t hAdapter;
        void    *pAdapter;
    };
    uint32_t Flags;
    uint32_t hDevice;
    void    *pCommandBuffer;
    uint32_t CommandBufferSize;
#ifdef _WIN64
    uint32_t Pad1;
#endif
    void    *pAllocationList;
    uint32_t AllocationListSize;
#ifdef _WIN64
    uint32_t Pad2;
#endif
    void    *pPatchLocationList;
    uint32_t PatchLocationListSize;
#ifdef _WIN64
    uint32_t Pad3;
#endif
} O1B_CREATEDEVICE;

_Static_assert(sizeof(O1B_ADAPTERINFO) == 20U, "D3DKMT_ADAPTERINFO must be 20 bytes");
#ifdef _WIN64
_Static_assert(sizeof(O1B_ENUMADAPTERS2) == 16U, "D3DKMT_ENUMADAPTERS2 must be 16 bytes (64-bit)");
_Static_assert(sizeof(O1B_CREATEDEVICE) == 64U, "D3DKMT_CREATEDEVICE must be 64 bytes (64-bit)");
_Static_assert(offsetof(O1B_CREATEDEVICE, Flags) == 8U, "D3DKMT_CREATEDEVICE.Flags must be at +8");
_Static_assert(offsetof(O1B_CREATEDEVICE, hDevice) == 12U, "D3DKMT_CREATEDEVICE.hDevice must be at +12");
#else
_Static_assert(sizeof(O1B_ENUMADAPTERS2) == 8U, "D3DKMT_ENUMADAPTERS2 must be 8 bytes (32-bit)");
_Static_assert(sizeof(O1B_CREATEDEVICE) == 36U, "D3DKMT_CREATEDEVICE must be 36 bytes (32-bit)");
_Static_assert(offsetof(O1B_CREATEDEVICE, Flags) == 4U, "D3DKMT_CREATEDEVICE.Flags must be at +4");
_Static_assert(offsetof(O1B_CREATEDEVICE, hDevice) == 8U, "D3DKMT_CREATEDEVICE.hDevice must be at +8");
#endif

typedef struct _O1B_DESTROYDEVICE {
    uint32_t hDevice;
} O1B_DESTROYDEVICE;

typedef struct _O1B_ESCAPE {
    uint32_t hAdapter;
    uint32_t hDevice;
    uint32_t Type; /* 0 = D3DKMT_ESCAPE_DRIVERPRIVATE */
    uint32_t Flags;
    void    *pPrivateDriverData;
    uint32_t PrivateDriverDataSize;
    uint32_t hContext;
} O1B_ESCAPE;
#ifdef _WIN64
_Static_assert(sizeof(O1B_ESCAPE) == 32U, "D3DKMT_ESCAPE must be 32 bytes (64-bit)");
#else
_Static_assert(sizeof(O1B_ESCAPE) == 28U, "D3DKMT_ESCAPE must be 28 bytes (32-bit)");
#endif

/* Verified verbatim against jinghu Build 26200.8037 dxgkrnl.sys (64-bit) & WDK d3dkmthk.h (32-bit WOW64) */
typedef struct _O1B_CREATECONTEXTVIRTUAL {
    uint32_t hDevice;               /* +0x00 */
    uint32_t NodeOrdinal;           /* +0x04: 0=3D, 1=Copy, 2=Compute */
    uint32_t EngineAffinity;        /* +0x08: 1 */
    uint32_t Flags;                 /* +0x0C: 0 */
    void    *pPrivateDriverData;    /* +0x10 */
    uint32_t PrivateDriverDataSize; /* +0x18 (64-bit) / +0x14 (32-bit) */
    uint32_t ClientHint;            /* +0x1C (64-bit) / +0x18 (32-bit) */
    uint32_t hContext;              /* +0x20 (64-bit) / +0x1C (32-bit) [out] */
#ifdef _WIN64
    uint32_t Pad0;                  /* +0x24 */
#endif
} O1B_CREATECONTEXTVIRTUAL;
#ifdef _WIN64
_Static_assert(sizeof(O1B_CREATECONTEXTVIRTUAL) == 40U, "D3DKMT_CREATECONTEXTVIRTUAL must be 40 bytes (64-bit)");
_Static_assert(offsetof(O1B_CREATECONTEXTVIRTUAL, hContext) == 0x20U, "hContext @ +0x20");
#else
_Static_assert(sizeof(O1B_CREATECONTEXTVIRTUAL) == 32U, "D3DKMT_CREATECONTEXTVIRTUAL must be 32 bytes (32-bit)");
_Static_assert(offsetof(O1B_CREATECONTEXTVIRTUAL, hContext) == 0x1CU, "hContext @ +0x1C");
#endif

typedef struct _O1B_DESTROYCONTEXT {
    uint32_t hContext;
} O1B_DESTROYCONTEXT;

typedef struct _O1B_SUBMITCOMMAND {
    uint64_t Commands;              /* +0x00 */
    uint32_t CommandLength;         /* +0x08 */
    uint32_t Flags;                 /* +0x0C */
    uint64_t PresentHistoryToken;   /* +0x10 */
    uint32_t BroadcastContextCount; /* +0x18 (1..64) */
    uint32_t BroadcastContext[64];  /* +0x1C..+0x11B */
#ifdef _WIN64
    uint32_t Pad0;                  /* +0x11C */
#endif
    void    *pPrivateDriverData;    /* +0x120 (64-bit) / +0x11C (32-bit) */
    uint32_t PrivateDriverDataSize; /* +0x128 (64-bit) / +0x120 (32-bit) */
    uint32_t NumPrimaries;          /* +0x12C (64-bit) / +0x124 (32-bit) */
    uint32_t WrittenPrimaries[16];  /* +0x130 (64-bit) / +0x128 (32-bit) */
    uint32_t NumHistoryBuffers;     /* +0x170 (64-bit) / +0x168 (32-bit) */
#ifdef _WIN64
    uint32_t Pad1;                  /* +0x174 */
#endif
    uint32_t *HistoryBufferArray;   /* +0x178 (64-bit) / +0x16C (32-bit) */
} O1B_SUBMITCOMMAND;
#ifdef _WIN64
_Static_assert(sizeof(O1B_SUBMITCOMMAND) == 384U, "D3DKMT_SUBMITCOMMAND must be 384 bytes (64-bit)");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, BroadcastContextCount) == 24U, "BroadcastContextCount @ +24");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, BroadcastContext) == 28U, "BroadcastContext @ +28");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, pPrivateDriverData) == 288U, "pPrivateDriverData @ +288");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, NumPrimaries) == 300U, "NumPrimaries @ +300");
#else
_Static_assert(sizeof(O1B_SUBMITCOMMAND) == 368U, "D3DKMT_SUBMITCOMMAND must be 368 bytes (32-bit)");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, BroadcastContextCount) == 24U, "BroadcastContextCount @ +24");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, BroadcastContext) == 28U, "BroadcastContext @ +28");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, pPrivateDriverData) == 284U, "pPrivateDriverData @ +284");
_Static_assert(offsetof(O1B_SUBMITCOMMAND, NumPrimaries) == 292U, "NumPrimaries @ +292");
#endif

typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_ENUMADAPTERS2)(O1B_ENUMADAPTERS2 *);
typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_CLOSEADAPTER)(const O1B_CLOSEADAPTER *);
typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_CREATEDEVICE)(O1B_CREATEDEVICE *);
typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_DESTROYDEVICE)(const O1B_DESTROYDEVICE *);
typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_ESCAPE)(const O1B_ESCAPE *);
typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_CREATECONTEXTVIRTUAL)(O1B_CREATECONTEXTVIRTUAL *);
typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_DESTROYCONTEXT)(const O1B_DESTROYCONTEXT *);
typedef O1B_NTSTATUS (O1B_API *PFN_D3DKMT_SUBMITCOMMAND)(const O1B_SUBMITCOMMAND *);

typedef struct _O1B_GROUP_FENCE_TRACK {
    uint32_t group_id;
    uint32_t active;
    uint64_t next_fence[8];
} O1B_GROUP_FENCE_TRACK;

typedef struct _O1GPU_BRIDGE {
    int                             mode; /* 0=closed, 1=WDM, 2=WDDM D3DKMTEscape+SubmitCommand */
    O1B_DWORD                       lastWdmErr;
    O1B_NTSTATUS                    lastWddmStatus;
    O1B_NTSTATUS                    lastSubmitStatus;
    O1B_NTSTATUS                    lastCtxStatus[3];
    O1B_HANDLE                      wdmHandle;
    O1B_HMODULE                     hGdi32;
    uint32_t                        hAdapter;
    uint32_t                        hDevice;
    uint32_t                        hCtx[3]; /* 0=3D, 1=Copy, 2=Compute */
    uint32_t                        defaultNode;
    uint32_t                        useWddmSched;
    O1B_HANDLE                      hSubmitEvt;
    uint64_t                        wddmSubmitCount;
    O1B_GROUP_FENCE_TRACK           fenceTrack[8];
    PFN_D3DKMT_ENUMADAPTERS2        pfnEnumAdapters2;
    PFN_D3DKMT_CLOSEADAPTER         pfnCloseAdapter;
    PFN_D3DKMT_CREATEDEVICE         pfnCreateDevice;
    PFN_D3DKMT_DESTROYDEVICE        pfnDestroyDevice;
    PFN_D3DKMT_ESCAPE               pfnEscape;
    PFN_D3DKMT_CREATECONTEXTVIRTUAL pfnCreateContextVirtual;
    PFN_D3DKMT_DESTROYCONTEXT       pfnDestroyContext;
    PFN_D3DKMT_SUBMITCOMMAND        pfnSubmitCommand;
} O1GPU_BRIDGE;

static inline void o1b_zero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

static inline void o1b_copy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

static inline void o1b_track_group_reset(O1GPU_BRIDGE *b, uint32_t group_id) {
    if (!b || group_id == 0U) return;
    int slot = -1;
    for (int i = 0; i < 8; ++i) {
        if (b->fenceTrack[i].active && b->fenceTrack[i].group_id == group_id) { slot = i; break; }
        if (!b->fenceTrack[i].active && slot < 0) slot = i;
    }
    if (slot >= 0) {
        o1b_zero(&b->fenceTrack[slot], sizeof(b->fenceTrack[slot]));
        b->fenceTrack[slot].group_id = group_id;
        b->fenceTrack[slot].active   = 1U;
    }
}

static inline void o1b_track_group_clear(O1GPU_BRIDGE *b, uint32_t group_id) {
    if (!b || group_id == 0U) return;
    for (int i = 0; i < 8; ++i) {
        if (b->fenceTrack[i].active && b->fenceTrack[i].group_id == group_id) {
            o1b_zero(&b->fenceTrack[i], sizeof(b->fenceTrack[i]));
        }
    }
}

static inline uint64_t o1b_track_next_fence(O1GPU_BRIDGE *b, uint32_t group_id, uint32_t subq) {
    if (!b || group_id == 0U || subq >= 8U) return 1ULL;
    for (int i = 0; i < 8; ++i) {
        if (b->fenceTrack[i].active && b->fenceTrack[i].group_id == group_id) {
            b->fenceTrack[i].next_fence[subq] += 1ULL;
            return b->fenceTrack[i].next_fence[subq];
        }
    }
    o1b_track_group_reset(b, group_id);
    for (int i = 0; i < 8; ++i) {
        if (b->fenceTrack[i].active && b->fenceTrack[i].group_id == group_id) {
            b->fenceTrack[i].next_fence[subq] = 1ULL;
            return 1ULL;
        }
    }
    return 1ULL;
}

static inline int o1gpu_bridge_submit_on_node(
    O1GPU_BRIDGE *b, uint32_t nodeIdx,
    const XringMaliAbiGroupSubmit *sub,
    XringMaliAbiGroupSubmitReply *rep)
{
    if (!b || !sub || b->mode != 2 || !b->pfnSubmitCommand) return 0;
    if (nodeIdx >= 3U) nodeIdx = O1GPU_WDDM_NODE_COMPUTE;
    uint32_t hCtx = b->hCtx[nodeIdx];
    if (hCtx == 0U) hCtx = b->hCtx[O1GPU_WDDM_NODE_3D];
    if (hCtx == 0U) return 0;

    O1GPU_WDDM_SUBMIT_PKT pkt;
    o1b_zero(&pkt, sizeof(pkt));
    pkt.magic        = O1GPU_WDDM_SUBMIT_MAGIC;
    pkt.version      = O1GPU_WDDM_SUBMIT_VER;
    pkt.group_id     = sub->group_id;
    pkt.subqueue_idx = sub->subqueue_idx;
    pkt.stream_addr  = sub->stream_addr;
    pkt.stream_size  = sub->stream_size;
    pkt.flags        = sub->flags;

    int wantWait = ((sub->flags & XRING_MALI_SUBMIT_FLAG_WAIT_SYNC) != 0U) && (b->hSubmitEvt != NULL);
    if (wantWait) {
        ResetEvent(b->hSubmitEvt);
        pkt.done_event_handle = (uint64_t)(uintptr_t)b->hSubmitEvt;
    }

    /* Build 26200 dxgkrnl!NtGdiDdDDISubmitCommand (0x14032a52c) short-circuits and returns
     * STATUS_SUCCESS without calling DxgkDdiSubmitCommandVirtual if CommandLength == 0!
     * Pass the real Mali CSF command stream GPU VA + length so VidSch routes to o1gw_SubmitCommandVirtual. */
    O1B_SUBMITCOMMAND sc;
    o1b_zero(&sc, sizeof(sc));
    sc.Commands              = (sub->stream_addr != 0ULL) ? sub->stream_addr : 0x1000ULL;
    sc.CommandLength         = (sub->stream_size != 0U)   ? sub->stream_size : 64U;
    sc.BroadcastContextCount = 1U;
    sc.BroadcastContext[0]   = hCtx;
    sc.pPrivateDriverData    = &pkt;
    sc.PrivateDriverDataSize = (uint32_t)sizeof(pkt);

    O1B_NTSTATUS st = b->pfnSubmitCommand(&sc);
    b->lastSubmitStatus = st;
    if (st < 0) return 0;

    if (wantWait) {
        if (WaitForSingleObject(b->hSubmitEvt, 5000U) != 0U) {
            return 0; /* Timed out waiting for WDDM VidSch completion -> fall back to Escape */
        }
    }
    b->wddmSubmitCount++;
    uint64_t fence = o1b_track_next_fence(b, sub->group_id, sub->subqueue_idx);
    if (rep) {
        rep->fence   = fence;
        rep->exec_us = 0ULL;
    }
    return 1;
}

static inline int o1gpu_bridge_ioctl(
    O1GPU_BRIDGE *b, uint32_t code,
    const void *inBuf, uint32_t inLen,
    void *outBuf, uint32_t outLen,
    uint32_t *retOut)
{
    if (!b || b->mode == 0) return 0;
    if (b->mode == 1) {
        O1B_DWORD br = 0;
        O1B_BOOL ok = DeviceIoControl(b->wdmHandle, code, (void *)inBuf, inLen, outBuf, outLen, &br, NULL);
        if (retOut) *retOut = br;
        return ok ? 1 : 0;
    }
    if (b->mode == 2 && code == IOCTL_O1GPU_GROUP_SUBMIT && b->useWddmSched &&
        inBuf && inLen >= sizeof(XringMaliAbiGroupSubmit)) {
        XringMaliAbiGroupSubmitReply srep;
        o1b_zero(&srep, sizeof(srep));
        if (o1gpu_bridge_submit_on_node(b, b->defaultNode, (const XringMaliAbiGroupSubmit *)inBuf, &srep)) {
            if (outBuf && outLen >= sizeof(srep)) o1b_copy(outBuf, &srep, sizeof(srep));
            if (retOut) *retOut = (uint32_t)sizeof(srep);
            return 1;
        }
        /* Fall back cleanly to D3DKMTEscape if WDDM SubmitCommand is unavailable */
    }
    if (b->mode == 2 && b->pfnEscape) {
        uint32_t payLen = (inLen > outLen) ? inLen : outLen;
        if (payLen > 512U) return 0;
        uint8_t pkt[sizeof(O1GPU_ESCAPE_HDR) + 512U];
        o1b_zero(pkt, sizeof(O1GPU_ESCAPE_HDR) + payLen);
        O1GPU_ESCAPE_HDR *hdr = (O1GPU_ESCAPE_HDR *)pkt;
        hdr->magic      = O1GPU_ESCAPE_MAGIC;
        hdr->ioctl_code = code;
        hdr->in_bytes   = inLen;
        hdr->out_bytes  = outLen;
        hdr->nt_status  = -1;
        if (inBuf && inLen > 0U) o1b_copy(pkt + sizeof(O1GPU_ESCAPE_HDR), inBuf, inLen);

        O1B_ESCAPE esc;
        o1b_zero(&esc, sizeof(esc));
        esc.hAdapter              = b->hAdapter;
        esc.hDevice               = b->hDevice;
        esc.Type                  = 0U; /* DRIVERPRIVATE */
        esc.pPrivateDriverData    = pkt;
        esc.PrivateDriverDataSize = (uint32_t)sizeof(O1GPU_ESCAPE_HDR) + payLen;
        if (b->pfnEscape(&esc) < 0) return 0;
        if (hdr->nt_status < 0) return 0;
        if (outBuf && outLen > 0U && hdr->bytes_ret > 0U) {
            uint32_t cp = (hdr->bytes_ret < outLen) ? hdr->bytes_ret : outLen;
            o1b_copy(outBuf, pkt + sizeof(O1GPU_ESCAPE_HDR), cp);
        }
        if (code == IOCTL_O1GPU_GROUP_CREATE && outBuf && outLen >= sizeof(O1GPU_GROUP_CREATE_REPLY)) {
            o1b_track_group_reset(b, ((const O1GPU_GROUP_CREATE_REPLY *)outBuf)->base.group_id);
        } else if (code == IOCTL_O1GPU_GROUP_DESTROY && inBuf && inLen >= sizeof(XringMaliAbiGroupDestroy)) {
            o1b_track_group_clear(b, ((const XringMaliAbiGroupDestroy *)inBuf)->group_id);
        } else if (code == IOCTL_O1GPU_GROUP_SUBMIT && inBuf && inLen >= sizeof(XringMaliAbiGroupSubmit)) {
            const XringMaliAbiGroupSubmit *s = (const XringMaliAbiGroupSubmit *)inBuf;
            (void)o1b_track_next_fence(b, s->group_id, s->subqueue_idx);
        }
        if (retOut) *retOut = hdr->bytes_ret;
        return 1;
    }
    return 0;
}

static inline int o1gpu_bridge_open(O1GPU_BRIDGE *b) {
    if (!b) return 0;
    o1b_zero(b, sizeof(*b));

    /* 1. Try direct WDM \\.\O1Gpu first (Stage A o1gpu v2.2) */
    static const O1B_WCHAR kDevPath[] = { '\\','\\','.','\\','O','1','G','p','u',0 };
    O1B_HANDLE h = CreateFileW(kDevPath, O1B_GENERIC_READ | O1B_GENERIC_WRITE,
                               O1B_FILE_SHARE_RW, NULL, O1B_OPEN_EXISTING, O1B_FILE_ATTR_NORM, NULL);
    if (h != O1B_INVALID_HANDLE) {
        b->mode = 1;
        b->wdmHandle = h;
        return 1;
    }
    b->lastWdmErr = GetLastError();

    /* 2. Fall back to WDDM 2.5 D3DKMTEscape (Stage B o1gpu_wddm v3.0) */
    b->hGdi32 = LoadLibraryA("gdi32.dll");
    if (!b->hGdi32) return 0;
    b->pfnEnumAdapters2        = (PFN_D3DKMT_ENUMADAPTERS2)GetProcAddress(b->hGdi32, "D3DKMTEnumAdapters2");
    b->pfnCloseAdapter         = (PFN_D3DKMT_CLOSEADAPTER)GetProcAddress(b->hGdi32, "D3DKMTCloseAdapter");
    b->pfnCreateDevice         = (PFN_D3DKMT_CREATEDEVICE)GetProcAddress(b->hGdi32, "D3DKMTCreateDevice");
    b->pfnDestroyDevice        = (PFN_D3DKMT_DESTROYDEVICE)GetProcAddress(b->hGdi32, "D3DKMTDestroyDevice");
    b->pfnEscape               = (PFN_D3DKMT_ESCAPE)GetProcAddress(b->hGdi32, "D3DKMTEscape");
    b->pfnCreateContextVirtual = (PFN_D3DKMT_CREATECONTEXTVIRTUAL)GetProcAddress(b->hGdi32, "D3DKMTCreateContextVirtual");
    b->pfnDestroyContext       = (PFN_D3DKMT_DESTROYCONTEXT)GetProcAddress(b->hGdi32, "D3DKMTDestroyContext");
    b->pfnSubmitCommand        = (PFN_D3DKMT_SUBMITCOMMAND)GetProcAddress(b->hGdi32, "D3DKMTSubmitCommand");
    if (!b->pfnEnumAdapters2 || !b->pfnCloseAdapter || !b->pfnCreateDevice ||
        !b->pfnDestroyDevice || !b->pfnEscape) {
        FreeLibrary(b->hGdi32);
        b->hGdi32 = NULL;
        return 0;
    }

    O1B_ADAPTERINFO infos[16];
    O1B_ENUMADAPTERS2 ea;
    o1b_zero(&ea, sizeof(ea));
    ea.NumAdapters = 16U;
    ea.pAdapters   = infos;
    O1B_NTSTATUS est = b->pfnEnumAdapters2(&ea);
    b->lastWddmStatus = est;
    if (est < 0 || ea.NumAdapters == 0U) {
        FreeLibrary(b->hGdi32);
        b->hGdi32 = NULL;
        return 0;
    }

    uint32_t foundAdapter = 0U;
    for (uint32_t i = 0U; i < ea.NumAdapters && i < 16U; ++i) {
        uint8_t pkt[sizeof(O1GPU_ESCAPE_HDR) + sizeof(O1GPU_INFO)];
        o1b_zero(pkt, sizeof(pkt));
        O1GPU_ESCAPE_HDR *hdr = (O1GPU_ESCAPE_HDR *)pkt;
        hdr->magic      = O1GPU_ESCAPE_MAGIC;
        hdr->ioctl_code = IOCTL_O1GPU_GET_INFO;
        hdr->out_bytes  = (uint32_t)sizeof(O1GPU_INFO);
        hdr->nt_status  = -1;
        O1B_ESCAPE esc;
        o1b_zero(&esc, sizeof(esc));
        esc.hAdapter              = infos[i].hAdapter;
        esc.pPrivateDriverData    = pkt;
        esc.PrivateDriverDataSize = (uint32_t)sizeof(pkt);
        if (foundAdapter == 0U && b->pfnEscape(&esc) >= 0 && hdr->nt_status == 0 && hdr->bytes_ret == sizeof(O1GPU_INFO)) {
            foundAdapter = infos[i].hAdapter;
            continue;
        }
        O1B_CLOSEADAPTER ca = { infos[i].hAdapter };
        (void)b->pfnCloseAdapter(&ca);
    }

    if (foundAdapter == 0U) {
        FreeLibrary(b->hGdi32);
        b->hGdi32 = NULL;
        return 0;
    }

    O1B_CREATEDEVICE cd;
    o1b_zero(&cd, sizeof(cd));
    cd.hAdapter = foundAdapter;
    if (b->pfnCreateDevice(&cd) < 0 || cd.hDevice == 0U) {
        O1B_CLOSEADAPTER ca = { foundAdapter };
        (void)b->pfnCloseAdapter(&ca);
        FreeLibrary(b->hGdi32);
        b->hGdi32 = NULL;
        return 0;
    }

    b->mode         = 2;
    b->hAdapter     = foundAdapter;
    b->hDevice      = cd.hDevice;
    b->defaultNode  = O1GPU_WDDM_NODE_COMPUTE;
    b->useWddmSched = 1U;
    b->hSubmitEvt   = CreateEventW(NULL, 1, 0, NULL);

    /* Create WDDM 2.5 virtual contexts on 3D (Node 0), Copy (Node 1), and Compute (Node 2)
     * so real Immortalis-G925 CSF jobs are metered by VidSch and visible in Task Manager!
     * Note: Windows 11 Render-Only CreateContextVirtual requires pPrivateDriverData=NULL/0
     * (verified STATUS_SUCCESS on Build 26200; passing non-NULL privTag returns 0xC000000D). */
    if (b->pfnCreateContextVirtual && b->pfnSubmitCommand) {
        for (uint32_t n = 0U; n < 3U; ++n) {
            O1B_CREATECONTEXTVIRTUAL cv;
            o1b_zero(&cv, sizeof(cv));
            cv.hDevice               = cd.hDevice;
            cv.NodeOrdinal           = n;
            cv.EngineAffinity        = 1U;
            cv.Flags                 = 0U;
            cv.pPrivateDriverData    = NULL;
            cv.PrivateDriverDataSize = 0U;
            cv.ClientHint            = 8U; /* D3DKMT_CLIENTHINT_VULKAN */
            O1B_NTSTATUS cst = b->pfnCreateContextVirtual(&cv);
            b->lastCtxStatus[n] = cst;
            if (cst >= 0 && cv.hContext != 0U) {
                b->hCtx[n] = cv.hContext;
            }
        }
    }
    return 1;
}

static inline void o1gpu_bridge_close(O1GPU_BRIDGE *b) {
    if (!b) return;
    if (b->mode == 1) {
        if (b->wdmHandle && b->wdmHandle != O1B_INVALID_HANDLE) CloseHandle(b->wdmHandle);
    } else if (b->mode == 2) {
        if (b->pfnDestroyContext) {
            for (uint32_t n = 0U; n < 3U; ++n) {
                if (b->hCtx[n] != 0U) {
                    O1B_DESTROYCONTEXT dc = { b->hCtx[n] };
                    (void)b->pfnDestroyContext(&dc);
                    b->hCtx[n] = 0U;
                }
            }
        }
        if (b->hSubmitEvt) {
            CloseHandle(b->hSubmitEvt);
            b->hSubmitEvt = NULL;
        }
        if (b->hDevice && b->pfnDestroyDevice) {
            O1B_DESTROYDEVICE dd = { b->hDevice };
            (void)b->pfnDestroyDevice(&dd);
        }
        if (b->hAdapter && b->pfnCloseAdapter) {
            O1B_CLOSEADAPTER ca = { b->hAdapter };
            (void)b->pfnCloseAdapter(&ca);
        }
        if (b->hGdi32) FreeLibrary(b->hGdi32);
    }
    o1b_zero(b, sizeof(*b));
}

#endif /* !O1GPU_BRIDGE_HOST_TEST */

#ifdef __cplusplus
}
#endif

#endif /* O1GPU_WIN_BRIDGE_H */
