/*
 * o1gpu_wddm.c - Xiaomi Pad 7 Ultra (jinghu / XRING O1) ARM Immortalis-G925 MC16
 *                WDDM 2.5 Render-Only KMD v3.0.0.4
 *
 * Architecture (2-TU link with o1gpu.c -DO1GPU_WDDM_MODE=1):
 *   1) Reuses the 120-FPS real-device-verified BasicRender / d3d10warp.dll WDDM 2.5 Render Engine
 *      (o1disp_wddm25_render.h) verbatim: exact _Static_assert-verified 576B DXGKRNL_INTERFACE,
 *      full Escape 0..15/0xD0D00001 shared-page & event handshake, Render/Present/SubmitCommandVirtual,
 *      non-blocking KeWaitForMultipleObjects render worker thread -> smooth DWM + DXGI + Task Manager!
 *   2) Pure Render-Only adapter (*NumberOfVideoPresentSources = 0, *NumberOfChildren = 0):
 *      all 17 VidPn/Display DDIs strictly NULL; zero conflict with o1disp (ACPI\XRNGD001).
 *   3) Intercepts O1GPU_ESCAPE_MAGIC ('O1GP') in DxgkDdiEscape to tunnel all 19 IOCTL_O1GPU_*
 *      Mali CSF v13 ABI v2 commands onto lazy-allocated per-D3DKMT-device 48-bit LPAE Mali clients!
 *   4) Exposes 3 GPU engine nodes (3D / Copy / Compute), real 38.4 MHz Mali hardware clock calibration,
 *      and QAI 24/25/26/27 ("Immortalis-G925 MC16" / 1392 MHz / "XRING O1") for Task Manager GPU tab.
 */

#ifdef O1GPU_HOST_TEST
#define O1DISP_HOST_TEST 1
#endif

#include "o1disp_wddm25_render.h"
#include "o1gpu_ioctl.h"

/* Pure-C WDDM Render-Only helpers (host-testable!) */
static inline int o1gw_fill_renderonly_umdriverprivate(uint8_t *out, uint32_t out_sz) {
    if (!out || out_sz < 8U) return 0;
    uint32_t *u = (uint32_t *)out;
    u[0] = 2U;                     /* Magic = 2 (BasicRender.sys 0x14000255C) */
    u[1] = DXGKDDI_WDDMv2_5_VAL;   /* 0x2500 (WDDM 2.5 - required by Win11 Build 26200 dwmcore.dll!) */
    if (out_sz >= 12U) u[2] = 1U;  /* Flags = 1 (proven 120-FPS o1disp_wddm25 / BasicRender Virtual mode) */
    return 1;
}

static inline int o1gw_fill_renderonly_drivercaps(uint8_t *out, uint32_t out_sz, uint32_t node_count) {
    if (!o1w_fill_qai_drivercaps(out, out_sz, node_count)) return 0;
    /* WDDM 2.5 Render-Only Hardware Adapter (ACPI\XRNG0925, non-SMMU):
     * - FlipCaps (+0x3C) = 0x12 (FlipOnVSyncMmIo | FlipIndependent)
     * - MemoryManagementCaps (+0x44) = 0x8078 (VirtualAddressing | GpuMmuSupported, bit 7 IoMmuSupported=0!)
     *   Build 26200 dxgkrnl!0x140328064 calls ExShareAddressSpaceWithDevice ONLY when bit 7 (IoMmu) is set,
     *   which fails with STATUS_NOT_SUPPORTED (0xC00000BB) on non-SMMU ACPI\XRNG0925. Using GpuMmuSupported (bit 6)
     *   keeps full WDDM 2.5 Virtual Addressing (QAI(0) Flags=1) for dwmcore.dll + d3d10warp.dll with zero IOMMU!
     * - WDDMVersion (+0x150) = 0x2500 (WDDM 2.5 -> satisfies Build 26200 dwmcore.dll!)
     * - +0x218 = 0x0001 (SupportNonVGA=1), +0x21A = 0x0101 (BasicRender.sys 0x1400024b0 verbatim!). */
    *(uint32_t *)(out + 0x03CU) = 0x00000012U;
    *(uint32_t *)(out + 0x044U) = 0x00008078U;
    *(uint16_t *)(out + 0x218U) = 0x0001U;
    *(uint16_t *)(out + 0x21AU) = 0x0101U;
    return 1;
}

static inline int o1gw_fill_gpummucaps(uint8_t *out, uint32_t out_sz) {
    /* QAI(13) DXGK_GPUMMUCAPS (24B, verified against Build 26200 dxgkrnl 0x1400fdf20 & dxgmms2 0x14006b9b0) */
    if (!out || out_sz < 24U) return 0;
    for (uint32_t i = 0U; i < 24U; ++i) out[i] = 0U;
    *(uint32_t *)(out + 0x00U) = 0U;  /* Flags: 0 (no DualPte, no CachedPageTables) */
    *(uint32_t *)(out + 0x04U) = 0U;  /* PageTableUpdateMode = 0 (DXGK_PAGETABLEUPDATE_CPU_VIRTUAL) */
    *(uint32_t *)(out + 0x08U) = 39U; /* VirtualAddressBitCount = 39 (13..63; 39-12 = 27 = 9+9+9) */
    *(uint32_t *)(out + 0x0CU) = 0U;  /* LeafPageTableSizeFor64KPagesInBytes = 0 */
    *(uint32_t *)(out + 0x10U) = 3U;  /* PageTableLevelCount = 3 (2..6) */
    *(uint32_t *)(out + 0x14U) = 0U;  /* Reserved = 0 */
    return 1;
}

static inline int o1gw_fill_pagetableleveldesc(uint8_t *out, uint32_t out_sz, uint32_t level_idx) {
    /* QAI(14) DXGK_PAGETABLELEVELDESC (20B, verified against Build 26200 dxgmms2 0x14006ba5c..0x14006bf28) */
    if (!out || out_sz < 20U || level_idx >= 3U) return 0;
    *(uint32_t *)(out + 0x00U) = 9U;    /* PageTableIndexBitCount = 9 (levels 0..2 sum = 27 == 39-12) */
    *(uint32_t *)(out + 0x04U) = 0U;    /* PageTableSegmentId = 0 (SystemMemory, CPU-visible) */
    *(uint32_t *)(out + 0x08U) = 0U;    /* PagingProcessPageTableSegmentId = 0 (SystemMemory) */
    *(uint32_t *)(out + 0x0CU) = 4096U; /* PageTableSizeInBytes = 4096 (512 * 8B, 4K aligned) */
    *(uint32_t *)(out + 0x10U) = 4096U; /* PageTableAlignmentInBytes = 4096 (power of 2) */
    return 1;
}

static inline int o1gw_fill_renderonly_segment(uint32_t qai_type, uint8_t *out, uint32_t out_sz, uint64_t total_ram_bytes) {
    /* Exact BasicRender.sys 0x1400022e0..0x140002304 & o1disp_wddm25 (v2.5.0.3):
     * bit 19 (0x80000) IS required for WDDM >= 2.0 (0x5013) VirtualAddressing -> keep 0x00080415U verbatim! */
    return o1w_fill_qai_segment(qai_type, out, out_sz, total_ram_bytes);
}

static inline int o1gw_fill_g925_node_perfdata(uint8_t *out, uint32_t out_sz, uint32_t node_ordinal) {
    (void)node_ordinal;
    /* Build 26200 dxgkrnl passes packed 44B (0x2C) DXGK_NODE_PERFDATA:
     * +0x00..+0x17: 3x uint64 Freq/MaxFreq/MaxFreqOC; +0x18..+0x23: 3x uint32 Voltage; +0x24..+0x2B: uint64 MaxTransLat */
    if (!out || out_sz < 44U) return 0;
    uint32_t clr = (out_sz >= 48U) ? 48U : 44U;
    for (uint32_t i = 0U; i < clr; ++i) out[i] = 0U;
    uint64_t hz = 1392000000ULL;
    *(uint64_t *)(out + 0x00U) = hz;
    *(uint64_t *)(out + 0x08U) = hz;
    *(uint64_t *)(out + 0x10U) = hz;
    return 1;
}

static inline int o1gw_fill_g925_adapter_perfdata(uint8_t *out, uint32_t out_sz) {
    /* Build 26200 dxgkrnl passes packed 53B (0x35) DXGK_ADAPTER_PERFDATA:
     * +0x00..+0x27: 5x uint64 MemFreq/Max/OC/BW/PCIeBW; +0x28..+0x33: 3x uint32 Fan/Pwr/Temp; +0x34: u8 PwrOverride */
    if (!out || out_sz < 53U) return 0;
    uint32_t clr = (out_sz >= 56U) ? 56U : 53U;
    for (uint32_t i = 0U; i < clr; ++i) out[i] = 0U;
    *(uint64_t *)(out + 0x00U) = O1W_PERF_MEM_FREQ_HZ;
    *(uint64_t *)(out + 0x08U) = O1W_PERF_MEM_FREQ_HZ;
    *(uint64_t *)(out + 0x10U) = O1W_PERF_MEM_FREQ_HZ;
    *(uint32_t *)(out + 0x30U) = O1W_PERF_ADAPTER_TEMP_DECI_C;
    return 1;
}

#ifndef O1GPU_HOST_TEST

/* External Mali CSF v13 KMD core bridge (compiled from o1gpu.c with -DO1GPU_WDDM_MODE=1) */
extern void   *o1g_wddm_hw_start(void);
extern void    o1g_wddm_hw_stop(void *hw);
extern void    o1g_wddm_log(void *hw, const char *tag, uint64_t a, uint64_t b);
extern int32_t o1g_wddm_client_create(void *hw, void *ownerTag, void **outCli);
extern void    o1g_wddm_client_destroy(void *hw, void *cli, int unmapUser);
extern int32_t o1g_wddm_ioctl(void *hw, void *cli, uint32_t code, void *buf, uint32_t inLen, uint32_t outLen, uint64_t *infoOut);
extern int     o1g_wddm_get_hw_clock(void *hw, uint64_t *freqOut, uint64_t *tsOut);

#define O1GW_NODE_COUNT         3U /* 0=3D, 1=Copy, 2=Compute */
#define O1GW_DMA_FLAG_MALI_CSF  0x10000U
#define O1GW_MALI_WORK_OFF      0x80U

typedef struct _O1GW_MALI_DMA_WORK {
    O1GPU_WDDM_SUBMIT_PKT pkt;
    PVOID                 pDoneEvt;
} O1GW_MALI_DMA_WORK;
_Static_assert(O1GW_MALI_WORK_OFF >= sizeof(O1W_DMA_PRIV), "O1GW_MALI_WORK_OFF must follow O1W_DMA_PRIV");
_Static_assert(O1GW_MALI_WORK_OFF + sizeof(O1GW_MALI_DMA_WORK) <= 0x130U, "O1GW_MALI_DMA_WORK must fit in 0x130B DmaPriv");

typedef struct _O1GW_ADAPTER {
    O1W_ADAPTER base;    /* MUST be at offset 0 for o1disp_wddm25_render.h verbatim compatibility! */
    void       *maliHw;
    ULONG       DbgLogCount;
    ULONG       ScvMissCount;
    uint64_t    MaliWddmSubmits;
    uint64_t    MaliWddmExecUs;
    uint64_t    MaliWddmNodeSubmits[O1GW_NODE_COUNT];
} O1GW_ADAPTER;

typedef struct _O1GW_DEVICE {
    O1W_DEVICE  base;    /* MUST be at offset 0 for o1disp_wddm25_render.h verbatim compatibility! */
    void       *maliClient;
} O1GW_DEVICE;

static void o1gw_render_worker_thread(PVOID Context);

/* Required hooks for o1disp_wddm25_render.h */
static inline void o1d_dpu_kick_flush(O1W_ADAPTER *a) { (void)a; }

typedef struct _O1GW_NOTIFY_CTX {
    O1W_ADAPTER                    *Adapter;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA Data;
} O1GW_NOTIFY_CTX;

static BOOLEAN o1gw_sync_notify_cb(PVOID Context) {
    O1GW_NOTIFY_CTX *nc = (O1GW_NOTIFY_CTX *)Context;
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
    O1GW_NOTIFY_CTX nc;
    nc.Adapter = a;
    o1d_memcpy(&nc.Data, ni, sizeof(*ni));
    if (a->DxgkIf.DxgkCbSynchronizeExecution) {
        BOOLEAN ret = 0U;
        (void)a->DxgkIf.DxgkCbSynchronizeExecution(a->DxgkIf.DeviceHandle, o1gw_sync_notify_cb, &nc, 0U, &ret);
    } else if (a->DxgkIf.DxgkCbNotifyInterrupt && a->DxgkIf.DxgkCbNotifyDpc) {
        a->DxgkIf.DxgkCbNotifyInterrupt(a->DxgkIf.DeviceHandle, &nc.Data);
        a->DxgkIf.DxgkCbNotifyDpc(a->DxgkIf.DeviceHandle);
    }
}

/* =========================================================================
 * WDDM 2.5 Render-Only Adapter Lifecycle
 * ========================================================================= */

static NTSTATUS o1gw_AddDevice(PVOID Pdo, PVOID *MiniportDeviceContext) {
    if (!MiniportDeviceContext) return STATUS_INVALID_PARAMETER;
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1GW_ADAPTER), O1W_POOL_TAG);
    if (!ga) return STATUS_NO_MEMORY;
    o1d_memzero(ga, sizeof(*ga));
    O1W_ADAPTER *a = &ga->base;
    a->PhysicalDeviceObject = Pdo;
    a->NodeCount            = O1GW_NODE_COUNT;
    KeInitializeSpinLock(&a->DispLock);
    KeInitializeSpinLock(&a->SchedLock);
    KeInitializeSpinLock(&a->LogLock);
    KeInitializeEvent(a->FlipWakeEvent,  1 /* SynchronizationEvent */, 0);
    KeInitializeEvent(a->SchedWakeEvent, 1 /* SynchronizationEvent */, 0);
    KeInitializeEvent(a->PreemptEvent,   1 /* SynchronizationEvent */, 0);
    KeInitializeEvent(a->ResetDoneEvent, 0 /* NotificationEvent */,    1);
    for (ULONG i = 0U; i < O1GW_NODE_COUNT; ++i) {
        o1w_list_init(&a->Nodes[i].Queue);
        a->Nodes[i].NodeOrdinal = i;
        KeInitializeEvent(a->Nodes[i].IdleEvent, 0 /* NotificationEvent */, 0);
        a->Nodes[i].WaitObj = a->Nodes[i].IdleEvent;
    }
    *MiniportDeviceContext = ga;
    return STATUS_SUCCESS;
}

static NTSTATUS o1gw_StartDevice(
    PVOID Context, DXGK_START_INFO *DxgkStartInfo, DXGKRNL_INTERFACE *DxgkInterface,
    ULONG *NumberOfVideoPresentSources, ULONG *NumberOfChildren)
{
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)Context;
    if (!ga || !DxgkStartInfo || !DxgkInterface || !NumberOfVideoPresentSources || !NumberOfChildren) {
        return STATUS_INVALID_PARAMETER;
    }
    O1W_ADAPTER *a = &ga->base;
    o1d_memcpy(&a->StartInfo, DxgkStartInfo, sizeof(a->StartInfo));
    ULONG copySz = DxgkInterface->Size;
    if (copySz > sizeof(a->DxgkIf)) copySz = (ULONG)sizeof(a->DxgkIf);
    o1d_memcpy(&a->DxgkIf, DxgkInterface, copySz);

    uint8_t sysBasic[64];
    o1d_memzero(sysBasic, sizeof(sysBasic));
    if (NT_SUCCESS(ZwQuerySystemInformation(0U, sysBasic, sizeof(sysBasic), NULL))) {
        uint32_t pgSz = *(uint32_t *)(sysBasic + 0x08U);
        uint32_t nPgs = *(uint32_t *)(sysBasic + 0x0CU);
        a->TotalRamBytes = (uint64_t)pgSz * (uint64_t)nPgs;
    }
    if (a->TotalRamBytes < 0x100000000ULL) a->TotalRamBytes = 0x300000000ULL;

    /* Launch verified non-blocking multi-node scheduler worker thread (BasicRender + Mali CSF HW) */
    a->StopThreads = 0U;
    OBJECT_ATTRIBUTES toa;
    o1d_memzero(&toa, sizeof(toa));
    toa.Length     = sizeof(toa);
    toa.Attributes = 0x00000200U; /* OBJ_KERNEL_HANDLE */
    NTSTATUS tst = PsCreateSystemThread(&a->RenderThreadHandle, 0x001FFFFFU, &toa, NULL, NULL, o1gw_render_worker_thread, a);
    if (!NT_SUCCESS(tst)) return tst;

    /* Pure Render-Only adapter: 0 VidPn sources, 0 display children */
    *NumberOfVideoPresentSources = 0U;
    *NumberOfChildren            = 0U;
    a->Started = 1U;
    (void)KeQueryPerformanceCounter(&a->QpcFreq);

    /* Launch proven Mali CSF v13 Immortalis-G925 MC16 bringup worker! */
    ga->maliHw = o1g_wddm_hw_start();
    return STATUS_SUCCESS;
}

static void o1gw_cleanup(O1GW_ADAPTER *ga) {
    if (!ga) return;
    O1W_ADAPTER *a = &ga->base;
    a->Started = 0U;
    a->StopThreads = 1U;
    (void)KeSetEvent(a->SchedWakeEvent, 0, 0);
    if (a->RenderThreadHandle) {
        (void)ZwWaitForSingleObject(a->RenderThreadHandle, 0, NULL);
        (void)ZwClose(a->RenderThreadHandle);
        a->RenderThreadHandle = NULL;
    }
    if (ga->maliHw) {
        o1g_wddm_hw_stop(ga->maliHw);
        ga->maliHw = NULL;
    }
}

static NTSTATUS o1gw_StopDevice(PVOID Context) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)Context;
    if (ga && ga->maliHw) {
        o1g_wddm_log(ga->maliHw, "STOP_DEV", ga->base.QaiCount, ga->base.EscapeCount);
    }
    o1gw_cleanup(ga);
    return STATUS_SUCCESS;
}

static NTSTATUS o1gw_RemoveDevice(PVOID Context) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)Context;
    if (ga) {
        o1gw_cleanup(ga);
        ExFreePoolWithTag(ga, O1W_POOL_TAG);
    }
    return STATUS_SUCCESS;
}

/* =========================================================================
 * Device Lifecycle (Lazy Isolated 48-bit LPAE Mali Client on First 'O1GP')
 * ========================================================================= */

static NTSTATUS o1gw_CreateDevice(PVOID hAdapter, PVOID pCreateDevice) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)hAdapter;
    if (!ga || !pCreateDevice) return STATUS_INVALID_PARAMETER;
    O1GW_DEVICE *gdev = (O1GW_DEVICE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1GW_DEVICE), O1W_POOL_TAG);
    if (!gdev) return STATUS_NO_MEMORY;
    o1d_memzero(gdev, sizeof(*gdev));
    gdev->base.Adapter    = &ga->base;
    gdev->base.DxgkHandle = *(HANDLE *)pCreateDevice;
    gdev->base.Flags      = *(ULONG *)((uint8_t *)pCreateDevice + 0x08U);
    gdev->base.Process    = PsGetCurrentProcess();
    if (gdev->base.Process) ObfReferenceObject(gdev->base.Process);
    *(HANDLE *)pCreateDevice = (HANDLE)gdev;
    if (ga->maliHw && ga->DbgLogCount < 24U) {
        ga->DbgLogCount++;
        o1g_wddm_log(ga->maliHw, "CDEV", gdev->base.Flags, ga->DbgLogCount);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1gw_CreateContext(PVOID hDevice, PVOID pCreateCtx) {
    O1W_DEVICE *dev = (O1W_DEVICE *)hDevice;
    if (!dev || !pCreateCtx) return STATUS_INVALID_PARAMETER;
    uint8_t *arg = (uint8_t *)pCreateCtx;
    O1W_CONTEXT *ctx = (O1W_CONTEXT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1W_CONTEXT), O1W_POOL_TAG);
    if (!ctx) return STATUS_NO_MEMORY;
    o1d_memzero(ctx, sizeof(*ctx));
    ctx->Dev         = dev;
    ctx->DxgkHandle  = *(HANDLE *)(arg + 0x00U);
    ctx->NodeOrdinal = *(ULONG *)(arg + 0x08U);
    ctx->Flags       = *(ULONG *)(arg + 0x10U);

    ULONG privSz = *(ULONG *)(arg + 0x20U);
    ULONG listSz = (ctx->Flags & 2U) ? 0x100U : 0x10U;
    *(ULONG *)(arg + 0x24U) = 0x1000U; /* DmaBufferSize */
    *(ULONG *)(arg + 0x28U) = 1U;      /* DmaBufferSegmentSet */
    *(ULONG *)(arg + 0x2CU) = 0x130U;  /* DmaBufferPrivateDataSize */
    *(ULONG *)(arg + 0x30U) = listSz;  /* AllocationListSize */
    *(ULONG *)(arg + 0x34U) = listSz;  /* PatchLocationListSize */
    /* Verified against Build 26200 dxgkrnl!DXGCONTEXT::Initialize (0x1402c66ac):
     * DXGK_CONTEXTINFO_CAPS: bit 0 (0x01) = NoPatchingRequired, bit 1 (0x02) = DriverManagesResidency,
     * bit 2 (0x04) = UseIoMmu! Because NodeMetadata.IoMmuSupported==0 (GpuMmuSupported==1, 0x8078),
     * setting bit 2 (0x04) causes dxgkrnl to reject EVERY CreateContextVirtual with 0xC0000001! */
    if (privSz != 0U || (ctx->Flags & 4U) != 0U) {
        *(ULONG *)(arg + 0x3CU) |= 0x03U; /* NoPatchingRequired | DriverManagesResidency (UseIoMmu=0) */
    }
    *(HANDLE *)(arg + 0x00U) = (HANDLE)ctx;

    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)dev->Adapter;
    if (ga && ga->maliHw && ga->DbgLogCount < 48U) {
        ga->DbgLogCount++;
        o1g_wddm_log(ga->maliHw, "CCTX", ((uint64_t)ctx->NodeOrdinal << 32) | ctx->Flags, privSz);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1gw_CreateAllocation(PVOID hAdapter, PVOID pCreateAlloc) {
    NTSTATUS st = o1w_CreateAllocation(hAdapter, pCreateAlloc);
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)hAdapter;
    if (ga && ga->maliHw && (!NT_SUCCESS(st) || ga->base.AllocCount <= 4U)) {
        o1g_wddm_log(ga->maliHw, "CALC", ga->base.AllocCount, (uint32_t)st);
    }
    return st;
}

static NTSTATUS o1gw_Render(PVOID hContext, PVOID pRender) {
    NTSTATUS st = o1w_Render(hContext, pRender);
    O1W_CONTEXT *ctx = (O1W_CONTEXT *)hContext;
    O1GW_ADAPTER *ga = (ctx && ctx->Dev) ? (O1GW_ADAPTER *)ctx->Dev->Adapter : NULL;
    if (ga && ga->maliHw && (!NT_SUCCESS(st) || ga->DbgLogCount < 24U)) {
        ga->DbgLogCount++;
        o1g_wddm_log(ga->maliHw, "REND", ctx->NodeOrdinal, (uint32_t)st);
    }
    return st;
}

static NTSTATUS o1gw_Present(PVOID hContext, PVOID pPres) {
    NTSTATUS st = o1w_Present(hContext, pPres);
    O1W_CONTEXT *ctx = (O1W_CONTEXT *)hContext;
    O1GW_ADAPTER *ga = (ctx && ctx->Dev) ? (O1GW_ADAPTER *)ctx->Dev->Adapter : NULL;
    if (ga && ga->maliHw && (!NT_SUCCESS(st) || ga->DbgLogCount < 24U)) {
        ga->DbgLogCount++;
        o1g_wddm_log(ga->maliHw, "PRES", ctx->NodeOrdinal, (uint32_t)st);
    }
    return st;
}

static NTSTATUS o1gw_DestroyDevice(PVOID hDevice) {
    O1GW_DEVICE *gdev = (O1GW_DEVICE *)hDevice;
    if (!gdev) return STATUS_SUCCESS;
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)gdev->base.Adapter;
    if (gdev->maliClient && ga && ga->maliHw) {
        if (gdev->base.Process) {
            __attribute__((aligned(16))) uint8_t apc[64];
            o1d_memzero(apc, sizeof(apc));
            KeStackAttachProcess(gdev->base.Process, apc);
            o1g_wddm_client_destroy(ga->maliHw, gdev->maliClient, 1);
            KeUnstackDetachProcess(apc);
        } else {
            o1g_wddm_client_destroy(ga->maliHw, gdev->maliClient, 0);
        }
        gdev->maliClient = NULL;
    }
    if (gdev->base.Process) { ObDereferenceObject(gdev->base.Process); gdev->base.Process = NULL; }
    ExFreePoolWithTag(gdev, O1W_POOL_TAG);
    return STATUS_SUCCESS;
}

/* =========================================================================
 * Dual-Protocol DxgkDdiEscape: 'O1GP' Mali CSF v13 ABI v2 + BasicRender 0..15
 * ========================================================================= */

static NTSTATUS o1gw_Escape(PVOID hAdapter, const PVOID pEsc) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)hAdapter;
    if (!ga || !pEsc) return STATUS_INVALID_PARAMETER;
    const uint8_t *arg = (const uint8_t *)pEsc;
    O1GW_DEVICE *gdev  = *(O1GW_DEVICE *const *)(arg + 0x00U);
    uint8_t     *buf   = *(uint8_t *const *)(arg + 0x10U);
    ULONG        sz    = *(const ULONG *)(arg + 0x18U);

    if (buf && sz >= sizeof(O1GPU_ESCAPE_HDR)) {
        O1GPU_ESCAPE_HDR *hdr = (O1GPU_ESCAPE_HDR *)buf;
        if (hdr->magic == O1GPU_ESCAPE_MAGIC) {
            if (!ga->maliHw) {
                hdr->nt_status = STATUS_UNSUCCESSFUL;
                hdr->bytes_ret = 0U;
                return STATUS_SUCCESS;
            }
            ULONG payCap = sz - (ULONG)sizeof(O1GPU_ESCAPE_HDR);
            if (hdr->in_bytes > payCap || hdr->out_bytes > payCap) {
                hdr->nt_status = STATUS_BUFFER_TOO_SMALL;
                hdr->bytes_ret = 0U;
                return STATUS_SUCCESS;
            }
            /* Lazy-create isolated 48-bit LPAE Mali client only for 'O1GP' callers (never consumes slots for DWM/WARP!) */
            void *cli = NULL;
            if (gdev) {
                if (!gdev->maliClient) {
                    (void)o1g_wddm_client_create(ga->maliHw, gdev, &gdev->maliClient);
                }
                cli = gdev->maliClient;
            }
            PVOID payload = (payCap > 0U) ? (PVOID)(buf + sizeof(O1GPU_ESCAPE_HDR)) : NULL;
            uint64_t info = 0ULL;
            int32_t st = o1g_wddm_ioctl(ga->maliHw, cli, hdr->ioctl_code, payload, hdr->in_bytes, hdr->out_bytes, &info);
            hdr->nt_status = st;
            hdr->bytes_ret = (ULONG)info;
            return STATUS_SUCCESS;
        }
    }

    /* Intercept BasicRender Escape 1 (QUERY_PREF_NODE): always return Node 0 (3D engine) */
    if (buf && sz == 0x10U && *(ULONG *)(buf + 0x00U) == O1W_ESC_QUERY_PREF_NODE) {
        *(ULONG *)(buf + 0x04U) = 0U;
        *(ULONG *)(buf + 0x08U) = 0U; /* Node 0 = 3D */
        *(ULONG *)(buf + 0x0CU) = 1U;
        return STATUS_SUCCESS;
    }

    /* All non-'O1GP' escapes go directly to verified 120-FPS BasicRender/d3d10warp engine! */
    NTSTATUS est = o1w_Escape(hAdapter, pEsc);
    if (ga->maliHw && (!NT_SUCCESS(est) || ga->DbgLogCount < 24U)) {
        ga->DbgLogCount++;
        ULONG op = (buf && sz >= 4U) ? *(ULONG *)buf : 0xFFFFFFFFU;
        o1g_wddm_log(ga->maliHw, "ESC", ((uint64_t)op << 32) | sz, (uint32_t)est);
    }
    return est;
}

/* =========================================================================
 * QueryAdapterInfo, NodeMetadata (3D / Copy / Compute) & Mali 38.4 MHz Clock
 * ========================================================================= */

static NTSTATUS o1gw_QueryAdapterInfo(PVOID Context, const DXGKARG_QUERYADAPTERINFO *pQai) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)Context;
    if (!ga || !pQai || !pQai->pOutputData) return STATUS_INVALID_PARAMETER;
    O1W_ADAPTER *a = &ga->base;
    a->QaiCount++;
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    switch (pQai->Type) {
    case O1W_QAI_UMDRIVERPRIVATE:
        st = o1gw_fill_renderonly_umdriverprivate((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
        break;
    case O1W_QAI_DRIVERCAPS:
        st = o1gw_fill_renderonly_drivercaps((uint8_t *)pQai->pOutputData, pQai->OutputDataSize, a->NodeCount)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
        break;
    case O1W_QAI_QUERYSEGMENT3:
    case O1W_QAI_QUERYSEGMENT4:
        st = o1gw_fill_renderonly_segment(pQai->Type, (uint8_t *)pQai->pOutputData, pQai->OutputDataSize, a->TotalRamBytes)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
        break;
    case O1W_QAI_PREFERRED_NODE: {
        if (pQai->OutputDataSize < 12U) { st = STATUS_INVALID_PARAMETER; break; }
        ULONG *u = (ULONG *)pQai->pOutputData;
        u[0] = 0U; u[1] = 0U; u[2] = 1U;
        st = STATUS_SUCCESS;
        break;
    }
    case O1W_QAI_HISTORYBUFFERPRECISION: {
        ULONG cnt = pQai->OutputDataSize >> 2;
        ULONG *u = (ULONG *)pQai->pOutputData;
        for (ULONG i = 0; i < cnt; ++i) u[i] = 64U;
        st = STATUS_SUCCESS;
        break;
    }
    case O1W_QAI_GPUMMUCAPS:
        st = o1gw_fill_gpummucaps((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
        break;
    case O1W_QAI_PAGETABLELEVELDESC: {
        uint32_t lvl = (pQai->pInputData && pQai->InputDataSize >= 2U)
            ? (uint32_t)(*(const uint16_t *)pQai->pInputData) : 0U;
        st = o1gw_fill_pagetableleveldesc((uint8_t *)pQai->pOutputData, pQai->OutputDataSize, lvl)
            ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
        break;
    }
    case O1W_QAI_NODEPERFDATA: {
        uint32_t nodeOrd = (pQai->pInputData && pQai->InputDataSize >= 4U) ? *(const ULONG *)pQai->pInputData : 0U;
        st = o1gw_fill_g925_node_perfdata((uint8_t *)pQai->pOutputData, pQai->OutputDataSize, nodeOrd)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
        break;
    }
    case O1W_QAI_ADAPTERPERFDATA:
        st = o1gw_fill_g925_adapter_perfdata((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
        break;
    case O1W_QAI_ADAPTERPERFDATA_CAPS:
        st = o1w_fill_qai_adapter_perfdata_caps((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
        break;
    case O1W_QAI_GPUVERSION:
        st = o1w_fill_qai_gpuversion((uint8_t *)pQai->pOutputData, pQai->OutputDataSize)
            ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
        break;
    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }
    if (a->QaiCount <= 40U && ga->maliHw) {
        o1g_wddm_log(ga->maliHw, "QAI", ((uint64_t)pQai->Type << 32) | pQai->OutputDataSize, (uint32_t)st);
    }
    return st;
}

static NTSTATUS o1gw_GetNodeMetadata(PVOID hAdapter, ULONG NodeOrdinal, PVOID pMeta) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)hAdapter;
    if (!pMeta) return STATUS_INVALID_PARAMETER;
    uint8_t *m = (uint8_t *)pMeta;
    o1d_memzero(m, 0x4AU);
    WCHAR *name = (WCHAR *)(m + 0x04U);
    if (NodeOrdinal == 0U) {
        *(ULONG *)(m + 0x00U) = 1U; /* DXGK_ENGINE_TYPE_3D */
        name[0]='3'; name[1]='D'; name[2]=0;
    } else if (NodeOrdinal == 1U) {
        *(ULONG *)(m + 0x00U) = 6U; /* DXGK_ENGINE_TYPE_COPY */
        name[0]='C'; name[1]='o'; name[2]='p'; name[3]='y'; name[4]=0;
    } else {
        *(ULONG *)(m + 0x00U) = 0U; /* DXGK_ENGINE_TYPE_OTHER -> Task Manager displays FriendlyName "Compute" */
        name[0]='C'; name[1]='o'; name[2]='m'; name[3]='p'; name[4]='u'; name[5]='t'; name[6]='e'; name[7]=0;
    }
    m[0x48U] = 1U; /* GpuMmuSupported = 1 (matches MemoryManagementCaps = 0x8078, avoids IoMmu PASID!) */
    m[0x49U] = 0U; /* IoMmuSupported  = 0 */
    if (ga && ga->maliHw && NodeOrdinal < O1GW_NODE_COUNT) {
        o1g_wddm_log(ga->maliHw, "NODE", NodeOrdinal, *(ULONG *)(m + 0x00U));
    }
    return STATUS_SUCCESS;
}

static SIZE_T o1gw_GetRootPageTableSize(PVOID hAdapter, PVOID pArgs) {
    (void)hAdapter;
    if (!pArgs) return 4096U;
    /* DXGKARG_GETROOTPAGETABLESIZE: +0x00 [in/out] NumberOfPte, +0x04 [in] PhysicalAdapterIndex.
     * Verified vs Build 26200 dxgmms2!0x1400c4750: returned NumberOfPte >= requested, Size >= prevSize. */
    uint32_t *numPte = (uint32_t *)pArgs;
    uint32_t n = *numPte;
    if (n < 512U) n = 512U;
    *numPte = n;
    return ((SIZE_T)n * 8U + 4095U) & ~(SIZE_T)4095U;
}

static void o1gw_SetRootPageTable(PVOID hAdapter, const PVOID pArgs) {
    (void)hAdapter; (void)pArgs;
}

static void o1gw_release_mali_work_event(O1W_DMA_PRIV *priv) {
    if (!priv || !(priv->Flags & O1GW_DMA_FLAG_MALI_CSF)) return;
    O1GW_MALI_DMA_WORK *work = (O1GW_MALI_DMA_WORK *)((uint8_t *)priv + O1GW_MALI_WORK_OFF);
    if (work->pDoneEvt) {
        PVOID ev = work->pDoneEvt;
        work->pDoneEvt = NULL;
        (void)KeSetEvent(ev, 0, 0);
        ObDereferenceObject(ev);
    }
}

static void o1gw_abort_dma(O1W_DMA_PRIV *priv) {
    if (!priv) return;
    if (priv->Flags & O1GW_DMA_FLAG_MALI_CSF) {
        o1gw_release_mali_work_event(priv);
        if (priv->Ctx && priv->Ctx->ActiveDma == priv) priv->Ctx->ActiveDma = NULL;
        return;
    }
    o1w_abort_dma(priv);
}

static NTSTATUS o1gw_CancelCommand(PVOID hAdapter, const PVOID pCancel) {
    (void)hAdapter;
    if (!pCancel) return STATUS_SUCCESS;
    const uint8_t *arg = (const uint8_t *)pCancel;
    O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV *const *)(arg + 0x20U);
    if (priv && (priv->Flags & 0x08U)) {
        o1gw_abort_dma(priv);
        priv->Flags |= 0x800U;
    }
    return STATUS_SUCCESS;
}

static void o1gw_pump_node(O1GW_ADAPTER *ga, O1W_NODE *node, BOOLEAN doneSignaled) {
    O1W_ADAPTER *a = &ga->base;
    for (;;) {
        O1W_DMA_PRIV *dma = node->ActiveDma;
        if (!dma) {
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->SchedLock);
            LIST_ENTRY *e = o1w_list_pop_head(&node->Queue);
            KeReleaseSpinLock(&a->SchedLock, irql);
            if (!e) {
                node->WaitObj = node->IdleEvent;
                return;
            }
            dma = (O1W_DMA_PRIV *)e;
            node->ActiveDma = dma;
            doneSignaled = 0U;
        }

        if (dma->Ctx) dma->Ctx->ActiveDma = dma;

        if (dma->Flags & O1GW_DMA_FLAG_MALI_CSF) {
            /* Real Immortalis-G925 MC16 Mali CSF hardware execution under WDDM VidSch accounting */
            O1GW_MALI_DMA_WORK *work = (O1GW_MALI_DMA_WORK *)((uint8_t *)dma + O1GW_MALI_WORK_OFF);
            if (!(dma->Flags & 0x800U) && ga->maliHw) {
                O1GW_DEVICE *gdev = (O1GW_DEVICE *)dma->Dev;
                void *cli = NULL;
                if (gdev) {
                    if (!gdev->maliClient) {
                        (void)o1g_wddm_client_create(ga->maliHw, gdev, &gdev->maliClient);
                    }
                    cli = gdev->maliClient;
                }
                if (cli) {
                    uint8_t ioBuf[sizeof(XringMaliAbiGroupSubmit) > sizeof(XringMaliAbiGroupSubmitReply)
                                      ? sizeof(XringMaliAbiGroupSubmit) : sizeof(XringMaliAbiGroupSubmitReply)];
                    o1d_memzero(ioBuf, sizeof(ioBuf));
                    XringMaliAbiGroupSubmit *sub = (XringMaliAbiGroupSubmit *)ioBuf;
                    sub->group_id     = work->pkt.group_id;
                    sub->stream_addr  = work->pkt.stream_addr;
                    sub->stream_size  = work->pkt.stream_size;
                    sub->subqueue_idx = work->pkt.subqueue_idx;
                    sub->latest_flush = 0U;
                    /* Wait for real Mali hardware 64-bit fence so VidSch meters true GPU busy time */
                    sub->flags        = (work->pkt.flags & XRING_MALI_SUBMIT_FLAGS_MASK) | XRING_MALI_SUBMIT_FLAG_WAIT_SYNC;
                    uint64_t info = 0ULL;
                    int32_t st = o1g_wddm_ioctl(ga->maliHw, cli, IOCTL_O1GPU_GROUP_SUBMIT,
                                                ioBuf, (uint32_t)sizeof(XringMaliAbiGroupSubmit),
                                                (uint32_t)sizeof(XringMaliAbiGroupSubmitReply), &info);
                    ga->MaliWddmSubmits++;
                    if (node->NodeOrdinal < O1GW_NODE_COUNT) ga->MaliWddmNodeSubmits[node->NodeOrdinal]++;
                    if (st == 0 && info >= sizeof(XringMaliAbiGroupSubmitReply)) {
                        const XringMaliAbiGroupSubmitReply *srep = (const XringMaliAbiGroupSubmitReply *)ioBuf;
                        ga->MaliWddmExecUs += srep->exec_us;
                    }
                    if (ga->MaliWddmSubmits == 1ULL || (ga->MaliWddmSubmits % 500ULL) == 0ULL) {
                        o1g_wddm_log(ga->maliHw, "MALI_SCH",
                                     ((uint64_t)node->NodeOrdinal << 32) | (uint32_t)ga->MaliWddmSubmits,
                                     (uint32_t)st);
                    }
                }
            }

            if (dma->Ctx && dma->Ctx->ActiveDma == dma) dma->Ctx->ActiveDma = NULL;
            node->ActiveDma = NULL;
            node->WaitObj   = node->IdleEvent;
            node->CompletedFence = dma->FenceId;

            DXGKARGCB_NOTIFY_INTERRUPT_DATA ni;
            o1d_memzero(&ni, sizeof(ni));
            ni.InterruptType = O1W_INTR_DMA_COMPLETED;
            ni.DmaCompleted.SubmissionFenceId = dma->FenceId;
            ni.DmaCompleted.NodeOrdinal       = node->NodeOrdinal;
            o1w_notify_interrupt(a, &ni);

            o1gw_release_mali_work_event(dma);
            continue;
        }

        if (!(dma->Flags & 0x4000U) && dma->CmdBuf) {
            uint8_t *base = (uint8_t *)dma->CmdBuf;
            while (dma->CurOff < dma->EndOff) {
                O1W_CMD_HDR *hdr = (O1W_CMD_HDR *)(base + dma->CurOff);
                if (hdr->Size == 0U) { dma->CurOff = dma->EndOff; break; }
                if (hdr->Type == O1W_CMD_SYNC) {
                    O1W_SYNC_CMD *sc = (O1W_SYNC_CMD *)hdr;
                    if (!sc->Started) {
                        if (sc->pStartEvt) (void)KeSetEvent(sc->pStartEvt, 0, 0);
                        sc->Started = 1U;
                        if (sc->pDoneEvt && !doneSignaled) {
                            node->WaitObj = sc->pDoneEvt;
                            return;
                        }
                    }
                    doneSignaled = 0U;
                    if (sc->pStartEvt) { ObDereferenceObject(sc->pStartEvt); sc->pStartEvt = NULL; }
                    if (sc->pDoneEvt)  { ObDereferenceObject(sc->pDoneEvt);  sc->pDoneEvt  = NULL; }
                } else if (hdr->Type == O1W_CMD_BLT) {
                    o1w_exec_blt_cmd(a, (O1W_BLT_CMD *)hdr);
                }
                dma->CurOff += hdr->Size;
            }
        }

        if (dma->Ctx && dma->Ctx->ActiveDma == dma) dma->Ctx->ActiveDma = NULL;
        node->ActiveDma = NULL;
        node->WaitObj   = node->IdleEvent;
        node->CompletedFence = dma->FenceId;

        DXGKARGCB_NOTIFY_INTERRUPT_DATA ni;
        o1d_memzero(&ni, sizeof(ni));
        ni.InterruptType = O1W_INTR_DMA_COMPLETED;
        ni.DmaCompleted.SubmissionFenceId = dma->FenceId;
        ni.DmaCompleted.NodeOrdinal       = node->NodeOrdinal;
        o1w_notify_interrupt(a, &ni);
    }
}

static void o1gw_render_worker_thread(PVOID Context) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)Context;
    O1W_ADAPTER  *a  = &ga->base;
    (void)KeSetPriorityThread(KeGetCurrentThread(), 16 /* LOW_REALTIME_PRIORITY */);

    PVOID waitObjs[64];
    __attribute__((aligned(16))) uint8_t waitBlocks[64 * 48];
    ULONG nNodes = a->NodeCount;
    if (nNodes > O1W_MAX_NODES) nNodes = O1W_MAX_NODES;

    for (;;) {
        for (ULONG i = 0U; i < nNodes; ++i) {
            if (a->Nodes[i].PreemptPending) {
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->SchedLock);
                ULONG pFence = a->Nodes[i].PendingPreemptFence;
                a->Nodes[i].PreemptPending = 0U;
                O1W_DMA_PRIV *active = a->Nodes[i].ActiveDma;
                a->Nodes[i].ActiveDma = NULL;
                LIST_ENTRY drained; o1w_list_init(&drained);
                while (!o1w_list_empty(&a->Nodes[i].Queue)) {
                    o1w_list_push_tail(&drained, o1w_list_pop_head(&a->Nodes[i].Queue));
                }
                KeReleaseSpinLock(&a->SchedLock, irql);

                if (active) o1gw_abort_dma(active);
                while (!o1w_list_empty(&drained)) {
                    o1gw_abort_dma((O1W_DMA_PRIV *)o1w_list_pop_head(&drained));
                }
                a->Nodes[i].WaitObj = a->Nodes[i].IdleEvent;

                DXGKARGCB_NOTIFY_INTERRUPT_DATA ni;
                o1d_memzero(&ni, sizeof(ni));
                ni.InterruptType = O1W_INTR_DMA_PREEMPTED;
                ni.DmaPreempted.PreemptionFenceId    = pFence;
                ni.DmaPreempted.LastCompletedFenceId = a->Nodes[i].CompletedFence;
                ni.DmaPreempted.NodeOrdinal          = i;
                o1w_notify_interrupt(a, &ni);
            }
        }

        if (a->ResetPending) {
            LONG tgt = a->ResetNodeOrdinal;
            ULONG lastAborted = (tgt >= 0 && (ULONG)tgt < nNodes) ? a->Nodes[tgt].CompletedFence : 0U;
            for (ULONG i = 0U; i < nNodes; ++i) {
                if (tgt >= 0 && (ULONG)tgt != i) continue;
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->SchedLock);
                O1W_DMA_PRIV *active = a->Nodes[i].ActiveDma;
                a->Nodes[i].ActiveDma = NULL;
                LIST_ENTRY drained; o1w_list_init(&drained);
                while (!o1w_list_empty(&a->Nodes[i].Queue)) {
                    o1w_list_push_tail(&drained, o1w_list_pop_head(&a->Nodes[i].Queue));
                }
                ULONG nodeLast = a->Nodes[i].CompletedFence;
                KeReleaseSpinLock(&a->SchedLock, irql);
                if (active) {
                    if ((LONG)(active->FenceId - nodeLast) > 0) nodeLast = active->FenceId;
                    o1gw_abort_dma(active);
                }
                while (!o1w_list_empty(&drained)) {
                    O1W_DMA_PRIV *d = (O1W_DMA_PRIV *)o1w_list_pop_head(&drained);
                    if ((LONG)(d->FenceId - nodeLast) > 0) nodeLast = d->FenceId;
                    o1gw_abort_dma(d);
                }
                a->Nodes[i].WaitObj = a->Nodes[i].IdleEvent;
                a->Nodes[i].CompletedFence = nodeLast;
                if (tgt >= 0) {
                    lastAborted = nodeLast;
                } else if ((LONG)(nodeLast - lastAborted) > 0) {
                    lastAborted = nodeLast;
                }
            }
            if (ga->maliHw) {
                o1g_wddm_log(ga->maliHw, "RESET_ENG", ((uint64_t)(uint32_t)tgt << 32) | lastAborted,
                             (tgt >= 0 && (ULONG)tgt < nNodes) ? a->Nodes[tgt].CompletedFence : a->Nodes[0].CompletedFence);
            }
            a->ResetLastAbortedFence = lastAborted;
            a->ResetPending = 0U;
            (void)KeSetEvent(a->ResetDoneEvent, 0, 0);
        }

        if (a->StopThreads) break;

        for (ULONG i = 0U; i < nNodes; ++i) {
            waitObjs[i] = a->Nodes[i].WaitObj ? a->Nodes[i].WaitObj : a->Nodes[i].IdleEvent;
        }
        waitObjs[nNodes + 0U] = a->PreemptEvent;
        waitObjs[nNodes + 1U] = a->SchedWakeEvent;

        NTSTATUS wst = KeWaitForMultipleObjects(nNodes + 2U, waitObjs, 1 /* WaitAny */, 0, 0, 0, NULL, waitBlocks);
        if (a->StopThreads) break;
        if (a->ResetPending) continue;

        ULONG idx = (ULONG)wst;
        if (idx < nNodes) {
            o1gw_pump_node(ga, &a->Nodes[idx], 1U);
        } else if (idx == nNodes + 1U) {
            for (ULONG i = 0U; i < nNodes; ++i) {
                if (a->Nodes[i].WaitObj == a->Nodes[i].IdleEvent) {
                    o1gw_pump_node(ga, &a->Nodes[i], 0U);
                }
            }
        }
    }
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS o1gw_SubmitCommandVirtual(PVOID hAdapter, const PVOID pSub) {
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)hAdapter;
    if (!ga || !pSub) return STATUS_INVALID_PARAMETER;
    const uint8_t *arg = (const uint8_t *)pSub;
    ULONG flags = *(const ULONG *)(arg + 0x34U);
    if (flags & 0x01U) {
        /* GpuMmu Paging submission via SubmitCommandVirtual (e.g. FlushTlb / VirtualTransfer):
         * complete the paging fence immediately on the render worker queue. */
        O1W_CONTEXT *ctx   = *(O1W_CONTEXT *const *)(arg + 0x00U);
        O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV *const *)(arg + 0x18U);
        ULONG fenceId      = *(const ULONG *)(arg + 0x28U);
        ULONG nodeIdx      = *(const ULONG *)(arg + 0x3CU);
        if (!priv) {
            ULONG n = (nodeIdx < ga->base.NodeCount) ? nodeIdx : 0U;
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ga->base.SchedLock);
            if ((LONG)(fenceId - ga->base.Nodes[n].CompletedFence) > 0) {
                ga->base.Nodes[n].CompletedFence = fenceId;
            }
            KeReleaseSpinLock(&ga->base.SchedLock, irql);
            DXGKARGCB_NOTIFY_INTERRUPT_DATA ni;
            o1d_memzero(&ni, sizeof(ni));
            ni.InterruptType = O1W_INTR_DMA_COMPLETED;
            ni.DmaCompleted.SubmissionFenceId = fenceId;
            ni.DmaCompleted.NodeOrdinal       = n;
            o1w_notify_interrupt(&ga->base, &ni);
            return STATUS_SUCCESS;
        }
        o1d_memzero(priv, sizeof(*priv));
        priv->Flags   = 0x400CU; /* Paging(0x04) | Active(0x08) | Empty(0x4000) */
        priv->Dev     = ctx ? ctx->Dev : NULL;
        priv->Ctx     = ctx;
        priv->FenceId = fenceId;
        ga->base.SubmitVirtCount++;
        o1w_enqueue_dma(&ga->base, nodeIdx, priv);
        return STATUS_SUCCESS;
    }

    /* Native Mali CSF v13 hardware submission routed through WDDM VidSch ('O1SB')!
     * Note: dxgkrnl passes DmaBufferPrivateDataSize (0x130) or UmdPrivateDataSize (48),
     * so check >= sizeof(O1GPU_WDDM_SUBMIT_PKT) and validate the 64-bit ('O1SB', ver=1) header. */
    uint8_t *rawPriv = *(uint8_t *const *)(arg + 0x18U);
    ULONG    dmaSz   = *(const ULONG *)(arg + 0x20U);
    ULONG    privSz  = *(const ULONG *)(arg + 0x24U);
    if (rawPriv && (privSz >= sizeof(O1GPU_WDDM_SUBMIT_PKT) || dmaSz >= sizeof(O1GPU_WDDM_SUBMIT_PKT)) &&
        *(const uint32_t *)(rawPriv + 0x00U) == O1GPU_WDDM_SUBMIT_MAGIC &&
        *(const uint32_t *)(rawPriv + 0x04U) == O1GPU_WDDM_SUBMIT_VER) {
        O1W_CONTEXT *ctx = *(O1W_CONTEXT *const *)(arg + 0x00U);
        ULONG fenceId    = *(const ULONG *)(arg + 0x28U);
        ULONG nodeIdx    = *(const ULONG *)(arg + 0x3CU);
        if (!ctx || !ctx->Dev || (flags & 0x08U)) return STATUS_INVALID_PARAMETER;

        O1GPU_WDDM_SUBMIT_PKT pkt;
        o1d_memcpy(&pkt, rawPriv, sizeof(pkt));

        PVOID pDoneEvt = NULL;
        if (pkt.done_event_handle != 0ULL && ctx->Dev->Process) {
            __attribute__((aligned(16))) uint8_t apc[64];
            o1d_memzero(apc, sizeof(apc));
            KeStackAttachProcess(ctx->Dev->Process, apc);
            NTSTATUS est = ObReferenceObjectByHandle(
                (HANDLE)(uintptr_t)pkt.done_event_handle, 2U /* EVENT_MODIFY_STATE */,
                ExEventObjectType, 1 /* UserMode */, &pDoneEvt, NULL);
            KeUnstackDetachProcess(apc);
            if (!NT_SUCCESS(est)) pDoneEvt = NULL;
        }

        o1d_memzero(rawPriv, 0x130U);
        O1W_DMA_PRIV *priv = (O1W_DMA_PRIV *)rawPriv;
        priv->Flags   = O1GW_DMA_FLAG_MALI_CSF | 0x08U;
        priv->Dev     = ctx->Dev;
        priv->Ctx     = ctx;
        priv->FenceId = fenceId;

        O1GW_MALI_DMA_WORK *work = (O1GW_MALI_DMA_WORK *)(rawPriv + O1GW_MALI_WORK_OFF);
        o1d_memcpy(&work->pkt, &pkt, sizeof(pkt));
        work->pDoneEvt = pDoneEvt;

        ga->base.SubmitVirtCount++;
        o1w_enqueue_dma(&ga->base, nodeIdx, priv);
        return STATUS_SUCCESS;
    }

    if (ga->maliHw && ga->ScvMissCount < 16U && rawPriv) {
        ga->ScvMissCount++;
        o1g_wddm_log(ga->maliHw, "SCV_MISS",
                     ((uint64_t)privSz << 32) | dmaSz,
                     *(const uint32_t *)rawPriv);
    }

    return o1w_SubmitCommandVirtual(hAdapter, pSub);
}

static NTSTATUS o1gw_CalibrateGpuClock(PVOID hAdapter, ULONG Node, ULONG Engine, PVOID pClk) {
    (void)Node; (void)Engine;
    O1GW_ADAPTER *ga = (O1GW_ADAPTER *)hAdapter;
    if (!ga || !pClk) return STATUS_INVALID_PARAMETER;
    LARGE_INTEGER freq; freq.QuadPart = 0;
    LARGE_INTEGER now = KeQueryPerformanceCounter(&freq);
    uint64_t gpuFreq = (uint64_t)freq.QuadPart;
    uint64_t gpuTs   = (uint64_t)now.QuadPart;
    if (ga->maliHw) (void)o1g_wddm_get_hw_clock(ga->maliHw, &gpuFreq, &gpuTs);
    *(uint64_t *)((uint8_t *)pClk + 0x00U) = gpuFreq;
    *(uint64_t *)((uint8_t *)pClk + 0x08U) = gpuTs;
    *(uint64_t *)((uint8_t *)pClk + 0x10U) = (uint64_t)now.QuadPart;
    return STATUS_SUCCESS;
}

static BOOLEAN  o1gw_InterruptRoutine(PVOID Ctx, ULONG MsgNum) { (void)Ctx; (void)MsgNum; return 0U; }
static void     o1gw_DpcRoutine(PVOID Ctx) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Ctx;
    if (a && a->DxgkIf.DxgkCbNotifyDpc) a->DxgkIf.DxgkCbNotifyDpc(a->DxgkIf.DeviceHandle);
}
static void     o1gw_ResetDevice(PVOID Ctx) { (void)Ctx; }
static void     o1gw_Unload(void) {}
static NTSTATUS o1gw_StubSuccess1(PVOID a) { (void)a; return STATUS_SUCCESS; }
static NTSTATUS o1gw_StubSuccess2(PVOID a, PVOID b) { (void)a; (void)b; return STATUS_SUCCESS; }
static NTSTATUS o1gw_StubSuccess3(PVOID a, PVOID b, PVOID c) { (void)a; (void)b; (void)c; return STATUS_SUCCESS; }
static NTSTATUS o1gw_StubNotSupp2(PVOID a, const PVOID b) { (void)a; (void)b; return STATUS_NOT_SUPPORTED; }
static NTSTATUS o1gw_StubNotSupp3(PVOID a, PVOID b, PVOID c) { (void)a; (void)b; (void)c; return STATUS_NOT_SUPPORTED; }
static NTSTATUS o1gw_FormatHistoryBuffer(HANDLE hCtx, PVOID pArg) { (void)hCtx; return pArg ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER; }

/* =========================================================================
 * Static Const WDDM 2.5 Dispatch Table (Exact BasicRender.sys Render-Only Set)
 * ========================================================================= */

static const O1W_DRIVER_INIT_DATA g_o1gw_init_proto = {
    .Version                                = DXGKDDI_INTERFACE_VERSION_WDDM2_5,
    .DxgkDdiAddDevice                       = (void *)o1gw_AddDevice,
    .DxgkDdiStartDevice                     = (void *)o1gw_StartDevice,
    .DxgkDdiStopDevice                      = (void *)o1gw_StopDevice,
    .DxgkDdiRemoveDevice                    = (void *)o1gw_RemoveDevice,
    .DxgkDdiDispatchIoRequest               = (void *)o1gw_StubNotSupp3,
    .DxgkDdiInterruptRoutine                = (void *)o1gw_InterruptRoutine,
    .DxgkDdiDpcRoutine                      = (void *)o1gw_DpcRoutine,
    .DxgkDdiQueryChildRelations             = (void *)o1gw_StubSuccess3,
    .DxgkDdiQueryChildStatus                = (void *)o1gw_StubNotSupp3,
    .DxgkDdiQueryDeviceDescriptor           = (void *)o1gw_StubNotSupp3,
    .DxgkDdiSetPowerState                   = (void *)o1gw_StubSuccess3,
    .DxgkDdiResetDevice                     = (void *)o1gw_ResetDevice,
    .DxgkDdiUnload                          = (void *)o1gw_Unload,
    .DxgkDdiQueryInterface                  = (void *)o1gw_StubNotSupp2,
    .DxgkDdiQueryAdapterInfo                = (void *)o1gw_QueryAdapterInfo,
    .DxgkDdiCreateDevice                    = (void *)o1gw_CreateDevice,
    .DxgkDdiCreateAllocation                = (void *)o1gw_CreateAllocation,
    .DxgkDdiDestroyAllocation               = (void *)o1w_DestroyAllocation,
    .DxgkDdiDescribeAllocation              = (void *)o1w_DescribeAllocation,
    .DxgkDdiGetStandardAllocationDriverData = (void *)o1w_GetStandardAllocationDriverData,
    .DxgkDdiPatch                           = (void *)o1w_Patch,
    .DxgkDdiSubmitCommand                   = (void *)o1w_SubmitCommand,
    .DxgkDdiPreemptCommand                  = (void *)o1w_PreemptCommand,
    .DxgkDdiBuildPagingBuffer               = (void *)o1w_BuildPagingBuffer,
    .DxgkDdiResetFromTimeout                = (void *)o1w_ResetFromTimeout,
    .DxgkDdiRestartFromTimeout              = (void *)o1gw_StubSuccess1,
    .DxgkDdiEscape                          = (void *)o1gw_Escape,
    .DxgkDdiCollectDbgInfo                  = (void *)o1gw_StubSuccess2,
    .DxgkDdiQueryCurrentFence               = (void *)o1w_QueryCurrentFence,
    .DxgkDdiControlInterrupt                = (void *)o1gw_StubSuccess3,
    .DxgkDdiDestroyDevice                   = (void *)o1gw_DestroyDevice,
    .DxgkDdiOpenAllocation                  = (void *)o1w_OpenAllocation,
    .DxgkDdiCloseAllocation                 = (void *)o1w_CloseAllocation,
    .DxgkDdiRender                          = (void *)o1gw_Render,
    .DxgkDdiPresent                         = (void *)o1gw_Present,
    .DxgkDdiCreateContext                   = (void *)o1gw_CreateContext,
    .DxgkDdiDestroyContext                  = (void *)o1w_DestroyContext,
    .DxgkDdiRenderKm                        = (void *)o1gw_StubSuccess2,
    .DxgkDdiQueryDependentEngineGroup       = (void *)o1w_QueryDependentEngineGroup,
    .DxgkDdiQueryEngineStatus               = (void *)o1w_QueryEngineStatus,
    .DxgkDdiResetEngine                     = (void *)o1w_ResetEngine,
    .DxgkDdiCancelCommand                   = (void *)o1gw_CancelCommand,
    .DxgkDdiGetNodeMetadata                 = (void *)o1gw_GetNodeMetadata,
    .DxgkDdiCalibrateGpuClock               = (void *)o1gw_CalibrateGpuClock,
    .DxgkDdiFormatHistoryBuffer             = (void *)o1gw_FormatHistoryBuffer,
    .DxgkDdiSubmitCommandVirtual            = (void *)o1gw_SubmitCommandVirtual,
    .DxgkDdiSetRootPageTable                = (void *)o1gw_SetRootPageTable,
    .DxgkDdiGetRootPageTableSize            = (void *)o1gw_GetRootPageTableSize,
    .DxgkDdiCreateProcess                   = (void *)o1w_CreateProcess,
    .DxgkDdiDestroyProcess                  = (void *)o1gw_StubSuccess2,
    .DxgkDdiSetStablePowerState             = (void *)o1w_SetStablePowerState,
    .DxgkDdiCreateProtectedSession          = (void *)o1w_CreateProtectedSession,
    .DxgkDdiDestroyProtectedSession         = (void *)o1gw_StubSuccess2,
    .DxgkDdiSetVirtualMachineData           = (void *)o1gw_StubSuccess2,
    .DxgkDdiBeginExclusiveAccess            = (void *)o1gw_StubSuccess2,
    .DxgkDdiEndExclusiveAccess              = (void *)o1gw_StubSuccess2,
};

typedef NTSTATUS (*PFN_DXGK_INIT_FULL)(PVOID DriverObject, PUNICODE_STRING RegistryPath, O1W_DRIVER_INIT_DATA *InitData);

static NTSTATUS o1gw_query_dxgk_init(PVOID devObj, ULONG ioctl, PFN_DXGK_INIT_FULL *outFn) {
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
    st = o1gw_query_dxgk_init(devObj, IOCTL_VIDEO_DDI_INITIALIZE_FULL, &pfnInit);
    if (st == STATUS_INVALID_DEVICE_REQUEST) {
        st = o1gw_query_dxgk_init(devObj, IOCTL_VIDEO_DDI_INITIALIZE_LEGACY, &pfnInit);
    }
    if (fileObj) ObDereferenceObject(fileObj);
    if (!NT_SUCCESS(st) || !pfnInit) return NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st;

    O1W_DRIVER_INIT_DATA init;
    o1d_memcpy(&init, &g_o1gw_init_proto, sizeof(init));
    return pfnInit(DriverObject, RegistryPath, &init);
}

#endif /* !O1GPU_HOST_TEST */
