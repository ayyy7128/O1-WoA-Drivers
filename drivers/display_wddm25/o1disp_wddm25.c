/*
 * o1disp_wddm25.c - Xiaomi Pad 7 Ultra (jinghu / XRING O1) Full WDDM 2.5+ Display+Render Driver
 *
 * Combines:
 *   1. Live-verified jinghu hardware Display engine (DPU 0xE7000000 CMD flush, Dual-DSI2 0xE8081000/0xE8181000
 *      120/90/60 Hz timing switch, 14-bit DBV BRIGHTNESS_V3 Nits 2..800, 256B CTA-861 HDR10 EDID, QAI 19/23,
 *      UpdateMonitorLinkInfo 0x003E, VidPN SDR + HDR10 R10G10B10A2 + scRGB R16G16B16A16F source modes)
 *   2. Byte-verified BasicRender.sys / d3d10warp.dll Full WDDM 2.5 Render engine (IOCTL 0x00230047 -> 0x0023003F,
 *      Version = 0xA002 / 1168B, QAI 0/1/5/8/10/11/16/19/23, SubmitCommandVirtual, Escape 0..15/0xD0D00001,
 *      non-blocking multi-node Render Worker Thread, PASSIVE_LEVEL Display Flip Worker Thread with 0-SIMD HDR10 blit)
 */

#include "o1disp_wddm25_render.h"

#ifndef O1DISP_HOST_TEST

static const GUID GUID_DEVINTERFACE_BRIGHTNESS_V1 = {
    0xFDE5BBA4U, 0xB3F9U, 0x46FBU, { 0xBD, 0xAA, 0x07, 0x28, 0xCE, 0x31, 0x00, 0xB4 }
};
static const GUID GUID_DEVINTERFACE_BRIGHTNESS_V2 = {
    0x148A3C98U, 0x0ECDU, 0x465AU, { 0xB6, 0x34, 0xB0, 0x5F, 0x19, 0x5F, 0x77, 0x39 }
};
static const GUID GUID_DEVINTERFACE_BRIGHTNESS_V3 = {
    0x197A4A6EU, 0x0391U, 0x4322U, { 0x96, 0xEA, 0xC2, 0x76, 0x0F, 0x88, 0x1D, 0x3A }
};

/* =========================================================================
 * Synchronized Interrupt Notification & DPU / Dual-DSI2 Hardware Helpers
 * ========================================================================= */

typedef struct _O1W_NOTIFY_CTX {
    O1W_ADAPTER                    *Adapter;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA Data;
} O1W_NOTIFY_CTX;

static BOOLEAN o1w_sync_notify_cb(PVOID Context) {
    O1W_NOTIFY_CTX *nc = (O1W_NOTIFY_CTX *)Context;
    O1W_ADAPTER *a = nc->Adapter;
    if (a && a->DxgkIf.DxgkCbNotifyInterrupt) {
        a->DxgkIf.DxgkCbNotifyInterrupt(a->DxgkIf.DeviceHandle, &nc->Data);
    }
    if (a && a->DxgkIf.DxgkCbQueueDpc) {
        return a->DxgkIf.DxgkCbQueueDpc(a->DxgkIf.DeviceHandle);
    }
    return 1U;
}

static void o1w_notify_interrupt(O1W_ADAPTER *a, const DXGKARGCB_NOTIFY_INTERRUPT_DATA *ni) {
    if (!a || !ni) return;
    O1W_NOTIFY_CTX nc;
    nc.Adapter = a;
    o1d_memcpy(&nc.Data, ni, sizeof(*ni));
    if (a->DxgkIf.DxgkCbSynchronizeExecution) {
        BOOLEAN ret = 0U;
        (void)a->DxgkIf.DxgkCbSynchronizeExecution(a->DxgkIf.DeviceHandle, o1w_sync_notify_cb, &nc, 0U, &ret);
    } else if (a->DxgkIf.DxgkCbNotifyInterrupt && a->DxgkIf.DxgkCbNotifyDpc) {
        a->DxgkIf.DxgkCbNotifyInterrupt(a->DxgkIf.DeviceHandle, &nc.Data);
        a->DxgkIf.DxgkCbNotifyDpc(a->DxgkIf.DeviceHandle);
    }
}

static inline void o1d_dpu_kick_flush(O1W_ADAPTER *a) {
    if (!a || !a->DpuMmio) return;
    __asm__ volatile("dsb oshst" ::: "memory");
    volatile uint32_t *scene = (volatile uint32_t *)(a->DpuMmio + O1_DPU_SCENE_OFF);
    scene[1] |= 1U;
    scene[2] |= 1U;
    __asm__ volatile("dsb oshst" ::: "memory");
}

static void o1d_discover_dpu_fb(O1W_ADAPTER *a) {
    a->DispInfo.Width       = O1_DEFAULT_WIDTH;
    a->DispInfo.Height      = O1_DEFAULT_HEIGHT;
    a->DispInfo.Pitch       = O1_DEFAULT_PITCH;
    a->DispInfo.ColorFormat = D3DDDIFMT_A8R8G8B8;
    a->DispInfo.PhysicAddress.QuadPart = (LONGLONG)O1_DEFAULT_FB_PHYS;
    a->DispInfo.TargetId    = 0U;
    a->DispInfo.AcpiId      = 0U;
    if (!a->DpuMmio) return;
    uint32_t sceneRchEn = *(volatile uint32_t *)(a->DpuMmio + O1_DPU_SCENE_OFF);
    uint32_t mixerWh    = *(volatile uint32_t *)(a->DpuMmio + O1_DPU_MIXER_WH_OFF);
    uint32_t mw = mixerWh & 0xFFFFU, mh = (mixerWh >> 16) & 0xFFFFU;
    if (mw >= 640U && mw <= 4096U && mh >= 480U && mh <= 4096U) {
        a->DispInfo.Width  = mw;
        a->DispInfo.Height = mh;
        a->DispInfo.Pitch  = mw * 4U;
    }
    for (int i = 0; i < 10; ++i) {
        if ((sceneRchEn & (1U << i)) == 0U) continue;
        volatile uint8_t *rch = a->DpuMmio + g_o1_rch_offsets[i];
        uint32_t mode   = *(volatile uint32_t *)(rch + 0x00U);
        uint32_t lo     = *(volatile uint32_t *)(rch + 0x34U);
        uint32_t hi     = (*(volatile uint32_t *)(rch + 0x38U)) & 0xFFFU;
        uint64_t addr   = ((uint64_t)hi << 32) | (uint64_t)lo;
        uint32_t stride = (*(volatile uint32_t *)(rch + 0x4CU)) & 0xFFFFU;
        if ((mode & 1U) == 0U && addr >= 0x20000000ULL && addr < 0x40000000ULL &&
            stride >= a->DispInfo.Width * 4U && (stride % 4U) == 0U) {
            a->DispInfo.PhysicAddress.QuadPart = (LONGLONG)addr;
            a->DispInfo.Pitch = stride;
            break;
        }
    }
}

static int o1d_dsi_wait_idle(volatile uint8_t *dsi) {
    if (!dsi) return -1;
    for (unsigned i = 0; i < 1000u; ++i) {
        uint32_t st = *(volatile uint32_t *)(dsi + O1_DSI_REG_CORE_STATUS);
        if (st == 0xFFFFFFFFU) return -2;
        if ((st & O1_DSI_CRI_BUSY_MASK) == 0U) return 0;
        KeStallExecutionProcessor(10U);
    }
    return -3;
}

static int o1d_dsi_send_long(volatile uint8_t *dsi, uint32_t hdr, uint32_t pld) {
    if (o1d_dsi_wait_idle(dsi) != 0) return -1;
    *(volatile uint32_t *)(dsi + O1_DSI_REG_CRI_TX_PLD) = pld;
    __asm__ volatile("dsb oshst" ::: "memory");
    *(volatile uint32_t *)(dsi + O1_DSI_REG_CRI_TX_HDR) = hdr;
    __asm__ volatile("dsb oshst" ::: "memory");
    return o1d_dsi_wait_idle(dsi);
}

static int o1d_dsi_send_short(volatile uint8_t *dsi, uint32_t hdr) {
    if (o1d_dsi_wait_idle(dsi) != 0) return -1;
    *(volatile uint32_t *)(dsi + O1_DSI_REG_CRI_TX_HDR) = hdr;
    __asm__ volatile("dsb oshst" ::: "memory");
    return o1d_dsi_wait_idle(dsi);
}

static void o1d_apply_dbv_hw(O1W_ADAPTER *a, uint16_t dbv, const char *tag, uint32_t val) {
    uint32_t hdr = 0, pld = 0;
    o1d_build_dcs_backlight_pkt(dbv, &hdr, &pld);
    int r0 = o1d_dsi_send_long(a->Dsi0Mmio, hdr, pld);
    if (r0 == 0) r0 = o1d_dsi_send_short(a->Dsi0Mmio, O1_DCS_COMMIT_6C_HS);
    int r1 = o1d_dsi_send_long(a->Dsi1Mmio, hdr, pld);
    if (r1 == 0) r1 = o1d_dsi_send_short(a->Dsi1Mmio, O1_DCS_COMMIT_6C_HS);
    a->BrightSetCount++;
    if (a->BrightSetCount <= 28u) {
        o1d_log_str(a, tag); o1d_log_dec(a, val);
        o1d_log_str(a, " dbv=0x"); o1d_log_hex(a, dbv, 4);
        o1d_log_str(a, " rc=("); o1d_log_dec(a, r0); o1d_log_str(a, ","); o1d_log_dec(a, r1); o1d_log_str(a, ")\r\n");
        o1d_log_flush(a);
    }
}

static void o1d_apply_brightness_hw(O1W_ADAPTER *a, uint8_t pct) {
    if (!a) return;
    a->BrightnessPct = (pct > 100u) ? 100u : pct;
    a->BrightnessMillinits = O1_NITS_MIN_MILLI +
        (ULONG)(((uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI) * (uint64_t)a->BrightnessPct) / 100ULL);
    o1d_apply_dbv_hw(a, o1d_brightness_pct_to_dbv(a->BrightnessPct), "BRIGHT pct=", a->BrightnessPct);
}

static void o1d_apply_brightness_millinits_hw(O1W_ADAPTER *a, uint32_t millinits) {
    if (!a) return;
    if (millinits < O1_NITS_MIN_MILLI) millinits = O1_NITS_MIN_MILLI;
    if (millinits > O1_NITS_MAX_MILLI) millinits = O1_NITS_MAX_MILLI;
    a->BrightnessMillinits = millinits;
    a->BrightnessPct = (UCHAR)(((uint64_t)(millinits - O1_NITS_MIN_MILLI) * 100ULL) /
                               (uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI));
    o1d_apply_dbv_hw(a, o1d_millinits_to_dbv(millinits), "BRIGHT3 mNits=", millinits);
}

static int o1d_dsi_apply_refresh_one(volatile uint8_t *dsi, const O1_DISP_MODE *m) {
    uint32_t hdr = 0, pld = 0;
    if (m->need_5a00) {
        o1d_build_dcs_long2_lp(0x5Au, 0x00u, &hdr, &pld);
        if (o1d_dsi_send_long(dsi, hdr, pld) != 0) return -1;
    }
    o1d_build_dcs_long2_lp(0x2Fu, m->dcs_2f_code, &hdr, &pld);
    if (o1d_dsi_send_long(dsi, hdr, pld) != 0) return -1;
    return o1d_dsi_send_short(dsi, O1_DCS_COMMIT_6C_LP);
}

static void o1d_apply_refresh_hw(O1W_ADAPTER *a, uint8_t mode_idx) {
    if (!a || mode_idx >= O1_NUM_MODES || mode_idx == a->CurrentModeIdx) return;
    const O1_DISP_MODE *m = &g_o1_modes[mode_idx];
    int r0 = o1d_dsi_apply_refresh_one(a->Dsi0Mmio, m);
    int r1 = o1d_dsi_apply_refresh_one(a->Dsi1Mmio, m);
    a->CurrentModeIdx = mode_idx;
    if (a->VSyncTimer) {
        (void)ExSetTimer(a->VSyncTimer, -m->period_100ns, m->period_100ns, NULL);
    } else if (a->TimerActive) {
        (void)KeSetTimerEx(a->RefreshTimer, -m->period_100ns, (LONG)m->timer_ms, a->RefreshDpc);
    }
    o1d_log_str(a, "REFRESH hz="); o1d_log_dec(a, m->refresh_hz);
    o1d_log_str(a, " rc=("); o1d_log_dec(a, r0); o1d_log_str(a, ","); o1d_log_dec(a, r1); o1d_log_str(a, ")\r\n");
    o1d_log_flush(a);
}

static void o1w_vsync_tick(O1W_ADAPTER *a) {
    if (!a || !a->Started) return;
    a->TimerTicks++;
    if (a->Visible) {
        o1d_dpu_kick_flush(a);
        /* Periodic ~30Hz keepalive blit for apps drawing directly to primary without SetVidPnSourceAddress */
        if ((a->TimerTicks & 3U) == 0U && a->ActivePrimaryAlloc) {
            (void)KeSetEvent(a->FlipWakeEvent, 0, 0);
        }
    }
    if (a->VSyncEnabled) {
        DXGKARGCB_NOTIFY_INTERRUPT_DATA ni;
        o1d_memzero(&ni, sizeof(ni));
        ni.InterruptType                = O1W_INTR_CRTC_VSYNC;
        ni.CrtcVsync.VidPnTargetId      = 0U;
        ni.CrtcVsync.PhysicalAddress    = a->ActivePrimaryAddress;
        ni.CrtcVsync.PhysicalAdapterMask = 1U;
        o1w_notify_interrupt(a, &ni);
        a->VSyncTicks++;
    }
}

static void o1w_vsync_timer_cb(PVOID Timer, PVOID Context) { (void)Timer; o1w_vsync_tick((O1W_ADAPTER *)Context); }
static void o1w_refresh_dpc(PVOID Dpc, PVOID Ctx, PVOID s1, PVOID s2) { (void)Dpc; (void)s1; (void)s2; o1w_vsync_tick((O1W_ADAPTER *)Ctx); }

/* =========================================================================
 * Brightness Callbacks (v1 / v2 / v3 Nits)
 * ========================================================================= */

static void o1d_iface_ref(PVOID Context)   { (void)Context; }
static void o1d_iface_deref(PVOID Context) { (void)Context; }

static NTSTATUS o1d_bright_get_possible(PVOID Ctx, ULONG BufSz, UCHAR *Cnt, UCHAR *Lvls) {
    (void)Ctx;
    if (!Cnt || !Lvls) return STATUS_INVALID_PARAMETER;
    if (BufSz < 101U) return STATUS_BUFFER_TOO_SMALL;
    for (ULONG i = 0; i <= 100U; ++i) Lvls[i] = (UCHAR)i;
    *Cnt = 101U;
    return STATUS_SUCCESS;
}
static NTSTATUS o1d_bright_set(PVOID Ctx, UCHAR b) { if (!Ctx) return STATUS_INVALID_PARAMETER; o1d_apply_brightness_hw((O1W_ADAPTER *)Ctx, b); return STATUS_SUCCESS; }
static NTSTATUS o1d_bright_get(PVOID Ctx, UCHAR *b) { if (!Ctx || !b) return STATUS_INVALID_PARAMETER; *b = ((O1W_ADAPTER *)Ctx)->BrightnessPct; return STATUS_SUCCESS; }
static NTSTATUS o1d_bright_get_caps(PVOID Ctx, ULONG *c) { (void)Ctx; if (!c) return STATUS_INVALID_PARAMETER; *c = 1U; return STATUS_SUCCESS; }
static NTSTATUS o1d_bright_set_state(PVOID Ctx, ULONG s) { (void)Ctx; (void)s; return STATUS_SUCCESS; }
static NTSTATUS o1d_bright_set_opt(PVOID Ctx, ULONG o) { (void)Ctx; (void)o; return STATUS_SUCCESS; }
static NTSTATUS o1d_bright_get_red(PVOID Ctx, PVOID p) { (void)Ctx; if (p) o1d_memzero(p, 12u); return STATUS_SUCCESS; }

static NTSTATUS o1d_bright3_set(PVOID Ctx, ULONG Uid, DXGK_BRIGHTNESS_SET_IN *pIn) {
    if (!Ctx || Uid != 0U || !pIn) return STATUS_INVALID_PARAMETER;
    o1d_apply_brightness_millinits_hw((O1W_ADAPTER *)Ctx, pIn->BrightnessMillinits);
    return STATUS_SUCCESS;
}
static NTSTATUS o1d_bright3_get(PVOID Ctx, ULONG Uid, DXGK_BRIGHTNESS_GET_OUT *pOut) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Ctx;
    if (!a || Uid != 0U || !pOut) return STATUS_INVALID_PARAMETER;
    pOut->CurrentBrightnessMillinits = a->BrightnessMillinits;
    pOut->TargetBrightnessMillinits  = a->BrightnessMillinits;
    return STATUS_SUCCESS;
}
static NTSTATUS o1d_bright3_get_caps(PVOID Ctx, ULONG Uid, ULONG *pCaps) {
    (void)Ctx;
    if (Uid != 0U || !pCaps) return STATUS_INVALID_PARAMETER;
    *pCaps = 0x05U; /* SmoothBrightness | NitsBrightness */
    return STATUS_SUCCESS;
}
static NTSTATUS o1d_bright3_get_ranges(PVOID Ctx, ULONG Uid, DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT *pOut) {
    (void)Ctx;
    if (Uid != 0U || !pOut) return STATUS_INVALID_PARAMETER;
    o1d_memzero(pOut, sizeof(*pOut));
    pOut->NormalRangeCount = 1U;
    pOut->RangeCount       = 1U;
    pOut->PreferredMaximumBrightness             = O1_NITS_MAX_MILLI;
    pOut->SupportedRanges[0].MinimumLevelMillinit = O1_NITS_MIN_MILLI;
    pOut->SupportedRanges[0].MaximumLevelMillinit = O1_NITS_MAX_MILLI;
    pOut->SupportedRanges[0].StepSizeMillinit     = O1_NITS_STEP_MILLI;
    return STATUS_SUCCESS;
}
static NTSTATUS o1d_bright3_set_opt(PVOID Ctx, ULONG Uid, ULONG Opt) { (void)Ctx; (void)Uid; (void)Opt; return STATUS_SUCCESS; }

/* =========================================================================
 * Core Lifecycle, Display, VidPN & WDDM 2.5 HDR10 DDIs
 * ========================================================================= */

static NTSTATUS o1w_AddDevice(PVOID PhysicalDeviceObject, PVOID *MiniportDeviceContext) {
    if (!PhysicalDeviceObject || !MiniportDeviceContext) return STATUS_INVALID_PARAMETER;
    *MiniportDeviceContext = NULL;
    O1W_ADAPTER *a = (O1W_ADAPTER *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1W_ADAPTER), O1W_POOL_TAG);
    if (!a) return STATUS_NO_MEMORY;
    o1d_memzero(a, sizeof(*a));
    a->PhysicalDeviceObject = PhysicalDeviceObject;
    a->BrightnessPct        = 75U;
    a->BrightnessMillinits  = O1_NITS_DEFAULT_MILLI;
    a->ActivePixelFormat    = D3DDDIFMT_A8R8G8B8;
    a->CurrentModeIdx       = 0U;
    KeInitializeSpinLock(&a->DispLock);
    KeInitializeSpinLock(&a->SchedLock);
    KeInitializeSpinLock(&a->LogLock);
    o1d_build_edid_256(a->Edid);
    o1d_log_str(a, "=== o1disp v2.5.0.3 AddDevice (Full WDDM 2.5 Display+Render + HDR10 + 120Hz) ===\r\n");
    o1d_log_flush(a);
    *MiniportDeviceContext = a;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_StartDevice(
    PVOID Context, DXGK_START_INFO *DxgkStartInfo, DXGKRNL_INTERFACE *DxgkInterface,
    ULONG *NumberOfVideoPresentSources, ULONG *NumberOfChildren)
{
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !DxgkStartInfo || !DxgkInterface || !NumberOfVideoPresentSources || !NumberOfChildren) {
        return STATUS_INVALID_PARAMETER;
    }
    o1d_memcpy(&a->StartInfo, DxgkStartInfo, sizeof(DXGK_START_INFO));
    o1d_memcpy(&a->DxgkIf, DxgkInterface, sizeof(DXGKRNL_INTERFACE));

    /* Query physical RAM size (exact BasicRender SystemBasicInformation method) */
    uint8_t sysBasic[64];
    o1d_memzero(sysBasic, sizeof(sysBasic));
    if (NT_SUCCESS(ZwQuerySystemInformation(0U, sysBasic, sizeof(sysBasic), NULL))) {
        uint32_t pgSz = *(uint32_t *)(sysBasic + 0x08U);
        uint32_t nPgs = *(uint32_t *)(sysBasic + 0x0CU);
        a->TotalRamBytes = (uint64_t)pgSz * (uint64_t)nPgs;
    }
    if (a->TotalRamBytes < 0x40000000ULL) a->TotalRamBytes = 0x400000000ULL; /* 16 GiB fallback */

    /* Node count = clamp(ActiveCpus + 1, 3, 62) */
    ULONG cpus = KeQueryActiveProcessorCountEx(0xFFFFU);
    ULONG nodes = cpus + 1U;
    if (nodes < 3U) nodes = 3U;
    if (nodes > O1W_MAX_NODES) nodes = O1W_MAX_NODES;
    a->NodeCount = nodes;

    KeInitializeEvent(a->SchedWakeEvent, 1 /* SynchronizationEvent */, 0);
    KeInitializeEvent(a->PreemptEvent,   1 /* SynchronizationEvent */, 0);
    KeInitializeEvent(a->ResetDoneEvent, 0 /* NotificationEvent */,    0);
    KeInitializeEvent(a->FlipWakeEvent,  1 /* SynchronizationEvent */, 0);
    for (ULONG i = 0U; i < a->NodeCount; ++i) {
        o1w_list_init(&a->Nodes[i].Queue);
        a->Nodes[i].NodeOrdinal = i;
        KeInitializeEvent(a->Nodes[i].IdleEvent, 1 /* SynchronizationEvent */, 0);
        a->Nodes[i].WaitObj = a->Nodes[i].IdleEvent;
    }

    /* Map DPU + Dual-DSI2 + Framebuffer */
    a->DpuMmio  = (volatile uint8_t *)MmMapIoSpace(O1_DPU_PHYS_BASE,  O1_DPU_MMIO_SIZE, 0);
    a->Dsi0Mmio = (volatile uint8_t *)MmMapIoSpace(O1_DSI0_PHYS_BASE, O1_DSI_MMIO_SIZE, 0);
    a->Dsi1Mmio = (volatile uint8_t *)MmMapIoSpace(O1_DSI1_PHYS_BASE, O1_DSI_MMIO_SIZE, 0);
    if (a->Dsi0Mmio) a->Dsi0StatusInit = *(volatile uint32_t *)(a->Dsi0Mmio + O1_DSI_REG_CORE_STATUS);
    if (a->Dsi1Mmio) a->Dsi1StatusInit = *(volatile uint32_t *)(a->Dsi1Mmio + O1_DSI_REG_CORE_STATUS);
    o1d_discover_dpu_fb(a);

    a->AcqPostStatus = (ULONG)STATUS_NOT_SUPPORTED;
    if (a->DxgkIf.DxgkCbAcquirePostDisplayOwnership) {
        DXGK_DISPLAY_INFORMATION postInfo;
        o1d_memzero(&postInfo, sizeof(postInfo));
        NTSTATUS ast = a->DxgkIf.DxgkCbAcquirePostDisplayOwnership(a->DxgkIf.DeviceHandle, &postInfo);
        a->AcqPostStatus = (ULONG)ast;
        if (NT_SUCCESS(ast) && postInfo.Width >= 640U && postInfo.Height >= 480U && postInfo.PhysicAddress.QuadPart != 0) {
            o1d_memcpy(&a->DispInfo, &postInfo, sizeof(postInfo));
            if (a->DispInfo.ColorFormat == 0U) a->DispInfo.ColorFormat = D3DDDIFMT_A8R8G8B8;
            if (a->DispInfo.TargetId == D3DDDI_ID_UNINITIALIZED) a->DispInfo.TargetId = 0U;
        }
    }

    a->FbSize = (SIZE_T)a->DispInfo.Pitch * (SIZE_T)a->DispInfo.Height;
    if (a->FbSize == 0) a->FbSize = (SIZE_T)O1_DEFAULT_PITCH * (SIZE_T)O1_DEFAULT_HEIGHT;
    a->FbVa = (uint8_t *)MmMapIoSpace((ULONGLONG)a->DispInfo.PhysicAddress.QuadPart, a->FbSize, 2);
    if (!a->FbVa) a->FbVa = (uint8_t *)MmMapIoSpace((ULONGLONG)a->DispInfo.PhysicAddress.QuadPart, a->FbSize, 0);

    /* Launch Render Scheduler Thread & Display Flip Worker Thread */
    OBJECT_ATTRIBUTES toa;
    o1d_memzero(&toa, sizeof(toa));
    toa.Length     = sizeof(toa);
    toa.Attributes = 0x00000200U; /* OBJ_KERNEL_HANDLE */
    NTSTATUS tst = PsCreateSystemThread(&a->RenderThreadHandle, 0x001FFFFFU, &toa, NULL, NULL, o1w_render_worker_thread, a);
    if (!NT_SUCCESS(tst)) return tst;
    tst = PsCreateSystemThread(&a->FlipThreadHandle, 0x001FFFFFU, &toa, NULL, NULL, o1w_display_flip_thread, a);
    if (!NT_SUCCESS(tst)) {
        a->StopThreads = 1U;
        (void)KeSetEvent(a->SchedWakeEvent, 0, 0);
        (void)ZwWaitForSingleObject(a->RenderThreadHandle, 0, NULL);
        (void)ZwClose(a->RenderThreadHandle);
        a->RenderThreadHandle = NULL;
        return tst;
    }

    *NumberOfVideoPresentSources = 1U;
    *NumberOfChildren            = 1U;
    a->Started = 1U;
    a->Visible = 1U;
    a->VSyncEnabled = 0U;
    (void)KeQueryPerformanceCounter(&a->QpcFreq);

    a->VSyncTimer = ExAllocateTimer((PVOID)o1w_vsync_timer_cb, a, EX_TIMER_HIGH_RESOLUTION);
    if (a->VSyncTimer) {
        (void)ExSetTimer(a->VSyncTimer, -g_o1_modes[0].period_100ns, g_o1_modes[0].period_100ns, NULL);
    } else {
        KeInitializeDpc(a->RefreshDpc, (PVOID)o1w_refresh_dpc, a);
        KeInitializeTimer(a->RefreshTimer);
        (void)KeSetTimerEx(a->RefreshTimer, -g_o1_modes[0].period_100ns, (LONG)g_o1_modes[0].timer_ms, a->RefreshDpc);
        a->TimerActive = 1U;
    }

    o1d_log_str(a, "StartDevice OK nodes="); o1d_log_dec(a, a->NodeCount);
    o1d_log_str(a, " ramMB="); o1d_log_dec(a, (int64_t)(a->TotalRamBytes >> 20));
    o1d_log_str(a, " acq=0x"); o1d_log_hex(a, a->AcqPostStatus, 8);
    o1d_log_str(a, " fb=0x"); o1d_log_hex(a, (uint64_t)a->DispInfo.PhysicAddress.QuadPart, 10);
    o1d_log_str(a, " "); o1d_log_dec(a, a->DispInfo.Width); o1d_log_str(a, "x"); o1d_log_dec(a, a->DispInfo.Height);
    o1d_log_str(a, "\r\n");
    o1d_log_flush(a);
    return STATUS_SUCCESS;
}

static void o1w_cleanup_hw(O1W_ADAPTER *a) {
    if (!a) return;
    a->VSyncEnabled = 0U;
    a->Started = 0U;
    if (a->VSyncTimer) { (void)ExDeleteTimer(a->VSyncTimer, 1U, 1U, NULL); a->VSyncTimer = NULL; }
    if (a->TimerActive) { (void)KeCancelTimer(a->RefreshTimer); a->TimerActive = 0U; }
    a->StopThreads = 1U;
    (void)KeSetEvent(a->SchedWakeEvent, 0, 0);
    (void)KeSetEvent(a->FlipWakeEvent,  0, 0);
    if (a->RenderThreadHandle) { (void)ZwWaitForSingleObject(a->RenderThreadHandle, 0, NULL); (void)ZwClose(a->RenderThreadHandle); a->RenderThreadHandle = NULL; }
    if (a->FlipThreadHandle)   { (void)ZwWaitForSingleObject(a->FlipThreadHandle,   0, NULL); (void)ZwClose(a->FlipThreadHandle);   a->FlipThreadHandle   = NULL; }
    if (a->FbVa)     { MmUnmapIoSpace(a->FbVa, a->FbSize); a->FbVa = NULL; }
    if (a->Dsi1Mmio) { MmUnmapIoSpace((PVOID)a->Dsi1Mmio, O1_DSI_MMIO_SIZE); a->Dsi1Mmio = NULL; }
    if (a->Dsi0Mmio) { MmUnmapIoSpace((PVOID)a->Dsi0Mmio, O1_DSI_MMIO_SIZE); a->Dsi0Mmio = NULL; }
    if (a->DpuMmio)  { MmUnmapIoSpace((PVOID)a->DpuMmio,  O1_DPU_MMIO_SIZE); a->DpuMmio  = NULL; }
}

static NTSTATUS o1w_StopDevice(PVOID Context) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (a) {
        o1d_log_str(a, "StopDevice flips="); o1d_log_dec(a, a->FlipCount);
        o1d_log_str(a, " blits="); o1d_log_dec(a, a->BlitCount);
        o1d_log_str(a, " subV="); o1d_log_dec(a, a->SubmitVirtCount);
        o1d_log_str(a, " esc="); o1d_log_dec(a, a->EscapeCount);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
        o1w_cleanup_hw(a);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_RemoveDevice(PVOID Context) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (a) { o1w_cleanup_hw(a); ExFreePoolWithTag(a, O1W_POOL_TAG); }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_DispatchIoRequest(PVOID Ctx, ULONG SrcId, PVOID Vrp) { (void)Ctx; (void)SrcId; (void)Vrp; return STATUS_NOT_SUPPORTED; }
static BOOLEAN  o1w_InterruptRoutine(PVOID Ctx, ULONG MsgNum) { (void)Ctx; (void)MsgNum; return 0U; }
static void     o1w_DpcRoutine(PVOID Ctx) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Ctx;
    if (a && a->DxgkIf.DxgkCbNotifyDpc) a->DxgkIf.DxgkCbNotifyDpc(a->DxgkIf.DeviceHandle);
}
static NTSTATUS o1w_SetPowerState(PVOID Ctx, ULONG Uid, ULONG State, ULONG Act) { (void)Ctx; (void)Uid; (void)State; (void)Act; return STATUS_SUCCESS; }
static void     o1w_ResetDevice(PVOID Ctx) { (void)Ctx; }
static void     o1w_Unload(void) {}
static NTSTATUS o1w_StubSuccess1(PVOID a) { (void)a; return STATUS_SUCCESS; }
static NTSTATUS o1w_StubSuccess2(PVOID a, PVOID b) { (void)a; (void)b; return STATUS_SUCCESS; }
static NTSTATUS o1w_StubNotSupp2(PVOID a, const PVOID b) { (void)a; (void)b; return STATUS_NOT_SUPPORTED; }

/* Build 26200 validator required DDIs: do not dereference unknown args; safe no-op implementations */
static NTSTATUS o1w_FormatHistoryBuffer(HANDLE hContext, PVOID pArg) {
    (void)hContext;
    if (!pArg) return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}
static NTSTATUS o1w_SetVirtualMachineData(PVOID hAdapter, PVOID pArg) {
    (void)hAdapter; (void)pArg;
    return STATUS_SUCCESS;
}
static NTSTATUS o1w_BeginExclusiveAccess(PVOID hAdapter, PVOID pArg) {
    (void)hAdapter; (void)pArg;
    return STATUS_SUCCESS;
}
static NTSTATUS o1w_EndExclusiveAccess(PVOID hAdapter, PVOID pArg) {
    (void)hAdapter; (void)pArg;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_QueryChildRelations(PVOID Context, DXGK_CHILD_DESCRIPTOR *Rel, ULONG Sz) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !Rel || Sz < 2U * sizeof(DXGK_CHILD_DESCRIPTOR)) return STATUS_INVALID_PARAMETER;
    o1d_memzero(Rel, Sz);
    Rel[0].ChildDeviceType                       = TypeIntegratedDisplay;
    Rel[0].IntegratedDisplay.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    Rel[0].IntegratedDisplay.DescriptorLength    = 256U;
    Rel[0].HpdAwareness                          = HpdAwarenessAlwaysConnected;
    Rel[0].AcpiUid                               = a->DispInfo.AcpiId;
    Rel[0].ChildUid                              = 0U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_QueryChildStatus(PVOID Context, DXGK_CHILD_STATUS *St, BOOLEAN NonDest) {
    (void)NonDest;
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !St || St->ChildUid != 0U) return STATUS_INVALID_PARAMETER;
    if (St->Type == StatusConnection) { St->HotPlug.Connected = a->Started ? 1U : 0U; return STATUS_SUCCESS; }
    if (St->Type == StatusRotation)   { St->Rotation.Angle    = 0U; return STATUS_SUCCESS; }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1w_QueryDeviceDescriptor(PVOID Context, ULONG Uid, DXGK_DEVICE_DESCRIPTOR *Desc) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || Uid != 0U || !Desc || !Desc->DescriptorBuffer) return STATUS_INVALID_PARAMETER;
    if (Desc->DescriptorOffset >= 256U) return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    ULONG avail = 256U - Desc->DescriptorOffset;
    ULONG n = (Desc->DescriptorLength < avail) ? Desc->DescriptorLength : avail;
    o1d_memcpy(Desc->DescriptorBuffer, a->Edid + Desc->DescriptorOffset, n);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_QueryInterface(PVOID Context, DXGK_QUERY_INTERFACE *Qi) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !Qi || !Qi->InterfaceType || !Qi->Interface) return STATUS_INVALID_PARAMETER;
    if (o1d_guid_eq(Qi->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS_V3) &&
        Qi->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE_3) && Qi->Version >= 3U) {
        DXGK_BRIGHTNESS_INTERFACE_3 *bi = (DXGK_BRIGHTNESS_INTERFACE_3 *)Qi->Interface;
        o1d_memzero(bi, sizeof(*bi));
        bi->Header.Size = sizeof(*bi); bi->Header.Version = 3U; bi->Header.Context = a;
        bi->Header.InterfaceReference = o1d_iface_ref; bi->Header.InterfaceDereference = o1d_iface_deref;
        bi->SetBrightness3 = o1d_bright3_set; bi->GetBrightness3 = o1d_bright3_get;
        bi->GetCaps3 = o1d_bright3_get_caps; bi->GetNitRanges3 = o1d_bright3_get_ranges;
        bi->SetBacklightOptimization3 = o1d_bright3_set_opt;
        return STATUS_SUCCESS;
    }
    if (o1d_guid_eq(Qi->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS_V2) &&
        Qi->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE_2) && Qi->Version >= 2U) {
        DXGK_BRIGHTNESS_INTERFACE_2 *bi = (DXGK_BRIGHTNESS_INTERFACE_2 *)Qi->Interface;
        o1d_memzero(bi, sizeof(*bi));
        bi->Header.Size = sizeof(*bi); bi->Header.Version = 2U; bi->Header.Context = a;
        bi->Header.InterfaceReference = o1d_iface_ref; bi->Header.InterfaceDereference = o1d_iface_deref;
        bi->GetPossibleBrightness = o1d_bright_get_possible; bi->SetBrightness = o1d_bright_set;
        bi->GetBrightness = o1d_bright_get; bi->GetBrightnessCaps = o1d_bright_get_caps;
        bi->SetBrightnessState = o1d_bright_set_state; bi->SetBacklightOptimization = o1d_bright_set_opt;
        bi->GetBacklightReduction = o1d_bright_get_red;
        return STATUS_SUCCESS;
    }
    if (o1d_guid_eq(Qi->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS_V1) &&
        Qi->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE) && Qi->Version >= 1U) {
        DXGK_BRIGHTNESS_INTERFACE *bi = (DXGK_BRIGHTNESS_INTERFACE *)Qi->Interface;
        o1d_memzero(bi, sizeof(*bi));
        bi->Header.Size = sizeof(*bi); bi->Header.Version = 1U; bi->Header.Context = a;
        bi->Header.InterfaceReference = o1d_iface_ref; bi->Header.InterfaceDereference = o1d_iface_deref;
        bi->GetPossibleBrightness = o1d_bright_get_possible; bi->SetBrightness = o1d_bright_set; bi->GetBrightness = o1d_bright_get;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1w_QueryAdapterInfo(PVOID Context, const DXGKARG_QUERYADAPTERINFO *pQai) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pQai || !pQai->pOutputData) return STATUS_INVALID_PARAMETER;
    int is_perf_qai = (pQai->Type >= O1W_QAI_NODEPERFDATA && pQai->Type <= O1W_QAI_GPUVERSION);
    if (a->QaiCount < 64U || (is_perf_qai && a->PerfQaiCount < 32U)) {
        if (a->QaiCount < 64U) a->QaiCount++;
        if (is_perf_qai) a->PerfQaiCount++;
        o1d_log_str(a, "QAI t="); o1d_log_dec(a, pQai->Type);
        o1d_log_str(a, " in="); o1d_log_dec(a, pQai->InputDataSize);
        o1d_log_str(a, " sz="); o1d_log_dec(a, pQai->OutputDataSize); o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    switch (pQai->Type) {
    case O1W_QAI_UMDRIVERPRIVATE:
        return o1w_fill_qai_umdriverprivate((uint8_t *)pQai->pOutputData, pQai->OutputDataSize) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    case O1W_QAI_DRIVERCAPS:
        return o1w_fill_qai_drivercaps((uint8_t *)pQai->pOutputData, pQai->OutputDataSize, a->NodeCount) ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    case O1W_QAI_QUERYSEGMENT3:
    case O1W_QAI_QUERYSEGMENT4:
        return o1w_fill_qai_segment(pQai->Type, (uint8_t *)pQai->pOutputData, pQai->OutputDataSize, a->TotalRamBytes) ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    case O1W_QAI_PREFERRED_NODE: {
        if (pQai->OutputDataSize < 12U) return STATUS_INVALID_PARAMETER;
        ULONG *u = (ULONG *)pQai->pOutputData;
        u[0] = 0U;
        u[1] = (a->NodeCount > 1U) ? (1U + (a->NextPrefNode++ % (a->NodeCount - 1U))) : 0U;
        u[2] = 1U;
        return STATUS_SUCCESS;
    }
    case O1W_QAI_HISTORYBUFFERPRECISION: {
        ULONG cnt = pQai->OutputDataSize >> 2;
        ULONG *u = (ULONG *)pQai->pOutputData;
        for (ULONG i = 0U; i < cnt; ++i) u[i] = 64U;
        return STATUS_SUCCESS;
    }
    case O1W_QAI_DISPLAY_DRIVERCAPS_EXTENSION:
        if (pQai->OutputDataSize < 4U) return STATUS_BUFFER_TOO_SMALL;
        *(ULONG *)pQai->pOutputData = 0x0AU; /* VirtualModeSupport | HdrARGB10ScanoutSupport */
        return STATUS_SUCCESS;
    case O1W_QAI_QUERYCOLORIMETRYOVERRIDES:
        if (pQai->OutputDataSize < sizeof(DXGK_COLORIMETRY)) return STATUS_BUFFER_TOO_SMALL;
        o1d_fill_colorimetry((DXGK_COLORIMETRY *)pQai->pOutputData);
        return STATUS_SUCCESS;
    case O1W_QAI_INTEGRATED_DISPLAY_DESCRIPTOR2: {
        if (pQai->OutputDataSize < sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2)) return STATUS_BUFFER_TOO_SMALL;
        uint32_t w = (a->DispInfo.Width >= 640U) ? a->DispInfo.Width : O1_DEFAULT_WIDTH;
        uint32_t h = (a->DispInfo.Height >= 480U) ? a->DispInfo.Height : O1_DEFAULT_HEIGHT;
        o1d_fill_integrated_display_out2((DXGK_QUERYINTEGRATEDDISPLAYOUT2 *)pQai->pOutputData, w, h);
        o1d_log_str(a, "QAI23 OK link=0x003e hdr10=1\r\n"); o1d_log_flush(a);
        return STATUS_SUCCESS;
    }
    case O1W_QAI_NODEPERFDATA: {
        uint32_t nodeOrdinal = 0U;
        if (pQai->pInputData && pQai->InputDataSize >= 4U) {
            nodeOrdinal = *(const ULONG *)pQai->pInputData;
        }
        return o1w_fill_qai_node_perfdata((uint8_t *)pQai->pOutputData, pQai->OutputDataSize, nodeOrdinal)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    }
    case O1W_QAI_ADAPTERPERFDATA:
        return o1w_fill_qai_adapter_perfdata((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    case O1W_QAI_ADAPTERPERFDATA_CAPS:
        return o1w_fill_qai_adapter_perfdata_caps((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    case O1W_QAI_GPUVERSION:
        return o1w_fill_qai_gpuversion((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
    default:
        return STATUS_NOT_SUPPORTED;
    }
}

static NTSTATUS o1w_UpdateMonitorLinkInfo(PVOID Context, DXGKARG_UPDATEMONITORLINKINFO *pInfo) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pInfo || pInfo->TargetId != 0U) return STATUS_INVALID_PARAMETER;
    pInfo->Capabilities = DXGK_MONITORLINKINFO_CAP_WIDECOLORSPACE |
                          DXGK_MONITORLINKINFO_CAP_HIGHCOLORSPACE |
                          DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORSPACE |
                          DXGK_MONITORLINKINFO_CAP_DYNAMICBPC |
                          DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORFMT;
    pInfo->DitheringSupport = 0U;
    o1d_log_str(a, "UpdateMonitorLinkInfo OK caps=0x003e\r\n"); o1d_log_flush(a);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_SetVidPnSourceAddress(PVOID Context, const DXGKARG_SETVIDPNSOURCEADDRESS *pArg) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pArg || pArg->VidPnSourceId != 0U) return STATUS_INVALID_PARAMETER;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->DispLock);
    a->ActivePrimaryAlloc   = (O1W_ALLOC *)pArg->hAllocation;
    a->ActivePrimaryAddress = pArg->PrimaryAddress;
    a->PendingFlip          = 1U;
    a->FlipCount++;
    KeReleaseSpinLock(&a->DispLock, irql);
    (void)KeSetEvent(a->FlipWakeEvent, 0, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_SetVidPnSourceVisibility(PVOID Context, const DXGKARG_SETVIDPNSOURCEVISIBILITY *pArg) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pArg || (pArg->VidPnSourceId != 0U && pArg->VidPnSourceId != D3DDDI_ID_ALL)) return STATUS_INVALID_PARAMETER;
    a->Visible = pArg->Visible ? 1U : 0U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_IsSupportedVidPn(PVOID Context, DXGKARG_ISSUPPORTEDVIDPN *pArg) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    pArg->IsVidPnSupported = 0U;
    if (!pArg->hDesiredVidPn || !a->DxgkIf.DxgkCbQueryVidPnInterface) { pArg->IsVidPnSupported = 1U; return STATUS_SUCCESS; }
    const DXGK_VIDPN_INTERFACE *vIf = NULL;
    NTSTATUS st = a->DxgkIf.DxgkCbQueryVidPnInterface(pArg->hDesiredVidPn, 1U, &vIf);
    if (!NT_SUCCESS(st) || !vIf) return st;
    HANDLE hTop = NULL; const DXGK_VIDPNTOPOLOGY_INTERFACE *tIf = NULL;
    st = vIf->pfnGetTopology(pArg->hDesiredVidPn, &hTop, &tIf);
    if (!NT_SUCCESS(st) || !hTop || !tIf) return st;
    SIZE_T n = 0;
    st = tIf->pfnGetNumPathsFromSource(hTop, 0U, &n);
    if (st == STATUS_GRAPHICS_SOURCE_NOT_IN_TOPOLOGY) { n = 0; st = STATUS_SUCCESS; }
    if (!NT_SUCCESS(st)) return st;
    if (n <= 1U) pArg->IsVidPnSupported = 1U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_RecommendFunctionalVidPn(PVOID Ctx, const PVOID pArg) {
    (void)Ctx; (void)pArg;
    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

static NTSTATUS o1w_add_src_mode(O1W_ADAPTER *a, HANDLE hSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE *pIf,
                                 ULONG fmt, ULONG stride, ULONG colorBasis, int optional)
{
    D3DKMDT_VIDPN_SOURCE_MODE *m = NULL;
    NTSTATUS st = pIf->pfnCreateNewModeInfo(hSet, &m);
    if (!NT_SUCCESS(st) || !m) return optional ? STATUS_SUCCESS : st;
    m->Type = D3DKMDT_RMT_GRAPHICS;
    m->PrimSurfSize.cx = m->VisibleRegionSize.cx = a->DispInfo.Width;
    m->PrimSurfSize.cy = m->VisibleRegionSize.cy = a->DispInfo.Height;
    m->Stride = stride;
    m->PixelFormat = fmt;
    m->ColorBasis  = colorBasis;
    m->PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
    st = pIf->pfnAddMode(hSet, m);
    if (!NT_SUCCESS(st)) {
        (void)pIf->pfnReleaseModeInfo(hSet, m);
        if (st == STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET || optional) return STATUS_SUCCESS;
        return st;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_fill_source_modes(O1W_ADAPTER *a, HANDLE hSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE *pIf) {
    NTSTATUS st = o1w_add_src_mode(a, hSet, pIf, D3DDDIFMT_A8R8G8B8, a->DispInfo.Width * 4U, D3DKMDT_CB_SRGB, 0);
    if (!NT_SUCCESS(st)) return st;
    /* Advertise Native HDR10 (10-bit A2B10G10R10) & scRGB (FP16 A16B16G16R16F) as optional modes */
    (void)o1w_add_src_mode(a, hSet, pIf, D3DDDIFMT_A2B10G10R10,   a->DispInfo.Width * 4U, D3DKMDT_CB_SRGB,  1);
    (void)o1w_add_src_mode(a, hSet, pIf, D3DDDIFMT_A16B16G16R16F, a->DispInfo.Width * 8U, D3DKMDT_CB_SCRGB, 1);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_fill_target_modes(O1W_ADAPTER *a, HANDLE hSet, const DXGK_VIDPNTARGETMODESET_INTERFACE *pIf) {
    for (uint32_t i = 0; i < O1_NUM_MODES; ++i) {
        D3DKMDT_VIDPN_TARGET_MODE *m = NULL;
        NTSTATUS st = pIf->pfnCreateNewModeInfo(hSet, &m);
        if (!NT_SUCCESS(st) || !m) return st;
        o1d_fill_signal_info(&m->VideoSignalInfo, &g_o1_modes[i], a->DispInfo.Width, a->DispInfo.Height);
        ULONG pref = g_o1_modes[i].preferred ? D3DKMDT_MP_PREFERRED : D3DKMDT_MP_NOTPREFERRED;
        m->WireFormatAndPreference = pref | D3DKMDT_WIRE_RGB_BPC8 | D3DKMDT_WIRE_RGB_BPC10;
        st = pIf->pfnAddMode(hSet, m);
        if (!NT_SUCCESS(st)) {
            (void)pIf->pfnReleaseModeInfo(hSet, m);
            if (st != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return st;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_EnumVidPnCofuncModality(PVOID Context, const DXGKARG_ENUMVIDPNCOFUNCMODALITY *pArg) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pArg || !pArg->hConstrainingVidPn || !a->DxgkIf.DxgkCbQueryVidPnInterface) return STATUS_INVALID_PARAMETER;
    const DXGK_VIDPN_INTERFACE *vIf = NULL;
    NTSTATUS st = a->DxgkIf.DxgkCbQueryVidPnInterface(pArg->hConstrainingVidPn, 1U, &vIf);
    if (!NT_SUCCESS(st) || !vIf) return st;
    HANDLE hTop = NULL; const DXGK_VIDPNTOPOLOGY_INTERFACE *tIf = NULL;
    st = vIf->pfnGetTopology(pArg->hConstrainingVidPn, &hTop, &tIf);
    if (!NT_SUCCESS(st) || !hTop || !tIf) return st;

    const D3DKMDT_VIDPN_PRESENT_PATH *pPath = NULL;
    st = tIf->pfnAcquireFirstPathInfo(hTop, &pPath);
    if (st == STATUS_GRAPHICS_DATASET_IS_EMPTY) return STATUS_SUCCESS;
    if (!NT_SUCCESS(st)) return st;

    while (pPath) {
        ULONG srcId = pPath->VidPnSourceId, tgtId = pPath->VidPnTargetId;
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE && pArg->PivotSourceId == srcId)) {
            HANDLE hS = NULL; const DXGK_VIDPNSOURCEMODESET_INTERFACE *sIf = NULL;
            if (NT_SUCCESS(vIf->pfnAcquireSourceModeSet(pArg->hConstrainingVidPn, srcId, &hS, &sIf))) {
                const D3DKMDT_VIDPN_SOURCE_MODE *pin = NULL;
                int pinned = NT_SUCCESS(sIf->pfnAcquirePinnedModeInfo(hS, &pin)) && pin;
                if (pinned) (void)sIf->pfnReleaseModeInfo(hS, pin);
                (void)vIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hS);
                if (!pinned) {
                    HANDLE hN = NULL; const DXGK_VIDPNSOURCEMODESET_INTERFACE *nIf = NULL;
                    if (NT_SUCCESS(vIf->pfnCreateNewSourceModeSet(pArg->hConstrainingVidPn, srcId, &hN, &nIf))) {
                        if (NT_SUCCESS(o1w_fill_source_modes(a, hN, nIf))) (void)vIf->pfnAssignSourceModeSet(pArg->hConstrainingVidPn, srcId, hN);
                        else (void)vIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hN);
                    }
                }
            }
        }
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET && pArg->PivotTargetId == tgtId)) {
            HANDLE hT = NULL; const DXGK_VIDPNTARGETMODESET_INTERFACE *tgIf = NULL;
            if (NT_SUCCESS(vIf->pfnAcquireTargetModeSet(pArg->hConstrainingVidPn, tgtId, &hT, &tgIf))) {
                const D3DKMDT_VIDPN_TARGET_MODE *pin = NULL;
                int pinned = NT_SUCCESS(tgIf->pfnAcquirePinnedModeInfo(hT, &pin)) && pin;
                if (pinned) (void)tgIf->pfnReleaseModeInfo(hT, pin);
                (void)vIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hT);
                if (!pinned) {
                    HANDLE hN = NULL; const DXGK_VIDPNTARGETMODESET_INTERFACE *nIf = NULL;
                    if (NT_SUCCESS(vIf->pfnCreateNewTargetModeSet(pArg->hConstrainingVidPn, tgtId, &hN, &nIf))) {
                        if (NT_SUCCESS(o1w_fill_target_modes(a, hN, nIf))) (void)vIf->pfnAssignTargetModeSet(pArg->hConstrainingVidPn, tgtId, hN);
                        else (void)vIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hN);
                    }
                }
            }
        }
        D3DKMDT_VIDPN_PRESENT_PATH modPath;
        o1d_memcpy(&modPath, pPath, sizeof(modPath));
        int upd = 0;
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_SCALING && pArg->PivotSourceId == srcId && pArg->PivotTargetId == tgtId) &&
            modPath.ContentTransformationScaling == D3DKMDT_VPPS_UNPINNED) { modPath.ScalingSupport = 0x1U; upd = 1; }
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_ROTATION && pArg->PivotSourceId == srcId && pArg->PivotTargetId == tgtId) &&
            modPath.ContentTransformationRotation == D3DKMDT_VPPR_UNPINNED) { modPath.RotationSupport = (modPath.RotationSupport & ~0x0FU) | 0x11U; upd = 1; }
        if (upd) (void)tIf->pfnUpdatePathSupportInfo(hTop, &modPath);

        const D3DKMDT_VIDPN_PRESENT_PATH *pNext = NULL;
        NTSTATUS nst = tIf->pfnAcquireNextPathInfo(hTop, pPath, &pNext);
        (void)tIf->pfnReleasePathInfo(hTop, pPath);
        if (nst == STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET || !NT_SUCCESS(nst)) break;
        pPath = pNext;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_CommitVidPn(PVOID Context, const DXGKARG_COMMITVIDPN *pArg) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    if (pArg->Flags & 0x2U) return STATUS_SUCCESS;
    uint32_t hz = g_o1_modes[a->CurrentModeIdx].refresh_hz;
    uint32_t fmt = a->ActivePixelFormat;
    if (pArg->hFunctionalVidPn && a->DxgkIf.DxgkCbQueryVidPnInterface) {
        const DXGK_VIDPN_INTERFACE *vIf = NULL;
        if (NT_SUCCESS(a->DxgkIf.DxgkCbQueryVidPnInterface(pArg->hFunctionalVidPn, 1U, &vIf)) && vIf) {
            HANDLE hS = NULL; const DXGK_VIDPNSOURCEMODESET_INTERFACE *sIf = NULL;
            if (NT_SUCCESS(vIf->pfnAcquireSourceModeSet(pArg->hFunctionalVidPn, 0U, &hS, &sIf)) && sIf) {
                const D3DKMDT_VIDPN_SOURCE_MODE *sm = NULL;
                if (NT_SUCCESS(sIf->pfnAcquirePinnedModeInfo(hS, &sm)) && sm) { fmt = sm->PixelFormat; (void)sIf->pfnReleaseModeInfo(hS, sm); }
                (void)vIf->pfnReleaseSourceModeSet(pArg->hFunctionalVidPn, hS);
            }
            HANDLE hT = NULL; const DXGK_VIDPNTARGETMODESET_INTERFACE *tIf = NULL;
            if (NT_SUCCESS(vIf->pfnAcquireTargetModeSet(pArg->hFunctionalVidPn, 0U, &hT, &tIf)) && tIf) {
                const D3DKMDT_VIDPN_TARGET_MODE *tm = NULL;
                if (NT_SUCCESS(tIf->pfnAcquirePinnedModeInfo(hT, &tm)) && tm) {
                    if (tm->VideoSignalInfo.VSyncFreq.Denominator && tm->VideoSignalInfo.VSyncFreq.Numerator != D3DKMDT_FREQUENCY_NOTSPECIFIED) {
                        uint32_t cand = tm->VideoSignalInfo.VSyncFreq.Numerator / tm->VideoSignalInfo.VSyncFreq.Denominator;
                        if (cand == 120U || cand == 90U || cand == 60U) hz = cand;
                    }
                    (void)tIf->pfnReleaseModeInfo(hT, tm);
                }
                (void)vIf->pfnReleaseTargetModeSet(pArg->hFunctionalVidPn, hT);
            }
        }
    }
    a->ActivePixelFormat = fmt;
    if (pArg->hPrimaryAllocation) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->DispLock);
        a->ActivePrimaryAlloc = (O1W_ALLOC *)pArg->hPrimaryAllocation;
        a->PendingFlip = 1U;
        KeReleaseSpinLock(&a->DispLock, irql);
        (void)KeSetEvent(a->FlipWakeEvent, 0, 0);
    }
    a->CommitCount++;
    o1d_log_str(a, "CommitVidPn #"); o1d_log_dec(a, a->CommitCount);
    o1d_log_str(a, " fmt="); o1d_log_dec(a, fmt);
    o1d_log_str(a, " hz="); o1d_log_dec(a, hz); o1d_log_str(a, "\r\n");
    o1d_log_flush(a);
    o1d_apply_refresh_hw(a, (uint8_t)o1d_find_mode_index(hz));
    o1d_dpu_kick_flush(a);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_RecommendMonitorModes(PVOID Context, const DXGKARG_RECOMMENDMONITORMODES *pArg) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pArg || !pArg->pMonitorSourceModeSetInterface || !pArg->hMonitorSourceModeSet) return STATUS_INVALID_PARAMETER;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *pIf = pArg->pMonitorSourceModeSetInterface;
    for (uint32_t i = 0; i < O1_NUM_MODES; ++i) {
        D3DKMDT_MONITOR_SOURCE_MODE *m = NULL;
        NTSTATUS st = pIf->pfnCreateNewModeInfo(pArg->hMonitorSourceModeSet, &m);
        if (!NT_SUCCESS(st) || !m) return st;
        o1d_fill_signal_info(&m->VideoSignalInfo, &g_o1_modes[i], a->DispInfo.Width, a->DispInfo.Height);
        m->ColorBasis = D3DKMDT_CB_SRGB;
        m->RedDynamicRange = m->GreenDynamicRange = m->BlueDynamicRange = 10U; m->FourthDynamicRange = 2U;
        m->Origin = D3DKMDT_MCO_DRIVER;
        m->Preference = g_o1_modes[i].preferred ? D3DKMDT_MP_PREFERRED : D3DKMDT_MP_NOTPREFERRED;
        st = pIf->pfnAddMode(pArg->hMonitorSourceModeSet, m);
        if (!NT_SUCCESS(st)) {
            (void)pIf->pfnReleaseModeInfo(pArg->hMonitorSourceModeSet, m);
            if (st != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return st;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_GetScanLine(PVOID Context, DXGKARG_GETSCANLINE *pArg) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    const O1_DISP_MODE *m = &g_o1_modes[(a->CurrentModeIdx < O1_NUM_MODES) ? a->CurrentModeIdx : 0u];
    LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
    uint64_t freq = (a->QpcFreq.QuadPart > 0) ? (uint64_t)a->QpcFreq.QuadPart : 38400000ULL;
    uint64_t ft   = freq / (uint64_t)m->refresh_hz;
    if (!ft) ft = 1ULL;
    uint32_t line = (uint32_t)((((uint64_t)now.QuadPart % ft) * (uint64_t)m->v_total) / ft);
    pArg->ScanLine        = line;
    pArg->InVerticalBlank = (line >= a->DispInfo.Height) ? 1U : 0U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_ControlInterrupt(PVOID Context, ULONG InterruptType, BOOLEAN Enable) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a) return STATUS_INVALID_PARAMETER;
    if (InterruptType == O1W_INTR_CRTC_VSYNC || InterruptType == 5U) {
        a->VSyncEnabled = Enable ? 1U : 0U;
    }
    if (a->CtrlIntCount < 16U) {
        a->CtrlIntCount++;
        o1d_log_str(a, "CtrlInt t="); o1d_log_dec(a, InterruptType);
        o1d_log_str(a, " en="); o1d_log_dec(a, Enable ? 1 : 0); o1d_log_str(a, "\r\n");
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_QueryVidPnHWCapability(PVOID Ctx, DXGKARG_QUERYVIDPNHWCAPABILITY *pCap) {
    (void)Ctx;
    if (!pCap) return STATUS_INVALID_PARAMETER;
    pCap->Capabilities = (pCap->Capabilities & ~0x3FU) | 0x09U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_StopAndReleasePost(PVOID Context, ULONG TargetId, DXGK_DISPLAY_INFORMATION *Info) {
    (void)TargetId;
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    if (!a || !Info) return STATUS_INVALID_PARAMETER;
    o1d_memcpy(Info, &a->DispInfo, sizeof(*Info));
    return o1w_StopDevice(Context);
}

static NTSTATUS o1w_SystemDisplayEnable(PVOID Ctx, ULONG Tgt, PVOID Src, ULONG *W, ULONG *H, ULONG *Fmt) {
    (void)Tgt; (void)Src;
    O1W_ADAPTER *a = (O1W_ADAPTER *)Ctx;
    if (!a || !W || !H || !Fmt) return STATUS_INVALID_PARAMETER;
    *W = a->DispInfo.Width; *H = a->DispInfo.Height; *Fmt = a->DispInfo.ColorFormat;
    a->Visible = 1U;
    return STATUS_SUCCESS;
}

static void o1w_SystemDisplayWrite(PVOID Ctx, PVOID Src, ULONG Sw, ULONG Sh, ULONG Ss, ULONG Px, ULONG Py) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Ctx;
    if (!a || !a->FbVa || !Src) return;
    for (ULONG y = 0; y < Sh; ++y) {
        ULONG dy = Py + y;
        if (dy >= a->DispInfo.Height || Px >= a->DispInfo.Width) break;
        ULONG cw = (Px + Sw > a->DispInfo.Width) ? (a->DispInfo.Width - Px) : Sw;
        o1d_memcpy(a->FbVa + (size_t)dy * a->DispInfo.Pitch + (size_t)Px * 4u, (const uint8_t *)Src + (size_t)y * Ss, (size_t)cw * 4u);
    }
    o1d_dpu_kick_flush(a);
}

/* =========================================================================
 * Static Const Dispatch Table (Emits Real PE .reloc Table on ARM64!) & DriverEntry
 * ========================================================================= */

static const O1W_DRIVER_INIT_DATA g_o1w_init_proto = {
    .Version                                        = DXGKDDI_INTERFACE_VERSION_WDDM2_5,
    .DxgkDdiAddDevice                               = (void *)o1w_AddDevice,
    .DxgkDdiStartDevice                             = (void *)o1w_StartDevice,
    .DxgkDdiStopDevice                              = (void *)o1w_StopDevice,
    .DxgkDdiRemoveDevice                            = (void *)o1w_RemoveDevice,
    .DxgkDdiDispatchIoRequest                       = (void *)o1w_DispatchIoRequest,
    .DxgkDdiInterruptRoutine                        = (void *)o1w_InterruptRoutine,
    .DxgkDdiDpcRoutine                              = (void *)o1w_DpcRoutine,
    .DxgkDdiQueryChildRelations                     = (void *)o1w_QueryChildRelations,
    .DxgkDdiQueryChildStatus                        = (void *)o1w_QueryChildStatus,
    .DxgkDdiQueryDeviceDescriptor                   = (void *)o1w_QueryDeviceDescriptor,
    .DxgkDdiSetPowerState                           = (void *)o1w_SetPowerState,
    .DxgkDdiResetDevice                             = (void *)o1w_ResetDevice,
    .DxgkDdiUnload                                  = (void *)o1w_Unload,
    .DxgkDdiQueryInterface                          = (void *)o1w_QueryInterface,
    .DxgkDdiQueryAdapterInfo                        = (void *)o1w_QueryAdapterInfo,
    .DxgkDdiCreateDevice                            = (void *)o1w_CreateDevice,
    .DxgkDdiCreateAllocation                        = (void *)o1w_CreateAllocation,
    .DxgkDdiDestroyAllocation                       = (void *)o1w_DestroyAllocation,
    .DxgkDdiDescribeAllocation                      = (void *)o1w_DescribeAllocation,
    .DxgkDdiGetStandardAllocationDriverData         = (void *)o1w_GetStandardAllocationDriverData,
    .DxgkDdiPatch                                   = (void *)o1w_Patch,
    .DxgkDdiSubmitCommand                           = (void *)o1w_SubmitCommand,
    .DxgkDdiPreemptCommand                          = (void *)o1w_PreemptCommand,
    .DxgkDdiBuildPagingBuffer                       = (void *)o1w_BuildPagingBuffer,
    .DxgkDdiSetPointerPosition                      = (void *)o1w_StubNotSupp2,
    .DxgkDdiSetPointerShape                         = (void *)o1w_StubNotSupp2,
    .DxgkDdiResetFromTimeout                        = (void *)o1w_ResetFromTimeout,
    .DxgkDdiRestartFromTimeout                      = (void *)o1w_StubSuccess1,
    .DxgkDdiEscape                                  = (void *)o1w_Escape,
    .DxgkDdiCollectDbgInfo                          = (void *)o1w_StubSuccess2,
    .DxgkDdiQueryCurrentFence                       = (void *)o1w_QueryCurrentFence,
    .DxgkDdiIsSupportedVidPn                        = (void *)o1w_IsSupportedVidPn,
    .DxgkDdiRecommendFunctionalVidPn                = (void *)o1w_RecommendFunctionalVidPn,
    .DxgkDdiEnumVidPnCofuncModality                 = (void *)o1w_EnumVidPnCofuncModality,
    .DxgkDdiSetVidPnSourceAddress                   = (void *)o1w_SetVidPnSourceAddress,
    .DxgkDdiSetVidPnSourceVisibility                = (void *)o1w_SetVidPnSourceVisibility,
    .DxgkDdiCommitVidPn                             = (void *)o1w_CommitVidPn,
    .DxgkDdiUpdateActiveVidPnPresentPath            = (void *)o1w_StubSuccess2,
    .DxgkDdiRecommendMonitorModes                   = (void *)o1w_RecommendMonitorModes,
    .DxgkDdiGetScanLine                             = (void *)o1w_GetScanLine,
    .DxgkDdiControlInterrupt                        = (void *)o1w_ControlInterrupt,
    .DxgkDdiDestroyDevice                           = (void *)o1w_DestroyDevice,
    .DxgkDdiOpenAllocation                          = (void *)o1w_OpenAllocation,
    .DxgkDdiCloseAllocation                         = (void *)o1w_CloseAllocation,
    .DxgkDdiRender                                  = (void *)o1w_Render,
    .DxgkDdiPresent                                 = (void *)o1w_Present,
    .DxgkDdiCreateContext                           = (void *)o1w_CreateContext,
    .DxgkDdiDestroyContext                          = (void *)o1w_DestroyContext,
    .DxgkDdiRenderKm                                = (void *)o1w_StubSuccess2,
    .DxgkDdiQueryVidPnHWCapability                  = (void *)o1w_QueryVidPnHWCapability,
    .DxgkDdiQueryDependentEngineGroup               = (void *)o1w_QueryDependentEngineGroup,
    .DxgkDdiQueryEngineStatus                       = (void *)o1w_QueryEngineStatus,
    .DxgkDdiResetEngine                             = (void *)o1w_ResetEngine,
    .DxgkDdiStopDeviceAndReleasePostDisplayOwnership = (void *)o1w_StopAndReleasePost,
    .DxgkDdiSystemDisplayEnable                     = (void *)o1w_SystemDisplayEnable,
    .DxgkDdiSystemDisplayWrite                      = (void *)o1w_SystemDisplayWrite,
    .DxgkDdiCancelCommand                           = (void *)o1w_CancelCommand,
    .DxgkDdiGetNodeMetadata                         = (void *)o1w_GetNodeMetadata,
    .DxgkDdiCalibrateGpuClock                       = (void *)o1w_CalibrateGpuClock,
    .DxgkDdiFormatHistoryBuffer                     = (void *)o1w_FormatHistoryBuffer,
    .DxgkDdiSubmitCommandVirtual                    = (void *)o1w_SubmitCommandVirtual,
    .DxgkDdiCreateProcess                           = (void *)o1w_CreateProcess,
    .DxgkDdiDestroyProcess                          = (void *)o1w_StubSuccess2,
    .DxgkDdiSetStablePowerState                     = (void *)o1w_SetStablePowerState,
    .DxgkDdiUpdateMonitorLinkInfo                   = (void *)o1w_UpdateMonitorLinkInfo,
    .DxgkDdiCreateProtectedSession                  = (void *)o1w_CreateProtectedSession,
    .DxgkDdiDestroyProtectedSession                 = (void *)o1w_StubSuccess2,
    .DxgkDdiSetVirtualMachineData                   = (void *)o1w_SetVirtualMachineData,
    .DxgkDdiBeginExclusiveAccess                    = (void *)o1w_BeginExclusiveAccess,
    .DxgkDdiEndExclusiveAccess                      = (void *)o1w_EndExclusiveAccess,
};

typedef NTSTATUS (*PFN_DXGK_INIT_FULL)(PVOID DriverObject, PUNICODE_STRING RegistryPath, O1W_DRIVER_INIT_DATA *InitData);

static NTSTATUS o1w_query_dxgk_init(PVOID devObj, ULONG ioctl, PFN_DXGK_INIT_FULL *outFn) {
    __attribute__((aligned(16))) uint8_t ev[64];
    o1d_memzero(ev, sizeof(ev));
    KeInitializeEvent(ev, 0, 0);
    IO_STATUS_BLOCK iosb; o1d_memzero(&iosb, sizeof(iosb));
    *outFn = NULL;
    PVOID irp = IoBuildDeviceIoControlRequest(ioctl, devObj, NULL, 0U, outFn, (ULONG)sizeof(*outFn), 1U, ev, &iosb);
    if (!irp) return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS st = IofCallDriver(devObj, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(ev, 0, 0, 0, NULL);
        st = iosb.Status;
    }
    return st;
}

NTSTATUS DriverEntry(PVOID DriverObject, PUNICODE_STRING RegistryPath) {
    static const WCHAR kDxgSvc[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";
    static const WCHAR kDxgDev[] = L"\\Device\\DxgKrnl";
    UNICODE_STRING usSvc, usDev;
    RtlInitUnicodeString(&usSvc, kDxgSvc);
    RtlInitUnicodeString(&usDev, kDxgDev);

    NTSTATUS loadSt = ZwLoadDriver(&usSvc);
    if (!NT_SUCCESS(loadSt) && loadSt != STATUS_IMAGE_ALREADY_LOADED) return loadSt;

    PVOID fileObj = NULL, devObj = NULL;
    NTSTATUS st = STATUS_UNSUCCESSFUL;
    for (int retry = 0; retry < 10; ++retry) {
        st = IoGetDeviceObjectPointer(&usDev, 0xC0000000U, &fileObj, &devObj);
        if (NT_SUCCESS(st)) break;
        if (loadSt != STATUS_IMAGE_ALREADY_LOADED) break;
        LARGE_INTEGER delay; delay.QuadPart = -50000LL;
        (void)KeDelayExecutionThread(0, 0, &delay);
    }
    if (!NT_SUCCESS(st) || !devObj) return st;

    PFN_DXGK_INIT_FULL pfnInit = NULL;
    st = o1w_query_dxgk_init(devObj, IOCTL_VIDEO_DDI_INITIALIZE_FULL, &pfnInit);
    if (st == STATUS_INVALID_DEVICE_REQUEST) {
        st = o1w_query_dxgk_init(devObj, IOCTL_VIDEO_DDI_INITIALIZE_LEGACY, &pfnInit);
    }
    if (fileObj) ObDereferenceObject(fileObj);
    if (!NT_SUCCESS(st) || !pfnInit) return NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st;

    O1W_DRIVER_INIT_DATA init;
    o1d_memcpy(&init, &g_o1w_init_proto, sizeof(init));
    return pfnInit(DriverObject, RegistryPath, &init);
}

#endif /* !O1DISP_HOST_TEST */
