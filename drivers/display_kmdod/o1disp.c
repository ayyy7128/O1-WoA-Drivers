/*
 * o1disp.c - Xiaomi Pad 7 Ultra (jinghu / XRING O1) Native WDDM Display-Only Driver (KMDOD)
 *
 * Features (P1-A):
 *  - Freestanding ARM64 Windows WDDM KMDOD (no WDK/displib.lib required; -mgeneral-regs-only, 0 SIMD)
 *  - Exact Windows 11 Build 26200.8037 ARM64 \Device\DxgKrnl bootstrap (IOCTL 0x00230043) and
 *    336-byte KMDDOD_INITIALIZATION_DATA ABI verified byte-for-byte against BasicDisplay.sys
 *  - Exposes native 3200x2136 @ 120 Hz (Default/Preferred), 90 Hz, and 60 Hz VidPN & Monitor modes
 *  - Write-Combined framebuffer mapping + zero-latency DPU (0xE7000000) CMD-mode scene flush on every
 *    PresentDisplayOnly + adaptive 120/90/60 Hz DPU scanout timer
 *  - Native Windows brightness slider via GUID_DEVINTERFACE_BRIGHTNESS (v1) & BRIGHTNESS_2 (v2),
 *    driving Dual-DSI2 CRI (0xE8081000 + 0xE8181000) 14-bit DCS Long Write 0x39 [0x51, hi, lo]
 *    and 120/90/60 Hz DCS Short Write 0x15 [0x2F, mode] (verified against jinghu xring_drm.ko)
 *  - Full diagnostic logging to \SystemRoot\O1Drivers\o1disp.log
 */

#include <stdint.h>
#include <stddef.h>

#ifdef O1DISP_HOST_TEST
#include <string.h>
#endif

/* =========================================================================
 * Basic Windows Kernel Types (Freestanding ARM64 LLP64)
 * ========================================================================= */

typedef int32_t  NTSTATUS;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef uint16_t USHORT;
typedef uint8_t  UCHAR;
typedef uint8_t  BOOLEAN;
typedef uint64_t ULONGLONG;
typedef int64_t  LONGLONG;
typedef uint64_t SIZE_T;
typedef void    *PVOID;
typedef void    *HANDLE;
typedef uint16_t WCHAR;

#define STATUS_SUCCESS                    ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                    ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL               ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_IMPLEMENTED            ((NTSTATUS)0xC0000002L)
#define STATUS_INVALID_PARAMETER          ((NTSTATUS)0xC000000DL)
#define STATUS_NO_MEMORY                  ((NTSTATUS)0xC0000017L)
#define STATUS_BUFFER_TOO_SMALL           ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES     ((NTSTATUS)0xC000009AL)
#define STATUS_NOT_SUPPORTED              ((NTSTATUS)0xC00000BBL)
#define STATUS_IMAGE_ALREADY_LOADED       ((NTSTATUS)0xC000010EL)
#define STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET ((NTSTATUS)0x401E0305L)
#define STATUS_GRAPHICS_DATASET_IS_EMPTY  ((NTSTATUS)0x401E0306L)
#define STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET     ((NTSTATUS)0xC01E0314L)
#define STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN ((NTSTATUS)0xC01E0323L)
#define STATUS_GRAPHICS_MONITOR_NO_MORE_DESCRIPTOR_DATA ((NTSTATUS)0x401E0329L)
#define STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA          ((NTSTATUS)0xC01D0008L)
#define STATUS_GRAPHICS_NO_AVAILABLE_IMPORTANCE_ORDINALS ((NTSTATUS)0xC01E0354L)

#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)

#define O1DISP_POOL_TAG 0x50534431U /* '1DSP' */
#define POOL_FLAG_NON_PAGED 0x0000000000000040ULL

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG           Length;
    ULONG           Pad0;
    HANDLE          RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG           Attributes;
    ULONG           Pad1;
    PVOID           SecurityDescriptor;
    PVOID           SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID    Pointer;
    };
    ULONGLONG Information;
} IO_STATUS_BLOCK;

typedef union _LARGE_INTEGER {
    struct {
        ULONG LowPart;
        LONG  HighPart;
    };
    LONGLONG QuadPart;
} LARGE_INTEGER;

typedef struct _POINT {
    LONG x;
    LONG y;
} POINT;

typedef struct _RECT {
    LONG left;
    LONG top;
    LONG right;
    LONG bottom;
} RECT;

typedef struct _INTERFACE {
    USHORT Size;
    USHORT Version;
    PVOID  Context;
    void (*InterfaceReference)(PVOID Context);
    void (*InterfaceDereference)(PVOID Context);
} INTERFACE;

/* =========================================================================
 * WDDM KMDOD ABI Structures (Verified Byte-for-Byte vs Build 26200 BasicDisplay.sys)
 * ========================================================================= */

#define IOCTL_VIDEO_DDI_INITIALIZE_DISPLAY_ONLY 0x00230043U
#define DXGKDDI_INTERFACE_VERSION_WDDM3_2       0x00011007U
#define DXGKDDI_WDDMv1_2                        0x00001200U
#define DXGKDDI_WDDMv1_3                        0x00001300U
#define DXGKDDI_WDDMv2_3                        0x00002300U
#define DXGKDDI_WDDMv2_5                        0x00002500U

#define DXGK_INTERRUPT_CRTC_VSYNC               2U
#define DXGK_INTERRUPT_DISPLAYONLY_VSYNC        5U
#define EX_TIMER_HIGH_RESOLUTION                0x00000004U

#define D3DDDIFMT_A8R8G8B8          21U
#define D3DDDIFMT_X8R8G8B8          22U
#define D3DDDIFMT_A2B10G10R10       31U
#define D3DDDIFMT_A2R10G10B10       35U
#define D3DDDI_ID_UNINITIALIZED     0xFFFFFFFFU
#define D3DDDI_ID_ALL               0xFFFFFFFDU
#define D3DKMDT_FREQUENCY_NOTSPECIFIED 0xFFFFFFFEU
#define D3DKMDT_WIRE_RGB_BPC8       (1U << 3)
#define D3DKMDT_WIRE_RGB_BPC10      (1U << 4)

#define D3DKMDT_VOT_INTERNAL        0x80000000U
#define D3DKMDT_MOA_NONE            1U
#define HpdAwarenessAlwaysConnected 4U
#define TypeVideoOutput             1U
#define TypeIntegratedDisplay       3U

#define StatusConnection            1U
#define StatusRotation              2U

#define DXGKQAITYPE_DRIVERCAPS                    1U
#define DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION 16U
#define DXGKQAITYPE_QUERYCOLORIMETRYOVERRIDES    19U
#define DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR2 23U

#define DXGK_MONITORLINKINFO_CAP_WIDECOLORSPACE      0x0002U
#define DXGK_MONITORLINKINFO_CAP_HIGHCOLORSPACE      0x0004U
#define DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORSPACE   0x0008U
#define DXGK_MONITORLINKINFO_CAP_DYNAMICBPC          0x0010U
#define DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORFMT     0x0020U

#define DXGK_COLORIMETRY_FLAG_BT2020YCC              0x0001U
#define DXGK_COLORIMETRY_FLAG_BT2020RGB              0x0002U
#define DXGK_COLORIMETRY_FLAG_ST2084                 0x0004U

#define DXGK_DISPLAY_TECH_OLED                       3U
#define DXGK_DISPLAY_DESCRIPTOR_TYPE_EDID            1U

#define D3DKMDT_RMT_GRAPHICS        1U
#define D3DKMDT_CB_SRGB             2U
#define D3DKMDT_CB_SCRGB            3U
#define D3DKMDT_PVAM_DIRECT         1U
#define D3DKMDT_VSS_OTHER           255U
#define D3DDDI_VSSLO_PROGRESSIVE    1U
#define D3DKMDT_MCO_DRIVER          5U
#define D3DKMDT_MP_PREFERRED        1U
#define D3DKMDT_MP_NOTPREFERRED     2U

#define D3DKMDT_VPPS_IDENTITY       1U
#define D3DKMDT_VPPS_UNPINNED       254U
#define D3DKMDT_VPPR_IDENTITY       1U
#define D3DKMDT_VPPR_ROTATE90       2U
#define D3DKMDT_VPPR_ROTATE180      3U
#define D3DKMDT_VPPR_ROTATE270      4U
#define D3DKMDT_VPPR_UNPINNED       254U

#define D3DKMDT_EPT_NOPIVOT         0U
#define D3DKMDT_EPT_VIDPNSOURCE     1U
#define D3DKMDT_EPT_VIDPNTARGET     2U
#define D3DKMDT_EPT_SCALING         3U
#define D3DKMDT_EPT_ROTATION        4U

typedef struct _DXGK_START_INFO {
    ULONG RequiredDmaQueueEntry;
    GUID  AdapterGuid;
    ULONGLONG AdapterLuid;
    ULONG Flags;
    ULONG Pad0;
} DXGK_START_INFO;

typedef struct _DXGK_DISPLAY_INFORMATION {
    ULONG         Width;
    ULONG         Height;
    ULONG         Pitch;
    ULONG         ColorFormat;
    LARGE_INTEGER PhysicAddress;
    ULONG         TargetId;
    ULONG         AcpiId;
} DXGK_DISPLAY_INFORMATION;

_Static_assert(sizeof(DXGK_DISPLAY_INFORMATION) == 32, "DXGK_DISPLAY_INFORMATION must be 32B");

typedef struct _DXGK_CHILD_DESCRIPTOR {
    ULONG   ChildDeviceType; /* +0x00: 1=TypeVideoOutput, 3=TypeIntegratedDisplay */
    union {
        struct {
            ULONG   InterfaceTechnology;         /* +0x04 */
            ULONG   MonitorOrientationAwareness; /* +0x08 */
            BOOLEAN SupportsSdtvModes;           /* +0x0C */
            UCHAR   Pad0[3];                     /* +0x0D */
        } VideoOutput;
        struct {
            ULONG   InterfaceTechnology;         /* +0x04 */
            USHORT  DescriptorLength;            /* +0x08 (verified in dxgkrnl 0x1401fa970) */
            USHORT  Pad0;                        /* +0x0A */
            ULONG   Pad1;                        /* +0x0C */
        } IntegratedDisplay;
    };
    ULONG   HpdAwareness;                /* +0x10 */
    ULONG   AcpiUid;                     /* +0x14 */
    ULONG   ChildUid;                    /* +0x18 */
} DXGK_CHILD_DESCRIPTOR;

_Static_assert(sizeof(DXGK_CHILD_DESCRIPTOR) == 28, "DXGK_CHILD_DESCRIPTOR must be 28B");
_Static_assert(offsetof(DXGK_CHILD_DESCRIPTOR, IntegratedDisplay.InterfaceTechnology) == 4, "IntegratedDisplay.InterfaceTechnology +4");
_Static_assert(offsetof(DXGK_CHILD_DESCRIPTOR, IntegratedDisplay.DescriptorLength) == 8, "IntegratedDisplay.DescriptorLength +8");
_Static_assert(offsetof(DXGK_CHILD_DESCRIPTOR, HpdAwareness) == 16, "HpdAwareness +16");
_Static_assert(offsetof(DXGK_CHILD_DESCRIPTOR, ChildUid) == 24, "ChildUid +24");

typedef struct _DXGK_CHILD_STATUS {
    ULONG Type;      /* +0x00 */
    ULONG ChildUid;  /* +0x04 */
    union {
        struct {
            BOOLEAN Connected;
        } HotPlug;
        struct {
            UCHAR Angle;
        } Rotation;
        ULONG Raw;
    };               /* +0x08 */
} DXGK_CHILD_STATUS;

typedef struct _DXGK_DEVICE_DESCRIPTOR {
    ULONG DescriptorOffset;
    ULONG DescriptorLength;
    PVOID DescriptorBuffer;
} DXGK_DEVICE_DESCRIPTOR;

typedef struct _DXGKARG_QUERYADAPTERINFO {
    ULONG Type;                /* +0x00 */
    ULONG Pad0;
    PVOID pInputData;          /* +0x08 */
    ULONG InputDataSize;       /* +0x10 */
    ULONG Pad1;
    PVOID pOutputData;         /* +0x18 */
    ULONG OutputDataSize;      /* +0x20 */
    ULONG Flags;               /* +0x24 */
    HANDLE hKmdProcessHandle;  /* +0x28 */
} DXGKARG_QUERYADAPTERINFO;

_Static_assert(offsetof(DXGKARG_QUERYADAPTERINFO, pOutputData) == 24, "pOutputData off 24");
_Static_assert(offsetof(DXGKARG_QUERYADAPTERINFO, OutputDataSize) == 32, "OutputDataSize off 32");

typedef struct _DXGK_QUERY_INTERFACE {
    const GUID *InterfaceType; /* +0x00 */
    USHORT      Size;          /* +0x08 */
    USHORT      Version;       /* +0x0A */
    ULONG       Pad0;
    INTERFACE  *Interface;     /* +0x10 */
    PVOID       InterfaceSpecificData; /* +0x18 */
} DXGK_QUERY_INTERFACE;

typedef struct _D3DKMT_MOVE_RECT {
    POINT SourcePoint; /* +0x00 */
    RECT  DestRect;    /* +0x08 */
} D3DKMT_MOVE_RECT;

_Static_assert(sizeof(D3DKMT_MOVE_RECT) == 24, "D3DKMT_MOVE_RECT must be 24B");

typedef struct _DXGKARG_PRESENT_DISPLAYONLY {
    ULONG            VidPnSourceId; /* +0x00 */
    ULONG            Pad0;
    PVOID            pSource;       /* +0x08 */
    ULONG            BytesPerPixel; /* +0x10 */
    LONG             Pitch;         /* +0x14 */
    ULONG            Flags;         /* +0x18 (bit0 = Rotate) */
    ULONG            NumMoves;      /* +0x1C */
    D3DKMT_MOVE_RECT *pMoves;       /* +0x20 */
    ULONG            NumDirtyRects; /* +0x28 */
    ULONG            Pad1;
    RECT            *pDirtyRect;    /* +0x30 */
} DXGKARG_PRESENT_DISPLAYONLY;

_Static_assert(offsetof(DXGKARG_PRESENT_DISPLAYONLY, pSource) == 8, "pSource off 8");
_Static_assert(offsetof(DXGKARG_PRESENT_DISPLAYONLY, BytesPerPixel) == 16, "BytesPerPixel off 16");
_Static_assert(offsetof(DXGKARG_PRESENT_DISPLAYONLY, NumMoves) == 28, "NumMoves off 28");
_Static_assert(offsetof(DXGKARG_PRESENT_DISPLAYONLY, pMoves) == 32, "pMoves off 32");
_Static_assert(offsetof(DXGKARG_PRESENT_DISPLAYONLY, NumDirtyRects) == 40, "NumDirtyRects off 40");
_Static_assert(offsetof(DXGKARG_PRESENT_DISPLAYONLY, pDirtyRect) == 48, "pDirtyRect off 48");

typedef struct _DXGKARG_ISSUPPORTEDVIDPN {
    HANDLE  hDesiredVidPn;
    BOOLEAN IsVidPnSupported;
    UCHAR   Pad[7];
} DXGKARG_ISSUPPORTEDVIDPN;

typedef struct _DXGKARG_RECOMMENDFUNCTIONALVIDPN {
    ULONG  NumberOfVidPnTargets;
    ULONG  Pad0;
    const ULONG *pVidPnTargetPrioritizationVector;
    HANDLE hRecommendedFunctionalVidPn;
    ULONG  RequestReason;
    ULONG  Pad1;
    PVOID  pPrivateDriverData;
    ULONG  PrivateDriverDataSize;
    ULONG  Pad2;
} DXGKARG_RECOMMENDFUNCTIONALVIDPN;

typedef struct _DXGKARG_ENUMVIDPNCOFUNCMODALITY {
    HANDLE hConstrainingVidPn; /* +0x00 */
    ULONG  EnumPivotType;      /* +0x08 */
    ULONG  PivotSourceId;      /* +0x0C */
    ULONG  PivotTargetId;      /* +0x10 */
    ULONG  Pad0;
} DXGKARG_ENUMVIDPNCOFUNCMODALITY;

typedef struct _DXGKARG_SETVIDPNSOURCEVISIBILITY {
    ULONG   VidPnSourceId;
    BOOLEAN Visible;
    UCHAR   Pad[3];
} DXGKARG_SETVIDPNSOURCEVISIBILITY;

typedef struct _DXGKARG_COMMITVIDPN {
    HANDLE hFunctionalVidPn;      /* +0x00 */
    ULONG  AffectedVidPnSourceId; /* +0x08 */
    ULONG  MonitorConnectivityChecks; /* +0x0C */
    HANDLE hPrimaryAllocation;    /* +0x10 */
    ULONG  Flags;                 /* +0x18 (bit1 = PathPoweredOff) */
    ULONG  Pad0;
} DXGKARG_COMMITVIDPN;

typedef struct _DXGKARG_QUERYVIDPNHWCAPABILITY {
    HANDLE hFunctionalVidPn; /* +0x00 */
    ULONG  SourceId;         /* +0x08 */
    ULONG  TargetId;         /* +0x0C */
    ULONG  Capabilities;     /* +0x10 */
    ULONG  Pad0;
} DXGKARG_QUERYVIDPNHWCAPABILITY;

typedef struct _DXGKARG_GETSCANLINE {
    ULONG   VidPnTargetId;   /* +0x00 (in) */
    BOOLEAN InVerticalBlank; /* +0x04 (out) */
    UCHAR   Pad[3];          /* +0x05 */
    ULONG   ScanLine;        /* +0x08 (out) */
} DXGKARG_GETSCANLINE;

_Static_assert(sizeof(DXGKARG_GETSCANLINE) == 12, "DXGKARG_GETSCANLINE must be 12B");

typedef struct _DXGKARGCB_NOTIFY_INTERRUPT_DATA {
    ULONG InterruptType; /* +0x00: 5 = DXGK_INTERRUPT_DISPLAYONLY_VSYNC */
    ULONG Pad0;          /* +0x04 */
    union {
        struct {
            ULONG VidPnTargetId; /* +0x08 (verified in Build 26200 dxgkrnl 0x14007a6b8) */
        } DisplayOnlyVsync;
        uint64_t Raw[8];
    };
} DXGKARGCB_NOTIFY_INTERRUPT_DATA;

_Static_assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, DisplayOnlyVsync.VidPnTargetId) == 8, "DisplayOnlyVsync.VidPnTargetId +0x08");

/* VidPN Mode Info Structures (Verified vs BasicDisplay.sys AddSourceMode / AddTargetMode / RecommendMonitorModes) */
typedef struct _D3DKMDT_2DREGION {
    ULONG cx;
    ULONG cy;
} D3DKMDT_2DREGION;

typedef struct _D3DDDI_RATIONAL {
    ULONG Numerator;
    ULONG Denominator;
} D3DDDI_RATIONAL;

typedef struct _D3DKMDT_VIDEO_SIGNAL_INFO {
    ULONG           VideoStandard;    /* +0x00 (in parent: +0x08) */
    D3DKMDT_2DREGION TotalSize;       /* +0x04 (+0x0C) */
    D3DKMDT_2DREGION ActiveSize;      /* +0x0C (+0x14) */
    D3DDDI_RATIONAL VSyncFreq;        /* +0x14 (+0x1C) */
    D3DDDI_RATIONAL HSyncFreq;        /* +0x1C (+0x24) */
    SIZE_T          PixelRate;        /* +0x28 (+0x30) - naturally 8B aligned! */
    ULONG           AdditionalSignalInfo; /* +0x30 (+0x38): bits[2:0]=ScanLineOrdering */
    ULONG           Pad0;             /* +0x34 (+0x3C) */
} D3DKMDT_VIDEO_SIGNAL_INFO;

_Static_assert(sizeof(D3DKMDT_VIDEO_SIGNAL_INFO) == 56, "D3DKMDT_VIDEO_SIGNAL_INFO must be 56B");

/* DXGK_COLORIMETRY (52B, verified vs Build 26200 dxgkrnl 0x1402088b0 & 0x1402194f4) */
typedef struct _DXGK_COLORIMETRY {
    D3DKMDT_2DREGION RedPoint;                 /* +0x00: 10-bit CIE 1931 [1..1023] */
    D3DKMDT_2DREGION GreenPoint;               /* +0x08 */
    D3DKMDT_2DREGION BluePoint;                /* +0x10 */
    D3DKMDT_2DREGION WhitePoint;               /* +0x18 */
    ULONG            MinLuminance;             /* +0x20: 0.0001 nits */
    ULONG            MaxLuminance;             /* +0x24: 0.0001 nits */
    ULONG            MaxFullFrameLuminance;    /* +0x28: 0.0001 nits */
    ULONG            FormatBitDepths;          /* +0x2C: bits[1:0]=0, bits[7:2]=RGB bpc */
    ULONG            StandardColorimetryFlags; /* +0x30: bit0=BT2020YCC, bit1=BT2020RGB, bit2=ST2084 */
} DXGK_COLORIMETRY;

_Static_assert(sizeof(DXGK_COLORIMETRY) == 52, "DXGK_COLORIMETRY must be 52B");

/* DXGK_QUERYINTEGRATEDDISPLAYOUT2 (128B, QAI type 23; verified vs dxgkrnl 0x1402047bc, 0x140208bc8, 0x14026d6e0) */
typedef struct _DXGK_QUERYINTEGRATEDDISPLAYOUT2 {
    ULONG                     Flags;             /* +0x00: < 16 */
    ULONG                     Pad0;              /* +0x04 */
    D3DKMDT_VIDEO_SIGNAL_INFO NativeTiming;      /* +0x08..+0x3F (56B) */
    ULONG                     LinkCapabilities;  /* +0x40 (64): DXGK_MONITORLINKINFO_CAPABILITIES */
    DXGK_COLORIMETRY          Colorimetry;       /* +0x44..+0x77 (68..119, 52B) */
    UCHAR                     NativeOrientation; /* +0x78 (120): 1..4 (1 = Identity) */
    UCHAR                     DisplayTechnology; /* +0x79 (121): 1..5 (3 = OLED) */
    UCHAR                     BuiltInPanelIndex; /* +0x7A (122): <= 16 (0) */
    UCHAR                     DescriptorType;    /* +0x7B (123): 1 = EDID */
    ULONG                     DitheringSupport;  /* +0x7C (124): 0 */
} DXGK_QUERYINTEGRATEDDISPLAYOUT2;

_Static_assert(sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2) == 128, "DXGK_QUERYINTEGRATEDDISPLAYOUT2 must be 128B");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, NativeTiming) == 8, "NativeTiming +8");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, LinkCapabilities) == 64, "LinkCapabilities +64");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, Colorimetry) == 68, "Colorimetry +68");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, NativeOrientation) == 120, "NativeOrientation +120");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DisplayTechnology) == 121, "DisplayTechnology +121");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, BuiltInPanelIndex) == 122, "BuiltInPanelIndex +122");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DescriptorType) == 123, "DescriptorType +123");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DitheringSupport) == 124, "DitheringSupport +124");

typedef struct _D3DKMDT_VIDPN_SOURCE_MODE {
    ULONG            Id;                /* +0x00 */
    ULONG            Type;              /* +0x04 */
    D3DKMDT_2DREGION PrimSurfSize;      /* +0x08 */
    D3DKMDT_2DREGION VisibleRegionSize; /* +0x10 */
    ULONG            Stride;            /* +0x18 */
    ULONG            PixelFormat;       /* +0x1C */
    ULONG            ColorBasis;        /* +0x20 */
    ULONG            PixelValueAccessMode; /* +0x24 */
} D3DKMDT_VIDPN_SOURCE_MODE;

_Static_assert(offsetof(D3DKMDT_VIDPN_SOURCE_MODE, Stride) == 24, "SourceMode.Stride off 24");
_Static_assert(offsetof(D3DKMDT_VIDPN_SOURCE_MODE, PixelFormat) == 28, "SourceMode.PixelFormat off 28");
_Static_assert(offsetof(D3DKMDT_VIDPN_SOURCE_MODE, ColorBasis) == 32, "SourceMode.ColorBasis off 32");
_Static_assert(offsetof(D3DKMDT_VIDPN_SOURCE_MODE, PixelValueAccessMode) == 36, "SourceMode.PVAM off 36");

typedef struct _D3DKMDT_VIDPN_TARGET_MODE {
    ULONG                     Id;                      /* +0x00 */
    ULONG                     Pad0;                    /* +0x04 */
    D3DKMDT_VIDEO_SIGNAL_INFO VideoSignalInfo;         /* +0x08 .. +0x3F */
    ULONG                     WireFormatAndPreference; /* +0x40: [1:0]=Pref, [7:2]=Rgb(Bpc6..16) */
    ULONG                     MinimumVSyncFreq;        /* +0x44 */
} D3DKMDT_VIDPN_TARGET_MODE;

_Static_assert(offsetof(D3DKMDT_VIDPN_TARGET_MODE, VideoSignalInfo) == 8, "TargetMode.VSI off 8");
_Static_assert(offsetof(D3DKMDT_VIDPN_TARGET_MODE, WireFormatAndPreference) == 64, "TargetMode.WireFormat off 64");

typedef struct _D3DKMDT_MONITOR_SOURCE_MODE {
    ULONG                     Id;             /* +0x00 */
    ULONG                     Pad0;           /* +0x04 */
    D3DKMDT_VIDEO_SIGNAL_INFO VideoSignalInfo;/* +0x08 .. +0x3F */
    ULONG                     ColorBasis;     /* +0x40 */
    ULONG                     RedDynamicRange;/* +0x44 */
    ULONG                     GreenDynamicRange; /* +0x48 */
    ULONG                     BlueDynamicRange;  /* +0x4C */
    ULONG                     FourthDynamicRange;/* +0x50 */
    ULONG                     Origin;         /* +0x54 */
    ULONG                     Preference;     /* +0x58 */
} D3DKMDT_MONITOR_SOURCE_MODE;

_Static_assert(offsetof(D3DKMDT_MONITOR_SOURCE_MODE, ColorBasis) == 64, "MonitorMode.ColorBasis off 64");
_Static_assert(offsetof(D3DKMDT_MONITOR_SOURCE_MODE, Origin) == 84, "MonitorMode.Origin off 84");
_Static_assert(offsetof(D3DKMDT_MONITOR_SOURCE_MODE, Preference) == 88, "MonitorMode.Preference off 88");

typedef struct _D3DKMDT_VIDPN_PRESENT_PATH {
    ULONG VidPnSourceId;                /* +0x00 */
    ULONG VidPnTargetId;                /* +0x04 */
    ULONG ImportanceOrdinal;            /* +0x08 */
    ULONG ContentTransformationScaling; /* +0x0C */
    ULONG ScalingSupport;               /* +0x10 */
    ULONG ContentTransformationRotation;/* +0x14 */
    ULONG RotationSupport;              /* +0x18 */
    UCHAR Rest[360 - 28];               /* Total 360 bytes verified at 0x1c000fcb0 */
} D3DKMDT_VIDPN_PRESENT_PATH;

_Static_assert(sizeof(D3DKMDT_VIDPN_PRESENT_PATH) == 360, "PresentPath must be 360B");

/* VidPN Interface VTables (Every slot verified vs BasicDisplay.sys Build 26200) */
typedef struct _DXGK_MONITORSOURCEMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE hSet, SIZE_T *pNum);                      /* +0x00 */
    NTSTATUS (*pfnAcquirePreferredModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE **pp); /* +0x08 */
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE **pp);     /* +0x10 */
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE *pCur, const D3DKMDT_MONITOR_SOURCE_MODE **ppNext); /* +0x18 */
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE hSet, D3DKMDT_MONITOR_SOURCE_MODE **ppNew);           /* +0x20 */
    NTSTATUS (*pfnAddMode)(HANDLE hSet, D3DKMDT_MONITOR_SOURCE_MODE *pMode);                      /* +0x28 */
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE *pMode);        /* +0x30 */
} DXGK_MONITORSOURCEMODESET_INTERFACE;

typedef struct _DXGKARG_RECOMMENDMONITORMODES {
    ULONG  VideoPresentTargetId; /* +0x00 */
    ULONG  Pad0;
    HANDLE hMonitorSourceModeSet;/* +0x08 */
    const DXGK_MONITORSOURCEMODESET_INTERFACE *pMonitorSourceModeSetInterface; /* +0x10 */
} DXGKARG_RECOMMENDMONITORMODES;

typedef struct _DXGK_VIDPNSOURCEMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE hSet, SIZE_T *pNum);                                     /* +0x00 */
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE **pp);    /* +0x08 */
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE *pCur, const D3DKMDT_VIDPN_SOURCE_MODE **ppNext); /* +0x10 */
    NTSTATUS (*pfnAcquirePinnedModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE **pp);   /* +0x18 */
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE *pMode);       /* +0x20 */
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE hSet, D3DKMDT_VIDPN_SOURCE_MODE **ppNew);          /* +0x28 */
    NTSTATUS (*pfnAddMode)(HANDLE hSet, D3DKMDT_VIDPN_SOURCE_MODE *pMode);                     /* +0x30 */
    NTSTATUS (*pfnPinMode)(HANDLE hSet, ULONG ModeId);                                         /* +0x38 */
} DXGK_VIDPNSOURCEMODESET_INTERFACE;

typedef struct _DXGK_VIDPNTARGETMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE hSet, SIZE_T *pNum);                                     /* +0x00 */
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE **pp);    /* +0x08 */
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE *pCur, const D3DKMDT_VIDPN_TARGET_MODE **ppNext); /* +0x10 */
    NTSTATUS (*pfnAcquirePinnedModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE **pp);   /* +0x18 */
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE *pMode);       /* +0x20 */
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE hSet, D3DKMDT_VIDPN_TARGET_MODE **ppNew);          /* +0x28 */
    NTSTATUS (*pfnAddMode)(HANDLE hSet, D3DKMDT_VIDPN_TARGET_MODE *pMode);                     /* +0x30 */
    NTSTATUS (*pfnPinMode)(HANDLE hSet, ULONG ModeId);                                         /* +0x38 */
} DXGK_VIDPNTARGETMODESET_INTERFACE;

typedef struct _DXGK_VIDPNTOPOLOGY_INTERFACE {
    NTSTATUS (*pfnGetNumPaths)(HANDLE hTop, SIZE_T *pNum);                                     /* +0x00 */
    NTSTATUS (*pfnGetNumPathsFromSource)(HANDLE hTop, ULONG SrcId, SIZE_T *pNum);              /* +0x08 */
    NTSTATUS (*pfnEnumPathTargetsFromSource)(HANDLE hTop, ULONG SrcId, SIZE_T Idx, ULONG *pTgt);/* +0x10 */
    NTSTATUS (*pfnGetPathSourceFromTarget)(HANDLE hTop, ULONG TgtId, ULONG *pSrc);             /* +0x18 */
    NTSTATUS (*pfnAcquirePathInfo)(HANDLE hTop, ULONG SrcId, ULONG TgtId, const D3DKMDT_VIDPN_PRESENT_PATH **pp); /* +0x20 */
    NTSTATUS (*pfnAcquireFirstPathInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH **pp);   /* +0x28 */
    NTSTATUS (*pfnAcquireNextPathInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH *pCur, const D3DKMDT_VIDPN_PRESENT_PATH **ppNext); /* +0x30 */
    NTSTATUS (*pfnUpdatePathSupportInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH *pPath);/* +0x38 */
    NTSTATUS (*pfnReleasePathInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH *pPath);      /* +0x40 */
    NTSTATUS (*pfnCreateNewPathInfo)(HANDLE hTop, D3DKMDT_VIDPN_PRESENT_PATH **ppNew);         /* +0x48 */
    NTSTATUS (*pfnAddPath)(HANDLE hTop, D3DKMDT_VIDPN_PRESENT_PATH *pPath);                    /* +0x50 */
    NTSTATUS (*pfnRemovePath)(HANDLE hTop, ULONG SrcId, ULONG TgtId);                          /* +0x58 */
} DXGK_VIDPNTOPOLOGY_INTERFACE;

typedef struct _DXGK_VIDPN_INTERFACE {
    ULONG Version;
    ULONG Pad0;
    NTSTATUS (*pfnGetTopology)(HANDLE hVidPn, HANDLE *phTop, const DXGK_VIDPNTOPOLOGY_INTERFACE **ppTopIf); /* +0x08 */
    NTSTATUS (*pfnAcquireSourceModeSet)(HANDLE hVidPn, ULONG SrcId, HANDLE *phSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE **ppIf); /* +0x10 */
    NTSTATUS (*pfnReleaseSourceModeSet)(HANDLE hVidPn, HANDLE hSet);                           /* +0x18 */
    NTSTATUS (*pfnCreateNewSourceModeSet)(HANDLE hVidPn, ULONG SrcId, HANDLE *phSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE **ppIf); /* +0x20 */
    NTSTATUS (*pfnAssignSourceModeSet)(HANDLE hVidPn, ULONG SrcId, HANDLE hSet);               /* +0x28 */
    NTSTATUS (*pfnAssignMultisamplingMethodSet)(HANDLE hVidPn, ULONG SrcId, SIZE_T Num, PVOID pMethods); /* +0x30 */
    NTSTATUS (*pfnAcquireTargetModeSet)(HANDLE hVidPn, ULONG TgtId, HANDLE *phSet, const DXGK_VIDPNTARGETMODESET_INTERFACE **ppIf); /* +0x38 */
    NTSTATUS (*pfnReleaseTargetModeSet)(HANDLE hVidPn, HANDLE hSet);                           /* +0x40 */
    NTSTATUS (*pfnCreateNewTargetModeSet)(HANDLE hVidPn, ULONG TgtId, HANDLE *phSet, const DXGK_VIDPNTARGETMODESET_INTERFACE **ppIf); /* +0x48 */
    NTSTATUS (*pfnAssignTargetModeSet)(HANDLE hVidPn, ULONG TgtId, HANDLE hSet);               /* +0x50 */
} DXGK_VIDPN_INTERFACE;

_Static_assert(offsetof(DXGK_VIDPN_INTERFACE, pfnGetTopology) == 0x08, "pfnGetTopology +0x08");
_Static_assert(offsetof(DXGK_VIDPN_INTERFACE, pfnAcquireSourceModeSet) == 0x10, "pfnAcquireSourceModeSet +0x10");
_Static_assert(offsetof(DXGK_VIDPN_INTERFACE, pfnAcquireTargetModeSet) == 0x38, "pfnAcquireTargetModeSet +0x38");
_Static_assert(offsetof(DXGK_VIDPN_INTERFACE, pfnAssignTargetModeSet) == 0x50, "pfnAssignTargetModeSet +0x50");

/* DXGKRNL_INTERFACE (576 bytes, verified anchors: +0x08, +0x18, +0x20, +0x38, +0x90) */
typedef struct _DXGKRNL_INTERFACE {
    ULONG  Size;         /* +0x00 */
    ULONG  Version;      /* +0x04 */
    HANDLE DeviceHandle; /* +0x08 */
    PVOID  DxgkCbEvalAcpiMethod;       /* +0x10 */
    NTSTATUS (*DxgkCbGetDeviceInformation)(HANDLE DeviceHandle, PVOID DeviceInfo); /* +0x18 */
    NTSTATUS (*DxgkCbIndicateChildStatus)(HANDLE DeviceHandle, DXGK_CHILD_STATUS *ChildStatus); /* +0x20 */
    PVOID  DxgkCbMapMemory;            /* +0x28 */
    PVOID  DxgkCbQueueDpc;             /* +0x30 */
    NTSTATUS (*DxgkCbQueryServices)(HANDLE DeviceHandle, ULONG ServicesType, INTERFACE *Interface); /* +0x38 */
    PVOID  DxgkCbReadDeviceSpace;      /* +0x40 */
    PVOID  DxgkCbSynchronizeExecution; /* +0x48 */
    PVOID  DxgkCbUnmapMemory;          /* +0x50 */
    PVOID  DxgkCbWriteDeviceSpace;     /* +0x58 */
    PVOID  DxgkCbIsDevicePresent;      /* +0x60 */
    PVOID  DxgkCbGetHandleData;        /* +0x68 */
    PVOID  DxgkCbGetHandleParent;      /* +0x70 */
    PVOID  DxgkCbEnumHandleChildren;   /* +0x78 */
    void (*DxgkCbNotifyInterrupt)(HANDLE DeviceHandle, const DXGKARGCB_NOTIFY_INTERRUPT_DATA *pData); /* +0x80 */
    void (*DxgkCbNotifyDpc)(HANDLE DeviceHandle);                                                     /* +0x88 */
    NTSTATUS (*DxgkCbQueryVidPnInterface)(HANDLE hVidPn, ULONG Version, const DXGK_VIDPN_INTERFACE **ppIf); /* +0x90 */
    PVOID  Reserved98[8];              /* +0x98 .. +0xD7 */
    NTSTATUS (*DxgkCbAcquirePostDisplayOwnership)(HANDLE DeviceHandle, DXGK_DISPLAY_INFORMATION *DisplayInfo); /* +0xD8 */
    UCHAR  Rest[576 - 0xE0];
} DXGKRNL_INTERFACE;

_Static_assert(sizeof(DXGKRNL_INTERFACE) == 576, "DXGKRNL_INTERFACE must be 576B");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DeviceHandle) == 0x08, "DeviceHandle +0x08");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbGetDeviceInformation) == 0x18, "GetDeviceInformation +0x18");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbQueryServices) == 0x38, "QueryServices +0x38");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbQueryVidPnInterface) == 0x90, "QueryVidPnInterface +0x90");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbAcquirePostDisplayOwnership) == 0xD8, "AcquirePostDisplayOwnership +0xD8");

/* DxgkCbQueryServices(DeviceHandle, 4, &iface): 40B interface verified in BasicDisplay.sys 0x1c000d620 */
typedef struct _DXGK_POST_DISPLAY_SERVICE_INTERFACE {
    INTERFACE Header; /* +0x00..+0x1F (Size=40, Version=1) */
    NTSTATUS (*pfnGetPostDisplayInfo)(HANDLE DeviceHandle, PVOID Info160B); /* +0x20 */
} DXGK_POST_DISPLAY_SERVICE_INTERFACE;

_Static_assert(sizeof(DXGK_POST_DISPLAY_SERVICE_INTERFACE) == 40, "PostDisplayService must be 40B");

/* Exact 336-byte KMDDOD_INITIALIZATION_DATA verified byte-for-byte vs Build 26200 BasicDisplay.sys */
typedef struct _KMDDOD_INITIALIZATION_DATA {
    ULONG Version;                                                    /* +0x000 */
    ULONG Pad0;                                                       /* +0x004 */
    NTSTATUS (*DxgkDdiAddDevice)(PVOID PhysicalDeviceObject, PVOID *MiniportDeviceContext); /* +0x008 */
    NTSTATUS (*DxgkDdiStartDevice)(PVOID Context, DXGK_START_INFO *DxgkStartInfo, DXGKRNL_INTERFACE *DxgkInterface, ULONG *NumberOfVideoPresentSources, ULONG *NumberOfChildren); /* +0x010 */
    NTSTATUS (*DxgkDdiStopDevice)(PVOID Context);                     /* +0x018 */
    NTSTATUS (*DxgkDdiRemoveDevice)(PVOID Context);                   /* +0x020 */
    NTSTATUS (*DxgkDdiDispatchIoRequest)(PVOID Context, ULONG VidPnSourceId, PVOID VideoRequestPacket); /* +0x028 */
    PVOID DxgkDdiInterruptRoutine;                                    /* +0x030 */
    PVOID DxgkDdiDpcRoutine;                                          /* +0x038 */
    NTSTATUS (*DxgkDdiQueryChildRelations)(PVOID Context, DXGK_CHILD_DESCRIPTOR *ChildRelations, ULONG ChildRelationsSize); /* +0x040 */
    NTSTATUS (*DxgkDdiQueryChildStatus)(PVOID Context, DXGK_CHILD_STATUS *ChildStatus, BOOLEAN NonDestructiveOnly); /* +0x048 */
    NTSTATUS (*DxgkDdiQueryDeviceDescriptor)(PVOID Context, ULONG ChildUid, DXGK_DEVICE_DESCRIPTOR *DeviceDescriptor); /* +0x050 */
    NTSTATUS (*DxgkDdiSetPowerState)(PVOID Context, ULONG HardwareUid, ULONG DevicePowerState, ULONG ActionType); /* +0x058 */
    PVOID DxgkDdiNotifyAcpiEvent;                                     /* +0x060 */
    void (*DxgkDdiResetDevice)(PVOID Context);                        /* +0x068 */
    void (*DxgkDdiUnload)(void);                                      /* +0x070 */
    NTSTATUS (*DxgkDdiQueryInterface)(PVOID Context, DXGK_QUERY_INTERFACE *QueryInterface); /* +0x078 */
    PVOID DxgkDdiControlEtwLogging;                                   /* +0x080 */
    NTSTATUS (*DxgkDdiQueryAdapterInfo)(PVOID Context, const DXGKARG_QUERYADAPTERINFO *pQueryAdapterInfo); /* +0x088 */
    PVOID DxgkDdiSetPalette;                                          /* +0x090 */
    NTSTATUS (*DxgkDdiSetPointerPosition)(PVOID Context, const PVOID pSetPointerPosition); /* +0x098 */
    NTSTATUS (*DxgkDdiSetPointerShape)(PVOID Context, const PVOID pSetPointerShape); /* +0x0A0 */
    NTSTATUS (*DxgkDdiEscape)(PVOID Context, const PVOID pEscape);    /* +0x0A8 */
    PVOID DxgkDdiCollectDbgInfo;                                      /* +0x0B0 */
    NTSTATUS (*DxgkDdiIsSupportedVidPn)(PVOID Context, DXGKARG_ISSUPPORTEDVIDPN *pIsSupportedVidPn); /* +0x0B8 */
    NTSTATUS (*DxgkDdiRecommendFunctionalVidPn)(PVOID Context, const DXGKARG_RECOMMENDFUNCTIONALVIDPN *pRecommendFunctionalVidPn); /* +0x0C0 */
    NTSTATUS (*DxgkDdiEnumVidPnCofuncModality)(PVOID Context, const DXGKARG_ENUMVIDPNCOFUNCMODALITY *pEnumCofuncModality); /* +0x0C8 */
    NTSTATUS (*DxgkDdiSetVidPnSourceVisibility)(PVOID Context, const DXGKARG_SETVIDPNSOURCEVISIBILITY *pSetVidPnSourceVisibility); /* +0x0D0 */
    NTSTATUS (*DxgkDdiCommitVidPn)(PVOID Context, const DXGKARG_COMMITVIDPN *pCommitVidPn); /* +0x0D8 */
    NTSTATUS (*DxgkDdiUpdateActiveVidPnPresentPath)(PVOID Context, const PVOID pUpdateActiveVidPnPresentPath); /* +0x0E0 */
    NTSTATUS (*DxgkDdiRecommendMonitorModes)(PVOID Context, const DXGKARG_RECOMMENDMONITORMODES *pRecommendMonitorModes); /* +0x0E8 */
    NTSTATUS (*DxgkDdiGetScanLine)(PVOID Context, DXGKARG_GETSCANLINE *pGetScanLine);                 /* +0x0F0 */
    NTSTATUS (*DxgkDdiQueryVidPnHWCapability)(PVOID Context, DXGKARG_QUERYVIDPNHWCAPABILITY *pVidPnHWCaps); /* +0x0F8 */
    NTSTATUS (*DxgkDdiPresentDisplayOnly)(PVOID Context, const DXGKARG_PRESENT_DISPLAYONLY *pPresentDisplayOnly); /* +0x100 */
    NTSTATUS (*DxgkDdiStopDeviceAndReleasePostDisplayOwnership)(PVOID Context, ULONG TargetId, DXGK_DISPLAY_INFORMATION *DisplayInfo); /* +0x108 */
    NTSTATUS (*DxgkDdiSystemDisplayEnable)(PVOID Context, ULONG TargetId, PVOID SourceId, ULONG *Width, ULONG *Height, ULONG *ColorFormat); /* +0x110 */
    void (*DxgkDdiSystemDisplayWrite)(PVOID Context, PVOID Source, ULONG SourceWidth, ULONG SourceHeight, ULONG SourceStride, ULONG PositionX, ULONG PositionY); /* +0x118 */
    PVOID DxgkDdiGetChildContainerId;                                 /* +0x120 */
    NTSTATUS (*DxgkDdiControlInterrupt)(PVOID Context, ULONG InterruptType, BOOLEAN Enable);          /* +0x128 */
    PVOID DxgkDdiSetPowerComponentFState;                             /* +0x130 */
    PVOID DxgkDdiPowerRuntimeControlRequest;                          /* +0x138 */
    PVOID DxgkDdiNotifySurpriseRemoval;                               /* +0x140 */
    PVOID DxgkDdiPowerRuntimeSetDeviceHandle;                         /* +0x148 */
} KMDDOD_INITIALIZATION_DATA;

_Static_assert(sizeof(KMDDOD_INITIALIZATION_DATA) == 336, "KMDDOD_INITIALIZATION_DATA must be 336B");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiGetScanLine) == 0x0F0, "GetScanLine +0x0F0");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiQueryVidPnHWCapability) == 0x0F8, "QueryVidPnHWCapability +0x0F8");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiPresentDisplayOnly) == 0x100, "PresentDisplayOnly +0x100");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiStopDeviceAndReleasePostDisplayOwnership) == 0x108, "StopAndRelease +0x108");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiSystemDisplayEnable) == 0x110, "SystemDisplayEnable +0x110");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiSystemDisplayWrite) == 0x118, "SystemDisplayWrite +0x118");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiControlInterrupt) == 0x128, "ControlInterrupt +0x128");

/* Brightness Interfaces (GUID_DEVINTERFACE_BRIGHTNESS v1 & v2) */
typedef struct _DXGK_BRIGHTNESS_INTERFACE {
    INTERFACE Header; /* +0x00..+0x1F (32B) */
    NTSTATUS (*GetPossibleBrightness)(PVOID Context, ULONG BufferSize, UCHAR *LevelCount, UCHAR *BrightnessLevels);
    NTSTATUS (*SetBrightness)(PVOID Context, UCHAR Brightness);
    NTSTATUS (*GetBrightness)(PVOID Context, UCHAR *Brightness);
} DXGK_BRIGHTNESS_INTERFACE;

_Static_assert(sizeof(DXGK_BRIGHTNESS_INTERFACE) == 56, "DXGK_BRIGHTNESS_INTERFACE v1 must be 56B");

typedef struct _DXGK_BRIGHTNESS_INTERFACE_2 {
    INTERFACE Header; /* +0x00..+0x1F (32B) */
    NTSTATUS (*GetPossibleBrightness)(PVOID Context, ULONG BufferSize, UCHAR *LevelCount, UCHAR *BrightnessLevels);
    NTSTATUS (*SetBrightness)(PVOID Context, UCHAR Brightness);
    NTSTATUS (*GetBrightness)(PVOID Context, UCHAR *Brightness);
    NTSTATUS (*GetBrightnessCaps)(PVOID Context, ULONG *BrightnessCaps);
    NTSTATUS (*SetBrightnessState)(PVOID Context, ULONG BrightnessState);
    NTSTATUS (*SetBacklightOptimization)(PVOID Context, ULONG OptimizationLevel);
    NTSTATUS (*GetBacklightReduction)(PVOID Context, PVOID BacklightReductionInfo);
} DXGK_BRIGHTNESS_INTERFACE_2;

_Static_assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_2) == 88, "DXGK_BRIGHTNESS_INTERFACE_2 must be 88B");

/* Brightness Interface v3 (GUID_DEVINTERFACE_BRIGHTNESS_3, verified byte-for-byte vs Build 26200 dxgkrnl.sys) */
typedef struct _DXGK_BRIGHTNESS_SET_IN {
    ULONG BrightnessMillinits;
    ULONG TransitionTimeMs;
} DXGK_BRIGHTNESS_SET_IN;

typedef struct _DXGK_BRIGHTNESS_GET_OUT {
    ULONG CurrentBrightnessMillinits;
    ULONG TargetBrightnessMillinits;
} DXGK_BRIGHTNESS_GET_OUT;

typedef struct _DXGK_BRIGHTNESS_NIT_RANGE {
    ULONG MinimumLevelMillinit;
    ULONG MaximumLevelMillinit;
    ULONG StepSizeMillinit;
} DXGK_BRIGHTNESS_NIT_RANGE;

typedef struct _DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT {
    ULONG NormalRangeCount;
    ULONG RangeCount;
    ULONG PreferredMaximumBrightness;
    DXGK_BRIGHTNESS_NIT_RANGE SupportedRanges[16];
} DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT;

typedef struct _DXGK_BRIGHTNESS_INTERFACE_3 {
    INTERFACE Header; /* +0x00..+0x1F (32B, Size=72, Version=3) */
    NTSTATUS (*SetBrightness3)(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_SET_IN *pIn);       /* +0x20 */
    NTSTATUS (*GetBrightness3)(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_GET_OUT *pOut);     /* +0x28 */
    NTSTATUS (*GetCaps3)(PVOID Context, ULONG ChildUid, ULONG *pCaps);                            /* +0x30 */
    NTSTATUS (*GetNitRanges3)(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT *pOut); /* +0x38 */
    NTSTATUS (*SetBacklightOptimization3)(PVOID Context, ULONG ChildUid, ULONG OptimizationLevel);/* +0x40 */
} DXGK_BRIGHTNESS_INTERFACE_3;

_Static_assert(sizeof(DXGK_BRIGHTNESS_SET_IN) == 8, "BRIGHTNESS_SET_IN must be 8B");
_Static_assert(sizeof(DXGK_BRIGHTNESS_GET_OUT) == 8, "BRIGHTNESS_GET_OUT must be 8B");
_Static_assert(sizeof(DXGK_BRIGHTNESS_NIT_RANGE) == 12, "BRIGHTNESS_NIT_RANGE must be 12B");
_Static_assert(sizeof(DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT) == 204, "GET_NIT_RANGES_OUT must be 204B");
_Static_assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_3) == 72, "DXGK_BRIGHTNESS_INTERFACE_3 must be 72B");

#define O1_NITS_MIN_MILLI      2000U    /* 2 nits */
#define O1_NITS_MAX_MILLI      800000U  /* 800 nits (jinghu OLED HDR10 peak) */
#define O1_NITS_STEP_MILLI     1000U    /* 1 nit step */
#define O1_NITS_DEFAULT_MILLI  450000U  /* 450 nits default */

/* =========================================================================
 * XRING O1 (jinghu) DPU & Dual-DSI2 Hardware Constants
 * ========================================================================= */

#define O1_DPU_PHYS_BASE       0x00000000E7000000ULL
#define O1_DPU_MMIO_SIZE       0x20000ULL
#define O1_DPU_SCENE_OFF       0x300U
#define O1_DPU_MIXER_WH_OFF    0x18004U

#define O1_DSI0_PHYS_BASE      0x00000000E8081000ULL
#define O1_DSI1_PHYS_BASE      0x00000000E8181000ULL
#define O1_DSI_MMIO_SIZE       0x1000ULL
#define O1_DSI_REG_CORE_STATUS 0x020U /* bit 16 = CRI_BUSY (verified in xring_drm.ko 0x13fcf8) */
#define O1_DSI_REG_CRI_TX_HDR  0x2C0U /* verified in xring_drm.ko 0x141ca4 */
#define O1_DSI_REG_CRI_TX_PLD  0x2C4U /* verified in xring_drm.ko 0x141bfc */
#define O1_DSI_CRI_BUSY_MASK   0x00010000U

#define O1_DEFAULT_FB_PHYS     0x0000000029BFF000ULL
#define O1_DEFAULT_WIDTH       3200U
#define O1_DEFAULT_HEIGHT      2136U
#define O1_DEFAULT_PITCH       (3200U * 4U)

/* jinghu Xiaomi o80_42_02_0a Dual-DSI OLED DBV range (verified from live DT) */
#define O1_DBV_MIN             0x000FU
#define O1_DBV_MAX             0x1FFFU
#define O1_DSI_HDR_LP_BIT      0x01000000U /* bit 24 = LPM (verified in xring_drm.ko 0x141c90) */
#define O1_DCS_COMMIT_6C_HS    0x00006C05U /* DT=0x05 Short Write 0-param [0x6C] HS mode */
#define O1_DCS_COMMIT_6C_LP    0x01006C05U /* DT=0x05 Short Write 0-param [0x6C] LP mode */

typedef struct _O1_DISP_MODE {
    uint32_t width;
    uint32_t height;
    uint32_t h_total;
    uint32_t v_total;
    uint32_t refresh_hz;
    uint8_t  dcs_2f_code;
    uint8_t  need_5a00;
    uint8_t  preferred;
    uint8_t  pad0;
    uint16_t timer_ms;
    uint16_t pad1;
    int64_t  period_100ns;
} O1_DISP_MODE;

/* Exact timing-switch codes verified from /sys/firmware/devicetree/base/dsi_panel_o80_42_02_0a_p3_dualdsi_dsc_cmd
 * All 3 modes share Total=3250x2160 (7,020,000 px/frame, exact multiple of 10kHz) so EDID DTDs & VidPN match to 0 Hz! */
static const O1_DISP_MODE g_o1_modes[3] = {
    { 3200U, 2136U, 3250U, 2160U, 120U, 0x03U, 0U, 1U, 0U,  8U, 0U,  83333LL }, /* Default 120 Hz: 842.40 MHz */
    { 3200U, 2136U, 3250U, 2160U,  90U, 0x02U, 0U, 0U, 0U, 11U, 0U, 111111LL }, /* 90 Hz:          631.80 MHz */
    { 3200U, 2136U, 3250U, 2160U,  60U, 0x33U, 1U, 0U, 0U, 16U, 0U, 166667LL }, /* 60 Hz:          421.20 MHz */
};
#define O1_NUM_MODES 3U

static const uint32_t g_o1_rch_offsets[10] = {
    0x1000U, 0x2000U, 0x3000U, 0x4000U, 0x5000U,
    0x6000U, 0x7000U, 0x8000U, 0x9000U, 0xA000U
};

/* =========================================================================
 * Pure C Helpers (Host-Testable!)
 * ========================================================================= */

static void o1d_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void o1d_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n >= 8u && ((((uintptr_t)d) | ((uintptr_t)s)) & 7u) == 0u) {
        *(uint64_t *)d = *(const uint64_t *)s;
        d += 8; s += 8; n -= 8;
    }
    while (n >= 4u && ((((uintptr_t)d) | ((uintptr_t)s)) & 3u) == 0u) {
        *(uint32_t *)d = *(const uint32_t *)s;
        d += 4; s += 4; n -= 4;
    }
    while (n--) *d++ = *s++;
}

static int o1d_guid_eq(const GUID *a, const GUID *b) {
    if (!a || !b) return 0;
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3) return 0;
    for (int i = 0; i < 8; ++i) {
        if (a->Data4[i] != b->Data4[i]) return 0;
    }
    return 1;
}

/* Map Windows brightness percentage [0..100] -> jinghu OLED 14-bit DBV [0x000F..0x1FFF] */
static uint16_t o1d_brightness_pct_to_dbv(uint8_t pct) {
    if (pct > 100u) pct = 100u;
    if (pct == 0u) return O1_DBV_MIN;
    /* Perceptual gamma ~1.6 curve blended with linear floor so low brightness stays usable */
    uint32_t p = (uint32_t)pct;
    uint32_t curved = (p * p * 3u + p * 100u) / 400u; /* 0..100 */
    uint32_t dbv = O1_DBV_MIN + ((O1_DBV_MAX - O1_DBV_MIN) * curved) / 100u;
    if (dbv < O1_DBV_MIN) dbv = O1_DBV_MIN;
    if (dbv > O1_DBV_MAX) dbv = O1_DBV_MAX;
    return (uint16_t)dbv;
}

/* Map Brightness v3 calibrated millinits [2000..800000] -> jinghu OLED 14-bit DBV [0x000F..0x1FFF] */
static uint16_t o1d_millinits_to_dbv(uint32_t millinits) {
    if (millinits <= O1_NITS_MIN_MILLI) return O1_DBV_MIN;
    if (millinits >= O1_NITS_MAX_MILLI) return O1_DBV_MAX;
    uint64_t num = (uint64_t)(millinits - O1_NITS_MIN_MILLI) * (uint64_t)(O1_DBV_MAX - O1_DBV_MIN);
    uint64_t den = (uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI);
    uint32_t dbv = O1_DBV_MIN + (uint32_t)(num / den);
    if (dbv < O1_DBV_MIN) dbv = O1_DBV_MIN;
    if (dbv > O1_DBV_MAX) dbv = O1_DBV_MAX;
    return (uint16_t)dbv;
}

/* Build DSI2 CRI_TX_HDR + CRI_TX_PLD for 14-bit DCS Long Write 0x39 [0x51, hi, lo] (HS mode) */
static void o1d_build_dcs_backlight_pkt(uint16_t dbv, uint32_t *hdr_out, uint32_t *pld_out) {
    uint8_t hi = (uint8_t)((dbv >> 8) & 0x3Fu);
    uint8_t lo = (uint8_t)(dbv & 0xFFu);
    /* Payload: byte0=0x51, byte1=hi, byte2=lo, byte3=0x00 */
    *pld_out = 0x51u | ((uint32_t)hi << 8) | ((uint32_t)lo << 16);
    /* Header: DT=0x39 (DCS Long Write), VC=0, WC=3, HS mode (bit24=0) */
    *hdr_out = 0x39u | (3u << 8);
}

/* Build DSI2 CRI_TX_HDR + CRI_TX_PLD for 2-byte DCS Long Write 0x39 [reg, val] in LP mode */
static void o1d_build_dcs_long2_lp(uint8_t reg, uint8_t val, uint32_t *hdr_out, uint32_t *pld_out) {
    *pld_out = (uint32_t)reg | ((uint32_t)val << 8);
    *hdr_out = 0x39u | (2u << 8) | O1_DSI_HDR_LP_BIT;
}

static void o1d_pack_edid_dtd(
    uint8_t d[18], uint16_t pclk_10khz,
    uint16_t h_act, uint16_t h_blk, uint16_t h_fp, uint16_t h_sw,
    uint16_t v_act, uint16_t v_blk, uint16_t v_fp, uint16_t v_sw,
    uint16_t phys_w_mm, uint16_t phys_h_mm)
{
    d[0]  = (uint8_t)(pclk_10khz & 0xFFu);
    d[1]  = (uint8_t)((pclk_10khz >> 8) & 0xFFu);
    d[2]  = (uint8_t)(h_act & 0xFFu);
    d[3]  = (uint8_t)(h_blk & 0xFFu);
    d[4]  = (uint8_t)((((h_act >> 8) & 0x0Fu) << 4) | ((h_blk >> 8) & 0x0Fu));
    d[5]  = (uint8_t)(v_act & 0xFFu);
    d[6]  = (uint8_t)(v_blk & 0xFFu);
    d[7]  = (uint8_t)((((v_act >> 8) & 0x0Fu) << 4) | ((v_blk >> 8) & 0x0Fu));
    d[8]  = (uint8_t)(h_fp & 0xFFu);
    d[9]  = (uint8_t)(h_sw & 0xFFu);
    d[10] = (uint8_t)(((v_fp & 0x0Fu) << 4) | (v_sw & 0x0Fu));
    d[11] = (uint8_t)((((h_fp >> 8) & 0x03u) << 6) | (((h_sw >> 8) & 0x03u) << 4) |
                      (((v_fp >> 4) & 0x03u) << 2) | ((v_sw >> 4) & 0x03u));
    d[12] = (uint8_t)(phys_w_mm & 0xFFu);
    d[13] = (uint8_t)(phys_h_mm & 0xFFu);
    d[14] = (uint8_t)((((phys_w_mm >> 8) & 0x0Fu) << 4) | ((phys_h_mm >> 8) & 0x0Fu));
    d[15] = 0u;
    d[16] = 0u;
    d[17] = 0x1Eu; /* Digital separate sync, +H/+V, non-interlaced */
}

static uint8_t o1d_edid_checksum(const uint8_t blk[128]) {
    uint32_t sum = 0u;
    for (int i = 0; i < 127; ++i) sum += blk[i];
    return (uint8_t)((256u - (sum & 0xFFu)) & 0xFFu);
}

/*
 * Build 256-byte Synthetic EDID 1.4 + CTA-861-G HDR10 Static Metadata Extension Block
 * for Xiaomi Pad 7 Ultra (o80 14.0" 3200x2136 10-bit DCI-P3 / BT.2020 HDR10 OLED):
 *   Block 0 (128B): EDID 1.4 Base, XIA/0x0800, 10 bpc digital, 295x197 mm, DCI-P3 primaries,
 *                   DTD1 3200x2136@60Hz (429.02MHz), DTD2 3200x2136@90Hz (629.86MHz), Name "MiPad7Ultra"
 *   Block 1 (128B): CTA-861-G Rev 3 with Colorimetry (BT.2020 + DCI-P3) + HDR Static Metadata (ST2084 PQ)
 *   (Native 120Hz @ 842.40MHz is injected as Preferred via DxgkDdiRecommendMonitorModes)
 */
static void o1d_build_edid_256(uint8_t edid[256]) {
    o1d_memzero(edid, 256u);

    /* ---- Block 0: EDID 1.4 Base ---- */
    uint8_t *b0 = edid;
    b0[0] = 0x00u; b0[1] = 0xFFu; b0[2] = 0xFFu; b0[3] = 0xFFu;
    b0[4] = 0xFFu; b0[5] = 0xFFu; b0[6] = 0xFFu; b0[7] = 0x00u;
    /* Mfg 'XIA' = (24<<10)|(9<<5)|1 = 0x6121 big-endian */
    b0[8] = 0x61u; b0[9] = 0x21u;
    /* Product 0x0800, Serial 1, Week 50, Year 2026 (36) */
    b0[10] = 0x00u; b0[11] = 0x08u;
    b0[12] = 0x01u; b0[13] = 0x00u; b0[14] = 0x00u; b0[15] = 0x00u;
    b0[16] = 50u;   b0[17] = 36u;
    /* EDID v1.4 */
    b0[18] = 0x01u; b0[19] = 0x04u;
    /* Digital | 10 bpc (011 << 4 = 0x30) | DisplayPort/eDP (0x05) = 0xB5 */
    b0[20] = 0xB5u;
    /* Screen size 30 cm x 20 cm (295 mm x 197 mm) */
    b0[21] = 30u;   b0[22] = 20u;
    /* Gamma 2.20 */
    b0[23] = 120u;
    /* Features: RGB 4:4:4 + Preferred Timing Mode in DTD1 */
    b0[24] = 0x02u;

    /* DCI-P3 OLED Chromaticity (10-bit fixed-point * 1024):
     * R(0.680, 0.320)=696,328  G(0.265, 0.690)=271,707  B(0.150, 0.060)=154,61  W(0.3127, 0.3290)=320,337 */
    uint16_t rx = 696u, ry = 328u, gx = 271u, gy = 707u;
    uint16_t bx = 154u, by = 61u,  wx = 320u, wy = 337u;
    b0[25] = (uint8_t)(((rx & 3u) << 6) | ((ry & 3u) << 4) | ((gx & 3u) << 2) | (gy & 3u));
    b0[26] = (uint8_t)(((bx & 3u) << 6) | ((by & 3u) << 4) | ((wx & 3u) << 2) | (wy & 3u));
    b0[27] = (uint8_t)(rx >> 2); b0[28] = (uint8_t)(ry >> 2);
    b0[29] = (uint8_t)(gx >> 2); b0[30] = (uint8_t)(gy >> 2);
    b0[31] = (uint8_t)(bx >> 2); b0[32] = (uint8_t)(by >> 2);
    b0[33] = (uint8_t)(wx >> 2); b0[34] = (uint8_t)(wy >> 2);

    /* Standard timings unused (0x01, 0x01) */
    for (int i = 38; i < 54; ++i) b0[i] = 0x01u;

    /* DTD1: 3200x2136 @ 60 Hz (Total 3250x2160, Pclk 421.20 MHz = 42120 * 10kHz, exact 60.000000 Hz) */
    o1d_pack_edid_dtd(&b0[54], 42120u, 3200u, 50u, 16u, 16u, 2136u, 24u, 4u, 4u, 295u, 197u);
    /* DTD2: 3200x2136 @ 90 Hz (Total 3250x2160, Pclk 631.80 MHz = 63180 * 10kHz, exact 90.000000 Hz) */
    o1d_pack_edid_dtd(&b0[72], 63180u, 3200u, 50u, 16u, 16u, 2136u, 24u, 4u, 4u, 295u, 197u);

    /* Descriptor 3: Monitor Name (0xFC) "MiPad7Ultra" */
    b0[90] = 0u; b0[91] = 0u; b0[92] = 0u; b0[93] = 0xFCu; b0[94] = 0u;
    static const char kMonName[13] = "MiPad7Ultra\n ";
    for (int i = 0; i < 13; ++i) b0[95 + i] = (uint8_t)kMonName[i];

    /* Descriptor 4: Alphanumeric Text (0xFE) "XRING O1 OLED" */
    b0[108] = 0u; b0[109] = 0u; b0[110] = 0u; b0[111] = 0xFEu; b0[112] = 0u;
    static const char kMonStr[13] = "XRING O1 OLED";
    for (int i = 0; i < 13; ++i) b0[113 + i] = (uint8_t)kMonStr[i];

    b0[126] = 1u; /* 1 CTA-861-G Extension Block */
    b0[127] = o1d_edid_checksum(b0);

    /* ---- Block 1: CTA-861-G Extension Block (BT.2020/DCI-P3 + HDR10 ST2084 PQ) ---- */
    uint8_t *b1 = edid + 128;
    b1[0] = 0x02u; /* CTA-861 Tag */
    b1[1] = 0x03u; /* Rev 3 */
    b1[2] = 15u;   /* DTD offset = 4 + 4 (Colorimetry) + 7 (HDR Static Metadata) */
    b1[3] = 0x00u; /* Digital RGB only */

    /* Colorimetry Data Block (Extended Tag 0x05, len=3): BT2020_RGB | BT2020_YCC | DCI-P3 */
    b1[4] = 0xE3u;
    b1[5] = 0x05u;
    b1[6] = 0xC0u; /* BT2020_RGB (bit7) | BT2020_YCC (bit6) */
    b1[7] = 0x80u; /* DCI-P3 (bit7) */

    /* HDR Static Metadata Data Block (Extended Tag 0x06, len=6):
     * EOTF = 0x07 (SDR | HDR Gamma | SMPTE ST 2084 PQ)
     * Static Metadata Descriptor = 0x01 (Type 1)
     * MaxLuminance = 0x7A (~800 nits), MaxFALL = 0x68 (~450 nits), MinLuminance = 0x0A (~0.005 nits) */
    b1[8]  = 0xE6u;
    b1[9]  = 0x06u;
    b1[10] = 0x07u;
    b1[11] = 0x01u;
    b1[12] = 0x7Au;
    b1[13] = 0x68u;
    b1[14] = 0x0Au;

    b1[127] = o1d_edid_checksum(b1);
}

static uint32_t o1d_find_mode_index(uint32_t hz) {
    for (uint32_t i = 0; i < O1_NUM_MODES; ++i) {
        if (g_o1_modes[i].refresh_hz == hz) return i;
    }
    return 0u; /* Default 120 Hz */
}

static void o1d_fill_signal_info(D3DKMDT_VIDEO_SIGNAL_INFO *vsi, const O1_DISP_MODE *m, uint32_t w, uint32_t h) {
    uint32_t ht = (m->h_total >= w) ? m->h_total : w;
    uint32_t vt = (m->v_total >= h) ? m->v_total : h;
    vsi->VideoStandard = D3DKMDT_VSS_OTHER;
    vsi->TotalSize.cx = ht;
    vsi->TotalSize.cy = vt;
    vsi->ActiveSize.cx = w;
    vsi->ActiveSize.cy = h;
    vsi->VSyncFreq.Numerator = m->refresh_hz;
    vsi->VSyncFreq.Denominator = 1U;
    vsi->HSyncFreq.Numerator = vt * m->refresh_hz;
    vsi->HSyncFreq.Denominator = 1U;
    vsi->PixelRate = (SIZE_T)ht * (SIZE_T)vt * (SIZE_T)m->refresh_hz;
    vsi->AdditionalSignalInfo = D3DDDI_VSSLO_PROGRESSIVE;
}

static void o1d_fill_colorimetry(DXGK_COLORIMETRY *c) {
    o1d_memzero(c, sizeof(*c));
    /* Xiaomi Pad 7 Ultra DCI-P3 / BT.2020 HDR10 OLED (10-bit CIE 1931 [1..1023], verified vs dxgkrnl 0x14005d518) */
    c->RedPoint.cx   = 696U; c->RedPoint.cy   = 328U; /* (0.680, 0.320) */
    c->GreenPoint.cx = 271U; c->GreenPoint.cy = 707U; /* (0.265, 0.690) */
    c->BluePoint.cx  = 154U; c->BluePoint.cy  =  61U; /* (0.150, 0.060) */
    c->WhitePoint.cx = 320U; c->WhitePoint.cy = 337U; /* D65 (0.3127, 0.3290) */
    /* Luminance in 0.0001 nits (verified vs dxgkrnl 0x140208924): 0.05..800 nits peak, 600 nits full-frame */
    c->MinLuminance          = 500U;
    c->MaxLuminance          = 8000000U;
    c->MaxFullFrameLuminance = 6000000U;
    c->FormatBitDepths       = D3DKMDT_WIRE_RGB_BPC8 | D3DKMDT_WIRE_RGB_BPC10; /* 0x18 (bits[1:0]=0) */
    c->StandardColorimetryFlags = DXGK_COLORIMETRY_FLAG_BT2020RGB | DXGK_COLORIMETRY_FLAG_ST2084; /* 0x06 (< 8) */
}

static void o1d_fill_integrated_display_out2(DXGK_QUERYINTEGRATEDDISPLAYOUT2 *out, uint32_t w, uint32_t h) {
    o1d_memzero(out, sizeof(*out));
    out->Flags = 0U;
    o1d_fill_signal_info(&out->NativeTiming, &g_o1_modes[0], w, h); /* 3200x2136 @ 120 Hz */
    /* Verified vs dxgkrnl 0x140208c2c, 0x140260f7c..0x140261168, 0x140379d60:
     * WideColorSpace | HighColorSpace (required for HDR10) | DynamicColorSpace | DynamicBpc | DynamicColorFmt */
    out->LinkCapabilities = DXGK_MONITORLINKINFO_CAP_WIDECOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_HIGHCOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICBPC |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORFMT;
    o1d_fill_colorimetry(&out->Colorimetry);
    out->NativeOrientation = (UCHAR)D3DKMDT_VPPR_IDENTITY; /* 1 (valid 1..4) */
    out->DisplayTechnology = DXGK_DISPLAY_TECH_OLED;       /* 3 (valid 1..5) */
    out->BuiltInPanelIndex = 0U;                           /* 0 (valid 0..16) */
    out->DescriptorType    = DXGK_DISPLAY_DESCRIPTOR_TYPE_EDID; /* 1 = EDID */
    out->DitheringSupport  = 0U;
}

/* Safe clipped dirty-rect copy (32bpp ARGB/XRGB, Identity rotation fast path) */
static void o1d_blit_rect_32bpp(
    uint8_t *dst_fb, uint32_t dst_pitch, uint32_t fb_w, uint32_t fb_h,
    const uint8_t *src_buf, int32_t src_pitch,
    int32_t left, int32_t top, int32_t right, int32_t bottom,
    int32_t src_dx, int32_t src_dy)
{
    if (!dst_fb || !src_buf || dst_pitch == 0u || src_pitch == 0) return;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int32_t)fb_w) right = (int32_t)fb_w;
    if (bottom > (int32_t)fb_h) bottom = (int32_t)fb_h;
    if (left >= right || top >= bottom) return;

    uint32_t copy_bytes = (uint32_t)(right - left) * 4u;
    for (int32_t y = top; y < bottom; ++y) {
        int32_t sy = y + src_dy;
        int32_t sx = left + src_dx;
        if (sy < 0 || sy >= (int32_t)fb_h || sx < 0 || sx + (right - left) > (int32_t)fb_w) continue;
        uint8_t *d = dst_fb + (size_t)y * (size_t)dst_pitch + (size_t)left * 4u;
        const uint8_t *s = src_buf + (intptr_t)sy * (intptr_t)src_pitch + (size_t)sx * 4u;
        o1d_memcpy(d, s, copy_bytes);
    }
}

/* Pure-integer 10-bit HDR (A2B10G10R10 / A2R10G10B10) -> X8R8G8B8 framebuffer blit (0 SIMD) */
static void o1d_blit_rect_10bit_to_x8r8g8b8(
    uint8_t *dst_fb, uint32_t dst_pitch, uint32_t fb_w, uint32_t fb_h,
    const uint8_t *src_buf, int32_t src_pitch,
    int32_t left, int32_t top, int32_t right, int32_t bottom,
    uint32_t src_fmt)
{
    if (!dst_fb || !src_buf || dst_pitch == 0u || src_pitch == 0) return;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int32_t)fb_w) right = (int32_t)fb_w;
    if (bottom > (int32_t)fb_h) bottom = (int32_t)fb_h;
    if (left >= right || top >= bottom) return;

    int is_argb10 = (src_fmt == D3DDDIFMT_A2R10G10B10);
    for (int32_t y = top; y < bottom; ++y) {
        uint32_t *d = (uint32_t *)(dst_fb + (size_t)y * (size_t)dst_pitch + (size_t)left * 4u);
        const uint32_t *s = (const uint32_t *)(src_buf + (intptr_t)y * (intptr_t)src_pitch + (size_t)left * 4u);
        int32_t n = right - left;
        if (is_argb10) {
            for (int32_t x = 0; x < n; ++x) {
                uint32_t p = s[x];
                uint32_t r = (p >> 22) & 0xFFu;
                uint32_t g = (p >> 12) & 0xFFu;
                uint32_t b = (p >> 2)  & 0xFFu;
                d[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
            }
        } else {
            /* D3DDDIFMT_A2B10G10R10: R=[9:0], G=[19:10], B=[29:20], A=[31:30] */
            for (int32_t x = 0; x < n; ++x) {
                uint32_t p = s[x];
                uint32_t r = (p >> 2)  & 0xFFu;
                uint32_t g = (p >> 12) & 0xFFu;
                uint32_t b = (p >> 22) & 0xFFu;
                d[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
            }
        }
    }
}

/* =========================================================================
 * Windows Kernel Imports & Implementation (Excluded under O1DISP_HOST_TEST)
 * ========================================================================= */
#ifndef O1DISP_HOST_TEST

__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) PVOID    MmMapIoSpace(ULONGLONG PhysicalAddress, SIZE_T NumberOfBytes, int CacheType);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS ZwLoadDriver(PUNICODE_STRING DriverServiceName);
__declspec(dllimport) NTSTATUS IoGetDeviceObjectPointer(PUNICODE_STRING ObjectName, ULONG DesiredAccess, PVOID *FileObject, PVOID *DeviceObject);
__declspec(dllimport) PVOID    IoBuildDeviceIoControlRequest(ULONG IoControlCode, PVOID DeviceObject, PVOID InputBuffer, ULONG InputBufferLength, PVOID OutputBuffer, ULONG OutputBufferLength, BOOLEAN InternalDeviceIoControl, PVOID Event, IO_STATUS_BLOCK *IoStatusBlock);
__declspec(dllimport) NTSTATUS IofCallDriver(PVOID DeviceObject, PVOID Irp);
__declspec(dllimport) void     ObDereferenceObject(PVOID Object);
__declspec(dllimport) void     KeInitializeEvent(PVOID Event, int Type, BOOLEAN State);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, int WaitReason, char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Interval);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) PVOID    ExAllocateTimer(PVOID Callback, PVOID CallbackContext, ULONG Attributes);
__declspec(dllimport) BOOLEAN  ExSetTimer(PVOID Timer, LONGLONG DueTime, LONGLONG Period, PVOID Parameters);
__declspec(dllimport) BOOLEAN  ExDeleteTimer(PVOID Timer, BOOLEAN Cancel, BOOLEAN Wait, PVOID Parameters);
__declspec(dllimport) LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *PerformanceFrequency);
__declspec(dllimport) void     KeInitializeTimer(PVOID Timer);
__declspec(dllimport) void     KeInitializeDpc(PVOID Dpc, PVOID DeferredRoutine, PVOID DeferredContext);
__declspec(dllimport) BOOLEAN  KeSetTimerEx(PVOID Timer, LONGLONG DueTime, LONG Period, PVOID Dpc);
__declspec(dllimport) BOOLEAN  KeCancelTimer(PVOID Timer);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LARGE_INTEGER *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LARGE_INTEGER *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);

static const GUID GUID_DEVINTERFACE_BRIGHTNESS_V1 = {
    0xFDE5BBA4U, 0xB3F9U, 0x46FBU, { 0xBD, 0xAA, 0x07, 0x28, 0xCE, 0x31, 0x00, 0xB4 }
};
static const GUID GUID_DEVINTERFACE_BRIGHTNESS_V2 = {
    0x148A3C98U, 0x0ECDU, 0x465AU, { 0xB6, 0x34, 0xB0, 0x5F, 0x19, 0x5F, 0x77, 0x39 }
};
static const GUID GUID_DEVINTERFACE_BRIGHTNESS_V3 = {
    0x197A4A6EU, 0x0391U, 0x4322U, { 0x96, 0xEA, 0xC2, 0x76, 0x0F, 0x88, 0x1D, 0x3A }
};

#define O1D_LOG_CAP 16384U

typedef struct _O1DISP_ADAPTER {
    PVOID              PhysicalDeviceObject;
    DXGKRNL_INTERFACE  DxgkIf;
    DXGK_START_INFO    StartInfo;
    BOOLEAN            Started;
    BOOLEAN            Visible;
    UCHAR              BrightnessPct;
    UCHAR              CurrentModeIdx;
    ULONG              BrightnessMillinits;
    ULONG              ActivePixelFormat;

    DXGK_DISPLAY_INFORMATION DispInfo;
    volatile uint8_t  *DpuMmio;
    volatile uint8_t  *Dsi0Mmio;
    volatile uint8_t  *Dsi1Mmio;
    uint8_t           *FbVa;
    SIZE_T             FbSize;

    ULONG              Dsi0StatusInit;
    ULONG              Dsi1StatusInit;
    ULONG              AcqPostStatus;
    ULONG              PresentCount;
    ULONG              CommitCount;
    ULONG              BrightSetCount;
    ULONG              QaiCount;
    ULONG              QiCount;
    ULONG              DescCount;
    ULONG              SuppCount;
    ULONG              CofuncCount;
    ULONG              VisCount;
    ULONG              HwCapCount;
    ULONG              CtrlIntCount;
    ULONG              TimerTicks;
    ULONG              VSyncTicks;
    ULONG              Rotation; /* 1=Identity, 2=90, 3=180, 4=270 */
    volatile ULONG     VSyncEnabled;
    LARGE_INTEGER      QpcFreq;
    uint8_t            Edid[256];

    PVOID              VSyncTimer;
    __attribute__((aligned(16))) uint8_t RefreshTimer[128];
    __attribute__((aligned(16))) uint8_t RefreshDpc[128];
    BOOLEAN            TimerActive;

    uint32_t           LogLen;
    char               LogBuf[O1D_LOG_CAP];
} O1DISP_ADAPTER;

/* ---------- Simple Buffered Logger (\SystemRoot\O1Drivers\o1disp.log) ---------- */

static void o1d_log_char(O1DISP_ADAPTER *a, char c) {
    if (!a || a->LogLen + 1u >= O1D_LOG_CAP) return;
    a->LogBuf[a->LogLen++] = c;
}

static void o1d_log_str(O1DISP_ADAPTER *a, const char *s) {
    if (!a || !s) return;
    while (*s) o1d_log_char(a, *s++);
}

static void o1d_log_hex(O1DISP_ADAPTER *a, uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789abcdef";
    for (int i = (int)digits - 1; i >= 0; --i) {
        o1d_log_char(a, hx[(v >> (i * 4)) & 0xFu]);
    }
}

static void o1d_log_dec(O1DISP_ADAPTER *a, int64_t v) {
    char tmp[24];
    int n = 0;
    uint64_t u;
    if (v < 0) { o1d_log_char(a, '-'); u = (uint64_t)(-v); } else { u = (uint64_t)v; }
    if (u == 0) { o1d_log_char(a, '0'); return; }
    while (u && n < 22) { tmp[n++] = (char)('0' + (u % 10ULL)); u /= 10ULL; }
    while (n > 0) o1d_log_char(a, tmp[--n]);
}

static void o1d_log_flush(O1DISP_ADAPTER *a) {
    if (!a || a->LogLen == 0u) return;
    static const WCHAR kLogPath[] = L"\\??\\C:\\Windows\\O1Drivers\\o1disp.log";
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, kLogPath);
    OBJECT_ATTRIBUTES oa;
    o1d_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &us;
    oa.Attributes = 0x00000240U; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    IO_STATUS_BLOCK iosb;
    o1d_memzero(&iosb, sizeof(iosb));
    HANDLE hFile = NULL;
    NTSTATUS st = ZwCreateFile(&hFile, 0x40100080U /* GENERIC_WRITE | SYNCHRONIZE */,
                               &oa, &iosb, NULL, 0x80U, 0x3U,
                               5U /* FILE_OVERWRITE_IF */, 0x20U /* FILE_SYNCHRONOUS_IO_NONALERT */,
                               NULL, 0U);
    if (NT_SUCCESS(st) && hFile) {
        LARGE_INTEGER off;
        off.QuadPart = 0;
        (void)ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, a->LogBuf, a->LogLen, &off, NULL);
        (void)ZwClose(hFile);
    }
}

/* ---------- Hardware Helpers: DPU & Dual-DSI2 ---------- */

static inline void o1d_dpu_kick_flush(O1DISP_ADAPTER *a) {
    if (!a || !a->DpuMmio) return;
    __asm__ volatile("dsb oshst" ::: "memory");
    volatile uint32_t *scene = (volatile uint32_t *)(a->DpuMmio + O1_DPU_SCENE_OFF);
    scene[1] |= 1U;
    scene[2] |= 1U;
    __asm__ volatile("dsb oshst" ::: "memory");
}

static void o1d_discover_dpu_fb(O1DISP_ADAPTER *a) {
    a->DispInfo.Width = O1_DEFAULT_WIDTH;
    a->DispInfo.Height = O1_DEFAULT_HEIGHT;
    a->DispInfo.Pitch = O1_DEFAULT_PITCH;
    a->DispInfo.ColorFormat = D3DDDIFMT_A8R8G8B8;
    a->DispInfo.PhysicAddress.QuadPart = (LONGLONG)O1_DEFAULT_FB_PHYS;
    a->DispInfo.TargetId = 0U;
    a->DispInfo.AcpiId = 0U;

    if (!a->DpuMmio) return;
    uint32_t sceneRchEn = *(volatile uint32_t *)(a->DpuMmio + O1_DPU_SCENE_OFF);
    uint32_t mixerWh = *(volatile uint32_t *)(a->DpuMmio + O1_DPU_MIXER_WH_OFF);
    uint32_t mw = mixerWh & 0xFFFFU;
    uint32_t mh = (mixerWh >> 16) & 0xFFFFU;
    if (mw >= 640U && mw <= 4096U && mh >= 480U && mh <= 4096U) {
        a->DispInfo.Width = mw;
        a->DispInfo.Height = mh;
        a->DispInfo.Pitch = mw * 4U;
    }
    for (int i = 0; i < 10; ++i) {
        if ((sceneRchEn & (1U << i)) == 0U) continue;
        volatile uint8_t *rch = a->DpuMmio + g_o1_rch_offsets[i];
        uint32_t mode = *(volatile uint32_t *)(rch + 0x00U);
        uint32_t lo   = *(volatile uint32_t *)(rch + 0x34U);
        uint32_t hi   = (*(volatile uint32_t *)(rch + 0x38U)) & 0xFFFU;
        uint64_t addr = ((uint64_t)hi << 32) | (uint64_t)lo;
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
        if (st == 0xFFFFFFFFU) return -2; /* DSI powered off / invalid */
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

static void o1d_apply_dbv_hw(O1DISP_ADAPTER *a, uint16_t dbv, const char *tag, uint32_t val) {
    uint32_t hdr = 0, pld = 0;
    o1d_build_dcs_backlight_pkt(dbv, &hdr, &pld);
    /* Xiaomi o80 OLED requires 0x39 [0x51, hi, lo] + 0x05 [0x6C] latch commit (HS mode) on both DSI0 & DSI1 */
    int r0 = o1d_dsi_send_long(a->Dsi0Mmio, hdr, pld);
    if (r0 == 0) r0 = o1d_dsi_send_short(a->Dsi0Mmio, O1_DCS_COMMIT_6C_HS);
    int r1 = o1d_dsi_send_long(a->Dsi1Mmio, hdr, pld);
    if (r1 == 0) r1 = o1d_dsi_send_short(a->Dsi1Mmio, O1_DCS_COMMIT_6C_HS);
    a->BrightSetCount++;
    if (a->BrightSetCount <= 28u) {
        o1d_log_str(a, tag); o1d_log_dec(a, val);
        o1d_log_str(a, " dbv=0x"); o1d_log_hex(a, dbv, 4);
        o1d_log_str(a, " rc=("); o1d_log_dec(a, r0);
        o1d_log_str(a, ","); o1d_log_dec(a, r1);
        o1d_log_str(a, ")\r\n");
        o1d_log_flush(a);
    }
}

static void o1d_apply_brightness_hw(O1DISP_ADAPTER *a, uint8_t pct) {
    if (!a) return;
    a->BrightnessPct = (pct > 100u) ? 100u : pct;
    a->BrightnessMillinits = O1_NITS_MIN_MILLI +
        (ULONG)(((uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI) * (uint64_t)a->BrightnessPct) / 100ULL);
    uint16_t dbv = o1d_brightness_pct_to_dbv(a->BrightnessPct);
    o1d_apply_dbv_hw(a, dbv, "BRIGHT pct=", a->BrightnessPct);
}

static void o1d_apply_brightness_millinits_hw(O1DISP_ADAPTER *a, uint32_t millinits) {
    if (!a) return;
    if (millinits < O1_NITS_MIN_MILLI) millinits = O1_NITS_MIN_MILLI;
    if (millinits > O1_NITS_MAX_MILLI) millinits = O1_NITS_MAX_MILLI;
    a->BrightnessMillinits = millinits;
    a->BrightnessPct = (UCHAR)(((uint64_t)(millinits - O1_NITS_MIN_MILLI) * 100ULL) /
                               (uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI));
    uint16_t dbv = o1d_millinits_to_dbv(millinits);
    o1d_apply_dbv_hw(a, dbv, "BRIGHT3 mNits=", millinits);
}

static int o1d_dsi_apply_refresh_one(volatile uint8_t *dsi, const O1_DISP_MODE *m) {
    uint32_t hdr = 0, pld = 0;
    int rc = 0;
    if (m->need_5a00) {
        o1d_build_dcs_long2_lp(0x5Au, 0x00u, &hdr, &pld);
        rc = o1d_dsi_send_long(dsi, hdr, pld);
        if (rc != 0) return rc;
    }
    o1d_build_dcs_long2_lp(0x2Fu, m->dcs_2f_code, &hdr, &pld);
    rc = o1d_dsi_send_long(dsi, hdr, pld);
    if (rc != 0) return rc;
    return o1d_dsi_send_short(dsi, O1_DCS_COMMIT_6C_LP);
}

static void o1d_apply_refresh_hw(O1DISP_ADAPTER *a, uint8_t mode_idx) {
    if (!a || mode_idx >= O1_NUM_MODES) return;
    if (mode_idx == a->CurrentModeIdx) return;
    const O1_DISP_MODE *m = &g_o1_modes[mode_idx];
    int r0 = o1d_dsi_apply_refresh_one(a->Dsi0Mmio, m);
    int r1 = o1d_dsi_apply_refresh_one(a->Dsi1Mmio, m);
    a->CurrentModeIdx = mode_idx;
    if (a->VSyncTimer) {
        (void)ExSetTimer(a->VSyncTimer, -m->period_100ns, m->period_100ns, NULL);
    } else if (a->TimerActive) {
        (void)KeSetTimerEx(a->RefreshTimer, -m->period_100ns,
                           (LONG)m->timer_ms, a->RefreshDpc);
    }
    o1d_log_str(a, "REFRESH hz="); o1d_log_dec(a, m->refresh_hz);
    o1d_log_str(a, " dcs2f=0x"); o1d_log_hex(a, m->dcs_2f_code, 2);
    o1d_log_str(a, " rc=("); o1d_log_dec(a, r0);
    o1d_log_str(a, ","); o1d_log_dec(a, r1);
    o1d_log_str(a, ")\r\n");
    o1d_log_flush(a);
}

static void o1d_vsync_tick(O1DISP_ADAPTER *a) {
    if (!a || !a->Started) return;
    a->TimerTicks++;
    if (a->Visible) {
        o1d_dpu_kick_flush(a);
    }
    if (a->VSyncEnabled && a->DxgkIf.DxgkCbNotifyInterrupt && a->DxgkIf.DxgkCbNotifyDpc) {
        DXGKARGCB_NOTIFY_INTERRUPT_DATA ni;
        o1d_memzero(&ni, sizeof(ni));
        ni.InterruptType = DXGK_INTERRUPT_DISPLAYONLY_VSYNC;
        ni.DisplayOnlyVsync.VidPnTargetId = 0U;
        a->DxgkIf.DxgkCbNotifyInterrupt(a->DxgkIf.DeviceHandle, &ni);
        a->DxgkIf.DxgkCbNotifyDpc(a->DxgkIf.DeviceHandle);
        a->VSyncTicks++;
    }
}

static void o1d_vsync_timer_cb(PVOID Timer, PVOID Context) {
    (void)Timer;
    o1d_vsync_tick((O1DISP_ADAPTER *)Context);
}

static void o1d_refresh_dpc(PVOID Dpc, PVOID DeferredContext, PVOID SysArg1, PVOID SysArg2) {
    (void)Dpc; (void)SysArg1; (void)SysArg2;
    o1d_vsync_tick((O1DISP_ADAPTER *)DeferredContext);
}

/* ---------- Brightness Interface Callbacks ---------- */

static void o1d_iface_ref(PVOID Context)   { (void)Context; }
static void o1d_iface_deref(PVOID Context) { (void)Context; }

static NTSTATUS o1d_bright_get_possible(PVOID Context, ULONG BufferSize, UCHAR *LevelCount, UCHAR *Levels) {
    (void)Context;
    if (!LevelCount || !Levels) return STATUS_INVALID_PARAMETER;
    if (BufferSize < 101U) return STATUS_BUFFER_TOO_SMALL;
    for (ULONG i = 0; i <= 100U; ++i) Levels[i] = (UCHAR)i;
    *LevelCount = 101U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright_set(PVOID Context, UCHAR Brightness) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a) return STATUS_INVALID_PARAMETER;
    o1d_apply_brightness_hw(a, Brightness);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright_get(PVOID Context, UCHAR *Brightness) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !Brightness) return STATUS_INVALID_PARAMETER;
    *Brightness = a->BrightnessPct;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright_get_caps(PVOID Context, ULONG *BrightnessCaps) {
    (void)Context;
    if (!BrightnessCaps) return STATUS_INVALID_PARAMETER;
    *BrightnessCaps = 1U; /* SmoothBrightness */
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright_set_state(PVOID Context, ULONG State) {
    (void)Context; (void)State;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright_set_opt(PVOID Context, ULONG OptLevel) {
    (void)Context; (void)OptLevel;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright_get_reduction(PVOID Context, PVOID Info) {
    (void)Context;
    if (Info) o1d_memzero(Info, 12u);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright3_set(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_SET_IN *pIn) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || ChildUid != 0U || !pIn) return STATUS_INVALID_PARAMETER;
    o1d_apply_brightness_millinits_hw(a, pIn->BrightnessMillinits);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright3_get(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_GET_OUT *pOut) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || ChildUid != 0U || !pOut) return STATUS_INVALID_PARAMETER;
    pOut->CurrentBrightnessMillinits = a->BrightnessMillinits;
    pOut->TargetBrightnessMillinits = a->BrightnessMillinits;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright3_get_caps(PVOID Context, ULONG ChildUid, ULONG *pCaps) {
    (void)Context;
    if (ChildUid != 0U || !pCaps) return STATUS_INVALID_PARAMETER;
    *pCaps = 0x05U; /* SmoothBrightness (bit0) | NitsBrightness (bit2) */
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright3_get_nit_ranges(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT *pOut) {
    (void)Context;
    if (ChildUid != 0U || !pOut) return STATUS_INVALID_PARAMETER;
    o1d_memzero(pOut, sizeof(*pOut));
    pOut->NormalRangeCount = 1U;
    pOut->RangeCount = 1U;
    pOut->PreferredMaximumBrightness = O1_NITS_MAX_MILLI;
    pOut->SupportedRanges[0].MinimumLevelMillinit = O1_NITS_MIN_MILLI;
    pOut->SupportedRanges[0].MaximumLevelMillinit = O1_NITS_MAX_MILLI;
    pOut->SupportedRanges[0].StepSizeMillinit = O1_NITS_STEP_MILLI;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_bright3_set_opt(PVOID Context, ULONG ChildUid, ULONG OptLevel) {
    (void)Context; (void)ChildUid; (void)OptLevel;
    return STATUS_SUCCESS;
}

/* =========================================================================
 * KMDOD DDI Callbacks
 * ========================================================================= */

static NTSTATUS o1d_AddDevice(PVOID PhysicalDeviceObject, PVOID *MiniportDeviceContext) {
    if (!PhysicalDeviceObject || !MiniportDeviceContext) return STATUS_INVALID_PARAMETER;
    *MiniportDeviceContext = NULL;
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1DISP_ADAPTER), O1DISP_POOL_TAG);
    if (!a) return STATUS_NO_MEMORY;
    o1d_memzero(a, sizeof(O1DISP_ADAPTER));
    a->PhysicalDeviceObject = PhysicalDeviceObject;
    a->BrightnessPct = 75U;
    a->BrightnessMillinits = O1_NITS_DEFAULT_MILLI;
    a->ActivePixelFormat = D3DDDIFMT_A8R8G8B8;
    a->CurrentModeIdx = 0U; /* 120 Hz default */
    a->Rotation = D3DKMDT_VPPR_IDENTITY;
    o1d_build_edid_256(a->Edid);
    o1d_log_str(a, "=== o1disp v1.0.0.8 AddDevice (WDDM 2.3 KMDOD + BRIGHTNESS_V3 Nits + 120/90/60Hz) ===\r\n");
    o1d_log_flush(a);
    *MiniportDeviceContext = a;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_StartDevice(
    PVOID Context,
    DXGK_START_INFO *DxgkStartInfo,
    DXGKRNL_INTERFACE *DxgkInterface,
    ULONG *NumberOfVideoPresentSources,
    ULONG *NumberOfChildren)
{
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !DxgkStartInfo || !DxgkInterface || !NumberOfVideoPresentSources || !NumberOfChildren) {
        return STATUS_INVALID_PARAMETER;
    }

    o1d_memcpy(&a->StartInfo, DxgkStartInfo, sizeof(DXGK_START_INFO));
    o1d_memcpy(&a->DxgkIf, DxgkInterface, sizeof(DXGKRNL_INTERFACE));

    /* Map DPU (0xE7000000) and Dual-DSI2 (0xE8081000 / 0xE8181000) */
    a->DpuMmio  = (volatile uint8_t *)MmMapIoSpace(O1_DPU_PHYS_BASE,  O1_DPU_MMIO_SIZE, 0);
    a->Dsi0Mmio = (volatile uint8_t *)MmMapIoSpace(O1_DSI0_PHYS_BASE, O1_DSI_MMIO_SIZE, 0);
    a->Dsi1Mmio = (volatile uint8_t *)MmMapIoSpace(O1_DSI1_PHYS_BASE, O1_DSI_MMIO_SIZE, 0);
    if (a->Dsi0Mmio) a->Dsi0StatusInit = *(volatile uint32_t *)(a->Dsi0Mmio + O1_DSI_REG_CORE_STATUS);
    if (a->Dsi1Mmio) a->Dsi1StatusInit = *(volatile uint32_t *)(a->Dsi1Mmio + O1_DSI_REG_CORE_STATUS);

    /* Discover fallback framebuffer from DPU RCH0 hardware */
    o1d_discover_dpu_fb(a);

    /* Acquire true POST Display Ownership from BasicDisplay.sys via DXGKRNL_INTERFACE+0xD8 */
    a->AcqPostStatus = (ULONG)STATUS_NOT_SUPPORTED;
    if (a->DxgkIf.DxgkCbAcquirePostDisplayOwnership) {
        DXGK_DISPLAY_INFORMATION postInfo;
        o1d_memzero(&postInfo, sizeof(postInfo));
        NTSTATUS ast = a->DxgkIf.DxgkCbAcquirePostDisplayOwnership(a->DxgkIf.DeviceHandle, &postInfo);
        a->AcqPostStatus = (ULONG)ast;
        if (NT_SUCCESS(ast) && postInfo.Width >= 640U && postInfo.Height >= 480U &&
            postInfo.PhysicAddress.QuadPart != 0) {
            o1d_memcpy(&a->DispInfo, &postInfo, sizeof(DXGK_DISPLAY_INFORMATION));
            if (a->DispInfo.ColorFormat == 0U) a->DispInfo.ColorFormat = D3DDDIFMT_A8R8G8B8;
            if (a->DispInfo.TargetId == D3DDDI_ID_UNINITIALIZED) a->DispInfo.TargetId = 0U;
        }
    }

    /* Map framebuffer Write-Combined (cache type 2 = MmWriteCombined, fallback 0 = NonCached) */
    a->FbSize = (SIZE_T)a->DispInfo.Pitch * (SIZE_T)a->DispInfo.Height;
    if (a->FbSize == 0) a->FbSize = (SIZE_T)O1_DEFAULT_PITCH * (SIZE_T)O1_DEFAULT_HEIGHT;
    a->FbVa = (uint8_t *)MmMapIoSpace((ULONGLONG)a->DispInfo.PhysicAddress.QuadPart, a->FbSize, 2);
    if (!a->FbVa) {
        a->FbVa = (uint8_t *)MmMapIoSpace((ULONGLONG)a->DispInfo.PhysicAddress.QuadPart, a->FbSize, 0);
    }

    *NumberOfVideoPresentSources = 1U;
    *NumberOfChildren = 1U;
    a->Started = 1U;
    a->Visible = 1U;
    a->VSyncEnabled = 0U;
    (void)KeQueryPerformanceCounter(&a->QpcFreq);

    /* Start precision 120 Hz (8.3333 ms) High-Resolution VSync + DPU scanout timer */
    a->VSyncTimer = ExAllocateTimer((PVOID)o1d_vsync_timer_cb, a, EX_TIMER_HIGH_RESOLUTION);
    if (a->VSyncTimer) {
        (void)ExSetTimer(a->VSyncTimer, -g_o1_modes[0].period_100ns, g_o1_modes[0].period_100ns, NULL);
    } else {
        KeInitializeDpc(a->RefreshDpc, (PVOID)o1d_refresh_dpc, a);
        KeInitializeTimer(a->RefreshTimer);
        (void)KeSetTimerEx(a->RefreshTimer, -g_o1_modes[0].period_100ns, (LONG)g_o1_modes[0].timer_ms, a->RefreshDpc);
        a->TimerActive = 1U;
    }

    o1d_log_str(a, "StartDevice OK if_sz="); o1d_log_dec(a, a->DxgkIf.Size);
    o1d_log_str(a, " if_ver=0x"); o1d_log_hex(a, a->DxgkIf.Version, 8);
    o1d_log_str(a, " acq_post=0x"); o1d_log_hex(a, a->AcqPostStatus, 8);
    o1d_log_str(a, " hrt="); o1d_log_dec(a, a->VSyncTimer ? 1 : 0);
    o1d_log_str(a, " qpc="); o1d_log_dec(a, a->QpcFreq.QuadPart);
    o1d_log_str(a, "\r\nFB phys=0x"); o1d_log_hex(a, (uint64_t)a->DispInfo.PhysicAddress.QuadPart, 10);
    o1d_log_str(a, " w="); o1d_log_dec(a, a->DispInfo.Width);
    o1d_log_str(a, " h="); o1d_log_dec(a, a->DispInfo.Height);
    o1d_log_str(a, " pitch="); o1d_log_dec(a, a->DispInfo.Pitch);
    o1d_log_str(a, " fmt="); o1d_log_dec(a, a->DispInfo.ColorFormat);
    o1d_log_str(a, " va="); o1d_log_hex(a, (uint64_t)(uintptr_t)a->FbVa, 16);
    o1d_log_str(a, "\r\nDSI0_ST=0x"); o1d_log_hex(a, a->Dsi0StatusInit, 8);
    o1d_log_str(a, " DSI1_ST=0x"); o1d_log_hex(a, a->Dsi1StatusInit, 8);
    o1d_log_str(a, "\r\n");
    o1d_log_flush(a);
    return STATUS_SUCCESS;
}

static void o1d_cleanup_hw(O1DISP_ADAPTER *a) {
    if (!a) return;
    a->VSyncEnabled = 0U;
    a->Started = 0U;
    if (a->VSyncTimer) {
        (void)ExDeleteTimer(a->VSyncTimer, 1U, 1U, NULL);
        a->VSyncTimer = NULL;
    }
    if (a->TimerActive) {
        (void)KeCancelTimer(a->RefreshTimer);
        a->TimerActive = 0U;
    }
    if (a->FbVa) { MmUnmapIoSpace(a->FbVa, a->FbSize); a->FbVa = NULL; }
    if (a->Dsi1Mmio) { MmUnmapIoSpace((PVOID)a->Dsi1Mmio, O1_DSI_MMIO_SIZE); a->Dsi1Mmio = NULL; }
    if (a->Dsi0Mmio) { MmUnmapIoSpace((PVOID)a->Dsi0Mmio, O1_DSI_MMIO_SIZE); a->Dsi0Mmio = NULL; }
    if (a->DpuMmio)  { MmUnmapIoSpace((PVOID)a->DpuMmio,  O1_DPU_MMIO_SIZE); a->DpuMmio  = NULL; }
}

static NTSTATUS o1d_StopDevice(PVOID Context) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (a) {
        o1d_log_str(a, "StopDevice pres="); o1d_log_dec(a, a->PresentCount);
        o1d_log_str(a, " ticks="); o1d_log_dec(a, a->TimerTicks);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
        o1d_cleanup_hw(a);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_RemoveDevice(PVOID Context) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (a) {
        o1d_cleanup_hw(a);
        ExFreePoolWithTag(a, O1DISP_POOL_TAG);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_DispatchIoRequest(PVOID Context, ULONG VidPnSourceId, PVOID VideoRequestPacket) {
    (void)Context; (void)VidPnSourceId; (void)VideoRequestPacket;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_QueryChildRelations(PVOID Context, DXGK_CHILD_DESCRIPTOR *ChildRelations, ULONG ChildRelationsSize) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !ChildRelations || ChildRelationsSize < 2U * sizeof(DXGK_CHILD_DESCRIPTOR)) {
        return STATUS_INVALID_PARAMETER;
    }
    o1d_memzero(ChildRelations, ChildRelationsSize);
    /* Report TypeIntegratedDisplay (3) with 256-byte EDID so WDDM 2.5 dxgkrnl queries
     * QAI type=23 (DXGK_QUERYINTEGRATEDDISPLAYOUT2) for MonitorLinkInfo + HDR10 Colorimetry! */
    ChildRelations[0].ChildDeviceType = TypeIntegratedDisplay;
    ChildRelations[0].IntegratedDisplay.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    ChildRelations[0].IntegratedDisplay.DescriptorLength = 256U;
    ChildRelations[0].HpdAwareness = HpdAwarenessAlwaysConnected;
    ChildRelations[0].AcpiUid = a->DispInfo.AcpiId;
    ChildRelations[0].ChildUid = 0U;
    /* ChildRelations[1] remains zero-filled sentinel */
    o1d_log_str(a, "QueryChildRelations IntegratedDisplay len=256\r\n");
    o1d_log_flush(a);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_QueryChildStatus(PVOID Context, DXGK_CHILD_STATUS *ChildStatus, BOOLEAN NonDestructiveOnly) {
    (void)NonDestructiveOnly;
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !ChildStatus || ChildStatus->ChildUid != 0U) return STATUS_INVALID_PARAMETER;
    if (ChildStatus->Type == StatusConnection) {
        ChildStatus->HotPlug.Connected = a->Started ? 1U : 0U;
        return STATUS_SUCCESS;
    }
    if (ChildStatus->Type == StatusRotation) {
        ChildStatus->Rotation.Angle = 0U;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_QueryDeviceDescriptor(PVOID Context, ULONG ChildUid, DXGK_DEVICE_DESCRIPTOR *DeviceDescriptor) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || ChildUid != 0U || !DeviceDescriptor || !DeviceDescriptor->DescriptorBuffer) {
        return STATUS_INVALID_PARAMETER;
    }
    if (a->DescCount < 8U) {
        a->DescCount++;
        o1d_log_str(a, "QueryDesc off="); o1d_log_dec(a, DeviceDescriptor->DescriptorOffset);
        o1d_log_str(a, " len="); o1d_log_dec(a, DeviceDescriptor->DescriptorLength);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    if (DeviceDescriptor->DescriptorOffset >= 256U) {
        return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;
    }
    ULONG avail = 256U - DeviceDescriptor->DescriptorOffset;
    ULONG n = (DeviceDescriptor->DescriptorLength < avail) ? DeviceDescriptor->DescriptorLength : avail;
    o1d_memcpy(DeviceDescriptor->DescriptorBuffer, a->Edid + DeviceDescriptor->DescriptorOffset, n);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_SetPowerState(PVOID Context, ULONG HardwareUid, ULONG DevicePowerState, ULONG ActionType) {
    (void)Context; (void)HardwareUid; (void)DevicePowerState; (void)ActionType;
    return STATUS_SUCCESS;
}

static void o1d_ResetDevice(PVOID Context) { (void)Context; }
static void o1d_Unload(void) {}

static NTSTATUS o1d_QueryInterface(PVOID Context, DXGK_QUERY_INTERFACE *QueryInterface) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !QueryInterface || !QueryInterface->InterfaceType || !QueryInterface->Interface) {
        return STATUS_INVALID_PARAMETER;
    }
    if (o1d_guid_eq(QueryInterface->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS_V3) &&
        QueryInterface->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE_3) && QueryInterface->Version >= 3U) {
        DXGK_BRIGHTNESS_INTERFACE_3 *bi = (DXGK_BRIGHTNESS_INTERFACE_3 *)QueryInterface->Interface;
        o1d_memzero(bi, sizeof(*bi));
        bi->Header.Size = sizeof(*bi);
        bi->Header.Version = 3U;
        bi->Header.Context = a;
        bi->Header.InterfaceReference = o1d_iface_ref;
        bi->Header.InterfaceDereference = o1d_iface_deref;
        bi->SetBrightness3 = o1d_bright3_set;
        bi->GetBrightness3 = o1d_bright3_get;
        bi->GetCaps3 = o1d_bright3_get_caps;
        bi->GetNitRanges3 = o1d_bright3_get_nit_ranges;
        bi->SetBacklightOptimization3 = o1d_bright3_set_opt;
        o1d_log_str(a, "QueryInterface BRIGHTNESS_V3 (Nits) OK\r\n");
        o1d_log_flush(a);
        return STATUS_SUCCESS;
    }
    if (o1d_guid_eq(QueryInterface->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS_V2) &&
        QueryInterface->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE_2) && QueryInterface->Version >= 2U) {
        DXGK_BRIGHTNESS_INTERFACE_2 *bi = (DXGK_BRIGHTNESS_INTERFACE_2 *)QueryInterface->Interface;
        o1d_memzero(bi, sizeof(*bi));
        bi->Header.Size = sizeof(*bi);
        bi->Header.Version = 2U;
        bi->Header.Context = a;
        bi->Header.InterfaceReference = o1d_iface_ref;
        bi->Header.InterfaceDereference = o1d_iface_deref;
        bi->GetPossibleBrightness = o1d_bright_get_possible;
        bi->SetBrightness = o1d_bright_set;
        bi->GetBrightness = o1d_bright_get;
        bi->GetBrightnessCaps = o1d_bright_get_caps;
        bi->SetBrightnessState = o1d_bright_set_state;
        bi->SetBacklightOptimization = o1d_bright_set_opt;
        bi->GetBacklightReduction = o1d_bright_get_reduction;
        o1d_log_str(a, "QueryInterface BRIGHTNESS_V2 OK\r\n");
        o1d_log_flush(a);
        return STATUS_SUCCESS;
    }
    if (o1d_guid_eq(QueryInterface->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS_V1) &&
        QueryInterface->Size >= sizeof(DXGK_BRIGHTNESS_INTERFACE) && QueryInterface->Version >= 1U) {
        DXGK_BRIGHTNESS_INTERFACE *bi = (DXGK_BRIGHTNESS_INTERFACE *)QueryInterface->Interface;
        o1d_memzero(bi, sizeof(*bi));
        bi->Header.Size = sizeof(*bi);
        bi->Header.Version = 1U;
        bi->Header.Context = a;
        bi->Header.InterfaceReference = o1d_iface_ref;
        bi->Header.InterfaceDereference = o1d_iface_deref;
        bi->GetPossibleBrightness = o1d_bright_get_possible;
        bi->SetBrightness = o1d_bright_set;
        bi->GetBrightness = o1d_bright_get;
        o1d_log_str(a, "QueryInterface BRIGHTNESS_V1 OK\r\n");
        o1d_log_flush(a);
        return STATUS_SUCCESS;
    }
    if (a->QiCount < 16U) {
        a->QiCount++;
        o1d_log_str(a, "QI guid="); o1d_log_hex(a, QueryInterface->InterfaceType->Data1, 8);
        o1d_log_str(a, "-"); o1d_log_hex(a, QueryInterface->InterfaceType->Data2, 4);
        o1d_log_str(a, " sz="); o1d_log_dec(a, QueryInterface->Size);
        o1d_log_str(a, " ver="); o1d_log_dec(a, QueryInterface->Version);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_QueryAdapterInfo(PVOID Context, const DXGKARG_QUERYADAPTERINFO *pQai) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!pQai || !pQai->pOutputData) return STATUS_INVALID_PARAMETER;
    if (a && a->QaiCount < 24U) {
        a->QaiCount++;
        o1d_log_str(a, "QAI type="); o1d_log_dec(a, pQai->Type);
        o1d_log_str(a, " out="); o1d_log_dec(a, pQai->OutputDataSize);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }

    if (pQai->Type == DXGKQAITYPE_DRIVERCAPS) {
        if (pQai->OutputDataSize < 592U) return STATUS_BUFFER_TOO_SMALL;
        uint8_t *caps = (uint8_t *)pQai->pOutputData;
        o1d_memzero(caps, pQai->OutputDataSize);
        /* Verified exact offsets from Build 26200 BasicDisplay.sys + dxgkrnl.sys (0x1400e87e4 / 0x1400f6c40) */
        *(uint64_t *)(caps + 0)   = 0xFFFFFFFFFFFFFFFFULL; /* HighestAcceptableAddress */
        *(uint32_t *)(caps + 24)  = 64U;                   /* MaxPointerWidth */
        *(uint32_t *)(caps + 28)  = 64U;                   /* MaxPointerHeight */
        *(uint32_t *)(caps + 32)  = 7U;                    /* PointerCaps: Mono|Color|Masked */
        *(uint32_t *)(caps + 64)  = 1U;                    /* SchedulingCaps.MultiEngineAware */
        /* Build 26200 dxgkrnl DpiInitializeEx (0x1401f8d84) caps KMDOD (IOCTL 0x230043) below WDDM 2.4
         * (DxgkDdiUpdateMonitorLinkInfo & DxgkDdiSetTimingsFromVidPn are zeroed for KMDOD, making WDDM >= 2.4
         * abort in _UpdateMonitorLinkInfo with 0xC00000BB). WDDM 2.3 (0x2300) enables 120/90/60Hz + BRIGHTNESS_V3. */
        *(uint32_t *)(caps + 336) = DXGKDDI_WDDMv2_3;      /* WDDMVersion = 0x2300 (max safe KMDOD WDDM) */
        *(uint16_t *)(caps + 536) = 0x0101U;               /* SupportNonVGA=1 | SupportSmoothRotation=1 */
        return STATUS_SUCCESS;
    }
    if (pQai->Type == DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION) {
        if (pQai->OutputDataSize < 4U) return STATUS_BUFFER_TOO_SMALL;
        *(uint32_t *)pQai->pOutputData = 0x0AU; /* VirtualModeSupport (0x02) | HdrARGB10ScanoutSupport (0x08) */
        return STATUS_SUCCESS;
    }
    if (pQai->Type == DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR2) {
        if (pQai->OutputDataSize < sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2)) return STATUS_BUFFER_TOO_SMALL;
        if (pQai->pInputData && pQai->InputDataSize >= 4U && *(const ULONG *)pQai->pInputData != 0U) {
            return STATUS_INVALID_PARAMETER;
        }
        uint32_t w = (a && a->DispInfo.Width >= 640U) ? a->DispInfo.Width : O1_DEFAULT_WIDTH;
        uint32_t h = (a && a->DispInfo.Height >= 480U) ? a->DispInfo.Height : O1_DEFAULT_HEIGHT;
        o1d_fill_integrated_display_out2((DXGK_QUERYINTEGRATEDDISPLAYOUT2 *)pQai->pOutputData, w, h);
        if (a) {
            o1d_log_str(a, "QAI23 IntegratedDisplay2 OK link=0x003e hdr10=1\r\n");
            o1d_log_flush(a);
        }
        return STATUS_SUCCESS;
    }
    if (pQai->Type == DXGKQAITYPE_QUERYCOLORIMETRYOVERRIDES) {
        if (pQai->OutputDataSize < sizeof(DXGK_COLORIMETRY)) return STATUS_BUFFER_TOO_SMALL;
        o1d_fill_colorimetry((DXGK_COLORIMETRY *)pQai->pOutputData);
        if (a) {
            o1d_log_str(a, "QAI19 Colorimetry OK\r\n");
            o1d_log_flush(a);
        }
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_SetPointerPosition(PVOID Context, const PVOID pPos) {
    (void)Context; (void)pPos;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_SetPointerShape(PVOID Context, const PVOID pShape) {
    (void)Context; (void)pShape;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_Escape(PVOID Context, const PVOID pEscape) {
    (void)Context; (void)pEscape;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_IsSupportedVidPn(PVOID Context, DXGKARG_ISSUPPORTEDVIDPN *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    pArg->IsVidPnSupported = 0U;
    if (!pArg->hDesiredVidPn || !a->DxgkIf.DxgkCbQueryVidPnInterface) {
        pArg->IsVidPnSupported = 1U;
        return STATUS_SUCCESS;
    }
    const DXGK_VIDPN_INTERFACE *pVidPnIf = NULL;
    NTSTATUS st = a->DxgkIf.DxgkCbQueryVidPnInterface(pArg->hDesiredVidPn, 1U, &pVidPnIf);
    if (!NT_SUCCESS(st) || !pVidPnIf) return st;

    HANDLE hTop = NULL;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *pTopIf = NULL;
    st = pVidPnIf->pfnGetTopology(pArg->hDesiredVidPn, &hTop, &pTopIf);
    if (!NT_SUCCESS(st) || !hTop || !pTopIf) return st;

    SIZE_T numPaths = 0;
    st = pTopIf->pfnGetNumPathsFromSource(hTop, 0U, &numPaths);
    if (st == (NTSTATUS)0xC01E0339L /* STATUS_GRAPHICS_SOURCE_NOT_IN_TOPOLOGY */) {
        numPaths = 0;
        st = STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(st)) return st;
    if (numPaths <= 1U) {
        pArg->IsVidPnSupported = 1U;
    }
    if (a->SuppCount < 6U) {
        a->SuppCount++;
        o1d_log_str(a, "IsSupp paths="); o1d_log_dec(a, (int64_t)numPaths);
        o1d_log_str(a, " ok="); o1d_log_dec(a, pArg->IsVidPnSupported);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_RecommendFunctionalVidPn(PVOID Context, const DXGKARG_RECOMMENDFUNCTIONALVIDPN *pArg) {
    (void)Context; (void)pArg;
    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

static NTSTATUS o1d_fill_source_modes(O1DISP_ADAPTER *a, HANDLE hSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE *pIf) {
    D3DKMDT_VIDPN_SOURCE_MODE *pMode = NULL;
    NTSTATUS st = pIf->pfnCreateNewModeInfo(hSet, &pMode);
    if (!NT_SUCCESS(st) || !pMode) return st;
    pMode->Type = D3DKMDT_RMT_GRAPHICS;
    pMode->PrimSurfSize.cx = a->DispInfo.Width;
    pMode->PrimSurfSize.cy = a->DispInfo.Height;
    pMode->VisibleRegionSize.cx = a->DispInfo.Width;
    pMode->VisibleRegionSize.cy = a->DispInfo.Height;
    pMode->Stride = a->DispInfo.Pitch;
    pMode->PixelFormat = D3DDDIFMT_A8R8G8B8;
    pMode->ColorBasis = D3DKMDT_CB_SRGB;
    pMode->PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
    st = pIf->pfnAddMode(hSet, pMode);
    if (!NT_SUCCESS(st)) {
        (void)pIf->pfnReleaseModeInfo(hSet, pMode);
        if (st != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return st;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_fill_target_modes(O1DISP_ADAPTER *a, HANDLE hSet, const DXGK_VIDPNTARGETMODESET_INTERFACE *pIf) {
    /* Verified in Build 26200 dxgkrnl.sys (0x1403601f4 & 0x14000abb8):
     * With DxgkDdiControlInterrupt (+0x128) & DxgkDdiGetScanLine (+0x0F0) provided, KMDOD VSync is enabled
     * and dxgkrnl accepts explicit 120 Hz / 90 Hz / 60 Hz VidPN target modes! */
    for (uint32_t i = 0; i < O1_NUM_MODES; ++i) {
        D3DKMDT_VIDPN_TARGET_MODE *pMode = NULL;
        NTSTATUS st = pIf->pfnCreateNewModeInfo(hSet, &pMode);
        if (!NT_SUCCESS(st) || !pMode) return st;
        o1d_fill_signal_info(&pMode->VideoSignalInfo, &g_o1_modes[i], a->DispInfo.Width, a->DispInfo.Height);
        ULONG pref = g_o1_modes[i].preferred ? D3DKMDT_MP_PREFERRED : D3DKMDT_MP_NOTPREFERRED;
        pMode->WireFormatAndPreference = pref | D3DKMDT_WIRE_RGB_BPC8 | D3DKMDT_WIRE_RGB_BPC10;
        st = pIf->pfnAddMode(hSet, pMode);
        if (!NT_SUCCESS(st)) {
            (void)pIf->pfnReleaseModeInfo(hSet, pMode);
            if (st != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return st;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_EnumVidPnCofuncModality(PVOID Context, const DXGKARG_ENUMVIDPNCOFUNCMODALITY *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg || !pArg->hConstrainingVidPn || !a->DxgkIf.DxgkCbQueryVidPnInterface) {
        return STATUS_INVALID_PARAMETER;
    }

    const DXGK_VIDPN_INTERFACE *pVidPnIf = NULL;
    NTSTATUS st = a->DxgkIf.DxgkCbQueryVidPnInterface(pArg->hConstrainingVidPn, 1U, &pVidPnIf);
    if (!NT_SUCCESS(st) || !pVidPnIf) return st;

    HANDLE hTop = NULL;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *pTopIf = NULL;
    st = pVidPnIf->pfnGetTopology(pArg->hConstrainingVidPn, &hTop, &pTopIf);
    if (!NT_SUCCESS(st) || !hTop || !pTopIf) return st;

    const D3DKMDT_VIDPN_PRESENT_PATH *pPath = NULL;
    st = pTopIf->pfnAcquireFirstPathInfo(hTop, &pPath);
    if (st == STATUS_GRAPHICS_DATASET_IS_EMPTY) return STATUS_SUCCESS;
    if (!NT_SUCCESS(st)) return st;

    while (pPath) {
        ULONG srcId = pPath->VidPnSourceId;
        ULONG tgtId = pPath->VidPnTargetId;
        NTSTATUS srcSt = 1, tgtSt = 1, updSt = 1;

        /* 1. Source Mode Set (if not pinned and not source pivot) */
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE && pArg->PivotSourceId == srcId)) {
            HANDLE hSrcSet = NULL;
            const DXGK_VIDPNSOURCEMODESET_INTERFACE *pSrcIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnAcquireSourceModeSet(pArg->hConstrainingVidPn, srcId, &hSrcSet, &pSrcIf))) {
                const D3DKMDT_VIDPN_SOURCE_MODE *pPinned = NULL;
                NTSTATUS pst = pSrcIf->pfnAcquirePinnedModeInfo(hSrcSet, &pPinned);
                if (NT_SUCCESS(pst) && pPinned) {
                    (void)pSrcIf->pfnReleaseModeInfo(hSrcSet, pPinned);
                    (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hSrcSet);
                    srcSt = 2; /* already pinned */
                } else {
                    (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hSrcSet);
                    HANDLE hNewSrc = NULL;
                    const DXGK_VIDPNSOURCEMODESET_INTERFACE *pNewSrcIf = NULL;
                    srcSt = pVidPnIf->pfnCreateNewSourceModeSet(pArg->hConstrainingVidPn, srcId, &hNewSrc, &pNewSrcIf);
                    if (NT_SUCCESS(srcSt)) {
                        srcSt = o1d_fill_source_modes(a, hNewSrc, pNewSrcIf);
                        if (NT_SUCCESS(srcSt)) {
                            srcSt = pVidPnIf->pfnAssignSourceModeSet(pArg->hConstrainingVidPn, srcId, hNewSrc);
                        } else {
                            (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hNewSrc);
                        }
                    }
                }
            }
        }

        /* 2. Target Mode Set (if not pinned and not target pivot) */
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET && pArg->PivotTargetId == tgtId)) {
            HANDLE hTgtSet = NULL;
            const DXGK_VIDPNTARGETMODESET_INTERFACE *pTgtIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnAcquireTargetModeSet(pArg->hConstrainingVidPn, tgtId, &hTgtSet, &pTgtIf))) {
                const D3DKMDT_VIDPN_TARGET_MODE *pPinned = NULL;
                NTSTATUS pst = pTgtIf->pfnAcquirePinnedModeInfo(hTgtSet, &pPinned);
                if (NT_SUCCESS(pst) && pPinned) {
                    (void)pTgtIf->pfnReleaseModeInfo(hTgtSet, pPinned);
                    (void)pVidPnIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hTgtSet);
                    tgtSt = 2; /* already pinned */
                } else {
                    (void)pVidPnIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hTgtSet);
                    HANDLE hNewTgt = NULL;
                    const DXGK_VIDPNTARGETMODESET_INTERFACE *pNewTgtIf = NULL;
                    tgtSt = pVidPnIf->pfnCreateNewTargetModeSet(pArg->hConstrainingVidPn, tgtId, &hNewTgt, &pNewTgtIf);
                    if (NT_SUCCESS(tgtSt)) {
                        tgtSt = o1d_fill_target_modes(a, hNewTgt, pNewTgtIf);
                        if (NT_SUCCESS(tgtSt)) {
                            tgtSt = pVidPnIf->pfnAssignTargetModeSet(pArg->hConstrainingVidPn, tgtId, hNewTgt);
                        } else {
                            (void)pVidPnIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hNewTgt);
                        }
                    }
                }
            }
        }

        /* 3. Path Scaling & Rotation Support (Exact BasicDisplay.sys 0x1c000fcc4..0x1c000fd74 ABI:
         *    WDDM 1.3+ requires bit 4 = Offset0 (0x10) in RotationSupport -> 0x11 = Identity | Offset0!) */
        D3DKMDT_VIDPN_PRESENT_PATH modPath;
        o1d_memcpy(&modPath, pPath, sizeof(modPath));
        int needUpd = 0;
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_SCALING &&
              pArg->PivotSourceId == srcId && pArg->PivotTargetId == tgtId)) {
            if (modPath.ContentTransformationScaling == D3DKMDT_VPPS_UNPINNED) {
                modPath.ScalingSupport = 0x1U; /* Identity */
                needUpd = 1;
            }
        }
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_ROTATION &&
              pArg->PivotSourceId == srcId && pArg->PivotTargetId == tgtId)) {
            if (modPath.ContentTransformationRotation == D3DKMDT_VPPR_UNPINNED) {
                modPath.RotationSupport = (modPath.RotationSupport & ~0x0FU) | 0x11U; /* Identity | Offset0 */
                needUpd = 1;
            }
        }
        if (needUpd) {
            updSt = pTopIf->pfnUpdatePathSupportInfo(hTop, &modPath);
        }

        if (a->CofuncCount < 10U) {
            a->CofuncCount++;
            o1d_log_str(a, "Cofunc piv="); o1d_log_dec(a, pArg->EnumPivotType);
            o1d_log_str(a, " s="); o1d_log_hex(a, (uint32_t)srcSt, 8);
            o1d_log_str(a, " t="); o1d_log_hex(a, (uint32_t)tgtSt, 8);
            o1d_log_str(a, " u="); o1d_log_hex(a, (uint32_t)updSt, 8);
            o1d_log_str(a, " sc="); o1d_log_dec(a, pPath->ContentTransformationScaling);
            o1d_log_str(a, " rt="); o1d_log_dec(a, pPath->ContentTransformationRotation);
            o1d_log_str(a, "\r\n");
            o1d_log_flush(a);
        }

        const D3DKMDT_VIDPN_PRESENT_PATH *pNext = NULL;
        NTSTATUS nst = pTopIf->pfnAcquireNextPathInfo(hTop, pPath, &pNext);
        (void)pTopIf->pfnReleasePathInfo(hTop, pPath);
        if (nst == STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET || !NT_SUCCESS(nst)) break;
        pPath = pNext;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_SetVidPnSourceVisibility(PVOID Context, const DXGKARG_SETVIDPNSOURCEVISIBILITY *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    if (pArg->VidPnSourceId != 0U && pArg->VidPnSourceId != D3DDDI_ID_ALL) return STATUS_INVALID_PARAMETER;
    a->Visible = pArg->Visible ? 1U : 0U;
    if (a->VisCount < 4U) {
        a->VisCount++;
        o1d_log_str(a, "SetVis vis="); o1d_log_dec(a, a->Visible);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_CommitVidPn(PVOID Context, const DXGKARG_COMMITVIDPN *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    if (pArg->Flags & 0x2U) { /* PathPoweredOff */
        return STATUS_SUCCESS;
    }
    uint32_t committed_hz = g_o1_modes[a->CurrentModeIdx].refresh_hz;
    uint32_t committed_fmt = a->ActivePixelFormat;
    uint32_t pin_w = 0, pin_h = 0, pin_num = 0, pin_den = 0;
    if (pArg->hFunctionalVidPn && a->DxgkIf.DxgkCbQueryVidPnInterface) {
        const DXGK_VIDPN_INTERFACE *pVidPnIf = NULL;
        if (NT_SUCCESS(a->DxgkIf.DxgkCbQueryVidPnInterface(pArg->hFunctionalVidPn, 1U, &pVidPnIf)) && pVidPnIf) {
            HANDLE hSrcSet = NULL;
            const DXGK_VIDPNSOURCEMODESET_INTERFACE *pSrcIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnAcquireSourceModeSet(pArg->hFunctionalVidPn, 0U, &hSrcSet, &pSrcIf)) && pSrcIf) {
                const D3DKMDT_VIDPN_SOURCE_MODE *pSrcMode = NULL;
                if (NT_SUCCESS(pSrcIf->pfnAcquirePinnedModeInfo(hSrcSet, &pSrcMode)) && pSrcMode) {
                    committed_fmt = pSrcMode->PixelFormat;
                    (void)pSrcIf->pfnReleaseModeInfo(hSrcSet, pSrcMode);
                }
                (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hFunctionalVidPn, hSrcSet);
            }
            HANDLE hTgtSet = NULL;
            const DXGK_VIDPNTARGETMODESET_INTERFACE *pTgtIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnAcquireTargetModeSet(pArg->hFunctionalVidPn, 0U, &hTgtSet, &pTgtIf)) && pTgtIf) {
                const D3DKMDT_VIDPN_TARGET_MODE *pMode = NULL;
                if (NT_SUCCESS(pTgtIf->pfnAcquirePinnedModeInfo(hTgtSet, &pMode)) && pMode) {
                    pin_w = pMode->VideoSignalInfo.ActiveSize.cx;
                    pin_h = pMode->VideoSignalInfo.ActiveSize.cy;
                    pin_num = pMode->VideoSignalInfo.VSyncFreq.Numerator;
                    pin_den = pMode->VideoSignalInfo.VSyncFreq.Denominator;
                    if (pin_den != 0U && pin_num != D3DKMDT_FREQUENCY_NOTSPECIFIED) {
                        uint32_t hz = pin_num / pin_den;
                        if (hz == 120U || hz == 90U || hz == 60U) {
                            committed_hz = hz;
                        }
                    }
                    (void)pTgtIf->pfnReleaseModeInfo(hTgtSet, pMode);
                }
                (void)pVidPnIf->pfnReleaseTargetModeSet(pArg->hFunctionalVidPn, hTgtSet);
            }
        }
    }
    a->ActivePixelFormat = committed_fmt;
    uint32_t midx = o1d_find_mode_index(committed_hz);
    a->CommitCount++;
    o1d_log_str(a, "CommitVidPn #"); o1d_log_dec(a, a->CommitCount);
    o1d_log_str(a, " "); o1d_log_dec(a, pin_w);
    o1d_log_str(a, "x"); o1d_log_dec(a, pin_h);
    o1d_log_str(a, " fmt="); o1d_log_dec(a, committed_fmt);
    o1d_log_str(a, " vsync="); o1d_log_hex(a, pin_num, 8);
    o1d_log_str(a, "/"); o1d_log_hex(a, pin_den, 8);
    o1d_log_str(a, " hz="); o1d_log_dec(a, committed_hz);
    o1d_log_str(a, "\r\n");
    o1d_log_flush(a);
    o1d_apply_refresh_hw(a, (uint8_t)midx);
    o1d_dpu_kick_flush(a);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_UpdateActiveVidPnPresentPath(PVOID Context, const PVOID pArg) {
    (void)Context; (void)pArg;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_RecommendMonitorModes(PVOID Context, const DXGKARG_RECOMMENDMONITORMODES *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg || !pArg->pMonitorSourceModeSetInterface || !pArg->hMonitorSourceModeSet) {
        return STATUS_INVALID_PARAMETER;
    }
    const DXGK_MONITORSOURCEMODESET_INTERFACE *pIf = pArg->pMonitorSourceModeSetInterface;
    for (uint32_t i = 0; i < O1_NUM_MODES; ++i) {
        D3DKMDT_MONITOR_SOURCE_MODE *pMode = NULL;
        NTSTATUS st = pIf->pfnCreateNewModeInfo(pArg->hMonitorSourceModeSet, &pMode);
        if (!NT_SUCCESS(st) || !pMode) return st;
        o1d_fill_signal_info(&pMode->VideoSignalInfo, &g_o1_modes[i], a->DispInfo.Width, a->DispInfo.Height);
        pMode->ColorBasis = D3DKMDT_CB_SRGB;
        pMode->RedDynamicRange = 10U;
        pMode->GreenDynamicRange = 10U;
        pMode->BlueDynamicRange = 10U;
        pMode->FourthDynamicRange = 2U;
        pMode->Origin = D3DKMDT_MCO_DRIVER;
        pMode->Preference = g_o1_modes[i].preferred ? D3DKMDT_MP_PREFERRED : D3DKMDT_MP_NOTPREFERRED;
        st = pIf->pfnAddMode(pArg->hMonitorSourceModeSet, pMode);
        if (!NT_SUCCESS(st)) {
            (void)pIf->pfnReleaseModeInfo(pArg->hMonitorSourceModeSet, pMode);
            if (st != STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET) return st;
        }
    }
    o1d_log_str(a, "RecommendMonitorModes 120/90/60Hz OK\r\n");
    o1d_log_flush(a);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_GetScanLine(PVOID Context, DXGKARG_GETSCANLINE *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    uint8_t idx = (a->CurrentModeIdx < O1_NUM_MODES) ? a->CurrentModeIdx : 0u;
    const O1_DISP_MODE *m = &g_o1_modes[idx];
    LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
    uint64_t freq = (a->QpcFreq.QuadPart > 0) ? (uint64_t)a->QpcFreq.QuadPart : 19200000ULL;
    uint64_t frame_ticks = freq / (uint64_t)m->refresh_hz;
    if (frame_ticks == 0ULL) frame_ticks = 1ULL;
    uint64_t pos = ((uint64_t)now.QuadPart) % frame_ticks;
    uint32_t line = (uint32_t)((pos * (uint64_t)m->v_total) / frame_ticks);
    pArg->ScanLine = line;
    pArg->InVerticalBlank = (line >= a->DispInfo.Height) ? 1U : 0U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_ControlInterrupt(PVOID Context, ULONG InterruptType, BOOLEAN Enable) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a) return STATUS_INVALID_PARAMETER;
    if (InterruptType == DXGK_INTERRUPT_DISPLAYONLY_VSYNC ||
        InterruptType == DXGK_INTERRUPT_CRTC_VSYNC) {
        a->VSyncEnabled = Enable ? 1U : 0U;
    }
    /* Note: may run at DISPATCH_LEVEL, so write only to non-paged LogBuf (never call ZwCreateFile here!) */
    if (a->CtrlIntCount < 16U) {
        a->CtrlIntCount++;
        o1d_log_str(a, "CtrlInt type="); o1d_log_dec(a, InterruptType);
        o1d_log_str(a, " en="); o1d_log_dec(a, Enable ? 1 : 0);
        o1d_log_str(a, "\r\n");
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_QueryVidPnHWCapability(PVOID Context, DXGKARG_QUERYVIDPNHWCAPABILITY *pCap) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!pCap) return STATUS_INVALID_PARAMETER;
    pCap->Capabilities = (pCap->Capabilities & ~0x3FU) | 0x09U; /* DriverRotation | DriverColorConvert (matches BasicDisplay 0x1c000cca8) */
    if (a && a->HwCapCount < 4U) {
        a->HwCapCount++;
        o1d_log_str(a, "HwCap src="); o1d_log_dec(a, pCap->SourceId);
        o1d_log_str(a, " tgt="); o1d_log_dec(a, pCap->TargetId);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_PresentDisplayOnly(PVOID Context, const DXGKARG_PRESENT_DISPLAYONLY *pPres) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pPres) return STATUS_INVALID_PARAMETER;
    if (pPres->BytesPerPixel < 4U) return STATUS_INVALID_PARAMETER;
    if (!a->FbVa || !a->Visible || !pPres->pSource) return STATUS_SUCCESS;

    const uint8_t *src = (const uint8_t *)pPres->pSource;
    uint32_t w = a->DispInfo.Width;
    uint32_t h = a->DispInfo.Height;
    int is_hdr10 = (a->ActivePixelFormat == D3DDDIFMT_A2B10G10R10 ||
                    a->ActivePixelFormat == D3DDDIFMT_A2R10G10B10);

    /* Copy MoveRects from source surface (matches BasicDisplay.sys 0x1c00126e4) */
    for (ULONG i = 0; i < pPres->NumMoves; ++i) {
        const RECT *r = &pPres->pMoves[i].DestRect;
        if (is_hdr10) {
            o1d_blit_rect_10bit_to_x8r8g8b8(a->FbVa, a->DispInfo.Pitch, w, h, src, pPres->Pitch,
                                            r->left, r->top, r->right, r->bottom, a->ActivePixelFormat);
        } else {
            o1d_blit_rect_32bpp(a->FbVa, a->DispInfo.Pitch, w, h, src, pPres->Pitch,
                                r->left, r->top, r->right, r->bottom, 0, 0);
        }
    }

    /* Copy DirtyRects */
    for (ULONG i = 0; i < pPres->NumDirtyRects; ++i) {
        const RECT *r = &pPres->pDirtyRect[i];
        if (is_hdr10) {
            o1d_blit_rect_10bit_to_x8r8g8b8(a->FbVa, a->DispInfo.Pitch, w, h, src, pPres->Pitch,
                                            r->left, r->top, r->right, r->bottom, a->ActivePixelFormat);
        } else {
            o1d_blit_rect_32bpp(a->FbVa, a->DispInfo.Pitch, w, h, src, pPres->Pitch,
                                r->left, r->top, r->right, r->bottom, 0, 0);
        }
    }

    o1d_dpu_kick_flush(a);
    a->PresentCount++;
    if (a->PresentCount == 1U || a->PresentCount == 10U || a->PresentCount == 120U) {
        o1d_log_str(a, "PresentDisplayOnly cnt="); o1d_log_dec(a, a->PresentCount);
        o1d_log_str(a, " fmt="); o1d_log_dec(a, a->ActivePixelFormat);
        o1d_log_str(a, " pitch="); o1d_log_dec(a, pPres->Pitch);
        o1d_log_str(a, " bpp="); o1d_log_dec(a, pPres->BytesPerPixel);
        o1d_log_str(a, " flg="); o1d_log_hex(a, pPres->Flags, 2);
        o1d_log_str(a, " moves="); o1d_log_dec(a, pPres->NumMoves);
        o1d_log_str(a, " dirty="); o1d_log_dec(a, pPres->NumDirtyRects);
        o1d_log_str(a, " vsync="); o1d_log_dec(a, a->VSyncTicks);
        o1d_log_str(a, "/"); o1d_log_dec(a, a->TimerTicks);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_StopDeviceAndReleasePostDisplayOwnership(
    PVOID Context, ULONG TargetId, DXGK_DISPLAY_INFORMATION *DisplayInfo)
{
    (void)TargetId;
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !DisplayInfo) return STATUS_INVALID_PARAMETER;
    o1d_memcpy(DisplayInfo, &a->DispInfo, sizeof(DXGK_DISPLAY_INFORMATION));
    o1d_log_str(a, "StopDeviceAndReleasePostDisplayOwnership\r\n");
    o1d_log_flush(a);
    return o1d_StopDevice(Context);
}

static NTSTATUS o1d_SystemDisplayEnable(
    PVOID Context, ULONG TargetId, PVOID SourceId, ULONG *Width, ULONG *Height, ULONG *ColorFormat)
{
    (void)TargetId; (void)SourceId;
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !Width || !Height || !ColorFormat) return STATUS_INVALID_PARAMETER;
    *Width = a->DispInfo.Width;
    *Height = a->DispInfo.Height;
    *ColorFormat = a->DispInfo.ColorFormat;
    a->Visible = 1U;
    return STATUS_SUCCESS;
}

static void o1d_SystemDisplayWrite(
    PVOID Context, PVOID Source, ULONG SourceWidth, ULONG SourceHeight,
    ULONG SourceStride, ULONG PositionX, ULONG PositionY)
{
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !a->FbVa || !Source) return;
    uint32_t w = a->DispInfo.Width;
    uint32_t h = a->DispInfo.Height;
    for (ULONG y = 0; y < SourceHeight; ++y) {
        ULONG dy = PositionY + y;
        if (dy >= h) break;
        ULONG copyW = SourceWidth;
        if (PositionX >= w) break;
        if (PositionX + copyW > w) copyW = w - PositionX;
        uint8_t *dst = a->FbVa + (size_t)dy * (size_t)a->DispInfo.Pitch + (size_t)PositionX * 4u;
        const uint8_t *src = (const uint8_t *)Source + (size_t)y * (size_t)SourceStride;
        o1d_memcpy(dst, src, (size_t)copyW * 4u);
    }
    o1d_dpu_kick_flush(a);
}

/* =========================================================================
 * Freestanding DxgkInitializeDisplayOnlyDriver (\Device\DxgKrnl IOCTL 0x230043)
 * Matches BasicDisplay.sys 0x1c0002058..0x1c00023c8 + 0x1c0012258
 * ========================================================================= */

typedef NTSTATUS (*PFN_DXGK_INIT_DOD)(PVOID DriverObject, PUNICODE_STRING RegistryPath, KMDDOD_INITIALIZATION_DATA *InitData);

static NTSTATUS o1d_register_kmdod(PVOID DriverObject, PUNICODE_STRING RegistryPath, KMDDOD_INITIALIZATION_DATA *InitData) {
    static const WCHAR kDxgSvc[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";
    static const WCHAR kDxgDev[] = L"\\Device\\DxgKrnl";
    UNICODE_STRING usSvc, usDev;
    RtlInitUnicodeString(&usSvc, kDxgSvc);
    RtlInitUnicodeString(&usDev, kDxgDev);

    NTSTATUS loadSt = ZwLoadDriver(&usSvc);
    if (!NT_SUCCESS(loadSt) && loadSt != STATUS_IMAGE_ALREADY_LOADED) {
        return loadSt;
    }

    PVOID fileObj = NULL;
    PVOID devObj = NULL;
    NTSTATUS st = STATUS_UNSUCCESSFUL;
    for (int retry = 0; retry < 10; ++retry) {
        st = IoGetDeviceObjectPointer(&usDev, 0xC0000000U /* GENERIC_READ|WRITE */, &fileObj, &devObj);
        if (NT_SUCCESS(st)) break;
        if (loadSt != STATUS_IMAGE_ALREADY_LOADED) break;
        LARGE_INTEGER delay;
        delay.QuadPart = -50000LL; /* 5 ms */
        (void)KeDelayExecutionThread(0, 0, &delay);
    }
    if (!NT_SUCCESS(st) || !devObj) return st;

    __attribute__((aligned(16))) uint8_t ev[64];
    o1d_memzero(ev, sizeof(ev));
    KeInitializeEvent(ev, 0 /* NotificationEvent */, 0);

    IO_STATUS_BLOCK iosb;
    o1d_memzero(&iosb, sizeof(iosb));
    PFN_DXGK_INIT_DOD pfnInit = NULL;

    PVOID irp = IoBuildDeviceIoControlRequest(
        IOCTL_VIDEO_DDI_INITIALIZE_DISPLAY_ONLY,
        devObj, NULL, 0U, &pfnInit, (ULONG)sizeof(pfnInit),
        1U /* InternalDeviceIoControl = TRUE */, ev, &iosb);
    if (!irp) {
        if (fileObj) ObDereferenceObject(fileObj);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    st = IofCallDriver(devObj, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(ev, 0 /* Executive */, 0 /* KernelMode */, 0, NULL);
        st = iosb.Status;
    }
    if (fileObj) ObDereferenceObject(fileObj);

    if (!NT_SUCCESS(st) || !pfnInit) {
        return NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st;
    }
    return pfnInit(DriverObject, RegistryPath, InitData);
}

NTSTATUS DriverEntry(PVOID DriverObject, PUNICODE_STRING RegistryPath) {
    KMDDOD_INITIALIZATION_DATA init;
    o1d_memzero(&init, sizeof(init));
    init.Version                                        = DXGKDDI_INTERFACE_VERSION_WDDM3_2;
    init.DxgkDdiAddDevice                               = o1d_AddDevice;
    init.DxgkDdiStartDevice                             = o1d_StartDevice;
    init.DxgkDdiStopDevice                              = o1d_StopDevice;
    init.DxgkDdiRemoveDevice                            = o1d_RemoveDevice;
    init.DxgkDdiDispatchIoRequest                       = o1d_DispatchIoRequest;
    init.DxgkDdiQueryChildRelations                     = o1d_QueryChildRelations;
    init.DxgkDdiQueryChildStatus                        = o1d_QueryChildStatus;
    init.DxgkDdiQueryDeviceDescriptor                   = o1d_QueryDeviceDescriptor;
    init.DxgkDdiSetPowerState                           = o1d_SetPowerState;
    init.DxgkDdiResetDevice                             = o1d_ResetDevice;
    init.DxgkDdiUnload                                  = o1d_Unload;
    init.DxgkDdiQueryInterface                          = o1d_QueryInterface;
    init.DxgkDdiQueryAdapterInfo                        = o1d_QueryAdapterInfo;
    init.DxgkDdiSetPointerPosition                      = o1d_SetPointerPosition;
    init.DxgkDdiSetPointerShape                         = o1d_SetPointerShape;
    init.DxgkDdiEscape                                  = o1d_Escape;
    init.DxgkDdiIsSupportedVidPn                        = o1d_IsSupportedVidPn;
    init.DxgkDdiRecommendFunctionalVidPn                = o1d_RecommendFunctionalVidPn;
    init.DxgkDdiEnumVidPnCofuncModality                 = o1d_EnumVidPnCofuncModality;
    init.DxgkDdiSetVidPnSourceVisibility                = o1d_SetVidPnSourceVisibility;
    init.DxgkDdiCommitVidPn                             = o1d_CommitVidPn;
    init.DxgkDdiUpdateActiveVidPnPresentPath            = o1d_UpdateActiveVidPnPresentPath;
    init.DxgkDdiRecommendMonitorModes                   = o1d_RecommendMonitorModes;
    init.DxgkDdiGetScanLine                             = o1d_GetScanLine;
    init.DxgkDdiQueryVidPnHWCapability                  = o1d_QueryVidPnHWCapability;
    init.DxgkDdiPresentDisplayOnly                      = o1d_PresentDisplayOnly;
    init.DxgkDdiStopDeviceAndReleasePostDisplayOwnership = o1d_StopDeviceAndReleasePostDisplayOwnership;
    init.DxgkDdiSystemDisplayEnable                     = o1d_SystemDisplayEnable;
    init.DxgkDdiSystemDisplayWrite                      = o1d_SystemDisplayWrite;
    init.DxgkDdiControlInterrupt                        = o1d_ControlInterrupt;

    return o1d_register_kmdod(DriverObject, RegistryPath, &init);
}

#endif /* !O1DISP_HOST_TEST */
