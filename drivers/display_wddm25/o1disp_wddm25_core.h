/*
 * o1disp_wddm25_core.h - Pure C11 Freestanding Core for jinghu Full WDDM 2.5+ (Display+Render)
 *
 * Implements & enforces byte-for-byte verified ABI against Windows 11 ARM64 Build 26200.8037:
 *   - IOCTL 0x0023003F DRIVER_INITIALIZATION_DATA (Version = 0xA002, 1168B / 0x490)
 *   - d3d10warp.dll QAI(0) {2, 0x2500, 1} & BasicRender.sys 96-byte Allocation PrivateData
 *   - QAI(1) DRIVERCAPS (FlipIndependent=0x10, MultiEngineAware=0x01, WDDMVersion=0x2500)
 *   - QAI(5) QUERYSEGMENT3 & QAI(11) QUERYSEGMENT4 (exact BasicRender.sys offsets)
 *   - QAI(16) DISPLAY_DRIVERCAPS_EXTENSION (HdrARGB10ScanoutSupport = 0x0A)
 *   - Pure-integer (0 SIMD / 0 FP) SDR & HDR10 (B8G8R8A8 / R8G8B8A8 / R10G10B10A2 / R16G16B16A16F)
 *     framebuffer conversion to XRING O1 DPU X8R8G8B8 scanout buffer
 */

#ifndef O1DISP_WDDM25_CORE_H
#define O1DISP_WDDM25_CORE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * WDDM 2.5 Full Display+Render Constants (Verified vs Build 26200 dxgkrnl.sys)
 * ========================================================================= */

#define IOCTL_VIDEO_DDI_INITIALIZE_FULL         0x00230047U /* Win8+ Full WDDM (BasicRender.sys 0x1400074ac) */
#define IOCTL_VIDEO_DDI_INITIALIZE_LEGACY       0x0023003FU /* Legacy fallback on STATUS_INVALID_DEVICE_REQUEST */
#define DXGKDDI_INTERFACE_VERSION_WDDM2_5       0x0000A002U /* 1168B (0x490), verified in dxgkrnl 0x14020b7dc */
#define DXGKDDI_WDDMv2_5_VAL                    0x00002500U /* 9472 */

/* QAI Types */
#define O1W_QAI_UMDRIVERPRIVATE                 0U
#define O1W_QAI_DRIVERCAPS                      1U
#define O1W_QAI_QUERYSEGMENT3                   5U
#define O1W_QAI_PREFERRED_NODE                  8U
#define O1W_QAI_HISTORYBUFFERPRECISION          10U
#define O1W_QAI_QUERYSEGMENT4                   11U
#define O1W_QAI_DISPLAY_DRIVERCAPS_EXTENSION    16U
#define O1W_QAI_QUERYCOLORIMETRYOVERRIDES       19U
#define O1W_QAI_INTEGRATED_DISPLAY_DESCRIPTOR2  23U
#define O1W_QAI_NODEPERFDATA                    24U
#define O1W_QAI_ADAPTERPERFDATA                 25U
#define O1W_QAI_ADAPTERPERFDATA_CAPS            26U
#define O1W_QAI_GPUVERSION                      27U

/* QAI 24/25/26 Perf Data Constants (XRING O1 Immortalis-G925 MC16 / LPDDR5X 4266) */
#define O1W_PERF_GPU_FREQ_HZ                    1891000000ULL
#define O1W_PERF_MEM_FREQ_HZ                    4266000000ULL
#define O1W_PERF_MAX_MEM_BANDWIDTH              68256000000ULL /* 4.266 GHz * 128-bit / 8 */
#define O1W_PERF_TEMP_MAX_DECI_C                850U /* 85.0 C */
#define O1W_PERF_TEMP_WARN_DECI_C               800U /* 80.0 C */
#define O1W_PERF_ADAPTER_TEMP_DECI_C            400U /* 40.0 C */

/* NotifyInterrupt Types (dxgkrnl.sys) */
#define O1W_INTR_DMA_COMPLETED                  1U
#define O1W_INTR_DMA_PREEMPTED                  2U
#define O1W_INTR_CRTC_VSYNC                     3U
#define O1W_INTR_GPU_ENGINE_TIMEOUT             9U

/* BuildPagingBuffer Operations */
#define O1W_PAGING_TRANSFER                     1U
#define O1W_PAGING_FILL                         2U
#define O1W_PAGING_MAP_APERTURE                 5U
#define O1W_PAGING_UNMAP_APERTURE               6U

/* BasicRender Escape Opcodes */
#define O1W_ESC_SET_DEV_SHARED_PAGE             0U
#define O1W_ESC_QUERY_PREF_NODE                 1U
#define O1W_ESC_WARP_VERSION                    3U
#define O1W_ESC_SET_CTX_SHARED_PAGE             4U
#define O1W_ESC_REGISTER_CTX_EVENTS             5U
#define O1W_ESC_OPEN_PRIMARY_EVENTS             6U
#define O1W_ESC_SET_CTX_PAGE_AND_RING           7U
#define O1W_ESC_QUERY_ALLOC_FLAGS               13U
#define O1W_ESC_CLEAR_ACTIVE_CMD                14U
#define O1W_ESC_SET_ACTIVE_CMD                  15U
#define O1W_ESC_KERNEL_PRIMARY_INFO             0xD0D00001U

/* BasicRender Render/Present Magic Tokens */
#define O1W_MAGIC_SYNC                          0x434E5953U /* 'SYNC' */
#define O1W_MAGIC_SYAK                          0x4B415953U /* 'SYAK' */
#define O1W_MAGIC_PRST                          0x54535250U /* 'PRST' */
#define O1W_MAGIC_PRAK                          0x4B415250U /* 'PRAK' */
#define O1W_MAGIC_OPFE                          0x4546504FU /* 'OPFE' */
#define O1W_MAGIC_OFEA                          0x4145464FU /* 'OFEA' */

/* BasicRender Allocation Flags (+0x58 in 96-byte private data) */
#define O1W_ALLOC_FLAG_SHARED_PRIMARY           0x00000001U
#define O1W_ALLOC_FLAG_SHADOW                   0x00000002U
#define O1W_ALLOC_FLAG_STAGING                  0x00000004U
#define O1W_ALLOC_FLAG_GDI_SURFACE              0x00000008U
#define O1W_ALLOC_FLAG_EXT_EVENTS               0x00000010U
#define O1W_ALLOC_FLAG_GDI_SUB5                 0x00000020U
#define O1W_ALLOC_FLAG_KMD_VALIDATED            0x00000080U
#define O1W_ALLOC_FLAG_ROTATED                  0x00000100U
#define O1W_ALLOC_FLAG_UNCACHED_MASK            0x00000A00U
#define O1W_ALLOC_FLAG_HISTORY_BUF              0x00010000U

/* Common DXGI_FORMAT values */
#define O1W_DXGI_FORMAT_UNKNOWN                 0U
#define O1W_DXGI_FORMAT_R16G16B16A16_FLOAT      10U
#define O1W_DXGI_FORMAT_R10G10B10A2_UNORM       24U
#define O1W_DXGI_FORMAT_R8G8B8A8_UNORM          28U
#define O1W_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB     29U
#define O1W_DXGI_FORMAT_B8G8R8A8_UNORM          87U
#define O1W_DXGI_FORMAT_B8G8R8X8_UNORM          88U
#define O1W_DXGI_FORMAT_R10G10B10_XR_BIAS_A2    89U
#define O1W_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB     91U
#define O1W_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB     93U

/* =========================================================================
 * Exact 1168-Byte (0x490) DRIVER_INITIALIZATION_DATA (WDDM 2.5 = 0xA002)
 * Cross-verified against BasicRender.sys (0x140001160) & dxgkrnl.sys (DpiGetDeviceData)
 * ========================================================================= */

typedef struct _O1W_DRIVER_INIT_DATA {
    uint32_t Version;                                  /* +0x000: 0x0000A002 */
    uint32_t Pad0;                                     /* +0x004 */
    void *DxgkDdiAddDevice;                            /* +0x008 */
    void *DxgkDdiStartDevice;                          /* +0x010 */
    void *DxgkDdiStopDevice;                           /* +0x018 */
    void *DxgkDdiRemoveDevice;                         /* +0x020 */
    void *DxgkDdiDispatchIoRequest;                    /* +0x028 */
    void *DxgkDdiInterruptRoutine;                     /* +0x030 */
    void *DxgkDdiDpcRoutine;                           /* +0x038 */
    void *DxgkDdiQueryChildRelations;                  /* +0x040 */
    void *DxgkDdiQueryChildStatus;                     /* +0x048 */
    void *DxgkDdiQueryDeviceDescriptor;                /* +0x050 */
    void *DxgkDdiSetPowerState;                        /* +0x058 */
    void *DxgkDdiNotifyAcpiEvent;                      /* +0x060 */
    void *DxgkDdiResetDevice;                          /* +0x068 */
    void *DxgkDdiUnload;                               /* +0x070 */
    void *DxgkDdiQueryInterface;                       /* +0x078 */
    void *DxgkDdiControlEtwLogging;                    /* +0x080 */
    void *DxgkDdiQueryAdapterInfo;                     /* +0x088 */
    void *DxgkDdiCreateDevice;                         /* +0x090 */
    void *DxgkDdiCreateAllocation;                     /* +0x098 */
    void *DxgkDdiDestroyAllocation;                    /* +0x0A0 */
    void *DxgkDdiDescribeAllocation;                   /* +0x0A8 */
    void *DxgkDdiGetStandardAllocationDriverData;      /* +0x0B0 */
    void *DxgkDdiAcquireSwizzlingRange;                /* +0x0B8 */
    void *DxgkDdiReleaseSwizzlingRange;                /* +0x0C0 */
    void *DxgkDdiPatch;                                /* +0x0C8 */
    void *DxgkDdiSubmitCommand;                        /* +0x0D0 */
    void *DxgkDdiPreemptCommand;                       /* +0x0D8 */
    void *DxgkDdiBuildPagingBuffer;                    /* +0x0E0 */
    void *DxgkDdiSetPalette;                           /* +0x0E8 */
    void *DxgkDdiSetPointerPosition;                   /* +0x0F0 */
    void *DxgkDdiSetPointerShape;                      /* +0x0F8 */
    void *DxgkDdiResetFromTimeout;                     /* +0x100 */
    void *DxgkDdiRestartFromTimeout;                   /* +0x108 */
    void *DxgkDdiEscape;                               /* +0x110 */
    void *DxgkDdiCollectDbgInfo;                       /* +0x118 */
    void *DxgkDdiQueryCurrentFence;                    /* +0x120 */
    void *DxgkDdiIsSupportedVidPn;                     /* +0x128 */
    void *DxgkDdiRecommendFunctionalVidPn;             /* +0x130 */
    void *DxgkDdiEnumVidPnCofuncModality;              /* +0x138 */
    void *DxgkDdiSetVidPnSourceAddress;                /* +0x140 */
    void *DxgkDdiSetVidPnSourceVisibility;             /* +0x148 */
    void *DxgkDdiCommitVidPn;                          /* +0x150 */
    void *DxgkDdiUpdateActiveVidPnPresentPath;         /* +0x158 */
    void *DxgkDdiRecommendMonitorModes;                /* +0x160 */
    void *DxgkDdiRecommendVidPnTopology;               /* +0x168 */
    void *DxgkDdiGetScanLine;                          /* +0x170 */
    void *DxgkDdiStopCapture;                          /* +0x178 */
    void *DxgkDdiControlInterrupt;                     /* +0x180 */
    void *DxgkDdiCreateOverlay;                        /* +0x188 */
    void *DxgkDdiDestroyDevice;                        /* +0x190 */
    void *DxgkDdiOpenAllocation;                       /* +0x198 */
    void *DxgkDdiCloseAllocation;                      /* +0x1A0 */
    void *DxgkDdiRender;                               /* +0x1A8 */
    void *DxgkDdiPresent;                              /* +0x1B0 */
    void *DxgkDdiUpdateOverlay;                        /* +0x1B8 */
    void *DxgkDdiFlipOverlay;                          /* +0x1C0 */
    void *DxgkDdiDestroyOverlay;                       /* +0x1C8 */
    void *DxgkDdiCreateContext;                        /* +0x1D0 */
    void *DxgkDdiDestroyContext;                       /* +0x1D8 */
    void *DxgkDdiLinkDevice;                           /* +0x1E0 */
    void *DxgkDdiSetDisplayPrivateDriverFormat;        /* +0x1E8 */
    /* WDDM 1.1 */
    void *DxgkDdiDescribeAllocation2;                  /* +0x1F0 (Reserved / WDDM1.1) */
    void *Reserved1F8[5];                              /* +0x1F8..+0x21F */
    void *DxgkDdiRenderKm;                             /* +0x220 */
    void *Reserved228;                                 /* +0x228 */
    /* WDDM 1.2 */
    void *DxgkDdiQueryVidPnHWCapability;               /* +0x230 */
    void *DxgkDdiPresentDisplayOnly;                   /* +0x238 (NULL for Full KMD) */
    void *DxgkDdiQueryDependentEngineGroup;            /* +0x240 */
    void *DxgkDdiQueryEngineStatus;                    /* +0x248 */
    void *DxgkDdiResetEngine;                          /* +0x250 */
    void *DxgkDdiStopDeviceAndReleasePostDisplayOwnership; /* +0x258 */
    void *DxgkDdiSystemDisplayEnable;                  /* +0x260 */
    void *DxgkDdiSystemDisplayWrite;                   /* +0x268 */
    void *DxgkDdiCancelCommand;                        /* +0x270 */
    void *DxgkDdiGetChildContainerId;                  /* +0x278 */
    void *Reserved280[3];                              /* +0x280..+0x297 */
    void *DxgkDdiGetNodeMetadata;                      /* +0x298 */
    void *Reserved2A0[3];                              /* +0x2A0..+0x2B7 */
    /* WDDM 1.3 / 2.0 */
    void *DxgkDdiCalibrateGpuClock;                    /* +0x2B8 */
    void *DxgkDdiFormatHistoryBuffer;                  /* +0x2C0 (required by Build 26200 validator) */
    void *Reserved2C8;                                 /* +0x2C8 */
    void *DxgkDdiSubmitCommandVirtual;                 /* +0x2D0 */
    void *Reserved2D8[5];                              /* +0x2D8..+0x2FF */
    void *DxgkDdiCreateProcess;                        /* +0x300 */
    void *DxgkDdiDestroyProcess;                       /* +0x308 */
    void *Reserved310[4];                              /* +0x310..+0x32F */
    void *DxgkDdiSetStablePowerState;                  /* +0x330 */
    void *Reserved338[6];                              /* +0x338..+0x367 */
    /* WDDM 2.1 */
    void *DxgkDdiUpdateMonitorLinkInfo;                /* +0x368 */
    void *Reserved370[9];                              /* +0x370..+0x3B7 */
    /* WDDM 2.2 */
    void *DxgkDdiSetTimingsFromVidPn;                  /* +0x3B8 */
    void *DxgkDdiSetTargetGamma;                       /* +0x3C0 */
    void *Reserved3C8[9];                              /* +0x3C8..+0x40F */
    /* WDDM 2.3 / 2.4 / 2.5 */
    void *DxgkDdiCreateProtectedSession;               /* +0x410 */
    void *DxgkDdiDestroyProtectedSession;              /* +0x418 */
    void *Reserved420[6];                              /* +0x420..+0x44F */
    void *DxgkDdiSetVirtualMachineData;                /* +0x450 (required by Build 26200 validator) */
    void *DxgkDdiBeginExclusiveAccess;                 /* +0x458 (required by Build 26200 validator) */
    void *DxgkDdiEndExclusiveAccess;                   /* +0x460 (required by Build 26200 validator) */
    void *Reserved468[5];                              /* +0x468..+0x48F */
} O1W_DRIVER_INIT_DATA;

_Static_assert(sizeof(O1W_DRIVER_INIT_DATA) == 0x490, "WDDM 2.5 DRIVER_INITIALIZATION_DATA must be 1168B (0x490)");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiQueryAdapterInfo) == 0x088, "+0x088");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCreateDevice) == 0x090, "+0x090");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCreateAllocation) == 0x098, "+0x098");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiGetStandardAllocationDriverData) == 0x0B0, "+0x0B0");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiPatch) == 0x0C8, "+0x0C8");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiSubmitCommand) == 0x0D0, "+0x0D0");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiPreemptCommand) == 0x0D8, "+0x0D8");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiBuildPagingBuffer) == 0x0E0, "+0x0E0");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiEscape) == 0x110, "+0x110");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiQueryCurrentFence) == 0x120, "+0x120");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiSetVidPnSourceAddress) == 0x140, "+0x140");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCommitVidPn) == 0x150, "+0x150");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiGetScanLine) == 0x170, "+0x170");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiControlInterrupt) == 0x180, "+0x180");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiDestroyDevice) == 0x190, "+0x190");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiOpenAllocation) == 0x198, "+0x198");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiRender) == 0x1A8, "+0x1A8");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiPresent) == 0x1B0, "+0x1B0");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCreateContext) == 0x1D0, "+0x1D0");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiRenderKm) == 0x220, "+0x220");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiQueryVidPnHWCapability) == 0x230, "+0x230");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiQueryDependentEngineGroup) == 0x240, "+0x240");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiResetEngine) == 0x250, "+0x250");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiStopDeviceAndReleasePostDisplayOwnership) == 0x258, "+0x258");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCancelCommand) == 0x270, "+0x270");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiGetNodeMetadata) == 0x298, "+0x298");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCalibrateGpuClock) == 0x2B8, "+0x2B8");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiFormatHistoryBuffer) == 0x2C0, "+0x2C0");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, Reserved2C8) == 0x2C8, "+0x2C8");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiSubmitCommandVirtual) == 0x2D0, "+0x2D0");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCreateProcess) == 0x300, "+0x300");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiSetStablePowerState) == 0x330, "+0x330");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiUpdateMonitorLinkInfo) == 0x368, "+0x368");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiSetTimingsFromVidPn) == 0x3B8, "+0x3B8");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiCreateProtectedSession) == 0x410, "+0x410");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiDestroyProtectedSession) == 0x418, "+0x418");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, Reserved420) == 0x420, "+0x420");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiSetVirtualMachineData) == 0x450, "+0x450");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiBeginExclusiveAccess) == 0x458, "+0x458");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiEndExclusiveAccess) == 0x460, "+0x460");
_Static_assert(offsetof(O1W_DRIVER_INIT_DATA, Reserved468) == 0x468, "+0x468");

/* =========================================================================
 * Exact 96-Byte BasicRender Allocation PrivateDriverData (0x60 B)
 * ========================================================================= */

#pragma pack(push, 1)
typedef struct _O1W_ALLOC_PRIV {
    uint32_t DimType;          /* +0x00: 1=1D/buffer, 3=2D surface */
    uint32_t Width;            /* +0x04 */
    uint32_t Height;           /* +0x08 */
    uint32_t Depth;            /* +0x0C */
    uint32_t DxgiFormat;       /* +0x10 */
    uint32_t Pitch;            /* +0x14 */
    uint32_t Size;             /* +0x18 */
    uint32_t MipLevels;        /* +0x1C */
    uint32_t ArraySize;        /* +0x20 */
    uint32_t Reserved24;       /* +0x24 */
    uint32_t Field28;          /* +0x28: 40 (0x28) */
    uint64_t Field2C;          /* +0x2C: 1 */
    uint32_t RefreshNum;       /* +0x34 */
    uint32_t RefreshDen;       /* +0x38 */
    uint32_t Rotation;         /* +0x3C: 1=Identity, 2=90, 3=180, 4=270 */
    uint32_t VidPnSourceId;    /* +0x40 */
    uint32_t Pad44;            /* +0x44 */
    uint64_t UserEvent0;       /* +0x48 */
    uint64_t UserEvent1;       /* +0x50 */
    uint32_t AllocFlags;       /* +0x58 */
    uint32_t Reserved5C;       /* +0x5C */
} O1W_ALLOC_PRIV;
#pragma pack(pop)

_Static_assert(sizeof(O1W_ALLOC_PRIV) == 0x60, "O1W_ALLOC_PRIV must be 96B");
_Static_assert(offsetof(O1W_ALLOC_PRIV, DxgiFormat) == 0x10, "DxgiFormat +0x10");
_Static_assert(offsetof(O1W_ALLOC_PRIV, Size) == 0x18, "Size +0x18");
_Static_assert(offsetof(O1W_ALLOC_PRIV, Field2C) == 0x2C, "Field2C +0x2C");
_Static_assert(offsetof(O1W_ALLOC_PRIV, RefreshNum) == 0x34, "RefreshNum +0x34");
_Static_assert(offsetof(O1W_ALLOC_PRIV, Rotation) == 0x3C, "Rotation +0x3C");
_Static_assert(offsetof(O1W_ALLOC_PRIV, UserEvent0) == 0x48, "UserEvent0 +0x48");
_Static_assert(offsetof(O1W_ALLOC_PRIV, AllocFlags) == 0x58, "AllocFlags +0x58");

/* =========================================================================
 * Format Converters (Verified Against BasicRender.sys 0x140002000 & 0x140002C78)
 * ========================================================================= */

static inline uint32_t o1w_d3dfmt_to_dxgi(uint32_t d3d) {
    switch (d3d) {
    case 0:    return 0;   /* UNKNOWN */
    case 21:   return 87;  /* A8R8G8B8 -> B8G8R8A8_UNORM */
    case 22:   return 88;  /* X8R8G8B8 -> B8G8R8X8_UNORM */
    case 23:   return 85;  /* R5G6B5 -> B5G6R5_UNORM */
    case 24:   return 121; /* X1R5G5B5 */
    case 25:   return 86;  /* A1R5G5B5 -> B5G5R5A1_UNORM */
    case 26:   return 115; /* A4R4G4B4 -> B4G4R4A4_UNORM */
    case 28:   return 65;  /* A8 -> A8_UNORM */
    case 30:   return 122; /* X4R4G4B4 */
    case 31:   return 24;  /* A2B10G10R10 -> R10G10B10A2_UNORM */
    case 32:   return 28;  /* A8B8G8R8 -> R8G8B8A8_UNORM */
    case 34:   return 35;  /* G16R16 -> R16G16_UNORM */
    case 35:   return 129; /* A2R10G10B10 */
    case 36:   return 11;  /* A16B16G16R16 -> R16G16B16A16_UNORM */
    case 50:   return 123; /* L8 */
    case 51:   return 125; /* A8L8 */
    case 60:   return 51;  /* V8U8 -> R8G8_SNORM */
    case 63:   return 31;  /* Q8W8V8U8 -> R8G8B8A8_SNORM */
    case 64:   return 37;  /* V16U16 -> R16G16_SNORM */
    case 70:   return 55;  /* D16_LOCKABLE -> D16_UNORM */
    case 81:   return 124; /* L16 */
    case 82:   return 40;  /* D32F_LOCKABLE -> D32_FLOAT */
    case 91:   return 49;  /* R8G8 -> R8G8_UNORM */
    case 92:   return 61;  /* R8 -> R8_UNORM */
    case 111:  return 54;  /* R16F -> R16_FLOAT */
    case 112:  return 34;  /* G16R16F -> R16G16_FLOAT */
    case 113:  return 10;  /* A16B16G16R16F -> R16G16B16A16_FLOAT */
    case 114:  return 41;  /* R32F -> R32_FLOAT */
    case 115:  return 16;  /* G32R32F -> R32G32_FLOAT */
    case 116:  return 2;   /* A32B32G32R32F -> R32G32B32A32_FLOAT */
    case 119:  return 89;  /* A2B10G10R10_XR_BIAS -> R10G10B10_XR_BIAS_A2_UNORM */
    case 0x31545844U: return 71;  /* DXT1 -> BC1_UNORM */
    case 0x32545844U: return 74;  /* DXT2/3 -> BC2_UNORM */
    case 0x33545844U: return 77;  /* DXT4/5 -> BC3_UNORM */
    case 0x32595559U: return 107; /* YUY2 */
    default:   return 0;
    }
}

static inline uint32_t o1w_dxgi_to_d3dfmt(uint32_t dxgi) {
    switch (dxgi) {
    case 2:    return 116; /* R32G32B32A32_FLOAT */
    case 10:   return 113; /* R16G16B16A16_FLOAT */
    case 11:   return 36;  /* R16G16B16A16_UNORM */
    case 16:   return 115; /* R32G32_FLOAT */
    case 24:   return 31;  /* R10G10B10A2_UNORM -> D3DDDIFMT_A2B10G10R10 */
    case 28:   return 32;  /* R8G8B8A8_UNORM -> D3DDDIFMT_A8B8G8R8 */
    case 29:   return 32;  /* R8G8B8A8_UNORM_SRGB */
    case 31:   return 63;  /* R8G8B8A8_SNORM */
    case 34:   return 112; /* R16G16_FLOAT */
    case 35:   return 34;  /* R16G16_UNORM */
    case 37:   return 64;  /* R16G16_SNORM */
    case 40:   return 82;  /* D32_FLOAT */
    case 41:   return 114; /* R32_FLOAT */
    case 49:   return 91;  /* R8G8_UNORM */
    case 51:   return 60;  /* R8G8_SNORM */
    case 54:   return 111; /* R16_FLOAT */
    case 55:   return 70;  /* D16_UNORM */
    case 61:   return 92;  /* R8_UNORM */
    case 65:   return 28;  /* A8_UNORM */
    case 71:   return 0x31545844U;
    case 74:   return 0x32545844U;
    case 77:   return 0x33545844U;
    case 85:   return 23;  /* B5G6R5_UNORM */
    case 86:   return 25;  /* B5G5R5A1_UNORM */
    case 87:   return 21;  /* B8G8R8A8_UNORM -> D3DDDIFMT_A8R8G8B8 */
    case 88:   return 22;  /* B8G8R8X8_UNORM -> D3DDDIFMT_X8R8G8B8 */
    case 89:   return 119; /* R10G10B10_XR_BIAS_A2 */
    case 91:   return 21;  /* B8G8R8A8_UNORM_SRGB */
    case 93:   return 22;  /* B8G8R8X8_UNORM_SRGB */
    case 107:  return 0x32595559U;
    case 115:  return 26;  /* B4G4R4A4_UNORM */
    case 121:  return 24;
    case 122:  return 30;
    case 123:  return 50;
    case 124:  return 81;
    case 125:  return 51;
    case 129:  return 35;  /* A2R10G10B10 */
    default:   return 0;
    }
}

/* Bits per pixel for DXGI_FORMAT (matches BasicRender.sys 0x140003198) */
static inline uint32_t o1w_dxgi_bpp(uint32_t f) {
    if (f >= 1 && f <= 4) return 128U;
    if (f >= 5 && f <= 8) return 96U;
    if (f >= 9 && f <= 22) return 64U;
    if ((f >= 23 && f <= 47) || (f >= 87 && f <= 93) || f == 107 || f == 129) return 32U;
    if ((f >= 48 && f <= 59) || f == 85 || f == 86 || f == 115 || f == 121 || f == 122 || f == 124 || f == 125) return 16U;
    if ((f >= 60 && f <= 65) || f == 123) return 8U;
    if (f == 66) return 1U;
    if ((f >= 70 && f <= 72) || (f >= 79 && f <= 81)) return 4U;
    if ((f >= 73 && f <= 78) || (f >= 82 && f <= 84) || (f >= 94 && f <= 99)) return 8U;
    if (f == 103 || f == 106) return 12U;
    if (f == 104 || f == 105) return 24U;
    return 32U;
}

static inline int o1w_dxgi_is_bc(uint32_t f) {
    return (f >= 70U && f <= 84U) || (f >= 94U && f <= 99U);
}

/* Validate 96-byte Allocation PrivateData (matches BasicRender.sys 0x140002790..0x140002834) */
static inline int o1w_validate_alloc_priv(const O1W_ALLOC_PRIV *p) {
    if (!p) return 0;
    if (p->Size == 0U) return 0;
    if (p->DimType == 1U || (p->AllocFlags & 0x00410000U)) {
        if (p->Height != 1U || p->Depth != 1U) return 0;
    } else {
        if (p->Width == 0U || p->Width > 0x800000U) return 0;
        if (p->Height == 0U || p->Height > 0x800000U) return 0;
        if (p->Depth == 0U || p->Depth > 2048U) return 0;
    }
    return 1;
}

/* Fill 96-byte O1W_ALLOC_PRIV for DxgkDdiGetStandardAllocationDriverData (Types 1..4) */
static inline int o1w_fill_std_alloc(
    uint32_t std_type, uint32_t width, uint32_t height, uint32_t d3d_fmt,
    uint32_t ref_num, uint32_t ref_den, uint32_t vidpn_src_id, uint32_t gdi_subtype,
    O1W_ALLOC_PRIV *out, uint32_t *out_pitch)
{
    if (!out) return 0;
    uint8_t *z = (uint8_t *)out;
    for (size_t i = 0; i < sizeof(*out); ++i) z[i] = 0;

    out->DimType   = 3U;
    out->Width     = width;
    out->Height    = height;
    out->Depth     = 1U;
    out->MipLevels = 1U;
    out->ArraySize = 1U;
    out->Field28   = 40U;
    out->Field2C   = 1ULL;

    uint32_t dxgi = (std_type == 3U) ? O1W_DXGI_FORMAT_B8G8R8X8_UNORM : o1w_d3dfmt_to_dxgi(d3d_fmt);
    out->DxgiFormat = dxgi;
    uint32_t bpp = o1w_dxgi_bpp(dxgi);
    uint64_t pitch = 0, size = 0;

    if (std_type == 1U) {
        /* SHAREDPRIMARYSURFACE */
        pitch = ((((uint64_t)width * bpp) >> 3) + 3ULL) & ~3ULL;
        size  = (uint64_t)height * pitch;
        out->RefreshNum    = ref_num;
        out->RefreshDen    = ref_den;
        out->Rotation      = 1U;
        out->VidPnSourceId = vidpn_src_id;
        out->AllocFlags    = O1W_ALLOC_FLAG_SHARED_PRIMARY;
    } else if (std_type == 2U) {
        /* SHADOWSURFACE */
        pitch = ((((uint64_t)width * bpp) >> 3) + 3ULL) & ~3ULL;
        size  = (uint64_t)height * pitch;
        out->AllocFlags = O1W_ALLOC_FLAG_SHADOW;
    } else if (std_type == 3U) {
        /* STAGINGSURFACE */
        pitch = ((((uint64_t)width * bpp) >> 3) + 3ULL) & ~3ULL;
        size  = (uint64_t)height * pitch;
        out->AllocFlags = O1W_ALLOC_FLAG_STAGING;
    } else if (std_type == 4U) {
        /* GDISURFACE */
        if (gdi_subtype == 7U || gdi_subtype == 8U) {
            if (d3d_fmt == 0U) {
                out->DimType = 1U;
                pitch = width;
                size  = (uint64_t)height * pitch;
            } else {
                pitch = ((((uint64_t)width * bpp) >> 3) + 127ULL) & ~127ULL;
                uint64_t h_al = ((uint64_t)height + 3ULL) & ~3ULL;
                size  = h_al * pitch;
            }
            out->AllocFlags = 0x0A08U;
        } else if (gdi_subtype == 1U || gdi_subtype == 6U) {
            uint64_t w_al = ((uint64_t)width + 1ULL) & ~1ULL;
            uint64_t h_al = ((uint64_t)height + 1ULL) & ~1ULL;
            pitch = (((w_al * bpp) >> 3) + 3ULL) & ~3ULL;
            size  = ((h_al * pitch) + 15ULL) & ~15ULL;
            out->AllocFlags = O1W_ALLOC_FLAG_GDI_SURFACE;
        } else {
            pitch = ((((uint64_t)width * bpp) >> 3) + 3ULL) & ~3ULL;
            size  = (uint64_t)height * pitch;
            out->AllocFlags = O1W_ALLOC_FLAG_GDI_SURFACE;
            if (gdi_subtype == 5U) out->AllocFlags |= O1W_ALLOC_FLAG_GDI_SUB5;
        }
    } else {
        return 0;
    }

    if (pitch > 0xFFFFFFFFULL || size > 0xFFFFFFFFULL || size == 0ULL) return 0;
    out->Pitch = (uint32_t)pitch;
    out->Size  = (uint32_t)size;
    if (out_pitch) *out_pitch = (uint32_t)pitch;
    return 1;
}

/* =========================================================================
 * Pure-Integer (0 SIMD / 0 FP) Framebuffer Conversion to DPU X8R8G8B8
 * Supports SDR (BGRA8/BGRX8/RGBA8) & Native HDR10 (R10G10B10A2_UNORM + FP16)
 * ========================================================================= */

/* Convert IEEE-754 binary16 (half-float, scRGB linear 0.0..1.0+) -> 8-bit sRGB (pure integer!) */
static inline uint8_t o1w_fp16_to_u8_srgb(uint16_t h) {
    if (h & 0x8000U) return 0U;              /* negative -> clamp 0 */
    uint32_t exp  = (h >> 10) & 0x1FU;
    uint32_t mant = h & 0x3FFU;
    if (exp == 0x1FU) return (mant == 0U) ? 255U : 0U; /* +Inf -> 255, NaN -> 0 */
    if (exp >= 15U) return 255U;             /* >= 1.0 -> clamp 255 */
    if (exp < 5U) return 0U;                 /* < 2^-10 -> 0 */
    /* Convert to Q12 linear [0..4096]: value = (1024 + mant) >> (25 - exp - 12) = (1024 + mant) >> (13 - exp) */
    uint32_t shift = 13U - exp;
    uint32_t lin12 = (shift < 32U) ? ((1024U + mant) >> shift) : 0U;
    if (lin12 >= 4096U) return 255U;
    /* Fast integer sqrt approximation for gamma ~2.0 (sRGB ~ x^(1/2.2)):
     * sqrt(lin12 * 16) in [0..256] via 5-step Newton-Raphson */
    uint32_t v = lin12 << 4; /* 0..65535 */
    if (v == 0U) return 0U;
    uint32_t x = (v >> 8) + 16U;
    x = (x + v / x) >> 1;
    x = (x + v / x) >> 1;
    x = (x + v / x) >> 1;
    x = (x + v / x) >> 1;
    return (x > 255U) ? 255U : (uint8_t)x;
}

/* Convert full frame from WARP primary allocation to DPU Write-Combined X8R8G8B8 framebuffer.
 * Returns number of pixels written (0 on unsupported/invalid args). */
static inline uint64_t o1w_blit_primary_to_dpu(
    uint8_t *dst_fb, uint32_t dst_pitch, uint32_t dst_w, uint32_t dst_h,
    const uint8_t *src_va, uint32_t src_pitch, uint32_t src_w, uint32_t src_h,
    uint32_t dxgi_fmt)
{
    if (!dst_fb || !src_va || dst_w == 0U || dst_h == 0U || src_w == 0U || src_h == 0U) return 0ULL;
    uint32_t w = (src_w < dst_w) ? src_w : dst_w;
    uint32_t h = (src_h < dst_h) ? src_h : dst_h;

    if (dxgi_fmt == O1W_DXGI_FORMAT_B8G8R8A8_UNORM ||
        dxgi_fmt == O1W_DXGI_FORMAT_B8G8R8X8_UNORM ||
        dxgi_fmt == O1W_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
        dxgi_fmt == O1W_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB) {
        for (uint32_t y = 0U; y < h; ++y) {
            uint32_t *d = (uint32_t *)(dst_fb + (size_t)y * dst_pitch);
            const uint32_t *s = (const uint32_t *)(src_va + (size_t)y * src_pitch);
            for (uint32_t x = 0U; x < w; ++x) d[x] = s[x];
        }
        return (uint64_t)w * (uint64_t)h;
    }

    if (dxgi_fmt == O1W_DXGI_FORMAT_R8G8B8A8_UNORM ||
        dxgi_fmt == O1W_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
        for (uint32_t y = 0U; y < h; ++y) {
            uint32_t *d = (uint32_t *)(dst_fb + (size_t)y * dst_pitch);
            const uint32_t *s = (const uint32_t *)(src_va + (size_t)y * src_pitch);
            for (uint32_t x = 0U; x < w; ++x) {
                uint32_t p = s[x]; /* R=[7:0], G=[15:8], B=[23:16], A=[31:24] */
                d[x] = 0xFF000000U | ((p & 0x000000FFU) << 16) | (p & 0x0000FF00U) | ((p >> 16) & 0x000000FFU);
            }
        }
        return (uint64_t)w * (uint64_t)h;
    }

    if (dxgi_fmt == O1W_DXGI_FORMAT_R10G10B10A2_UNORM ||
        dxgi_fmt == O1W_DXGI_FORMAT_R10G10B10_XR_BIAS_A2) {
        /* 2x2 ordered Bayer dither offsets in [0..3] for smooth 10->8 bit HDR10 gradients */
        static const uint32_t bayer[4] = { 0U, 2U, 3U, 1U };
        for (uint32_t y = 0U; y < h; ++y) {
            uint32_t *d = (uint32_t *)(dst_fb + (size_t)y * dst_pitch);
            const uint32_t *s = (const uint32_t *)(src_va + (size_t)y * src_pitch);
            uint32_t by = (y & 1U) << 1;
            for (uint32_t x = 0U; x < w; ++x) {
                uint32_t p = s[x]; /* R=[9:0], G=[19:10], B=[29:20], A=[31:30] */
                uint32_t dth = bayer[by | (x & 1U)];
                uint32_t r = ((p & 0x3FFU) + dth) >> 2;
                uint32_t g = (((p >> 10) & 0x3FFU) + dth) >> 2;
                uint32_t b = (((p >> 20) & 0x3FFU) + dth) >> 2;
                if (r > 255U) r = 255U;
                if (g > 255U) g = 255U;
                if (b > 255U) b = 255U;
                d[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
            }
        }
        return (uint64_t)w * (uint64_t)h;
    }

    if (dxgi_fmt == O1W_DXGI_FORMAT_R16G16B16A16_FLOAT) {
        for (uint32_t y = 0U; y < h; ++y) {
            uint32_t *d = (uint32_t *)(dst_fb + (size_t)y * dst_pitch);
            const uint16_t *s = (const uint16_t *)(src_va + (size_t)y * src_pitch);
            for (uint32_t x = 0U; x < w; ++x) {
                uint32_t r = o1w_fp16_to_u8_srgb(s[x * 4U + 0U]);
                uint32_t g = o1w_fp16_to_u8_srgb(s[x * 4U + 1U]);
                uint32_t b = o1w_fp16_to_u8_srgb(s[x * 4U + 2U]);
                d[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
            }
        }
        return (uint64_t)w * (uint64_t)h;
    }

    return 0ULL;
}

/* =========================================================================
 * QAI Payload Fillers (Host-Testable, Exact BasicRender + dxgkrnl Offsets)
 * ========================================================================= */

static inline int o1w_fill_qai_umdriverprivate(uint8_t *out, uint32_t out_sz) {
    if (!out || out_sz < 8U) return 0;
    uint32_t *u = (uint32_t *)out;
    u[0] = 2U;                     /* Magic = 2 (BasicRender.sys 0x14000255C) */
    u[1] = DXGKDDI_WDDMv2_5_VAL;   /* 0x2500 -> enables 77 D3D10/11/12 DDI versions + Escape 13 */
    if (out_sz >= 12U) u[2] = 1U;  /* Flags = 1 -> Escape + SubmitCommandVirtual mode, no SoftGPU/GPU-PV */
    return 1;
}

static inline int o1w_fill_qai_drivercaps(uint8_t *out, uint32_t out_sz, uint32_t node_count) {
    /* Build 26200 dxgkrnl 0x1400e7190: Version 0xA002 (40962, >= 36866 and < 57347) expects 584B (0x248) for QAI type 1 DRIVERCAPS.
     * Highest write offset is +0x21B (uint16 at +0x21A), fully within 0x248. */
    if (!out || out_sz < 0x248U) return 0;
    /* Preserve caller-initialized bits while applying exact BasicRender + Full Display+Render WDDM 2.5 caps */
    *(uint64_t *)(out + 0x000U) = 0xFFFFFFFFFFFFFFFFULL; /* HighestAcceptableAddress */
    uint32_t pres = *(uint32_t *)(out + 0x034U);
    *(uint32_t *)(out + 0x034U) = (pres & 0xFFF6FFFBU) | 0x1006C003U; /* PresentationCaps */
    *(uint32_t *)(out + 0x03CU) |= 0x00000012U; /* FlipCaps: FlipOnVSyncMmIo(0x2) | FlipIndependent(0x10) */
    *(uint32_t *)(out + 0x040U) |= 0x00000015U; /* SchedulingCaps: MultiEngineAware(0x1) | CancelCommandAware(0x4) | 0x10 */
    *(uint32_t *)(out + 0x044U) |= 0x000080B8U; /* MemoryManagementCaps: exact BasicRender (NO GpuMmuSupported bit 6!) */
    *(uint32_t *)(out + 0x04CU)  = node_count;  /* NbAsymetricProcessingNodes (3..62) */
    *(uint32_t *)(out + 0x150U)  = DXGKDDI_WDDMv2_5_VAL; /* WDDMVersion = 0x2500 */
    *(uint64_t *)(out + 0x210U)  = 0x000001F4000001F4ULL; /* PreemptionCaps (500/500) */
    *(uint16_t *)(out + 0x218U)  = 0x0101U;     /* SupportNonVGA (+0x218) | SupportSmoothRotation (+0x219) */
    *(uint16_t *)(out + 0x21AU)  = 0x0101U;     /* SupportPerEngineTDR (+0x21A) | SupportDirectFlip (+0x21B) */
    return 1;
}

/* Exact BasicRender.sys QAI(5) QUERYSEGMENT3 & QAI(11) QUERYSEGMENT4 */
static inline int o1w_fill_qai_segment(uint32_t qai_type, uint8_t *out, uint32_t out_sz, uint64_t total_ram_bytes) {
    if (!out) return 0;
    if (qai_type == O1W_QAI_QUERYSEGMENT3 && out_sz < 0x20U) return 0;
    if (qai_type == O1W_QAI_QUERYSEGMENT4 && out_sz < 0x28U) return 0;

    uint8_t *desc = *(uint8_t **)(out + 0x08U);
    if (!desc) {
        *(uint32_t *)(out + 0x00U) = 1U; /* NbSegment = 1 */
        return 1;
    }
    *(uint32_t *)(out + 0x10U) = 1U;     /* PagingBufferSegmentId */
    *(uint32_t *)(out + 0x14U) = 0x1000U;/* PagingBufferSize = 4096 */
    *(uint32_t *)(out + 0x18U) = 0x130U; /* PagingBufferPrivateDataSize = 304 */

    uint32_t seg_flags = *(uint32_t *)(desc + 0x00U) | 0x00080415U;
    *(uint32_t *)(desc + 0x00U) = seg_flags;
    *(uint64_t *)(desc + 0x08U) = 0x00000000C0000000ULL; /* 3 GiB segment size */
    if (total_ram_bytes == 0ULL) total_ram_bytes = 0x0000000100000000ULL; /* 4 GiB fallback */

    if (qai_type == O1W_QAI_QUERYSEGMENT3) {
        *(uint64_t *)(desc + 0x10U) = 0xFFFFFFFE00000000ULL;
        *(uint64_t *)(desc + 0x18U) = total_ram_bytes;
        *(uint64_t *)(desc + 0x30U) = total_ram_bytes;
    } else {
        *(uint64_t *)(desc + 0x10U) = total_ram_bytes;
        *(uint64_t *)(desc + 0x18U) = total_ram_bytes;
        *(uint64_t *)(desc + 0x28U) = 0xFFFFFFFE00000000ULL;
    }
    return 1;
}

/* =========================================================================
 * QAI 24/25/26/27 Perf Data Fillers (Exact WDK d3dkmdt.h Layouts, Pure Integer)
 * ========================================================================= */

/* QAI 24 DXGK_NODE_PERFDATA (48 bytes):
 * +0x00 ULONGLONG Frequency, +0x08 MaxFrequency, +0x10 MaxFrequencyOC,
 * +0x18 ULONG Voltage, +0x1C VoltageMax, +0x20 VoltageMaxOC,
 * +0x24 pad[4], +0x28 ULONGLONG MaxTransitionLatency */
static inline int o1w_fill_qai_node_perfdata(uint8_t *out, uint32_t out_sz, uint32_t node_ordinal) {
    (void)node_ordinal;
    if (!out || out_sz < 48U) return 0;
    for (uint32_t i = 0U; i < 48U; ++i) out[i] = 0U;
    *(uint64_t *)(out + 0x00U) = O1W_PERF_GPU_FREQ_HZ;
    *(uint64_t *)(out + 0x08U) = O1W_PERF_GPU_FREQ_HZ;
    *(uint64_t *)(out + 0x10U) = O1W_PERF_GPU_FREQ_HZ;
    *(uint32_t *)(out + 0x18U) = 0U;
    *(uint32_t *)(out + 0x1CU) = 0U;
    *(uint32_t *)(out + 0x20U) = 0U;
    *(uint64_t *)(out + 0x28U) = 0ULL;
    return 1;
}

/* QAI 25 DXGK_ADAPTER_PERFDATA (56 bytes, 8-byte aligned):
 * +0x00 ULONGLONG MemoryFrequency, +0x08 MaxMemoryFrequency, +0x10 MaxMemoryFrequencyOC,
 * +0x18 MemoryBandwidth, +0x20 PCIEBandwidth,
 * +0x28 ULONG FanRPM, +0x2C Power, +0x30 Temperature,
 * +0x34 UCHAR PowerStateOverride, +0x35..+0x37 pad[3] */
static inline int o1w_fill_qai_adapter_perfdata(uint8_t *out, uint32_t out_sz) {
    if (!out || out_sz < 56U) return 0;
    for (uint32_t i = 0U; i < 56U; ++i) out[i] = 0U;
    *(uint64_t *)(out + 0x00U) = O1W_PERF_MEM_FREQ_HZ;
    *(uint64_t *)(out + 0x08U) = O1W_PERF_MEM_FREQ_HZ;
    *(uint64_t *)(out + 0x10U) = O1W_PERF_MEM_FREQ_HZ;
    *(uint64_t *)(out + 0x18U) = 0ULL;
    *(uint64_t *)(out + 0x20U) = 0ULL;
    *(uint32_t *)(out + 0x28U) = 0U;
    *(uint32_t *)(out + 0x2CU) = 0U;
    *(uint32_t *)(out + 0x30U) = O1W_PERF_ADAPTER_TEMP_DECI_C;
    out[0x34U] = 0U;
    return 1;
}

/* QAI 26 DXGK_ADAPTER_PERFDATACAPS (validator requires OutputDataSize==28; packed 28B, do NOT write byte 32):
 * +0x00 ULONGLONG MaxMemoryBandwidth, +0x08 ULONGLONG MaxPCIEBandwidth,
 * +0x10 ULONG MaxFanRPM, +0x14 ULONG TemperatureMax, +0x18 ULONG TemperatureWarning */
static inline int o1w_fill_qai_adapter_perfdata_caps(uint8_t *out, uint32_t out_sz) {
    if (!out || out_sz < 28U) return 0;
    for (uint32_t i = 0U; i < 28U; ++i) out[i] = 0U;
    *(uint64_t *)(out + 0x00U) = O1W_PERF_MAX_MEM_BANDWIDTH;
    *(uint64_t *)(out + 0x08U) = 0ULL;
    *(uint32_t *)(out + 0x10U) = 0U;
    *(uint32_t *)(out + 0x14U) = O1W_PERF_TEMP_MAX_DECI_C;
    *(uint32_t *)(out + 0x18U) = O1W_PERF_TEMP_WARN_DECI_C;
    return 1;
}

/* QAI 27 DXGK_GPUVERSION (128 bytes): WCHAR BiosVersion[32] + WCHAR GpuArchitecture[32] */
static inline int o1w_fill_qai_gpuversion(uint8_t *out, uint32_t out_sz) {
    if (!out || out_sz < 128U) return 0;
    for (uint32_t i = 0U; i < 128U; ++i) out[i] = 0U;
    static const char k_bios[] = "XRING O1";
    static const char k_arch[] = "Immortalis-G925 MC16";
    for (uint32_t i = 0U; k_bios[i] != '\0'; ++i) {
        uint16_t w = (uint16_t)(uint8_t)k_bios[i];
        out[i * 2U] = (uint8_t)(w & 0xFFU);
        out[i * 2U + 1U] = (uint8_t)(w >> 8);
    }
    for (uint32_t i = 0U; k_arch[i] != '\0'; ++i) {
        uint16_t w = (uint16_t)(uint8_t)k_arch[i];
        out[64U + i * 2U] = (uint8_t)(w & 0xFFU);
        out[64U + i * 2U + 1U] = (uint8_t)(w >> 8);
    }
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* O1DISP_WDDM25_CORE_H */
