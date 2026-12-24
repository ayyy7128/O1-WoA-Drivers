/*
 * o1disp_wddm25_render.h - Full WDDM 2.5 BasicRender-ABI Render Engine & Flip Worker Thread
 *                          for jinghu (Xiaomi Pad 7 Ultra / XRING O1) Native HDR10 Driver
 */

#ifndef O1DISP_WDDM25_RENDER_H
#define O1DISP_WDDM25_RENDER_H

#include "o1disp_wddm25_types.h"

#ifndef O1DISP_HOST_TEST

/* =========================================================================
 * Internal DMA Command Packets (Embedded in DmaBuffer / Context CmdRing)
 * ========================================================================= */

#define O1W_CMD_BLT  1U
#define O1W_CMD_SYNC 2U

typedef struct _O1W_CMD_HDR {
    uint64_t Magic;    /* +0x00 */
    uint32_t Type;     /* +0x08: 1=BLT, 2=SYNC */
    uint32_t Size;     /* +0x0C: byte size of this command */
} O1W_CMD_HDR;

typedef struct _O1W_SYNC_CMD {
    O1W_CMD_HDR Hdr;       /* +0x00 (16B) */
    PVOID       pStartEvt; /* +0x10 */
    PVOID       pDoneEvt;  /* +0x18 */
    ULONG       Started;   /* +0x20 */
    ULONG       Pad;       /* +0x24 */
} O1W_SYNC_CMD;
_Static_assert(sizeof(O1W_SYNC_CMD) == 40, "O1W_SYNC_CMD == 40B");

typedef struct _O1W_BLT_CMD {
    O1W_CMD_HDR Hdr;       /* +0x00 (16B) */
    O1W_ALLOC  *SrcAlloc;  /* +0x10 */
    O1W_ALLOC  *DstAlloc;  /* +0x18 */
    O1W_CONTEXT *Ctx;      /* +0x20 */
    uint64_t    SrcVaOpt;  /* +0x28 */
    uint64_t    DstVaOpt;  /* +0x30 */
    ULONG       Flags;     /* +0x38 */
    ULONG       Color;     /* +0x3C */
    RECT        DstRect;   /* +0x40 */
    RECT        SrcRect;   /* +0x50 */
    ULONG       SubRectCnt;/* +0x60 */
    BOOLEAN     PoolRects; /* +0x64 */
    UCHAR       Pad[3];    /* +0x65 */
    RECT       *SubRects;  /* +0x68 */
} O1W_BLT_CMD;
_Static_assert(sizeof(O1W_BLT_CMD) == 0x70, "O1W_BLT_CMD == 0x70");

/* =========================================================================
 * Object-Manager Event & Handle Lookup Helpers
 * ========================================================================= */

static NTSTATUS o1w_create_kernel_event(PVOID *out_evt) {
    *out_evt = NULL;
    OBJECT_ATTRIBUTES oa;
    o1d_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.Attributes = 0x00000200U; /* OBJ_KERNEL_HANDLE */
    HANDLE hEvt = NULL;
    NTSTATUS st = ZwCreateEvent(&hEvt, 0x001F0003U /* EVENT_ALL_ACCESS */, &oa, 0 /* NotificationEvent */, 0);
    if (!NT_SUCCESS(st) || !hEvt) return NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st;
    PVOID pEvt = NULL;
    st = ObReferenceObjectByHandle(hEvt, 0x001F0003U, ExEventObjectType, 0 /* KernelMode */, &pEvt, NULL);
    (void)ZwClose(hEvt);
    if (!NT_SUCCESS(st) || !pEvt) return NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st;
    *out_evt = pEvt;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_open_primary_events(O1W_ALLOC *al, HANDLE *h0_out, HANDLE *h1_out) {
    if (!al || !(al->Priv.AllocFlags & O1W_ALLOC_FLAG_SHARED_PRIMARY) || !al->PrimaryEvt0 || !al->PrimaryEvt1) {
        return STATUS_INVALID_PARAMETER;
    }
    HANDLE h0 = NULL, h1 = NULL;
    NTSTATUS st = ObOpenObjectByPointer(al->PrimaryEvt0, 0x80U, NULL, 0x00100002U, ExEventObjectType, 1 /* UserMode */, &h0);
    if (!NT_SUCCESS(st)) return st;
    st = ObOpenObjectByPointer(al->PrimaryEvt1, 0x80U, NULL, 0x00100002U, ExEventObjectType, 1 /* UserMode */, &h1);
    if (!NT_SUCCESS(st)) {
        (void)ZwClose(h0);
        return st;
    }
    *h0_out = h0;
    *h1_out = h1;
    return STATUS_SUCCESS;
}

static void o1w_alloc_free_events(O1W_ALLOC *al) {
    if (!al) return;
    if (al->PrimaryEvt0) { ObDereferenceObject(al->PrimaryEvt0); al->PrimaryEvt0 = NULL; }
    if (al->PrimaryEvt1) { ObDereferenceObject(al->PrimaryEvt1); al->PrimaryEvt1 = NULL; }
}

static PVOID o1w_acquire_handle(O1W_ADAPTER *a, ULONG hObj, ULONG devSpecific, DXGKARGCB_RELEASEHANDLEDATA *rel) {
    if (!a || !a->DxgkIf.DxgkCbAcquireHandleData || !rel) return NULL;
    DXGKARGCB_GETHANDLEDATA ghd;
    ghd.hObject = hObj;
    ghd.Type    = 1U; /* DXGK_HANDLE_ALLOCATION */
    ghd.Flags   = devSpecific ? 1U : 0U;
    o1d_memzero(rel, sizeof(*rel));
    rel->Type = 1U;
    return a->DxgkIf.DxgkCbAcquireHandleData(&ghd, rel);
}

static void o1w_release_handle(O1W_ADAPTER *a, DXGKARGCB_RELEASEHANDLEDATA rel) {
    if (a && a->DxgkIf.DxgkCbReleaseHandleData && rel.ReleaseHandle) {
        a->DxgkIf.DxgkCbReleaseHandleData(rel);
    }
}

/* =========================================================================
 * Allocation, Device, Context & Paging Buffer DDIs (Exact BasicRender ABI)
 * ========================================================================= */

static NTSTATUS o1w_CreateDevice(PVOID hAdapter, PVOID pCreateDevice) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pCreateDevice) return STATUS_INVALID_PARAMETER;
    O1W_DEVICE *dev = (O1W_DEVICE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1W_DEVICE), O1W_POOL_TAG);
    if (!dev) return STATUS_NO_MEMORY;
    o1d_memzero(dev, sizeof(*dev));
    dev->Adapter    = a;
    dev->DxgkHandle = *(HANDLE *)pCreateDevice;
    dev->Flags      = *(ULONG *)((uint8_t *)pCreateDevice + 0x08U);
    dev->Process    = PsGetCurrentProcess();
    if (dev->Process) ObfReferenceObject(dev->Process);
    *(HANDLE *)pCreateDevice = (HANDLE)dev;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_DestroyDevice(PVOID hDevice) {
    O1W_DEVICE *dev = (O1W_DEVICE *)hDevice;
    if (dev) {
        if (dev->Process) { ObDereferenceObject(dev->Process); dev->Process = NULL; }
        ExFreePoolWithTag(dev, O1W_POOL_TAG);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_unmap_alloc_va(O1W_ALLOC *al) {
    if (!al) return STATUS_SUCCESS;
    O1W_ADAPTER *a = al->Adapter;
    if (a) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->DispLock);
        al->Unmapping = 1U;
        if (a->ActivePrimaryAlloc == al) a->ActivePrimaryAlloc = NULL;
        BOOLEAN waitPin = (al->PinCount > 0) ? 1U : 0U;
        if (waitPin) KeResetEvent(al->UnmapReadyEvent);
        KeReleaseSpinLock(&a->DispLock, irql);
        if (waitPin) {
            (void)KeWaitForSingleObject(al->UnmapReadyEvent, 0, 0, 0, NULL);
        }
    }
    if (al->SysVa) {
        if (al->LockedMdl) MmUnmapLockedPages(al->SysVa, al->LockedMdl);
        al->SysVa = NULL;
    }
    if (al->PagesLocked && al->LockedMdl) {
        MmUnlockPages(al->LockedMdl);
        al->PagesLocked = 0U;
    }
    if (al->LockedMdl) {
        IoFreeMdl(al->LockedMdl);
        al->LockedMdl = NULL;
    }
    al->Unmapping = 0U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_map_alloc_mdl(O1W_ALLOC *al, O1W_MDL *mdl) {
    if (!al || !mdl) return STATUS_SUCCESS;
    if (!mdl->Process) {
        if (mdl->MdlFlags & 0x05U) {
            al->SysVa = (uint8_t *)mdl->MappedSystemVa;
        } else {
            al->SysVa = (uint8_t *)MmMapLockedPagesSpecifyCache(mdl, 0 /* KernelMode */, 1 /* MmCached */, NULL, 0, 0x40000020U);
        }
        return STATUS_SUCCESS;
    }
    __attribute__((aligned(16))) uint8_t apc[64];
    o1d_memzero(apc, sizeof(apc));
    KeStackAttachProcess(mdl->Process, apc);
    uint8_t *va = (uint8_t *)mdl->StartVa + mdl->ByteOffset;
    O1W_MDL *newMdl = (O1W_MDL *)IoAllocateMdl(va, mdl->ByteCount, 0, 0, NULL);
    al->LockedMdl = newMdl;
    if (newMdl) {
        MmProbeAndLockPages(newMdl, 1 /* UserMode */, 2 /* IoModifyAccess */);
        al->PagesLocked = 1U;
        al->SysVa = (uint8_t *)MmMapLockedPagesSpecifyCache(newMdl, 0, 1, NULL, 0, 0x40000020U);
    }
    KeUnstackDetachProcess(apc);
    if (!al->SysVa) (void)o1w_unmap_alloc_va(al);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_CreateAllocation(PVOID hAdapter, PVOID pCreateAlloc) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pCreateAlloc) return STATUS_INVALID_PARAMETER;
    uint8_t *arg = (uint8_t *)pCreateAlloc;
    ULONG privResSz = *(ULONG *)(arg + 0x08U);
    ULONG numAlloc  = *(ULONG *)(arg + 0x0CU);
    uint8_t *arr    = *(uint8_t **)(arg + 0x10U);
    if (privResSz != 0U || numAlloc == 0U || !arr) return STATUS_INVALID_PARAMETER;

    for (ULONG i = 0U; i < numAlloc; ++i) {
        uint8_t *info = arr + (size_t)i * 0x58U;
        const O1W_ALLOC_PRIV *inPriv = *(const O1W_ALLOC_PRIV **)(info + 0x00U);
        ULONG inPrivSz = *(ULONG *)(info + 0x08U);
        if (!inPriv || inPrivSz != sizeof(O1W_ALLOC_PRIV) || !o1w_validate_alloc_priv(inPriv)) {
            return STATUS_INVALID_PARAMETER;
        }
        O1W_ALLOC *al = (O1W_ALLOC *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1W_ALLOC), O1W_POOL_TAG);
        if (!al) return STATUS_NO_MEMORY;
        o1d_memzero(al, sizeof(*al));
        o1d_memcpy(&al->Priv, inPriv, sizeof(O1W_ALLOC_PRIV));
        al->Adapter = a;
        KeInitializeEvent(al->UnmapReadyEvent, 0 /* NotificationEvent */, 1);

        if (al->Priv.AllocFlags & O1W_ALLOC_FLAG_SHARED_PRIMARY) {
            NTSTATUS st = o1w_create_kernel_event(&al->PrimaryEvt0);
            if (NT_SUCCESS(st)) st = o1w_create_kernel_event(&al->PrimaryEvt1);
            if (!NT_SUCCESS(st)) {
                o1w_alloc_free_events(al);
                ExFreePoolWithTag(al, O1W_POOL_TAG);
                return st;
            }
        } else if (al->Priv.AllocFlags & O1W_ALLOC_FLAG_EXT_EVENTS) {
            NTSTATUS st = ObReferenceObjectByHandle((HANDLE)(uintptr_t)al->Priv.UserEvent0, 2U, ExEventObjectType, 1, &al->PrimaryEvt0, NULL);
            if (NT_SUCCESS(st)) {
                st = ObReferenceObjectByHandle((HANDLE)(uintptr_t)al->Priv.UserEvent1, 2U, ExEventObjectType, 1, &al->PrimaryEvt1, NULL);
            }
            if (!NT_SUCCESS(st)) {
                o1w_alloc_free_events(al);
                ExFreePoolWithTag(al, O1W_POOL_TAG);
                return STATUS_INVALID_PARAMETER;
            }
        }

        al->Priv.AllocFlags |= O1W_ALLOC_FLAG_KMD_VALIDATED;

        /* Fill exact 88-byte (0x58) DXGK_ALLOCATIONINFO matching BasicRender.sys 0x140002ac0..0x140002b5c */
        *(ULONG *)(info + 0x0CU)    = 0x1000U;                       /* Alignment */
        *(uint64_t *)(info + 0x10U) = (uint64_t)al->Priv.Size;       /* Size */
        *(uint64_t *)(info + 0x18U) = 0ULL;                          /* PitchAlignedSize */
        *(ULONG *)(info + 0x20U)    = 0U;                            /* HintedBank */
        *(ULONG *)(info + 0x24U)    = 1U;                            /* PreferredSegment = 1 */
        *(ULONG *)(info + 0x28U)    = 1U;                            /* SupportedReadSegmentSet = 1 */
        *(ULONG *)(info + 0x2CU)    = 1U;                            /* SupportedWriteSegmentSet = 1 */
        *(ULONG *)(info + 0x30U)    = 0U;                            /* EvictionSegmentSet */
        *(ULONG *)(info + 0x34U)    = 0U;                            /* PhysicalAdapterIndex */
        *(HANDLE *)(info + 0x38U)   = (HANDLE)al;                    /* hAllocation */
        ULONG aflags = 0x01U; /* CpuVisible */
        if ((inPriv->AllocFlags & O1W_ALLOC_FLAG_UNCACHED_MASK) == 0U) aflags |= 0x04U; /* Cached */
        if (al->Priv.AllocFlags & O1W_ALLOC_FLAG_HISTORY_BUF) aflags |= 0x4000U;
        *(ULONG *)(info + 0x40U)    = aflags;
        *(PVOID *)(info + 0x48U)    = NULL;
        *(ULONG *)(info + 0x50U)    = (al->Priv.AllocFlags & 0x11U) ? 0xA0000000U : 0x78000000U;
        *(ULONG *)(info + 0x54U)    = 0U;
        a->AllocCount++;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_DestroyAllocation(PVOID hAdapter, const PVOID pDestroyAlloc) {
    (void)hAdapter;
    if (!pDestroyAlloc) return STATUS_SUCCESS;
    const uint8_t *arg = (const uint8_t *)pDestroyAlloc;
    ULONG num = *(const ULONG *)(arg + 0x00U);
    O1W_ALLOC *const *list = *(O1W_ALLOC *const **)(arg + 0x08U);
    for (ULONG i = 0U; i < num; ++i) {
        O1W_ALLOC *al = list[i];
        if (!al) continue;
        (void)o1w_unmap_alloc_va(al);
        o1w_alloc_free_events(al);
        ExFreePoolWithTag(al, O1W_POOL_TAG);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_DescribeAllocation(PVOID hAdapter, PVOID pDesc) {
    (void)hAdapter;
    if (!pDesc) return STATUS_INVALID_PARAMETER;
    uint8_t *arg = (uint8_t *)pDesc;
    O1W_ALLOC *al = *(O1W_ALLOC **)(arg + 0x00U);
    if (!al) return STATUS_INVALID_PARAMETER;
    ULONG flags = *(ULONG *)(arg + 0x28U);
    if ((flags & 1U) && (al->Priv.AllocFlags & O1W_ALLOC_FLAG_ROTATED) &&
        (al->Priv.Rotation == 2U || al->Priv.Rotation == 4U)) {
        *(ULONG *)(arg + 0x08U) = al->Priv.Height;
        *(ULONG *)(arg + 0x0CU) = al->Priv.Width;
    } else {
        *(ULONG *)(arg + 0x08U) = al->Priv.Width;
        *(ULONG *)(arg + 0x0CU) = al->Priv.Height;
    }
    if (flags & 1U) *(ULONG *)(arg + 0x2CU) = al->Priv.Rotation;
    *(ULONG *)(arg + 0x10U) = o1w_dxgi_to_d3dfmt(al->Priv.DxgiFormat);
    if (al->Priv.AllocFlags & 0x11U) {
        *(ULONG *)(arg + 0x1CU) = al->Priv.RefreshNum;
        *(ULONG *)(arg + 0x20U) = al->Priv.RefreshDen;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_OpenAllocation(PVOID hDevice, const PVOID pOpen) {
    O1W_DEVICE *dev = (O1W_DEVICE *)hDevice;
    if (!dev || !dev->Adapter || !pOpen) return STATUS_INVALID_PARAMETER;
    uint8_t *arg = (uint8_t *)pOpen;
    ULONG num    = *(ULONG *)(arg + 0x00U);
    uint8_t *arr = *(uint8_t **)(arg + 0x08U);
    ULONG flags  = *(ULONG *)(arg + 0x1CU);

    for (ULONG i = 0U; i < num; ++i) {
        uint8_t *entry = arr + (size_t)i * 0x20U;
        O1W_OPEN_ALLOC *oa = (O1W_OPEN_ALLOC *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1W_OPEN_ALLOC), O1W_POOL_TAG);
        if (!oa) return STATUS_NO_MEMORY;
        o1d_memzero(oa, sizeof(*oa));
        oa->Dev        = dev;
        oa->DxgkHandle = *(ULONG *)(entry + 0x00U);
        DXGKARGCB_RELEASEHANDLEDATA rel;
        oa->Alloc = (O1W_ALLOC *)o1w_acquire_handle(dev->Adapter, oa->DxgkHandle, 0U, &rel);
        if (!oa->Alloc) {
            o1w_release_handle(dev->Adapter, rel);
            ExFreePoolWithTag(oa, O1W_POOL_TAG);
            return STATUS_NO_MEMORY;
        }
        if (flags & 1U) oa->CreatedFlag  = 1U;
        if (flags & 2U) oa->ReadOnlyFlag = 1U;
        *(uint64_t *)(arg + 0x28U) = 0ULL;
        *(ULONG *)(arg + 0x30U)    = oa->Alloc->Priv.Pitch;
        o1w_release_handle(dev->Adapter, rel);
        *(HANDLE *)(entry + 0x18U) = (HANDLE)oa;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_CloseAllocation(PVOID hDevice, const PVOID pClose) {
    (void)hDevice;
    if (!pClose) return STATUS_SUCCESS;
    const uint8_t *arg = (const uint8_t *)pClose;
    ULONG num = *(const ULONG *)(arg + 0x00U);
    PVOID *list = *(PVOID **)(arg + 0x08U);
    for (ULONG i = 0U; i < num; ++i) {
        if (list[i]) ExFreePoolWithTag(list[i], O1W_POOL_TAG);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_GetStandardAllocationDriverData(PVOID hAdapter, PVOID pStd) {
    (void)hAdapter;
    if (!pStd) return STATUS_INVALID_PARAMETER;
    uint8_t *arg = (uint8_t *)pStd;
    O1W_ALLOC_PRIV *outPriv = *(O1W_ALLOC_PRIV **)(arg + 0x10U);
    if (!outPriv) {
        *(ULONG *)(arg + 0x18U) = sizeof(O1W_ALLOC_PRIV);
        return STATUS_SUCCESS;
    }
    ULONG stype = *(ULONG *)(arg + 0x00U);
    uint8_t *sd = *(uint8_t **)(arg + 0x08U);
    if (!sd) return STATUS_INVALID_PARAMETER;
    ULONG pitch = 0U;
    int ok = 0;
    if (stype == 1U) {
        ok = o1w_fill_std_alloc(1U, *(ULONG *)(sd+0), *(ULONG *)(sd+4), *(ULONG *)(sd+8),
                                *(ULONG *)(sd+12), *(ULONG *)(sd+16), *(ULONG *)(sd+20), 0U, outPriv, &pitch);
    } else if (stype == 2U) {
        ok = o1w_fill_std_alloc(2U, *(ULONG *)(sd+0), *(ULONG *)(sd+4), *(ULONG *)(sd+8), 0U, 0U, 0U, 0U, outPriv, &pitch);
        if (ok) *(ULONG *)(sd + 12) = pitch;
    } else if (stype == 3U) {
        ok = o1w_fill_std_alloc(3U, *(ULONG *)(sd+0), *(ULONG *)(sd+4), 0U, 0U, 0U, 0U, 0U, outPriv, &pitch);
        if (ok) *(ULONG *)(sd + 8) = pitch;
    } else if (stype == 4U) {
        ok = o1w_fill_std_alloc(4U, *(ULONG *)(sd+0), *(ULONG *)(sd+4), *(ULONG *)(sd+8), 0U, 0U, 0U, *(ULONG *)(sd+12), outPriv, &pitch);
        if (ok) *(ULONG *)(sd + 20) = pitch;
    }
    return ok ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

static NTSTATUS o1w_BuildPagingBuffer(PVOID hAdapter, PVOID pPaging) {
    (void)hAdapter;
    if (!pPaging) return STATUS_INVALID_PARAMETER;
    uint8_t *arg = (uint8_t *)pPaging;
    O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV **)(arg + 0x10U);
    if (priv) {
        o1d_memzero(priv, sizeof(*priv));
        priv->CmdBuf = *(PVOID *)(arg + 0x00U);
        priv->Flags  = 0x04U; /* Paging */
    }
    ULONG op = *(ULONG *)(arg + 0x1CU);
    if (op == O1W_PAGING_MAP_APERTURE) {
        O1W_ALLOC *al = *(O1W_ALLOC **)(arg + 0x30U);
        O1W_MDL  *mdl = *(O1W_MDL **)(arg + 0x50U);
        if (al && mdl) return o1w_map_alloc_mdl(al, mdl);
    } else if (op == O1W_PAGING_UNMAP_APERTURE) {
        O1W_ALLOC *al = *(O1W_ALLOC **)(arg + 0x30U);
        if (al) return o1w_unmap_alloc_va(al);
    }
    return STATUS_SUCCESS;
}

/* =========================================================================
 * Context, Process, ProtectedSession, NodeMetadata & Clock DDIs
 * ========================================================================= */

static NTSTATUS o1w_ctx_ensure_ring(O1W_CONTEXT *ctx) {
    if (!ctx) return STATUS_INVALID_PARAMETER;
    if (ctx->CmdRing) return STATUS_SUCCESS;
    uint8_t *ring = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, O1W_CMD_RING_SIZE, O1W_POOL_TAG);
    if (!ring) return STATUS_NO_MEMORY;
    o1d_memzero(ring, O1W_CMD_RING_SIZE);
    ctx->CmdRing     = ring;
    ctx->CmdRingSize = O1W_CMD_RING_SIZE;
    ctx->CmdRingPos  = 0U;
    return STATUS_SUCCESS;
}

static void o1w_ctx_cleanup(O1W_CONTEXT *ctx) {
    if (!ctx) return;
    for (ULONG i = 0U; i < ctx->EvtCount && i < O1W_MAX_CTX_EVENTS; ++i) {
        if (ctx->StartEvts[i]) { ObDereferenceObject(ctx->StartEvts[i]); ctx->StartEvts[i] = NULL; }
        if (ctx->DoneEvts[i])  { ObDereferenceObject(ctx->DoneEvts[i]);  ctx->DoneEvts[i]  = NULL; }
    }
    ctx->EvtCount = 0U;
    if (ctx->CmdRing) { ExFreePoolWithTag(ctx->CmdRing, O1W_POOL_TAG); ctx->CmdRing = NULL; }
}

static NTSTATUS o1w_CreateContext(PVOID hDevice, PVOID pCreateCtx) {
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
    ULONG privSz     = *(ULONG *)(arg + 0x20U);

    ULONG listSz = (ctx->Flags & 2U) ? 0x100U : 0x10U;
    *(ULONG *)(arg + 0x24U) = 0x1000U; /* DmaBufferSize */
    *(ULONG *)(arg + 0x28U) = 1U;      /* DmaBufferSegmentSet */
    *(ULONG *)(arg + 0x2CU) = 0x130U;  /* DmaBufferPrivateDataSize */
    *(ULONG *)(arg + 0x30U) = listSz;  /* AllocationListSize */
    *(ULONG *)(arg + 0x34U) = listSz;  /* PatchLocationListSize */
    if (privSz != 0U) {
        *(ULONG *)(arg + 0x3CU) |= 0x06U; /* NoPatchingRequired | DriverManagesResidency */
    }
    *(HANDLE *)(arg + 0x00U) = (HANDLE)ctx;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_DestroyContext(PVOID hContext) {
    O1W_CONTEXT *ctx = (O1W_CONTEXT *)hContext;
    if (ctx) {
        o1w_ctx_cleanup(ctx);
        ExFreePoolWithTag(ctx, O1W_POOL_TAG);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_GetNodeMetadata(PVOID hAdapter, ULONG NodeOrdinal, PVOID pMeta) {
    (void)hAdapter;
    if (!pMeta) return STATUS_INVALID_PARAMETER;
    uint8_t *m = (uint8_t *)pMeta;
    o1d_memzero(m, 0x4AU);
    *(ULONG *)(m + 0x00U) = 1U; /* DXGK_ENGINE_TYPE_3D */
    static const char hx[] = "0123456789ABCDEF";
    WCHAR *name = (WCHAR *)(m + 0x04U);
    name[0]='3'; name[1]='D'; name[2]='N'; name[3]='o'; name[4]='d'; name[5]='e';
    name[6]=(WCHAR)hx[(NodeOrdinal >> 4) & 0xFU];
    name[7]=(WCHAR)hx[NodeOrdinal & 0xFU];
    name[8]=0;
    m[0x49U] = 1U; /* IoMmuSupported = 1 (matches BasicRender.sys 0x140003128) */
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_CalibrateGpuClock(PVOID hAdapter, ULONG Node, ULONG Engine, PVOID pClk) {
    (void)hAdapter; (void)Node; (void)Engine;
    if (!pClk) return STATUS_INVALID_PARAMETER;
    LARGE_INTEGER freq; freq.QuadPart = 0;
    LARGE_INTEGER now = KeQueryPerformanceCounter(&freq);
    *(uint64_t *)((uint8_t *)pClk + 0x00U) = (uint64_t)freq.QuadPart;
    *(uint64_t *)((uint8_t *)pClk + 0x08U) = (uint64_t)now.QuadPart;
    *(uint64_t *)((uint8_t *)pClk + 0x10U) = (uint64_t)now.QuadPart;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_CreateProcess(PVOID hAdapter, PVOID pArg) {
    (void)hAdapter;
    if (pArg) *(PVOID *)((uint8_t *)pArg + 0x08U) = NULL;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_CreateProtectedSession(PVOID hAdapter, PVOID pArg) {
    (void)hAdapter;
    if (pArg) *(uint64_t *)pArg = 0xFEFEFEFEFEFEFEFEULL;
    return STATUS_SUCCESS;
}

static void o1w_SetStablePowerState(PVOID hAdapter, BOOLEAN Enabled) { (void)hAdapter; (void)Enabled; }

/* =========================================================================
 * Command Construction, Render, Present, Escape & Submission DDIs
 * ========================================================================= */

static NTSTATUS o1w_emit_sync_from_handles(O1W_CONTEXT *ctx, HANDLE hStart, HANDLE hDone, PVOID *outBuf, ULONG *outLen) {
    *outBuf = NULL; *outLen = 0U;
    if (!ctx || !NT_SUCCESS(o1w_ctx_ensure_ring(ctx))) return STATUS_INVALID_PARAMETER;
    if (ctx->CmdRingPos + sizeof(O1W_SYNC_CMD) > ctx->CmdRingSize) ctx->CmdRingPos = 0U;
    O1W_SYNC_CMD *cmd = (O1W_SYNC_CMD *)(ctx->CmdRing + ctx->CmdRingPos);
    o1d_memzero(cmd, sizeof(*cmd));
    if (hStart) {
        if (!NT_SUCCESS(ObReferenceObjectByHandle(hStart, 2U, ExEventObjectType, 1, &cmd->pStartEvt, NULL))) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    if (hDone) {
        if (!NT_SUCCESS(ObReferenceObjectByHandle(hDone, 2U, ExEventObjectType, 1, &cmd->pDoneEvt, NULL))) {
            if (cmd->pStartEvt) ObDereferenceObject(cmd->pStartEvt);
            cmd->pStartEvt = NULL;
            return STATUS_INVALID_PARAMETER;
        }
    }
    cmd->Hdr.Type = O1W_CMD_SYNC;
    cmd->Hdr.Size = sizeof(O1W_SYNC_CMD);
    ctx->CmdRingPos += sizeof(O1W_SYNC_CMD);
    *outBuf = cmd;
    *outLen = sizeof(O1W_SYNC_CMD);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_emit_sync_from_index(O1W_CONTEXT *ctx, ULONG idx, PVOID *outBuf, ULONG *outLen) {
    *outBuf = NULL; *outLen = 0U;
    if (!ctx || idx >= ctx->EvtCount || !NT_SUCCESS(o1w_ctx_ensure_ring(ctx))) return STATUS_INVALID_PARAMETER;
    if (ctx->CmdRingPos + sizeof(O1W_SYNC_CMD) > ctx->CmdRingSize) ctx->CmdRingPos = 0U;
    O1W_SYNC_CMD *cmd = (O1W_SYNC_CMD *)(ctx->CmdRing + ctx->CmdRingPos);
    o1d_memzero(cmd, sizeof(*cmd));
    PVOID pS = ctx->StartEvts[idx];
    PVOID pD = ctx->DoneEvts[idx];
    if (pS) {
        if (!NT_SUCCESS(ObReferenceObjectByPointer(pS, 2U, ExEventObjectType, 0))) return STATUS_INVALID_PARAMETER;
        cmd->pStartEvt = pS;
    }
    if (pD) {
        if (!NT_SUCCESS(ObReferenceObjectByPointer(pD, 2U, ExEventObjectType, 0))) {
            if (cmd->pStartEvt) ObDereferenceObject(cmd->pStartEvt);
            cmd->pStartEvt = NULL;
            return STATUS_INVALID_PARAMETER;
        }
        cmd->pDoneEvt = pD;
    }
    cmd->Hdr.Type = O1W_CMD_SYNC;
    cmd->Hdr.Size = sizeof(O1W_SYNC_CMD);
    ctx->CmdRingPos += sizeof(O1W_SYNC_CMD);
    *outBuf = cmd;
    *outLen = sizeof(O1W_SYNC_CMD);
    return STATUS_SUCCESS;
}

static void o1w_enqueue_dma(O1W_ADAPTER *a, ULONG nodeIdx, O1W_DMA_PRIV *priv) {
    if (nodeIdx >= a->NodeCount) nodeIdx = 0U;
    priv->NodeOrdinal = nodeIdx;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->SchedLock);
    o1w_list_push_tail(&a->Nodes[nodeIdx].Queue, &priv->Link);
    KeReleaseSpinLock(&a->SchedLock, irql);
    (void)KeSetEvent(a->SchedWakeEvent, 0, 0);
}

static NTSTATUS o1w_Patch(PVOID hAdapter, const PVOID pPatch) {
    (void)hAdapter;
    if (!pPatch) return STATUS_SUCCESS;
    const uint8_t *arg = (const uint8_t *)pPatch;
    O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV **)(arg + 0x30U);
    if (priv) {
        priv->CmdBuf = *(PVOID *)(arg + 0x18U);
        priv->Flags |= 0x2000U;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_SubmitCommand(PVOID hAdapter, const PVOID pSub) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pSub) return STATUS_INVALID_PARAMETER;
    const uint8_t *arg = (const uint8_t *)pSub;
    ULONG nodeIdx      = *(const ULONG *)(arg + 0x58U);
    O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV *const *)(arg + 0x28U);
    if (!priv) return STATUS_INVALID_PARAMETER;
    uint64_t dmaAddr = *(const uint64_t *)(arg + 0x10U);
    ULONG startOff   = *(const ULONG *)(arg + 0x1CU);
    ULONG endOff     = *(const ULONG *)(arg + 0x20U);
    if (dmaAddr == 0ULL && startOff == 0U && endOff == 0U) {
        priv->StartOff = 0U;
        priv->EndOff   = priv->CmdLen;
        priv->Flags   |= 0x4000U;
    } else {
        priv->StartOff = startOff;
        priv->EndOff   = endOff;
    }
    if ((priv->Flags & 0x08U) == 0U) {
        priv->CurOff = priv->StartOff;
        priv->Flags |= 0x08U;
    }
    priv->FenceId = *(const ULONG *)(arg + 0x3CU);
    a->SubmitCount++;
    o1w_enqueue_dma(a, nodeIdx, priv);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_SubmitCommandVirtual(PVOID hAdapter, const PVOID pSub) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pSub) return STATUS_INVALID_PARAMETER;
    const uint8_t *arg = (const uint8_t *)pSub;
    O1W_CONTEXT *ctx   = *(O1W_CONTEXT *const *)(arg + 0x00U);
    ULONG flags        = *(const ULONG *)(arg + 0x34U);
    if (!ctx || (flags & 0x08U)) return STATUS_INVALID_PARAMETER;

    uint8_t *rawPriv   = *(uint8_t *const *)(arg + 0x18U);
    ULONG privSz       = *(const ULONG *)(arg + 0x24U);
    ULONG fenceId      = *(const ULONG *)(arg + 0x28U);
    ULONG nodeIdx      = *(const ULONG *)(arg + 0x3CU);
    PVOID cmdBuf       = *(PVOID *)(arg + 0x08U);
    ULONG cmdLen       = *(const ULONG *)(arg + 0x10U);
    if (!rawPriv) return STATUS_INVALID_PARAMETER;

    if ((flags & 0x03U) == 0U && (ctx->Flags & 0x0BU) == 0U) {
        if (privSz != 0x118U && privSz != 0x130U) return STATUS_INVALID_PARAMETER;
        NTSTATUS st;
        if (privSz == 0x130U) {
            HANDLE hStart = *(HANDLE *)(rawPriv + 0x120U);
            HANDLE hDone  = *(HANDLE *)(rawPriv + 0x128U);
            __attribute__((aligned(16))) uint8_t apc[64];
            o1d_memzero(apc, sizeof(apc));
            KeStackAttachProcess(ctx->Dev->Process, apc);
            st = o1w_emit_sync_from_handles(ctx, hStart, hDone, &cmdBuf, &cmdLen);
            KeUnstackDetachProcess(apc);
        } else {
            ULONG evtIdx = *(ULONG *)(rawPriv + 0x100U);
            st = o1w_emit_sync_from_index(ctx, evtIdx, &cmdBuf, &cmdLen);
        }
        if (!NT_SUCCESS(st)) {
            ctx->Tainted = 1U;
            for (ULONG i = 0U; i < ctx->EvtCount && i < O1W_MAX_CTX_EVENTS; ++i) {
                if (ctx->StartEvts[i]) (void)KeSetEvent(ctx->StartEvts[i], 0, 0);
            }
            return st;
        }
    } else if ((flags & 0x02U) == 0U) {
        return STATUS_INVALID_PARAMETER;
    }

    O1W_DMA_PRIV *priv = (O1W_DMA_PRIV *)rawPriv;
    if ((flags & 0x02U) == 0U) {
        o1d_memzero(priv, sizeof(*priv));
        priv->CmdBuf = cmdBuf;
        priv->CmdLen = cmdLen;
    } else {
        /* Present via SubmitCommandVirtual keeps CmdBuf set by DxgkDdiPresent */
        if (cmdLen != 0U) priv->CmdLen = cmdLen;
    }
    priv->StartOff = 0U;
    priv->EndOff   = priv->CmdLen;
    priv->CurOff   = 0U;
    priv->Flags   |= 0x08U;
    if (priv->CmdLen == 0U) priv->Flags |= 0x4000U;
    priv->Dev      = ctx->Dev;
    priv->Ctx      = ctx;
    priv->FenceId  = fenceId;
    a->SubmitVirtCount++;
    o1w_enqueue_dma(a, nodeIdx, priv);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_build_user_sync_cmd(O1W_SYNC_CMD *dst, uint8_t *userBuf) {
    if (!dst || !o1w_is_valid_user_va(userBuf, 0x18U)) return STATUS_INVALID_PARAMETER;
    ULONG magic = *(ULONG *)(userBuf + 0x00U);
    ULONG len   = *(ULONG *)(userBuf + 0x04U);
    if (!((magic == O1W_MAGIC_SYNC && len == 0x18U) || (magic == O1W_MAGIC_PRST && len == 0x20U))) {
        return STATUS_INVALID_PARAMETER;
    }
    o1d_memzero(dst, sizeof(*dst));
    HANDLE hStart = *(HANDLE *)(userBuf + 0x08U);
    HANDLE hDone  = *(HANDLE *)(userBuf + 0x10U);
    if (hStart) {
        if (!NT_SUCCESS(ObReferenceObjectByHandle(hStart, 2U, ExEventObjectType, 1, &dst->pStartEvt, NULL))) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    if (hDone) {
        if (!NT_SUCCESS(ObReferenceObjectByHandle(hDone, 2U, ExEventObjectType, 1, &dst->pDoneEvt, NULL))) {
            if (dst->pStartEvt) { ObDereferenceObject(dst->pStartEvt); dst->pStartEvt = NULL; }
            return STATUS_INVALID_PARAMETER;
        }
    }
    *(ULONG *)(userBuf + 0x00U) = O1W_MAGIC_SYAK;
    *(ULONG *)(userBuf + 0x04U) = 8U;
    dst->Hdr.Type = O1W_CMD_SYNC;
    dst->Hdr.Size = sizeof(O1W_SYNC_CMD);
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_Render(PVOID hContext, PVOID pRender) {
    O1W_CONTEXT *ctx = (O1W_CONTEXT *)hContext;
    if (!ctx || !pRender) return STATUS_INVALID_PARAMETER;
    if (ctx->Dev->DeviceStateFlags & 0x10U) return STATUS_DEVICE_REMOVED;
    uint8_t *arg = (uint8_t *)pRender;
    ULONG cmdLen = *(ULONG *)(arg + 0x08U);
    if (cmdLen == 0U) return STATUS_SUCCESS;

    uint8_t *uCmd   = *(uint8_t **)(arg + 0x00U);
    uint8_t *dmaBuf = *(uint8_t **)(arg + 0x10U);
    ULONG dmaSz     = *(ULONG *)(arg + 0x18U);
    O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV **)(arg + 0x20U);
    if (!o1w_is_valid_user_va(uCmd, 8U)) return STATUS_INVALID_PARAMETER;

    ULONG magic = *(ULONG *)(uCmd + 0x00U);
    ULONG ulen  = *(ULONG *)(uCmd + 0x04U);
    if (magic == O1W_MAGIC_OPFE && ulen == 0x18U) {
        ULONG allocCnt = *(ULONG *)(arg + 0x38U);
        uint8_t *allocList = *(uint8_t **)(arg + 0x30U);
        if (allocCnt == 0U || !allocList) return STATUS_INVALID_PARAMETER;
        O1W_OPEN_ALLOC *oa = *(O1W_OPEN_ALLOC **)(allocList + 0x00U);
        if (!oa || !oa->Alloc) return STATUS_INVALID_PARAMETER;
        HANDLE h0 = NULL, h1 = NULL;
        NTSTATUS st = o1w_open_primary_events(oa->Alloc, &h0, &h1);
        if (!NT_SUCCESS(st)) return st;
        *(ULONG *)(uCmd + 0x00U)  = O1W_MAGIC_OFEA;
        *(HANDLE *)(uCmd + 0x08U) = h0;
        *(HANDLE *)(uCmd + 0x10U) = h1;
    } else if (magic == O1W_MAGIC_SYNC) {
        if (dmaSz < sizeof(O1W_SYNC_CMD) || !dmaBuf) return STATUS_NO_MEMORY;
        NTSTATUS st = o1w_build_user_sync_cmd((O1W_SYNC_CMD *)dmaBuf, uCmd);
        if (!NT_SUCCESS(st)) return st;
        *(uint8_t **)(arg + 0x10U) = dmaBuf + sizeof(O1W_SYNC_CMD);
    } else {
        return STATUS_INVALID_PARAMETER;
    }

    if (priv) {
        o1d_memzero(priv, sizeof(*priv));
        priv->CmdBuf = dmaBuf;
        priv->CmdLen = (ULONG)(*(uint8_t **)(arg + 0x10U) - dmaBuf);
        priv->Flags  = 0x01U;
        priv->Dev    = ctx->Dev;
        priv->Ctx    = ctx;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_Present(PVOID hContext, PVOID pPres) {
    O1W_CONTEXT *ctx = (O1W_CONTEXT *)hContext;
    if (!ctx || !pPres) return STATUS_INVALID_PARAMETER;
    uint8_t *arg = (uint8_t *)pPres;
    if (*(PVOID *)(arg + 0xA0U) != NULL || *(ULONG *)(arg + 0x98U) != 0U) return (NTSTATUS)0xC00000F0L;
    if (ctx->Dev->DeviceStateFlags & 0x10U) return STATUS_DEVICE_REMOVED;

    uint8_t *dmaBuf   = *(uint8_t **)(arg + 0x00U);
    ULONG dmaSz       = *(ULONG *)(arg + 0x08U);
    O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV **)(arg + 0x10U);
    uint8_t *alList   = *(uint8_t **)(arg + 0x20U);
    uint8_t *patchOut = *(uint8_t **)(arg + 0x28U);
    ULONG pflags      = *(ULONG *)(arg + 0x6CU);

    O1W_OPEN_ALLOC *srcOa = NULL, *dstOa = NULL;
    uint64_t srcVaOpt = 0ULL, dstVaOpt = 0ULL;
    if (alList) {
        if (patchOut) {
            srcOa = *(O1W_OPEN_ALLOC **)(alList + 0x18U);
            dstOa = *(O1W_OPEN_ALLOC **)(alList + 0x30U);
        } else {
            srcOa = *(O1W_OPEN_ALLOC **)(alList + 0x20U);
            srcVaOpt = *(uint64_t *)(alList + 0x28U);
            dstOa = *(O1W_OPEN_ALLOC **)(alList + 0x40U);
            dstVaOpt = *(uint64_t *)(alList + 0x48U);
        }
    }

    if (pflags & 0x04U) {
        /* Flip flag: record source as active primary and wake flip worker */
        if (srcOa && srcOa->Alloc && ctx->Dev && ctx->Dev->Adapter) {
            O1W_ADAPTER *a = ctx->Dev->Adapter;
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->DispLock);
            a->ActivePrimaryAlloc = srcOa->Alloc;
            a->PendingFlip = 1U;
            KeReleaseSpinLock(&a->DispLock, irql);
            (void)KeSetEvent(a->FlipWakeEvent, 0, 0);
        }
        if (priv) { o1d_memzero(priv, sizeof(*priv)); priv->CmdBuf = dmaBuf; priv->Flags = 0x02U; priv->Dev = ctx->Dev; priv->Ctx = ctx; }
        return STATUS_SUCCESS;
    }

    uint8_t *userPage = (uint8_t *)(ctx->UserSharedPage ? ctx->UserSharedPage : ctx->Dev->UserSharedPage);
    if ((pflags & 0x03U) && dstOa && dstOa->Alloc &&
        (dstOa->Alloc->Priv.AllocFlags & O1W_ALLOC_FLAG_GDI_SURFACE) && userPage &&
        o1w_is_valid_user_va(userPage, 0x20U)) {
        if (dmaSz < sizeof(O1W_SYNC_CMD) || !dmaBuf) return STATUS_NO_MEMORY;
        NTSTATUS st = o1w_build_user_sync_cmd((O1W_SYNC_CMD *)dmaBuf, userPage);
        if (!NT_SUCCESS(st)) return st;
        uint8_t *uInfo = *(uint8_t **)(userPage + 0x18U);
        if (!o1w_is_valid_user_va(uInfo, 0x130U)) return STATUS_INVALID_PARAMETER;
        ULONG uInfoSz = *(ULONG *)(uInfo + 0x00U);
        if (uInfoSz >= 0x138U) {
            *(ULONG *)(uInfo + 0x130U) = pflags;
            *(ULONG *)(uInfo + 0x134U) = *(ULONG *)(arg + 0x38U);
        }
        o1d_memcpy(uInfo + 0x08U, arg + 0x4CU, 16U); /* SrcRect */
        o1d_memcpy(uInfo + 0x18U, arg + 0x3CU, 16U); /* DstRect */
        ULONG nRects = *(ULONG *)(arg + 0x5CU);
        *(ULONG *)(uInfo + 0x28U) = nRects;
        PVOID dstRectBuf = (PVOID)(uInfo + 0x2CU);
        if (nRects > 16U) {
            SIZE_T rsz = (SIZE_T)nRects * sizeof(RECT);
            dstRectBuf = NULL;
            if (!NT_SUCCESS(ZwAllocateVirtualMemory((HANDLE)-1, &dstRectBuf, 0, &rsz, 0x1000U, 0x04U))) {
                return STATUS_NO_MEMORY;
            }
        }
        if (nRects > 0U && *(PVOID *)(arg + 0x60U)) {
            o1d_memcpy(dstRectBuf, *(PVOID *)(arg + 0x60U), (size_t)nRects * sizeof(RECT));
        }
        *(PVOID *)(uInfo + 0x00U)  = dstRectBuf;
        *(ULONG *)(userPage + 0x04U) = (uInfoSz >= 0x138U) ? uInfoSz : 0x130U;
        *(ULONG *)(userPage + 0x00U) = O1W_MAGIC_PRAK;
        if (patchOut) {
            *(ULONG *)(patchOut + 0x00U) = 1U;
            *(ULONG *)(patchOut + 0x04U) = (*(ULONG *)(patchOut + 0x04U) & 0xFF000000U) | 1U;
            *(ULONG *)(patchOut + 0x10U) = 4U;
            *(ULONG *)(patchOut + 0x18U) = 2U;
            *(ULONG *)(patchOut + 0x1CU) = (*(ULONG *)(patchOut + 0x1CU) & 0xFF000000U) | 2U;
            *(ULONG *)(patchOut + 0x28U) = 8U;
            *(uint8_t **)(arg + 0x28U)   = patchOut + 0x30U;
        }
        *(uint8_t **)(arg + 0x00U) = dmaBuf + sizeof(O1W_SYNC_CMD);
    } else {
        ULONG subCnt = *(ULONG *)(arg + 0x5CU);
        ULONG need   = (ULONG)sizeof(O1W_BLT_CMD) + subCnt * (ULONG)sizeof(RECT);
        RECT *poolR  = NULL;
        ULONG cmdSz  = need;
        if (need > dmaSz) {
            if (dmaSz < sizeof(O1W_BLT_CMD)) return STATUS_NO_MEMORY;
            poolR = (RECT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)subCnt * sizeof(RECT), O1W_POOL_TAG);
            if (!poolR) return STATUS_NO_MEMORY;
            cmdSz = (ULONG)sizeof(O1W_BLT_CMD);
        }
        O1W_BLT_CMD *blt = (O1W_BLT_CMD *)dmaBuf;
        o1d_memzero(blt, sizeof(*blt));
        blt->Hdr.Type   = O1W_CMD_BLT;
        blt->Hdr.Size   = cmdSz;
        blt->SrcAlloc   = srcOa ? srcOa->Alloc : NULL;
        blt->DstAlloc   = dstOa ? dstOa->Alloc : NULL;
        blt->Ctx        = ctx;
        blt->SrcVaOpt   = srcVaOpt;
        blt->DstVaOpt   = dstVaOpt;
        blt->Flags      = pflags;
        blt->Color      = *(ULONG *)(arg + 0x38U);
        o1d_memcpy(&blt->DstRect, arg + 0x3CU, sizeof(RECT));
        o1d_memcpy(&blt->SrcRect, arg + 0x4CU, sizeof(RECT));
        blt->SubRectCnt = subCnt;
        blt->PoolRects  = poolR ? 1U : 0U;
        blt->SubRects   = poolR ? poolR : (RECT *)(dmaBuf + sizeof(O1W_BLT_CMD));
        if (subCnt > 0U && *(PVOID *)(arg + 0x60U)) {
            o1d_memcpy(blt->SubRects, *(PVOID *)(arg + 0x60U), (size_t)subCnt * sizeof(RECT));
        }
        if (patchOut) {
            *(ULONG *)(patchOut + 0x00U) = 1U;
            *(ULONG *)(patchOut + 0x18U) = 2U;
            *(uint8_t **)(arg + 0x28U)   = patchOut + 0x30U;
        }
        *(uint8_t **)(arg + 0x00U) = dmaBuf + cmdSz;
    }

    if (priv) {
        o1d_memzero(priv, sizeof(*priv));
        priv->CmdBuf = dmaBuf;
        priv->CmdLen = (ULONG)(*(uint8_t **)(arg + 0x00U) - dmaBuf);
        priv->Flags  = 0x02U;
        priv->Dev    = ctx->Dev;
        priv->Ctx    = ctx;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_Escape(PVOID hAdapter, const PVOID pEsc) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pEsc) return STATUS_INVALID_PARAMETER;
    const uint8_t *arg = (const uint8_t *)pEsc;
    O1W_DEVICE  *dev   = *(O1W_DEVICE  *const *)(arg + 0x00U);
    ULONG        flags = *(const ULONG *)(arg + 0x08U);
    uint8_t     *buf   = *(uint8_t *const *)(arg + 0x10U);
    ULONG        sz    = *(const ULONG *)(arg + 0x18U);
    O1W_CONTEXT *ctx   = *(O1W_CONTEXT *const *)(arg + 0x20U);
    if (!buf || sz < 4U) return STATUS_INVALID_PARAMETER;

    a->EscapeCount++;
    ULONG op = *(ULONG *)(buf + 0x00U);

    if (op == O1W_ESC_SET_DEV_SHARED_PAGE) {
        if (sz != 0x38U || !dev) return STATUS_INVALID_PARAMETER;
        PVOID uVa = *(PVOID *)(buf + 0x10U);
        ULONG uSz = *(ULONG *)(buf + 0x18U);
        if (uSz != 0x1000U || !o1w_is_valid_user_va(uVa, 0x1000U)) return STATUS_INVALID_PARAMETER;
        *(uint64_t *)(buf + 0x1CU) = 1ULL;
        dev->UserSharedPage = uVa;
        dev->UserSharedSize = uSz;
        dev->UserCookie     = *(uint64_t *)(buf + 0x08U);
        ULONG dflg = *(ULONG *)(buf + 0x30U);
        if (dflg & 2U) dev->DeviceStateFlags |= 0x40U;
        if (dflg & 1U) dev->DeviceStateFlags |= 0x20U;
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_QUERY_PREF_NODE) {
        if (sz != 0x10U) return STATUS_INVALID_PARAMETER;
        ULONG n = (a->NodeCount > 1U) ? (1U + (a->NextPrefNode++ % (a->NodeCount - 1U))) : 0U;
        *(ULONG *)(buf + 0x04U) = 0U;
        *(ULONG *)(buf + 0x08U) = n;
        *(ULONG *)(buf + 0x0CU) = 1U;
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_WARP_VERSION) {
        if (sz != 0x08U) return STATUS_INVALID_PARAMETER;
        *(ULONG *)(buf + 0x04U) = 2U;
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_SET_CTX_SHARED_PAGE) {
        if (sz != 0x20U || !ctx) return STATUS_INVALID_PARAMETER;
        PVOID uVa = *(PVOID *)(buf + 0x10U);
        ULONG uSz = *(ULONG *)(buf + 0x18U);
        if (uSz != 0x1000U || !o1w_is_valid_user_va(uVa, 0x1000U)) return STATUS_INVALID_PARAMETER;
        ctx->UserSharedPage = uVa;
        ctx->UserSharedSize = uSz;
        ctx->UserCookie     = *(uint64_t *)(buf + 0x08U);
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_REGISTER_CTX_EVENTS) {
        if (sz != 0x130U || !ctx) return STATUS_INVALID_PARAMETER;
        PVOID uVa = *(PVOID *)(buf + 0x10U);
        ULONG uSz = *(ULONG *)(buf + 0x18U);
        ULONG cnt = *(ULONG *)(buf + 0x1CU);
        if (uSz != 0x1000U || !o1w_is_valid_user_va(uVa, 0x1000U) || cnt > O1W_MAX_CTX_EVENTS) {
            return STATUS_INVALID_PARAMETER;
        }
        ctx->UserSharedPage = uVa;
        ctx->UserSharedSize = uSz;
        ctx->UserCookie     = *(uint64_t *)(buf + 0x08U);
        o1w_ctx_cleanup(ctx);
        const HANDLE *sArr = (const HANDLE *)(buf + 0x20U);
        const HANDLE *dArr = (const HANDLE *)(buf + 0xA0U);
        for (ULONG i = 0U; i < cnt; ++i) {
            NTSTATUS st = ObReferenceObjectByHandle(sArr[i], 2U, ExEventObjectType, 1, &ctx->StartEvts[i], NULL);
            if (!NT_SUCCESS(st)) { ctx->EvtCount = i; o1w_ctx_cleanup(ctx); return st; }
        }
        for (ULONG i = 0U; i < cnt; ++i) {
            NTSTATUS st = ObReferenceObjectByHandle(dArr[i], 2U, ExEventObjectType, 1, &ctx->DoneEvts[i], NULL);
            if (!NT_SUCCESS(st)) { ctx->EvtCount = cnt; o1w_ctx_cleanup(ctx); return st; }
        }
        ctx->EvtCount = cnt;
        NTSTATUS rst = o1w_ctx_ensure_ring(ctx);
        if (!NT_SUCCESS(rst)) return rst;
        *(ULONG *)(buf + 0x128U) = ctx->CmdRingSize;
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_OPEN_PRIMARY_EVENTS) {
        if (sz != 0x18U || !ctx) return STATUS_INVALID_PARAMETER;
        uint8_t *uBuf = *(uint8_t **)(buf + 0x08U);
        ULONG hAlloc  = *(ULONG *)(buf + 0x10U);
        if (!hAlloc || !o1w_is_valid_user_va(uBuf, 0x18U)) return STATUS_INVALID_PARAMETER;
        if (*(ULONG *)(uBuf + 0x00U) != O1W_MAGIC_OPFE || *(ULONG *)(uBuf + 0x04U) != 0x18U) {
            return STATUS_INVALID_PARAMETER;
        }
        DXGKARGCB_RELEASEHANDLEDATA rel;
        O1W_OPEN_ALLOC *oa = (O1W_OPEN_ALLOC *)o1w_acquire_handle(a, hAlloc, 1U, &rel);
        if (!oa || !oa->Alloc) { o1w_release_handle(a, rel); return STATUS_INVALID_PARAMETER; }
        HANDLE h0 = NULL, h1 = NULL;
        NTSTATUS st = o1w_open_primary_events(oa->Alloc, &h0, &h1);
        o1w_release_handle(a, rel);
        if (!NT_SUCCESS(st)) return st;
        *(ULONG *)(uBuf + 0x00U)  = O1W_MAGIC_OFEA;
        *(HANDLE *)(uBuf + 0x08U) = h0;
        *(HANDLE *)(uBuf + 0x10U) = h1;
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_SET_CTX_PAGE_AND_RING) {
        if (sz != 0x30U || !ctx) return STATUS_INVALID_PARAMETER;
        PVOID uVa = *(PVOID *)(buf + 0x10U);
        ULONG uSz = *(ULONG *)(buf + 0x18U);
        if (uSz != 0x1000U || !o1w_is_valid_user_va(uVa, 0x1000U)) return STATUS_INVALID_PARAMETER;
        ctx->UserSharedPage = uVa;
        ctx->UserSharedSize = uSz;
        ctx->UserCookie     = *(uint64_t *)(buf + 0x08U);
        NTSTATUS rst = o1w_ctx_ensure_ring(ctx);
        if (!NT_SUCCESS(rst)) return rst;
        *(ULONG *)(buf + 0x28U) = ctx->CmdRingSize;
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_QUERY_ALLOC_FLAGS) {
        if (sz != 0x08U) return STATUS_INVALID_PARAMETER;
        ULONG hAlloc = *(ULONG *)(buf + 0x04U);
        DXGKARGCB_RELEASEHANDLEDATA rel;
        O1W_OPEN_ALLOC *oa = (O1W_OPEN_ALLOC *)o1w_acquire_handle(a, hAlloc, 1U, &rel);
        if (!oa) { o1w_release_handle(a, rel); return STATUS_INVALID_PARAMETER; }
        *(ULONG *)(buf + 0x04U) = oa->ReadOnlyFlag;
        o1w_release_handle(a, rel);
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_CLEAR_ACTIVE_CMD) {
        if (sz != 0x08U || !ctx) return STATUS_INVALID_PARAMETER;
        if (!ctx->ActiveDma) return STATUS_UNSUCCESSFUL;
        ctx->ActiveDma->Flags |= 0x8000U;
        ctx->ActiveDma->ActiveCmdPtr = NULL;
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_SET_ACTIVE_CMD) {
        if (sz != 0x10U || !ctx) return STATUS_INVALID_PARAMETER;
        if (!ctx->ActiveDma) return STATUS_UNSUCCESSFUL;
        ctx->ActiveDma->Flags |= 0x8000U;
        ctx->ActiveDma->ActiveCmdPtr = *(PVOID *)(buf + 0x08U);
        return STATUS_SUCCESS;
    }
    if (op == O1W_ESC_KERNEL_PRIMARY_INFO) {
        if (sz != 0x50U || !(flags & 0x10U)) return STATUS_INVALID_PARAMETER;
        O1W_ALLOC *al = *(O1W_ALLOC **)(buf + 0x08U);
        if (!al) return STATUS_INVALID_PARAMETER;
        *(PVOID *)(buf + 0x10U) = al->PrimaryEvt0;
        *(PVOID *)(buf + 0x18U) = al->PrimaryEvt1;
        *(ULONG *)(buf + 0x20U) = al->Priv.Pitch;
        ULONG bpp = o1w_dxgi_bpp(al->Priv.DxgiFormat);
        *(ULONG *)(buf + 0x24U) = (((al->Priv.Height * bpp) >> 3) + 3U) & ~3U;
        buf[0x28U] = (UCHAR)((al->Priv.AllocFlags >> 8) & 1U);
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

/* =========================================================================
 * Preemption, Cancellation, Fence & Engine Reset DDIs
 * ========================================================================= */

static NTSTATUS o1w_PreemptCommand(PVOID hAdapter, const PVOID pPreempt) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pPreempt) return STATUS_INVALID_PARAMETER;
    ULONG fence   = *(const ULONG *)((const uint8_t *)pPreempt + 0x00U);
    ULONG nodeIdx = *(const ULONG *)((const uint8_t *)pPreempt + 0x04U);
    if (nodeIdx >= a->NodeCount) nodeIdx = 0U;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->SchedLock);
    a->Nodes[nodeIdx].PendingPreemptFence = fence;
    a->Nodes[nodeIdx].PreemptPending      = 1U;
    KeReleaseSpinLock(&a->SchedLock, irql);
    (void)KeSetEvent(a->PreemptEvent, 0, 0);
    return STATUS_SUCCESS;
}

static void o1w_abort_dma(O1W_DMA_PRIV *priv) {
    if (!priv || !priv->CmdBuf) return;
    uint8_t *base = (uint8_t *)priv->CmdBuf;
    ULONG off = priv->CurOff;
    while (off < priv->EndOff) {
        O1W_CMD_HDR *hdr = (O1W_CMD_HDR *)(base + off);
        if (hdr->Size == 0U) break;
        if (hdr->Type == O1W_CMD_SYNC) {
            O1W_SYNC_CMD *sc = (O1W_SYNC_CMD *)hdr;
            if (sc->pStartEvt) {
                if (!sc->Started) (void)KeSetEvent(sc->pStartEvt, 0, 0);
                ObDereferenceObject(sc->pStartEvt);
                sc->pStartEvt = NULL;
            }
            if (sc->pDoneEvt) { ObDereferenceObject(sc->pDoneEvt); sc->pDoneEvt = NULL; }
        } else if (hdr->Type == O1W_CMD_BLT) {
            O1W_BLT_CMD *bc = (O1W_BLT_CMD *)hdr;
            if (bc->PoolRects && bc->SubRects) { ExFreePoolWithTag(bc->SubRects, O1W_POOL_TAG); bc->SubRects = NULL; }
        }
        off += hdr->Size;
    }
    priv->CurOff = priv->EndOff;
    if (priv->Ctx && priv->Ctx->ActiveDma == priv) priv->Ctx->ActiveDma = NULL;
}

static NTSTATUS o1w_CancelCommand(PVOID hAdapter, const PVOID pCancel) {
    (void)hAdapter;
    if (!pCancel) return STATUS_SUCCESS;
    const uint8_t *arg = (const uint8_t *)pCancel;
    O1W_DMA_PRIV *priv = *(O1W_DMA_PRIV *const *)(arg + 0x20U);
    if (priv && (priv->Flags & 0x08U)) {
        o1w_abort_dma(priv);
        priv->Flags |= 0x800U;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_QueryCurrentFence(PVOID hAdapter, PVOID pFence) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pFence) return STATUS_INVALID_PARAMETER;
    ULONG nodeIdx = *(ULONG *)((uint8_t *)pFence + 0x04U);
    *(ULONG *)pFence = (nodeIdx < a->NodeCount) ? a->Nodes[nodeIdx].CompletedFence : 0U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_QueryDependentEngineGroup(PVOID hAdapter, PVOID pDep) {
    (void)hAdapter;
    if (!pDep) return STATUS_INVALID_PARAMETER;
    ULONG nodeIdx = *(ULONG *)pDep;
    *(uint64_t *)((uint8_t *)pDep + 0x08U) = (nodeIdx < 64U) ? (1ULL << nodeIdx) : 1ULL;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_QueryEngineStatus(PVOID hAdapter, PVOID pStat) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pStat) return STATUS_INVALID_PARAMETER;
    *(ULONG *)((uint8_t *)pStat + 0x08U) |= 1U; /* Responsive */
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_ResetEngine(PVOID hAdapter, PVOID pReset) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a || !pReset) return STATUS_INVALID_PARAMETER;
    ULONG nodeIdx = *(ULONG *)pReset;
    KeResetEvent(a->ResetDoneEvent);
    a->ResetNodeOrdinal = (LONG)nodeIdx;
    a->ResetPending     = 1U;
    (void)KeSetEvent(a->SchedWakeEvent, 0, 0);
    (void)KeWaitForSingleObject(a->ResetDoneEvent, 0, 0, 0, NULL);
    *(ULONG *)((uint8_t *)pReset + 0x08U) = a->ResetLastAbortedFence;
    return STATUS_SUCCESS;
}

static NTSTATUS o1w_ResetFromTimeout(PVOID hAdapter) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)hAdapter;
    if (!a) return STATUS_SUCCESS;
    KeResetEvent(a->ResetDoneEvent);
    a->ResetNodeOrdinal = -1;
    a->ResetPending     = 1U;
    (void)KeSetEvent(a->SchedWakeEvent, 0, 0);
    (void)KeWaitForSingleObject(a->ResetDoneEvent, 0, 0, 0, NULL);
    return STATUS_SUCCESS;
}

/* =========================================================================
 * Blt Executor, Render Worker Thread & Display Flip Worker Thread
 * ========================================================================= */

static void o1w_exec_blt_cmd(O1W_ADAPTER *a, O1W_BLT_CMD *bc) {
    if (!bc || !bc->DstAlloc) return;
    if ((bc->Flags & 1U) && bc->SrcAlloc) {
        const uint8_t *srcVa = bc->SrcAlloc->SysVa;
        uint8_t       *dstVa = bc->DstAlloc->SysVa;
        if (srcVa && dstVa && !o1w_dxgi_is_bc(bc->SrcAlloc->Priv.DxgiFormat) && !o1w_dxgi_is_bc(bc->DstAlloc->Priv.DxgiFormat)) {
            uint32_t bpp = o1w_dxgi_bpp(bc->SrcAlloc->Priv.DxgiFormat);
            if (bpp == o1w_dxgi_bpp(bc->DstAlloc->Priv.DxgiFormat) && (bpp & 7U) == 0U && bpp > 0U) {
                uint32_t bytesPx = bpp >> 3;
                int32_t dx = bc->SrcRect.left - bc->DstRect.left;
                int32_t dy = bc->SrcRect.top  - bc->DstRect.top;
                uint32_t sp = bc->SrcAlloc->Priv.Pitch;
                uint32_t dp = bc->DstAlloc->Priv.Pitch;
                for (ULONG r = 0U; r < bc->SubRectCnt; ++r) {
                    RECT rc = bc->SubRects[r];
                    if (rc.left < 0) rc.left = 0;
                    if (rc.top  < 0) rc.top  = 0;
                    if (rc.right  > (LONG)bc->DstAlloc->Priv.Width)  rc.right  = (LONG)bc->DstAlloc->Priv.Width;
                    if (rc.bottom > (LONG)bc->DstAlloc->Priv.Height) rc.bottom = (LONG)bc->DstAlloc->Priv.Height;
                    if (rc.left >= rc.right || rc.top >= rc.bottom) continue;
                    size_t rowBytes = (size_t)(rc.right - rc.left) * bytesPx;
                    for (LONG y = rc.top; y < rc.bottom; ++y) {
                        LONG sy = y + dy;
                        LONG sx = rc.left + dx;
                        if (sy < 0 || sy >= (LONG)bc->SrcAlloc->Priv.Height || sx < 0) continue;
                        o1d_memcpy(dstVa + (size_t)y * dp + (size_t)rc.left * bytesPx,
                                   srcVa + (size_t)sy * sp + (size_t)sx * bytesPx, rowBytes);
                    }
                }
            }
        }
        if (a && a->ActivePrimaryAlloc == bc->DstAlloc) {
            a->PendingFlip = 1U;
            (void)KeSetEvent(a->FlipWakeEvent, 0, 0);
        }
    }
    if (bc->PoolRects && bc->SubRects) {
        ExFreePoolWithTag(bc->SubRects, O1W_POOL_TAG);
        bc->SubRects = NULL;
    }
}

static void o1w_pump_node(O1W_ADAPTER *a, O1W_NODE *node, BOOLEAN doneSignaled) {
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
                            return; /* Non-blocking wait in KeWaitForMultipleObjects */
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

        /* DMA complete! Signal dxgkrnl via SynchronizeExecution + NotifyInterrupt + QueueDpc */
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

static void o1w_render_worker_thread(PVOID Context) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    (void)KeSetPriorityThread(KeGetCurrentThread(), 16 /* LOW_REALTIME_PRIORITY */);

    PVOID waitObjs[64];
    __attribute__((aligned(16))) uint8_t waitBlocks[64 * 48];
    ULONG nNodes = a->NodeCount;
    if (nNodes > O1W_MAX_NODES) nNodes = O1W_MAX_NODES;

    for (;;) {
        /* 1. Handle any pending node preemptions */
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

                if (active) o1w_abort_dma(active);
                while (!o1w_list_empty(&drained)) {
                    o1w_abort_dma((O1W_DMA_PRIV *)o1w_list_pop_head(&drained));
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

        /* 2. Handle ResetEngine / ResetFromTimeout */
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
                    o1w_abort_dma(active);
                }
                while (!o1w_list_empty(&drained)) {
                    O1W_DMA_PRIV *d = (O1W_DMA_PRIV *)o1w_list_pop_head(&drained);
                    if ((LONG)(d->FenceId - nodeLast) > 0) nodeLast = d->FenceId;
                    o1w_abort_dma(d);
                }
                a->Nodes[i].WaitObj = a->Nodes[i].IdleEvent;
                a->Nodes[i].CompletedFence = nodeLast;
                if (tgt >= 0) {
                    lastAborted = nodeLast;
                } else if ((LONG)(nodeLast - lastAborted) > 0) {
                    lastAborted = nodeLast;
                }
            }
            a->ResetLastAbortedFence = lastAborted;
            a->ResetPending = 0U;
            (void)KeSetEvent(a->ResetDoneEvent, 0, 0);
        }

        if (a->StopThreads) break;

        /* 3. Build wait list and sleep until any node DoneEvent, Preempt, or new Submit arrives */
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
            o1w_pump_node(a, &a->Nodes[idx], 1U);
        } else if (idx == nNodes + 1U) {
            for (ULONG i = 0U; i < nNodes; ++i) {
                if (a->Nodes[i].WaitObj == a->Nodes[i].IdleEvent) {
                    o1w_pump_node(a, &a->Nodes[i], 0U);
                }
            }
        }
    }
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

static void o1w_display_flip_thread(PVOID Context) {
    O1W_ADAPTER *a = (O1W_ADAPTER *)Context;
    (void)KeSetPriorityThread(KeGetCurrentThread(), 16 /* LOW_REALTIME_PRIORITY */);

    for (;;) {
        (void)KeWaitForSingleObject(a->FlipWakeEvent, 0, 0, 0, NULL);
        if (a->StopThreads) break;

        O1W_ALLOC *al = NULL;
        const uint8_t *va = NULL;
        uint32_t w = 0, h = 0, pitch = 0, fmt = 0;

        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->DispLock);
        al = a->ActivePrimaryAlloc;
        if (al && al->SysVa && !al->Unmapping) {
            al->PinCount++;
            va    = al->SysVa;
            w     = al->Priv.Width;
            h     = al->Priv.Height;
            pitch = al->Priv.Pitch;
            fmt   = al->Priv.DxgiFormat;
            a->PendingFlip = 0U;
        } else {
            al = NULL;
        }
        KeReleaseSpinLock(&a->DispLock, irql);

        if (al && va && a->FbVa && a->Visible) {
            if (o1w_blit_primary_to_dpu(a->FbVa, a->DispInfo.Pitch, a->DispInfo.Width, a->DispInfo.Height,
                                        va, pitch, w, h, fmt) > 0ULL) {
                o1d_dpu_kick_flush(a);
                a->BlitCount++;
                if (a->BlitCount == 1U || a->BlitCount == 10U || a->BlitCount == 120U) {
                    o1d_log_str(a, "FlipBlit cnt="); o1d_log_dec(a, a->BlitCount);
                    o1d_log_str(a, " "); o1d_log_dec(a, w); o1d_log_str(a, "x"); o1d_log_dec(a, h);
                    o1d_log_str(a, " dxgi="); o1d_log_dec(a, fmt);
                    o1d_log_str(a, " sub="); o1d_log_dec(a, a->SubmitVirtCount);
                    o1d_log_str(a, " vsync="); o1d_log_dec(a, a->VSyncTicks);
                    o1d_log_str(a, "\r\n");
                    o1d_log_flush(a);
                }
            }
        }

        if (al) {
            irql = KeAcquireSpinLockRaiseToDpc(&a->DispLock);
            al->PinCount--;
            BOOLEAN notifyUnmap = (al->PinCount == 0 && al->Unmapping) ? 1U : 0U;
            KeReleaseSpinLock(&a->DispLock, irql);
            if (notifyUnmap) (void)KeSetEvent(al->UnmapReadyEvent, 0, 0);
        }
    }
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

#endif /* !O1DISP_HOST_TEST */
#endif /* O1DISP_WDDM25_RENDER_H */
