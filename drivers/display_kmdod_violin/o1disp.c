/*
 * o1disp.c - Xiaomi Pad 7S Pro (violin / O81A / XRING O1) Native WDDM Display-Only Driver (KMDOD)
 *            with Dual-I2C KTZ8866A LCD Backlight Brightness Control
 *
 * Hardware verified against live FDT (/dsi_panel_o81a_0a_dualdsi_dsc_lcd_video, i2c3, i2c11),
 * stock xr-clk.ko, xr_ip_reset.ko, pinctrl-xr.ko, ViolinGopDxe.c, and O1GopDxe.c:
 *  - ACPI: Device (DPU0) _HID = "XRNGD001"
 *  - Panel: 12.5" 3200x2136 (264 x 176 mm) Dual-DSI DSC LCD in continuous VIDEO mode @ 120 Hz
 *  - DPU (0xE7000000): RCH0..9 offsets {0x1000,0x2000,0xB000..0xE000,0x10000..0x13000} (active RCH9 @ 0x29BFF000)
 *    * Automatically detects Video vs CMD mode via Scene0 bit18 (0 = Video mode on violin):
 *      in Video mode, PresentDisplayOnly drains WC writes via `dsb oshst` and NEVER pokes CMD-mode scene flush regs.
 *    * NEVER sends OLED DSI CRI commands (0x51/0x6C/0x2F) to DSI0/DSI1.
 *  - Backlight: Dual KTZ8866A 11-bit LED drivers @ 7-bit I2C addr 0x11 on:
 *      * I2C3  (0xEC103000): PERI_CRG bit 3  (0x0008), GPIO134/135 (PERI_IOM +0x1C/+0x20 func 1, PERIL_IOC +0x1C/+0x20)
 *      * I2C11 (0xEC10B000): PERI_CRG bit 11 (0x0800), GPIO099/100 (PERI_IOM +0x9C/+0xA0 func 1, PERIR_IOC +0x30/+0x34)
 *    * Read-only boot probe of regs 0x01/0x02/0x04/0x05/0x08/0x11/0x15 logged to C:\Windows\O1Drivers\o1disp.log.
 *    * Updates ONLY 0x04 (BL_BRT_LSB[2:0]) then 0x05 (BL_BRT_MSB[10:3]) clamped to [0x010..0x7FF] (never 0x000,
 *      never touches 0x08 BL_EN or LCD bias registers!).
 *  - Freestanding ARM64 WDDM 2.3 KMDOD (-mgeneral-regs-only, 0 SIMD/FP, exact Build 26200/26300 ABI).
 *  - Native Windows 11 brightness slider via GUID_DEVINTERFACE_BRIGHTNESS v1, v2, and v3 (Nits).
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
#define STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA      ((NTSTATUS)0xC01D0008L)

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
#define DXGKDDI_WDDMv2_3                        0x00002300U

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
#define HpdAwarenessAlwaysConnected 4U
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

#define DXGK_DISPLAY_TECH_LCD                        2U
#define DXGK_DISPLAY_DESCRIPTOR_TYPE_EDID            1U

#define D3DKMDT_RMT_GRAPHICS        1U
#define D3DKMDT_CB_SRGB             2U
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
#define D3DKMDT_VPPR_MAX_VALID      16U
#define D3DKMDT_VPPR_UNPINNED       254U
#define D3DKMDT_ROTATION_SUPPORT_ALL 0x1FU /* Identity|Rotate90|Rotate180|Rotate270|Offset0 (exact BasicDisplay.sys ABI) */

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
    ULONG   ChildDeviceType;
    union {
        struct {
            ULONG   InterfaceTechnology;
            ULONG   MonitorOrientationAwareness;
            BOOLEAN SupportsSdtvModes;
            UCHAR   Pad0[3];
        } VideoOutput;
        struct {
            ULONG   InterfaceTechnology;
            USHORT  DescriptorLength;
            USHORT  Pad0;
            ULONG   Pad1;
        } IntegratedDisplay;
    };
    ULONG   HpdAwareness;
    ULONG   AcpiUid;
    ULONG   ChildUid;
} DXGK_CHILD_DESCRIPTOR;

_Static_assert(sizeof(DXGK_CHILD_DESCRIPTOR) == 28, "DXGK_CHILD_DESCRIPTOR must be 28B");
_Static_assert(offsetof(DXGK_CHILD_DESCRIPTOR, IntegratedDisplay.DescriptorLength) == 8, "DescriptorLength +8");
_Static_assert(offsetof(DXGK_CHILD_DESCRIPTOR, HpdAwareness) == 16, "HpdAwareness +16");
_Static_assert(offsetof(DXGK_CHILD_DESCRIPTOR, ChildUid) == 24, "ChildUid +24");

typedef struct _DXGK_CHILD_STATUS {
    ULONG Type;
    ULONG ChildUid;
    union {
        struct { BOOLEAN Connected; } HotPlug;
        struct { UCHAR Angle; } Rotation;
        ULONG Raw;
    };
} DXGK_CHILD_STATUS;

typedef struct _DXGK_DEVICE_DESCRIPTOR {
    ULONG DescriptorOffset;
    ULONG DescriptorLength;
    PVOID DescriptorBuffer;
} DXGK_DEVICE_DESCRIPTOR;

typedef struct _DXGKARG_QUERYADAPTERINFO {
    ULONG Type;
    ULONG Pad0;
    PVOID pInputData;
    ULONG InputDataSize;
    ULONG Pad1;
    PVOID pOutputData;
    ULONG OutputDataSize;
    ULONG Flags;
    HANDLE hKmdProcessHandle;
} DXGKARG_QUERYADAPTERINFO;

_Static_assert(offsetof(DXGKARG_QUERYADAPTERINFO, pOutputData) == 24, "pOutputData off 24");
_Static_assert(offsetof(DXGKARG_QUERYADAPTERINFO, OutputDataSize) == 32, "OutputDataSize off 32");

typedef struct _DXGK_QUERY_INTERFACE {
    const GUID *InterfaceType;
    USHORT      Size;
    USHORT      Version;
    ULONG       Pad0;
    INTERFACE  *Interface;
    PVOID       InterfaceSpecificData;
} DXGK_QUERY_INTERFACE;

typedef struct _D3DKMT_MOVE_RECT {
    POINT SourcePoint;
    RECT  DestRect;
} D3DKMT_MOVE_RECT;

_Static_assert(sizeof(D3DKMT_MOVE_RECT) == 24, "D3DKMT_MOVE_RECT must be 24B");

typedef struct _DXGKARG_PRESENT_DISPLAYONLY {
    ULONG            VidPnSourceId;
    ULONG            Pad0;
    PVOID            pSource;
    ULONG            BytesPerPixel;
    LONG             Pitch;
    ULONG            Flags;
    ULONG            NumMoves;
    D3DKMT_MOVE_RECT *pMoves;
    ULONG            NumDirtyRects;
    ULONG            Pad1;
    RECT            *pDirtyRect;
} DXGKARG_PRESENT_DISPLAYONLY;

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
    HANDLE hConstrainingVidPn;
    ULONG  EnumPivotType;
    ULONG  PivotSourceId;
    ULONG  PivotTargetId;
    ULONG  Pad0;
} DXGKARG_ENUMVIDPNCOFUNCMODALITY;

typedef struct _DXGKARG_SETVIDPNSOURCEVISIBILITY {
    ULONG   VidPnSourceId;
    BOOLEAN Visible;
    UCHAR   Pad[3];
} DXGKARG_SETVIDPNSOURCEVISIBILITY;

typedef struct _DXGKARG_COMMITVIDPN {
    HANDLE hFunctionalVidPn;
    ULONG  AffectedVidPnSourceId;
    ULONG  MonitorConnectivityChecks;
    HANDLE hPrimaryAllocation;
    ULONG  Flags;
    ULONG  Pad0;
} DXGKARG_COMMITVIDPN;

typedef struct _DXGKARG_QUERYVIDPNHWCAPABILITY {
    HANDLE hFunctionalVidPn;
    ULONG  SourceId;
    ULONG  TargetId;
    ULONG  Capabilities;
    ULONG  Pad0;
} DXGKARG_QUERYVIDPNHWCAPABILITY;

typedef struct _DXGKARG_GETSCANLINE {
    ULONG   VidPnTargetId;
    BOOLEAN InVerticalBlank;
    UCHAR   Pad[3];
    ULONG   ScanLine;
} DXGKARG_GETSCANLINE;

_Static_assert(sizeof(DXGKARG_GETSCANLINE) == 12, "DXGKARG_GETSCANLINE must be 12B");

typedef struct _DXGKARGCB_NOTIFY_INTERRUPT_DATA {
    ULONG InterruptType;
    ULONG Pad0;
    union {
        struct { ULONG VidPnTargetId; } DisplayOnlyVsync;
        uint64_t Raw[8];
    };
} DXGKARGCB_NOTIFY_INTERRUPT_DATA;

_Static_assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, DisplayOnlyVsync.VidPnTargetId) == 8, "VidPnTargetId +8");

typedef struct _D3DKMDT_2DREGION { ULONG cx; ULONG cy; } D3DKMDT_2DREGION;
typedef struct _D3DDDI_RATIONAL  { ULONG Numerator; ULONG Denominator; } D3DDDI_RATIONAL;

typedef struct _D3DKMDT_VIDEO_SIGNAL_INFO {
    ULONG            VideoStandard;
    D3DKMDT_2DREGION TotalSize;
    D3DKMDT_2DREGION ActiveSize;
    D3DDDI_RATIONAL  VSyncFreq;
    D3DDDI_RATIONAL  HSyncFreq;
    SIZE_T           PixelRate;
    ULONG            AdditionalSignalInfo;
    ULONG            Pad0;
} D3DKMDT_VIDEO_SIGNAL_INFO;

_Static_assert(sizeof(D3DKMDT_VIDEO_SIGNAL_INFO) == 56, "D3DKMDT_VIDEO_SIGNAL_INFO must be 56B");

typedef struct _DXGK_COLORIMETRY {
    D3DKMDT_2DREGION RedPoint;
    D3DKMDT_2DREGION GreenPoint;
    D3DKMDT_2DREGION BluePoint;
    D3DKMDT_2DREGION WhitePoint;
    ULONG            MinLuminance;
    ULONG            MaxLuminance;
    ULONG            MaxFullFrameLuminance;
    ULONG            FormatBitDepths;
    ULONG            StandardColorimetryFlags;
} DXGK_COLORIMETRY;

_Static_assert(sizeof(DXGK_COLORIMETRY) == 52, "DXGK_COLORIMETRY must be 52B");

typedef struct _DXGK_QUERYINTEGRATEDDISPLAYOUT2 {
    ULONG                     Flags;
    ULONG                     Pad0;
    D3DKMDT_VIDEO_SIGNAL_INFO NativeTiming;
    ULONG                     LinkCapabilities;
    DXGK_COLORIMETRY          Colorimetry;
    UCHAR                     NativeOrientation;
    UCHAR                     DisplayTechnology;
    UCHAR                     BuiltInPanelIndex;
    UCHAR                     DescriptorType;
    ULONG                     DitheringSupport;
} DXGK_QUERYINTEGRATEDDISPLAYOUT2;

_Static_assert(sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2) == 128, "DXGK_QUERYINTEGRATEDDISPLAYOUT2 must be 128B");
_Static_assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DisplayTechnology) == 121, "DisplayTechnology +121");

typedef struct _D3DKMDT_VIDPN_SOURCE_MODE {
    ULONG            Id;
    ULONG            Type;
    D3DKMDT_2DREGION PrimSurfSize;
    D3DKMDT_2DREGION VisibleRegionSize;
    ULONG            Stride;
    ULONG            PixelFormat;
    ULONG            ColorBasis;
    ULONG            PixelValueAccessMode;
} D3DKMDT_VIDPN_SOURCE_MODE;

typedef struct _D3DKMDT_VIDPN_TARGET_MODE {
    ULONG                     Id;
    ULONG                     Pad0;
    D3DKMDT_VIDEO_SIGNAL_INFO VideoSignalInfo;
    ULONG                     WireFormatAndPreference;
    ULONG                     MinimumVSyncFreq;
} D3DKMDT_VIDPN_TARGET_MODE;

_Static_assert(offsetof(D3DKMDT_VIDPN_TARGET_MODE, WireFormatAndPreference) == 64, "WireFormat off 64");

typedef struct _D3DKMDT_MONITOR_SOURCE_MODE {
    ULONG                     Id;
    ULONG                     Pad0;
    D3DKMDT_VIDEO_SIGNAL_INFO VideoSignalInfo;
    ULONG                     ColorBasis;
    ULONG                     RedDynamicRange;
    ULONG                     GreenDynamicRange;
    ULONG                     BlueDynamicRange;
    ULONG                     FourthDynamicRange;
    ULONG                     Origin;
    ULONG                     Preference;
} D3DKMDT_MONITOR_SOURCE_MODE;

typedef struct _D3DKMDT_VIDPN_PRESENT_PATH {
    ULONG VidPnSourceId;
    ULONG VidPnTargetId;
    ULONG ImportanceOrdinal;
    ULONG ContentTransformationScaling;
    ULONG ScalingSupport;
    ULONG ContentTransformationRotation;
    ULONG RotationSupport;
    UCHAR Rest[360 - 28];
} D3DKMDT_VIDPN_PRESENT_PATH;

_Static_assert(sizeof(D3DKMDT_VIDPN_PRESENT_PATH) == 360, "PresentPath must be 360B");

typedef struct _DXGK_MONITORSOURCEMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE hSet, SIZE_T *pNum);
    NTSTATUS (*pfnAcquirePreferredModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE **pp);
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE **pp);
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE *pCur, const D3DKMDT_MONITOR_SOURCE_MODE **ppNext);
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE hSet, D3DKMDT_MONITOR_SOURCE_MODE **ppNew);
    NTSTATUS (*pfnAddMode)(HANDLE hSet, D3DKMDT_MONITOR_SOURCE_MODE *pMode);
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE hSet, const D3DKMDT_MONITOR_SOURCE_MODE *pMode);
} DXGK_MONITORSOURCEMODESET_INTERFACE;

typedef struct _DXGKARG_RECOMMENDMONITORMODES {
    ULONG  VideoPresentTargetId;
    ULONG  Pad0;
    HANDLE hMonitorSourceModeSet;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *pMonitorSourceModeSetInterface;
} DXGKARG_RECOMMENDMONITORMODES;

typedef struct _DXGK_VIDPNSOURCEMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE hSet, SIZE_T *pNum);
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE **pp);
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE *pCur, const D3DKMDT_VIDPN_SOURCE_MODE **ppNext);
    NTSTATUS (*pfnAcquirePinnedModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE **pp);
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_SOURCE_MODE *pMode);
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE hSet, D3DKMDT_VIDPN_SOURCE_MODE **ppNew);
    NTSTATUS (*pfnAddMode)(HANDLE hSet, D3DKMDT_VIDPN_SOURCE_MODE *pMode);
    NTSTATUS (*pfnPinMode)(HANDLE hSet, ULONG ModeId);
} DXGK_VIDPNSOURCEMODESET_INTERFACE;

typedef struct _DXGK_VIDPNTARGETMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE hSet, SIZE_T *pNum);
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE **pp);
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE *pCur, const D3DKMDT_VIDPN_TARGET_MODE **ppNext);
    NTSTATUS (*pfnAcquirePinnedModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE **pp);
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE hSet, const D3DKMDT_VIDPN_TARGET_MODE *pMode);
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE hSet, D3DKMDT_VIDPN_TARGET_MODE **ppNew);
    NTSTATUS (*pfnAddMode)(HANDLE hSet, D3DKMDT_VIDPN_TARGET_MODE *pMode);
    NTSTATUS (*pfnPinMode)(HANDLE hSet, ULONG ModeId);
} DXGK_VIDPNTARGETMODESET_INTERFACE;

typedef struct _DXGK_VIDPNTOPOLOGY_INTERFACE {
    NTSTATUS (*pfnGetNumPaths)(HANDLE hTop, SIZE_T *pNum);
    NTSTATUS (*pfnGetNumPathsFromSource)(HANDLE hTop, ULONG SrcId, SIZE_T *pNum);
    NTSTATUS (*pfnEnumPathTargetsFromSource)(HANDLE hTop, ULONG SrcId, SIZE_T Idx, ULONG *pTgt);
    NTSTATUS (*pfnGetPathSourceFromTarget)(HANDLE hTop, ULONG TgtId, ULONG *pSrc);
    NTSTATUS (*pfnAcquirePathInfo)(HANDLE hTop, ULONG SrcId, ULONG TgtId, const D3DKMDT_VIDPN_PRESENT_PATH **pp);
    NTSTATUS (*pfnAcquireFirstPathInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH **pp);
    NTSTATUS (*pfnAcquireNextPathInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH *pCur, const D3DKMDT_VIDPN_PRESENT_PATH **ppNext);
    NTSTATUS (*pfnUpdatePathSupportInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH *pPath);
    NTSTATUS (*pfnReleasePathInfo)(HANDLE hTop, const D3DKMDT_VIDPN_PRESENT_PATH *pPath);
    NTSTATUS (*pfnCreateNewPathInfo)(HANDLE hTop, D3DKMDT_VIDPN_PRESENT_PATH **ppNew);
    NTSTATUS (*pfnAddPath)(HANDLE hTop, D3DKMDT_VIDPN_PRESENT_PATH *pPath);
    NTSTATUS (*pfnRemovePath)(HANDLE hTop, ULONG SrcId, ULONG TgtId);
} DXGK_VIDPNTOPOLOGY_INTERFACE;

typedef struct _DXGK_VIDPN_INTERFACE {
    ULONG Version;
    ULONG Pad0;
    NTSTATUS (*pfnGetTopology)(HANDLE hVidPn, HANDLE *phTop, const DXGK_VIDPNTOPOLOGY_INTERFACE **ppTopIf);
    NTSTATUS (*pfnAcquireSourceModeSet)(HANDLE hVidPn, ULONG SrcId, HANDLE *phSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE **ppIf);
    NTSTATUS (*pfnReleaseSourceModeSet)(HANDLE hVidPn, HANDLE hSet);
    NTSTATUS (*pfnCreateNewSourceModeSet)(HANDLE hVidPn, ULONG SrcId, HANDLE *phSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE **ppIf);
    NTSTATUS (*pfnAssignSourceModeSet)(HANDLE hVidPn, ULONG SrcId, HANDLE hSet);
    NTSTATUS (*pfnAssignMultisamplingMethodSet)(HANDLE hVidPn, ULONG SrcId, SIZE_T Num, PVOID pMethods);
    NTSTATUS (*pfnAcquireTargetModeSet)(HANDLE hVidPn, ULONG TgtId, HANDLE *phSet, const DXGK_VIDPNTARGETMODESET_INTERFACE **ppIf);
    NTSTATUS (*pfnReleaseTargetModeSet)(HANDLE hVidPn, HANDLE hSet);
    NTSTATUS (*pfnCreateNewTargetModeSet)(HANDLE hVidPn, ULONG TgtId, HANDLE *phSet, const DXGK_VIDPNTARGETMODESET_INTERFACE **ppIf);
    NTSTATUS (*pfnAssignTargetModeSet)(HANDLE hVidPn, ULONG TgtId, HANDLE hSet);
} DXGK_VIDPN_INTERFACE;

typedef struct _DXGKRNL_INTERFACE {
    ULONG  Size;
    ULONG  Version;
    HANDLE DeviceHandle;
    PVOID  DxgkCbEvalAcpiMethod;
    NTSTATUS (*DxgkCbGetDeviceInformation)(HANDLE DeviceHandle, PVOID DeviceInfo);
    NTSTATUS (*DxgkCbIndicateChildStatus)(HANDLE DeviceHandle, DXGK_CHILD_STATUS *ChildStatus);
    PVOID  DxgkCbMapMemory;
    PVOID  DxgkCbQueueDpc;
    NTSTATUS (*DxgkCbQueryServices)(HANDLE DeviceHandle, ULONG ServicesType, INTERFACE *Interface);
    PVOID  DxgkCbReadDeviceSpace;
    PVOID  DxgkCbSynchronizeExecution;
    PVOID  DxgkCbUnmapMemory;
    PVOID  DxgkCbWriteDeviceSpace;
    PVOID  DxgkCbIsDevicePresent;
    PVOID  DxgkCbGetHandleData;
    PVOID  DxgkCbGetHandleParent;
    PVOID  DxgkCbEnumHandleChildren;
    void (*DxgkCbNotifyInterrupt)(HANDLE DeviceHandle, const DXGKARGCB_NOTIFY_INTERRUPT_DATA *pData);
    void (*DxgkCbNotifyDpc)(HANDLE DeviceHandle);
    NTSTATUS (*DxgkCbQueryVidPnInterface)(HANDLE hVidPn, ULONG Version, const DXGK_VIDPN_INTERFACE **ppIf);
    PVOID  Reserved98[8];
    NTSTATUS (*DxgkCbAcquirePostDisplayOwnership)(HANDLE DeviceHandle, DXGK_DISPLAY_INFORMATION *DisplayInfo);
    UCHAR  Rest[576 - 0xE0];
} DXGKRNL_INTERFACE;

_Static_assert(sizeof(DXGKRNL_INTERFACE) == 576, "DXGKRNL_INTERFACE must be 576B");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbAcquirePostDisplayOwnership) == 0xD8, "AcquirePostDisplayOwnership +0xD8");

typedef struct _KMDDOD_INITIALIZATION_DATA {
    ULONG Version;
    ULONG Pad0;
    NTSTATUS (*DxgkDdiAddDevice)(PVOID PhysicalDeviceObject, PVOID *MiniportDeviceContext);
    NTSTATUS (*DxgkDdiStartDevice)(PVOID Context, DXGK_START_INFO *DxgkStartInfo, DXGKRNL_INTERFACE *DxgkInterface, ULONG *NumberOfVideoPresentSources, ULONG *NumberOfChildren);
    NTSTATUS (*DxgkDdiStopDevice)(PVOID Context);
    NTSTATUS (*DxgkDdiRemoveDevice)(PVOID Context);
    NTSTATUS (*DxgkDdiDispatchIoRequest)(PVOID Context, ULONG VidPnSourceId, PVOID VideoRequestPacket);
    PVOID DxgkDdiInterruptRoutine;
    PVOID DxgkDdiDpcRoutine;
    NTSTATUS (*DxgkDdiQueryChildRelations)(PVOID Context, DXGK_CHILD_DESCRIPTOR *ChildRelations, ULONG ChildRelationsSize);
    NTSTATUS (*DxgkDdiQueryChildStatus)(PVOID Context, DXGK_CHILD_STATUS *ChildStatus, BOOLEAN NonDestructiveOnly);
    NTSTATUS (*DxgkDdiQueryDeviceDescriptor)(PVOID Context, ULONG ChildUid, DXGK_DEVICE_DESCRIPTOR *DeviceDescriptor);
    NTSTATUS (*DxgkDdiSetPowerState)(PVOID Context, ULONG HardwareUid, ULONG DevicePowerState, ULONG ActionType);
    PVOID DxgkDdiNotifyAcpiEvent;
    void (*DxgkDdiResetDevice)(PVOID Context);
    void (*DxgkDdiUnload)(void);
    NTSTATUS (*DxgkDdiQueryInterface)(PVOID Context, DXGK_QUERY_INTERFACE *QueryInterface);
    PVOID DxgkDdiControlEtwLogging;
    NTSTATUS (*DxgkDdiQueryAdapterInfo)(PVOID Context, const DXGKARG_QUERYADAPTERINFO *pQueryAdapterInfo);
    PVOID DxgkDdiSetPalette;
    NTSTATUS (*DxgkDdiSetPointerPosition)(PVOID Context, const PVOID pSetPointerPosition);
    NTSTATUS (*DxgkDdiSetPointerShape)(PVOID Context, const PVOID pSetPointerShape);
    NTSTATUS (*DxgkDdiEscape)(PVOID Context, const PVOID pEscape);
    PVOID DxgkDdiCollectDbgInfo;
    NTSTATUS (*DxgkDdiIsSupportedVidPn)(PVOID Context, DXGKARG_ISSUPPORTEDVIDPN *pIsSupportedVidPn);
    NTSTATUS (*DxgkDdiRecommendFunctionalVidPn)(PVOID Context, const DXGKARG_RECOMMENDFUNCTIONALVIDPN *pRecommendFunctionalVidPn);
    NTSTATUS (*DxgkDdiEnumVidPnCofuncModality)(PVOID Context, const DXGKARG_ENUMVIDPNCOFUNCMODALITY *pEnumCofuncModality);
    NTSTATUS (*DxgkDdiSetVidPnSourceVisibility)(PVOID Context, const DXGKARG_SETVIDPNSOURCEVISIBILITY *pSetVidPnSourceVisibility);
    NTSTATUS (*DxgkDdiCommitVidPn)(PVOID Context, const DXGKARG_COMMITVIDPN *pCommitVidPn);
    NTSTATUS (*DxgkDdiUpdateActiveVidPnPresentPath)(PVOID Context, const PVOID pUpdateActiveVidPnPresentPath);
    NTSTATUS (*DxgkDdiRecommendMonitorModes)(PVOID Context, const DXGKARG_RECOMMENDMONITORMODES *pRecommendMonitorModes);
    NTSTATUS (*DxgkDdiGetScanLine)(PVOID Context, DXGKARG_GETSCANLINE *pGetScanLine);
    NTSTATUS (*DxgkDdiQueryVidPnHWCapability)(PVOID Context, DXGKARG_QUERYVIDPNHWCAPABILITY *pVidPnHWCaps);
    NTSTATUS (*DxgkDdiPresentDisplayOnly)(PVOID Context, const DXGKARG_PRESENT_DISPLAYONLY *pPresentDisplayOnly);
    NTSTATUS (*DxgkDdiStopDeviceAndReleasePostDisplayOwnership)(PVOID Context, ULONG TargetId, DXGK_DISPLAY_INFORMATION *DisplayInfo);
    NTSTATUS (*DxgkDdiSystemDisplayEnable)(PVOID Context, ULONG TargetId, PVOID SourceId, ULONG *Width, ULONG *Height, ULONG *ColorFormat);
    void (*DxgkDdiSystemDisplayWrite)(PVOID Context, PVOID Source, ULONG SourceWidth, ULONG SourceHeight, ULONG SourceStride, ULONG PositionX, ULONG PositionY);
    PVOID DxgkDdiGetChildContainerId;
    NTSTATUS (*DxgkDdiControlInterrupt)(PVOID Context, ULONG InterruptType, BOOLEAN Enable);
    PVOID DxgkDdiSetPowerComponentFState;
    PVOID DxgkDdiPowerRuntimeControlRequest;
    PVOID DxgkDdiNotifySurpriseRemoval;
    PVOID DxgkDdiPowerRuntimeSetDeviceHandle;
} KMDDOD_INITIALIZATION_DATA;

_Static_assert(sizeof(KMDDOD_INITIALIZATION_DATA) == 336, "KMDDOD_INITIALIZATION_DATA must be 336B");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiPresentDisplayOnly) == 0x100, "PresentDisplayOnly +0x100");
_Static_assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiControlInterrupt) == 0x128, "ControlInterrupt +0x128");

/* Brightness Interfaces (v1, v2, v3) */
typedef struct _DXGK_BRIGHTNESS_INTERFACE {
    INTERFACE Header;
    NTSTATUS (*GetPossibleBrightness)(PVOID Context, ULONG BufferSize, UCHAR *LevelCount, UCHAR *BrightnessLevels);
    NTSTATUS (*SetBrightness)(PVOID Context, UCHAR Brightness);
    NTSTATUS (*GetBrightness)(PVOID Context, UCHAR *Brightness);
} DXGK_BRIGHTNESS_INTERFACE;

typedef struct _DXGK_BRIGHTNESS_INTERFACE_2 {
    INTERFACE Header;
    NTSTATUS (*GetPossibleBrightness)(PVOID Context, ULONG BufferSize, UCHAR *LevelCount, UCHAR *BrightnessLevels);
    NTSTATUS (*SetBrightness)(PVOID Context, UCHAR Brightness);
    NTSTATUS (*GetBrightness)(PVOID Context, UCHAR *Brightness);
    NTSTATUS (*GetBrightnessCaps)(PVOID Context, ULONG *BrightnessCaps);
    NTSTATUS (*SetBrightnessState)(PVOID Context, ULONG BrightnessState);
    NTSTATUS (*SetBacklightOptimization)(PVOID Context, ULONG OptimizationLevel);
    NTSTATUS (*GetBacklightReduction)(PVOID Context, PVOID BacklightReductionInfo);
} DXGK_BRIGHTNESS_INTERFACE_2;

typedef struct _DXGK_BRIGHTNESS_SET_IN  { ULONG BrightnessMillinits; ULONG TransitionTimeMs; } DXGK_BRIGHTNESS_SET_IN;
typedef struct _DXGK_BRIGHTNESS_GET_OUT { ULONG CurrentBrightnessMillinits; ULONG TargetBrightnessMillinits; } DXGK_BRIGHTNESS_GET_OUT;
typedef struct _DXGK_BRIGHTNESS_NIT_RANGE { ULONG MinimumLevelMillinit; ULONG MaximumLevelMillinit; ULONG StepSizeMillinit; } DXGK_BRIGHTNESS_NIT_RANGE;
typedef struct _DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT {
    ULONG NormalRangeCount;
    ULONG RangeCount;
    ULONG PreferredMaximumBrightness;
    DXGK_BRIGHTNESS_NIT_RANGE SupportedRanges[16];
} DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT;

typedef struct _DXGK_BRIGHTNESS_INTERFACE_3 {
    INTERFACE Header;
    NTSTATUS (*SetBrightness3)(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_SET_IN *pIn);
    NTSTATUS (*GetBrightness3)(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_GET_OUT *pOut);
    NTSTATUS (*GetCaps3)(PVOID Context, ULONG ChildUid, ULONG *pCaps);
    NTSTATUS (*GetNitRanges3)(PVOID Context, ULONG ChildUid, DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT *pOut);
    NTSTATUS (*SetBacklightOptimization3)(PVOID Context, ULONG ChildUid, ULONG OptimizationLevel);
} DXGK_BRIGHTNESS_INTERFACE_3;

_Static_assert(sizeof(DXGK_BRIGHTNESS_INTERFACE) == 56, "BRIGHTNESS v1 must be 56B");
_Static_assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_2) == 88, "BRIGHTNESS v2 must be 88B");
_Static_assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_3) == 72, "BRIGHTNESS v3 must be 72B");
_Static_assert(sizeof(DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT) == 204, "GET_NIT_RANGES_OUT must be 204B");

/* =========================================================================
 * XRING O1 (violin / O81A) DPU & Dual-KTZ8866A Backlight Hardware Constants
 * ========================================================================= */

#define O1_DPU_PHYS_BASE        0x00000000E7000000ULL
#define O1_DPU_MMIO_SIZE        0x20000ULL
#define O1_DPU_SCENE_OFF        0x00300U
#define O1_DPU_SCENE_CMD_BIT    (1U << 18)
#define O1_DPU_MIXER_WH_OFF     0x18004U

#define O1_DPU_LOGO_MEM_MIN     0x24200000ULL
#define O1_DPU_LOGO_MEM_MAX     0x34200000ULL
#define O1_DEFAULT_FB_PHYS      0x0000000029BFF000ULL
#define O1_DEFAULT_WIDTH        3200U
#define O1_DEFAULT_HEIGHT       2136U
#define O1_DEFAULT_PITCH        (3200U * 4U)

/* Dual KTZ8866A backlight driver ICs on I2C3 (0xEC103000) & I2C11 (0xEC10B000), addr 0x11 */
#define O1_PERI_CRG_PHYS        0x00000000EC001000ULL
#define O1_I2C3_PHYS            0x00000000EC103000ULL
#define O1_I2C11_PHYS           0x00000000EC10B000ULL
#define O1_PERI_IOM_PHYS        0x00000000EC130000ULL
#define O1_PERIL_IOC_PHYS       0x00000000EC138000ULL
#define O1_PERIR_IOC_PHYS       0x00000000EC139000ULL

#define O1_CRG_I2C3_MASK        (1U << 3)  /* 0x0008 (verified in xr-clk.ko & xr_ip_reset.ko) */
#define O1_CRG_I2C11_MASK       (1U << 11) /* 0x0800 (verified in xr-clk.ko & xr_ip_reset.ko) */

/* DW APB I2C registers */
#define IC_CON                  0x00U
#define IC_TAR                  0x04U
#define IC_DATA_CMD             0x10U
#define IC_FS_SCL_HCNT          0x1CU
#define IC_FS_SCL_LCNT          0x20U
#define IC_INTR_MASK            0x30U
#define IC_RAW_INTR_STAT        0x34U
#define IC_CLR_INTR             0x40U
#define IC_CLR_TX_ABRT          0x54U
#define IC_ENABLE               0x6CU
#define IC_STATUS               0x70U
#define IC_RXFLR                0x78U
#define IC_TX_ABRT_SOURCE       0x80U
#define IC_ENABLE_STATUS        0x9CU

/* KTZ8866A registers (7-bit I2C addr 0x11, 11-bit brightness: 0x04[2:0]=LSB, 0x05[7:0]=MSB) */
#define KTZ8866A_I2C_ADDR       0x11U
#define KTZ_REG_DEVICE_ID       0x01U
#define KTZ_REG_BL_CFG1         0x02U
#define KTZ_REG_BL_BRT_LSB      0x04U /* bits [2:0] = BRT[2:0] */
#define KTZ_REG_BL_BRT_MSB      0x05U /* bits [7:0] = BRT[10:3] (write MSB second to latch!) */
#define KTZ_REG_BL_EN           0x08U /* READ-ONLY in o1disp: NEVER alter bias/enable! */
#define KTZ_REG_BL_OPTION2      0x11U
#define KTZ_REG_FULL_SCALE      0x15U

/* 11-bit safe brightness floor/ceiling (mi,max-brightness-normal = 0x7FF; NEVER write 0x000!) */
#define O1_KTZ_BL_MIN           0x010U /* 16 / 2047 (~0.8% dim, keeps boost alive) */
#define O1_KTZ_BL_MAX           0x7FFU /* 2047 (100% normal LCD brightness) */

#define O1_NITS_MIN_MILLI       2000U   /* 2 nits (dark-room comfortable, KTZ exp code ~0x076) */
#define O1_NITS_MAX_MILLI       700000U /* 700 nits (Pad 7S Pro 12.5" LCD) */
#define O1_NITS_STEP_MILLI      1000U   /* 1 nit step */
#define O1_NITS_DEFAULT_MILLI   200000U /* 200 nits default */

typedef struct _O1_DISP_MODE {
    uint32_t width;
    uint32_t height;
    uint32_t h_total;
    uint32_t v_total;
    uint32_t refresh_hz;
    uint8_t  preferred;
    uint8_t  pad0[3];
    uint16_t timer_ms;
    uint16_t pad1;
    int64_t  period_100ns;
} O1_DISP_MODE;

/* Native 120 Hz (preferred) + 60 Hz video-mode timing options */
static const O1_DISP_MODE g_o1_modes[2] = {
    { 3200U, 2136U, 3250U, 2160U, 120U, 1U, { 0U, 0U, 0U }, 8U,  0U,  83333LL },
    { 3200U, 2136U, 3250U, 2160U,  60U, 0U, { 0U, 0U, 0U }, 16U, 0U, 166667LL },
};
#define O1_NUM_MODES 2U

/* Verified RCH0..9 register offsets from ViolinGopDxe.c & O1GopDxe.c (active RCH9 = 0x13000!) */
static const uint32_t g_o1_rch_offsets[10] = {
    0x01000U, 0x02000U, 0x0B000U, 0x0C000U, 0x0D000U,
    0x0E000U, 0x10000U, 0x11000U, 0x12000U, 0x13000U
};

/* =========================================================================
 * Pure C Helpers (Host-Testable!)
 * ========================================================================= */

static void o1d_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void o1d_memcpy(void *dst, const void *src, size_t n) {
    typedef uint64_t __attribute__((__may_alias__)) u64_a;
    typedef uint32_t __attribute__((__may_alias__)) u32_a;
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if ((((uintptr_t)d) | ((uintptr_t)s)) & 7u) {
        while (n >= 4u && ((((uintptr_t)d) | ((uintptr_t)s)) & 3u) == 0u) {
            *(u32_a *)d = *(const u32_a *)s;
            d += 4; s += 4; n -= 4;
        }
        while (n--) *d++ = *s++;
        return;
    }
    while (n >= 64u) {
        const u64_a *sq = (const u64_a *)s;
        u64_a *dq = (u64_a *)d;
        uint64_t v0 = sq[0], v1 = sq[1], v2 = sq[2], v3 = sq[3];
        uint64_t v4 = sq[4], v5 = sq[5], v6 = sq[6], v7 = sq[7];
        dq[0] = v0; dq[1] = v1; dq[2] = v2; dq[3] = v3;
        dq[4] = v4; dq[5] = v5; dq[6] = v6; dq[7] = v7;
        d += 64; s += 64; n -= 64;
    }
    while (n >= 8u) {
        *(u64_a *)d = *(const u64_a *)s;
        d += 8; s += 8; n -= 8;
    }
    while (n--) *d++ = *s++;
}

#ifndef O1DISP_HOST_TEST
static int o1d_guid_eq(const GUID *a, const GUID *b) {
    if (!a || !b) return 0;
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3) return 0;
    for (int i = 0; i < 8; ++i) {
        if (a->Data4[i] != b->Data4[i]) return 0;
    }
    return 1;
}
#endif

/* Pure-integer log2(x) in Q16 fixed-point (0 SIMD/FP). Valid for x >= 1. */
static uint32_t o1d_log2_q16(uint32_t x) {
    static const uint16_t k_log2_lut[65] = {
            0u,  1466u,  2910u,  4332u,  5732u,  7112u,  8472u,  9813u,
        11136u, 12440u, 13726u, 14996u, 16248u, 17485u, 18705u, 19911u,
        21101u, 22277u, 23438u, 24586u, 25720u, 26842u, 27950u, 29046u,
        30130u, 31202u, 32262u, 33311u, 34349u, 35376u, 36392u, 37398u,
        38394u, 39380u, 40356u, 41323u, 42280u, 43228u, 44167u, 45097u,
        46019u, 46932u, 47836u, 48732u, 49620u, 50500u, 51372u, 52236u,
        53093u, 53942u, 54784u, 55618u, 56445u, 57266u, 58079u, 58885u,
        59685u, 60478u, 61264u, 62044u, 62817u, 63584u, 64345u, 65099u,
        65535u /* clamped top guard; true 64/64 handled by bit_len */
    };
    if (x <= 1u) return 0u;
    uint32_t b = 31u - (uint32_t)__builtin_clz(x);
    uint32_t norm = (b >= 24u) ? ((x >> (b - 24u)) & 0xFFFFFFu)
                               : ((x << (24u - b)) & 0xFFFFFFu);
    uint32_t idx  = norm >> 18;
    uint32_t frac = norm & 0x3FFFFu;
    uint32_t y0   = k_log2_lut[idx];
    uint32_t y1   = (idx == 63u) ? 65536u : (uint32_t)k_log2_lut[idx + 1u];
    uint32_t interp = y0 + (uint32_t)(((uint64_t)(y1 - y0) * (uint64_t)frac) >> 18);
    return (b << 16) + interp;
}

/*
 * KTZ8866A on violin boots with BL_CFG1 (0x02) = 0x93 -> BLED_MAP (bit 3) = 0 (EXPONENTIAL)!
 * Datasheet transfer function: I_LED(code) / I_MAX = 1.003040572 ^ (code - 2047).
 * Inverse: code = 2047 - log2(NITS_MAX / millinits) * (ln(2) / ln(1.003040572)).
 * ln(2) / ln(1.003040572) = 228.312446 -> Q8 = 58448.
 * Because Windows 11 Brightness V3 already applies perceptual gamma to produce linear
 * physical millinits, inverting KTZ8866A's exponential curve eliminates the double-gamma
 * crush (formerly 50% slider was ~5.6 nits!) and makes 0..100% smooth and accurate.
 */
#define O1_KTZ_EXP_SCALE_Q8     58448ULL

static uint16_t o1d_millinits_to_ktz(uint32_t millinits) {
    if (millinits <= O1_NITS_MIN_MILLI) millinits = O1_NITS_MIN_MILLI;
    if (millinits >= O1_NITS_MAX_MILLI) return O1_KTZ_BL_MAX;
    uint32_t lmax = o1d_log2_q16(O1_NITS_MAX_MILLI);
    uint32_t lcur = o1d_log2_q16(millinits);
    uint32_t diff = (lmax > lcur) ? (lmax - lcur) : 0u;
    uint32_t delta = (uint32_t)(((uint64_t)diff * O1_KTZ_EXP_SCALE_Q8 + (1ULL << 23)) >> 24);
    int32_t bl = (int32_t)O1_KTZ_BL_MAX - (int32_t)delta;
    if (bl < (int32_t)O1_KTZ_BL_MIN) bl = (int32_t)O1_KTZ_BL_MIN;
    if (bl > (int32_t)O1_KTZ_BL_MAX) bl = (int32_t)O1_KTZ_BL_MAX;
    return (uint16_t)bl;
}

/* Map Windows brightness percentage [0..100] -> KTZ8866A 11-bit exponential code.
 * Since KTZ8866A BLED_MAP=0 is already exponential, linear code mapping IS perceptually linear! */
static uint16_t o1d_brightness_pct_to_ktz(uint8_t pct) {
    if (pct > 100u) pct = 100u;
    uint16_t bl_min = o1d_millinits_to_ktz(O1_NITS_MIN_MILLI);
    if (pct == 0u) return bl_min;
    uint32_t bl = (uint32_t)bl_min + (((uint32_t)(O1_KTZ_BL_MAX - bl_min) * (uint32_t)pct + 50u) / 100u);
    if (bl < O1_KTZ_BL_MIN) bl = O1_KTZ_BL_MIN;
    if (bl > O1_KTZ_BL_MAX) bl = O1_KTZ_BL_MAX;
    return (uint16_t)bl;
}

/* Split/join KTZ8866A 11-bit brightness across reg 0x04 (LSB[2:0]) and reg 0x05 (MSB[10:3]) */
static void o1d_ktz_encode_11bit(uint16_t bl, uint8_t *lsb_04, uint8_t *msb_05) {
    if (bl < O1_KTZ_BL_MIN) bl = O1_KTZ_BL_MIN;
    if (bl > O1_KTZ_BL_MAX) bl = O1_KTZ_BL_MAX;
    *lsb_04 = (uint8_t)(bl & 0x07u);
    *msb_05 = (uint8_t)((bl >> 3) & 0xFFu);
}

static uint16_t o1d_ktz_decode_11bit(uint8_t lsb_04, uint8_t msb_05) {
    return (uint16_t)(((uint16_t)msb_05 << 3) | (uint16_t)(lsb_04 & 0x07u));
}

/* Exact monotonic inverse of o1d_millinits_to_ktz() via 20-step binary search */
static uint32_t o1d_ktz_to_millinits(uint16_t bl) {
    uint16_t bl_min = o1d_millinits_to_ktz(O1_NITS_MIN_MILLI);
    if (bl <= bl_min) return O1_NITS_MIN_MILLI;
    if (bl >= O1_KTZ_BL_MAX) return O1_NITS_MAX_MILLI;
    uint32_t lo = O1_NITS_MIN_MILLI;
    uint32_t hi = O1_NITS_MAX_MILLI;
    for (int i = 0; i < 20; ++i) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (o1d_millinits_to_ktz(mid) < bl) lo = mid + 1u;
        else hi = mid;
    }
    return lo;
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
 * 256-byte Synthetic EDID 1.4 + CTA-861-G Extension Block for Xiaomi Pad 7S Pro (violin / o81a):
 *   12.5" 3200x2136 (264 x 176 mm, 10 bpc DCI-P3 LCD).
 *   Native 120 Hz @ 842.40 MHz is injected as Preferred via DxgkDdiRecommendMonitorModes & QAI23.
 */
static void o1d_build_edid_256(uint8_t edid[256]) {
    o1d_memzero(edid, 256u);

    uint8_t *b0 = edid;
    b0[0] = 0x00u; b0[1] = 0xFFu; b0[2] = 0xFFu; b0[3] = 0xFFu;
    b0[4] = 0xFFu; b0[5] = 0xFFu; b0[6] = 0xFFu; b0[7] = 0x00u;
    b0[8] = 0x61u; b0[9] = 0x21u; /* 'XIA' */
    b0[10] = 0x1Au; b0[11] = 0x08u; /* Product 0x081A (O81A) */
    b0[12] = 0x01u; b0[13] = 0x00u; b0[14] = 0x00u; b0[15] = 0x00u;
    b0[16] = 50u;   b0[17] = 36u;   /* Week 50, Year 2026 */
    b0[18] = 0x01u; b0[19] = 0x04u; /* EDID 1.4 */
    b0[20] = 0xB5u;                 /* Digital | 10 bpc | eDP/Internal */
    b0[21] = 26u;   b0[22] = 18u;   /* 26 cm x 18 cm (264 x 176 mm, 12.5") */
    b0[23] = 120u;                  /* Gamma 2.20 */
    b0[24] = 0x02u;                 /* RGB 4:4:4 + Preferred Timing in DTD1 */

    /* DCI-P3 Chromaticity (10-bit fixed-point * 1024) */
    uint16_t rx = 696u, ry = 328u, gx = 271u, gy = 707u;
    uint16_t bx = 154u, by = 61u,  wx = 320u, wy = 337u;
    b0[25] = (uint8_t)(((rx & 3u) << 6) | ((ry & 3u) << 4) | ((gx & 3u) << 2) | (gy & 3u));
    b0[26] = (uint8_t)(((bx & 3u) << 6) | ((by & 3u) << 4) | ((wx & 3u) << 2) | (wy & 3u));
    b0[27] = (uint8_t)(rx >> 2); b0[28] = (uint8_t)(ry >> 2);
    b0[29] = (uint8_t)(gx >> 2); b0[30] = (uint8_t)(gy >> 2);
    b0[31] = (uint8_t)(bx >> 2); b0[32] = (uint8_t)(by >> 2);
    b0[33] = (uint8_t)(wx >> 2); b0[34] = (uint8_t)(wy >> 2);

    for (int i = 38; i < 54; ++i) b0[i] = 0x01u;

    /* DTD1: 3200x2136 @ 60 Hz (Total 3250x2160, Pclk 421.20 MHz fits 16-bit EDID cap; 264x176 mm) */
    o1d_pack_edid_dtd(&b0[54], 42120u, 3200u, 50u, 16u, 16u, 2136u, 24u, 4u, 4u, 264u, 176u);

    /* Descriptor 2: Dummy / Unused (0x10) */
    b0[72] = 0u; b0[73] = 0u; b0[74] = 0u; b0[75] = 0x10u; b0[76] = 0u;

    /* Descriptor 3: Monitor Name (0xFC) "MiPad7SPro" */
    b0[90] = 0u; b0[91] = 0u; b0[92] = 0u; b0[93] = 0xFCu; b0[94] = 0u;
    static const char kMonName[13] = "MiPad7SPro\n  ";
    for (int i = 0; i < 13; ++i) b0[95 + i] = (uint8_t)kMonName[i];

    /* Descriptor 4: Alphanumeric Text (0xFE) "XRING O1 LCD" */
    b0[108] = 0u; b0[109] = 0u; b0[110] = 0u; b0[111] = 0xFEu; b0[112] = 0u;
    static const char kMonStr[13] = "XRING O1 LCD\n";
    for (int i = 0; i < 13; ++i) b0[113 + i] = (uint8_t)kMonStr[i];

    b0[126] = 1u;
    b0[127] = o1d_edid_checksum(b0);

    /* Block 1: CTA-861-G Extension Block (BT.2020/DCI-P3 + HDR Static Metadata) */
    uint8_t *b1 = edid + 128;
    b1[0] = 0x02u; b1[1] = 0x03u; b1[2] = 15u; b1[3] = 0x00u;
    b1[4] = 0xE3u; b1[5] = 0x05u; b1[6] = 0xC0u; b1[7] = 0x80u;
    b1[8] = 0xE6u; b1[9] = 0x06u; b1[10] = 0x07u; b1[11] = 0x01u;
    b1[12] = 0x76u; b1[13] = 0x6Cu; b1[14] = 0x20u;
    b1[127] = o1d_edid_checksum(b1);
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
    c->RedPoint.cx   = 696U; c->RedPoint.cy   = 328U;
    c->GreenPoint.cx = 271U; c->GreenPoint.cy = 707U;
    c->BluePoint.cx  = 154U; c->BluePoint.cy  =  61U;
    c->WhitePoint.cx = 320U; c->WhitePoint.cy = 337U;
    c->MinLuminance          = 3000U;    /* 0.30 nits (LCD black floor) */
    c->MaxLuminance          = 7000000U; /* 700 nits */
    c->MaxFullFrameLuminance = 6000000U; /* 600 nits */
    c->FormatBitDepths       = D3DKMDT_WIRE_RGB_BPC8 | D3DKMDT_WIRE_RGB_BPC10;
    c->StandardColorimetryFlags = DXGK_COLORIMETRY_FLAG_BT2020RGB | DXGK_COLORIMETRY_FLAG_ST2084;
}

static void o1d_fill_integrated_display_out2(DXGK_QUERYINTEGRATEDDISPLAYOUT2 *out, uint32_t w, uint32_t h) {
    o1d_memzero(out, sizeof(*out));
    out->Flags = 0U;
    o1d_fill_signal_info(&out->NativeTiming, &g_o1_modes[0], w, h); /* 3200x2136 @ 120 Hz */
    out->LinkCapabilities = DXGK_MONITORLINKINFO_CAP_WIDECOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_HIGHCOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICBPC |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORFMT;
    o1d_fill_colorimetry(&out->Colorimetry);
    out->NativeOrientation = (UCHAR)D3DKMDT_VPPR_IDENTITY;
    out->DisplayTechnology = DXGK_DISPLAY_TECH_LCD; /* 2 = LCD */
    out->BuiltInPanelIndex = 0U;
    out->DescriptorType    = DXGK_DISPLAY_DESCRIPTOR_TYPE_EDID;
    out->DitheringSupport  = 0U;
}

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

static uint32_t o1d_normalize_rotation(uint32_t rot) {
    if (rot >= D3DKMDT_VPPR_IDENTITY && rot <= D3DKMDT_VPPR_MAX_VALID) {
        uint32_t content = (rot - 1U) & 3U;
        uint32_t offset  = (rot - 1U) >> 2;
        return ((content + offset) & 3U) + 1U;
    }
    return D3DKMDT_VPPR_IDENTITY;
}

static inline uint32_t o1d_convert_hdr10_px(uint32_t p, int is_argb10) {
    if (is_argb10) {
        uint32_t r = (p >> 22) & 0xFFu;
        uint32_t g = (p >> 12) & 0xFFu;
        uint32_t b = (p >> 2)  & 0xFFu;
        return 0xFF000000U | (r << 16) | (g << 8) | b;
    } else {
        uint32_t r = (p >> 2)  & 0xFFu;
        uint32_t g = (p >> 12) & 0xFFu;
        uint32_t b = (p >> 22) & 0xFFu;
        return 0xFF000000U | (r << 16) | (g << 8) | b;
    }
}

/*
 * Cache-friendly 16x16 tiled rotated blit from source (src_w x src_h) into
 * physical framebuffer (fb_w x fb_h, pitch dst_pitch), 0 SIMD/FP.
 *
 * WDDM KMDOD convention (d3dkmdt.h / BDD bltfuncs.cxx):
 *   - IDENTITY  (1): (sx, sy) -> (sx,                sy)
 *   - ROTATE90  (2): (sx, sy) -> (fb_w - 1 - sy,     sx)             [90 deg CW]
 *   - ROTATE180 (3): (sx, sy) -> (fb_w - 1 - sx,     fb_h - 1 - sy)  [180 deg]
 *   - ROTATE270 (4): (sx, sy) -> (sy,                fb_h - 1 - sx)  [270 deg CW / 90 deg CCW]
 */
static void o1d_blit_rect_rotated_32bpp(
    uint8_t *dst_fb, uint32_t dst_pitch, uint32_t fb_w, uint32_t fb_h,
    const uint8_t *src_buf, int32_t src_pitch, uint32_t src_w, uint32_t src_h,
    int32_t left, int32_t top, int32_t right, int32_t bottom,
    uint32_t rotation, uint32_t src_fmt)
{
    uint32_t rot = o1d_normalize_rotation(rotation);
    int is_hdr10 = (src_fmt == D3DDDIFMT_A2B10G10R10 || src_fmt == D3DDDIFMT_A2R10G10B10);
    int is_argb10 = (src_fmt == D3DDDIFMT_A2R10G10B10);

    if (rot == D3DKMDT_VPPR_IDENTITY) {
        if (is_hdr10) {
            o1d_blit_rect_10bit_to_x8r8g8b8(dst_fb, dst_pitch, fb_w, fb_h, src_buf, src_pitch,
                                            left, top, right, bottom, src_fmt);
        } else {
            o1d_blit_rect_32bpp(dst_fb, dst_pitch, fb_w, fb_h, src_buf, src_pitch,
                                left, top, right, bottom, 0, 0);
        }
        return;
    }

    if (!dst_fb || !src_buf || dst_pitch == 0u || src_pitch == 0 || fb_w == 0u || fb_h == 0u) return;

    /* Clamp source rect to both source dimensions and rotated physical FB bounds */
    uint32_t max_sx = (rot == D3DKMDT_VPPR_ROTATE180) ? fb_w : fb_h;
    uint32_t max_sy = (rot == D3DKMDT_VPPR_ROTATE180) ? fb_h : fb_w;
    if (src_w > 0u && src_w < max_sx) max_sx = src_w;
    if (src_h > 0u && src_h < max_sy) max_sy = src_h;

    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > (int32_t)max_sx) right = (int32_t)max_sx;
    if (bottom > (int32_t)max_sy) bottom = (int32_t)max_sy;
    if (left >= right || top >= bottom) return;

    const int32_t TILE = 16;
    for (int32_t ty = top; ty < bottom; ty += TILE) {
        int32_t ty_end = (ty + TILE < bottom) ? (ty + TILE) : bottom;
        for (int32_t tx = left; tx < right; tx += TILE) {
            int32_t tx_end = (tx + TILE < right) ? (tx + TILE) : right;
            for (int32_t sy = ty; sy < ty_end; ++sy) {
                const uint32_t *srow = (const uint32_t *)(src_buf + (intptr_t)sy * (intptr_t)src_pitch);
                if (rot == D3DKMDT_VPPR_ROTATE180) {
                    uint32_t dy = (fb_h - 1u) - (uint32_t)sy;
                    uint32_t *drow = (uint32_t *)(dst_fb + (size_t)dy * (size_t)dst_pitch);
                    for (int32_t sx = tx; sx < tx_end; ++sx) {
                        uint32_t px = srow[sx];
                        if (is_hdr10) px = o1d_convert_hdr10_px(px, is_argb10);
                        drow[(fb_w - 1u) - (uint32_t)sx] = px;
                    }
                } else if (rot == D3DKMDT_VPPR_ROTATE90) {
                    uint32_t dx = (fb_w - 1u) - (uint32_t)sy;
                    uint8_t *dcol = dst_fb + (size_t)dx * 4u;
                    for (int32_t sx = tx; sx < tx_end; ++sx) {
                        uint32_t px = srow[sx];
                        if (is_hdr10) px = o1d_convert_hdr10_px(px, is_argb10);
                        *(uint32_t *)(dcol + (size_t)(uint32_t)sx * (size_t)dst_pitch) = px;
                    }
                } else { /* D3DKMDT_VPPR_ROTATE270 */
                    uint32_t dx = (uint32_t)sy;
                    uint8_t *dcol = dst_fb + (size_t)dx * 4u;
                    for (int32_t sx = tx; sx < tx_end; ++sx) {
                        uint32_t px = srow[sx];
                        if (is_hdr10) px = o1d_convert_hdr10_px(px, is_argb10);
                        uint32_t dy = (fb_h - 1u) - (uint32_t)sx;
                        *(uint32_t *)(dcol + (size_t)dy * (size_t)dst_pitch) = px;
                    }
                }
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
__declspec(dllimport) LONG     KeSetEvent(PVOID Event, LONG Increment, BOOLEAN Wait);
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
    BOOLEAN            CommandMode; /* 0 = continuous Video mode (violin LCD), 1 = CMD mode */
    UCHAR              BrightnessPct;
    ULONG              BrightnessMillinits;
    ULONG              ActivePixelFormat;
    ULONG              ActiveRotation;
    ULONG              ActiveSrcWidth;
    ULONG              ActiveSrcHeight;
    uint16_t           CurrentKtzBl;
    uint8_t            BlI2c3Ok;
    uint8_t            BlI2c11Ok;

    DXGK_DISPLAY_INFORMATION DispInfo;
    volatile uint8_t  *DpuMmio;
    volatile uint32_t *PeriCrg;
    volatile uint32_t *I2c3Regs;
    volatile uint32_t *I2c11Regs;
    volatile uint32_t *PeriIom;
    volatile uint32_t *PerilIoc;
    volatile uint32_t *PerirIoc;
    uint8_t           *FbVa;
    SIZE_T             FbSize;

    ULONG              Scene0Init;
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
    volatile ULONG     VSyncEnabled;
    LARGE_INTEGER      QpcFreq;
    uint8_t            Edid[256];

    __attribute__((aligned(16))) uint8_t BlMutex[64]; /* SynchronizationEvent for I2C3/I2C11 */
    PVOID              VSyncTimer;
    __attribute__((aligned(16))) uint8_t RefreshTimer[128];
    __attribute__((aligned(16))) uint8_t RefreshDpc[128];
    BOOLEAN            TimerActive;

    uint32_t           LogLen;
    char               LogBuf[O1D_LOG_CAP];
} O1DISP_ADAPTER;

/* ---------- Buffered Write-Through Logger (\??\C:\Windows\O1Drivers\o1disp.log) ---------- */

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
    oa.Attributes = 0x00000240U;
    IO_STATUS_BLOCK iosb;
    o1d_memzero(&iosb, sizeof(iosb));
    HANDLE hFile = NULL;
    NTSTATUS st = ZwCreateFile(&hFile, 0x40100080U,
                               &oa, &iosb, NULL, 0x80U, 0x3U,
                               5U, 0x20U, NULL, 0U);
    if (NT_SUCCESS(st) && hFile) {
        LARGE_INTEGER off;
        off.QuadPart = 0;
        (void)ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, a->LogBuf, a->LogLen, &off, NULL);
        (void)ZwClose(hFile);
    }
}

/* ---------- Hardware Helpers: DPU (Video-Mode Safe) ---------- */

static inline void o1d_dpu_kick_flush(O1DISP_ADAPTER *a) {
    __asm__ volatile("dsb oshst" ::: "memory");
    if (!a || !a->DpuMmio || !a->CommandMode) return; /* Video mode scans out continuously without scene kicks */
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
    a->CommandMode = 0U;

    if (!a->DpuMmio) return;
    uint32_t sceneRchEn = *(volatile uint32_t *)(a->DpuMmio + O1_DPU_SCENE_OFF);
    uint32_t mixerWh = *(volatile uint32_t *)(a->DpuMmio + O1_DPU_MIXER_WH_OFF);
    a->Scene0Init = sceneRchEn;
    /* violin is ALWAYS continuous DSI Video-mode LCD (scene0=0x01840200 has bit18 set even in video mode!).
     * Never poke CMD-mode scene[1]/scene[2] flush regs on violin! */
    a->CommandMode = 0U;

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
        if ((mode & 1U) == 0U && addr >= O1_DPU_LOGO_MEM_MIN && addr < O1_DPU_LOGO_MEM_MAX &&
            stride >= a->DispInfo.Width * 4U && (stride % 4U) == 0U) {
            a->DispInfo.PhysicAddress.QuadPart = (LONGLONG)addr;
            a->DispInfo.Pitch = stride;
            break;
        }
    }
}

/* ---------- Hardware Helpers: DW APB I2C3 & I2C11 -> Dual KTZ8866A Backlight ---------- */

static inline uint32_t o1d_i2c_rd(volatile uint32_t *regs, uint32_t off) {
    uint32_t v = regs[off / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static inline void o1d_i2c_wr(volatile uint32_t *regs, uint32_t off, uint32_t v) {
    __asm__ volatile("dsb st" ::: "memory");
    regs[off / 4u] = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int o1d_i2c_set_enable(volatile uint32_t *regs, uint32_t en) {
    o1d_i2c_wr(regs, IC_ENABLE, en);
    for (unsigned t = 0; t < 200u; ++t) {
        if ((o1d_i2c_rd(regs, IC_ENABLE_STATUS) & 1u) == (en & 1u)) return 0;
        KeStallExecutionProcessor(10U);
    }
    return -1;
}

static int o1d_i2c_wait_idle(volatile uint32_t *regs) {
    for (unsigned t = 0; t < 2000u; ++t) {
        if ((o1d_i2c_rd(regs, IC_STATUS) & 0x21u) == 0u) return 0;
        KeStallExecutionProcessor(5U);
    }
    return -1;
}

static void o1d_i2c_recover(volatile uint32_t *regs) {
    o1d_i2c_wr(regs, IC_ENABLE, 0x03u); /* ENABLE | ABORT */
    for (unsigned t = 0; t < 200u; ++t) {
        if ((o1d_i2c_rd(regs, IC_ENABLE) & 0x02u) == 0u) break;
        KeStallExecutionProcessor(10U);
    }
    (void)o1d_i2c_set_enable(regs, 0u);
    (void)o1d_i2c_rd(regs, IC_CLR_INTR);
    (void)o1d_i2c_set_enable(regs, 1u);
    for (unsigned d = 0; d < 64u && o1d_i2c_rd(regs, IC_RXFLR) > 0u; ++d) {
        (void)o1d_i2c_rd(regs, IC_DATA_CMD);
    }
}

static int o1d_i2c_init_ctrl(volatile uint32_t *regs, uint8_t slave_addr) {
    if (!regs) return -1;
    if (o1d_i2c_set_enable(regs, 0u) != 0) return -2;
    o1d_i2c_wr(regs, IC_INTR_MASK, 0u);
    o1d_i2c_wr(regs, IC_CON, 0x65u); /* MASTER | FAST_400K | RESTART_EN | SLAVE_DISABLE */
    o1d_i2c_wr(regs, IC_FS_SCL_HCNT, 180u);
    o1d_i2c_wr(regs, IC_FS_SCL_LCNT, 300u);
    o1d_i2c_wr(regs, IC_TAR, (uint32_t)slave_addr);
    (void)o1d_i2c_rd(regs, IC_CLR_INTR);
    if (o1d_i2c_set_enable(regs, 1u) != 0) return -3;
    for (unsigned d = 0; d < 64u && o1d_i2c_rd(regs, IC_RXFLR) > 0u; ++d) {
        (void)o1d_i2c_rd(regs, IC_DATA_CMD);
    }
    return 0;
}

static int o1d_i2c_read_reg8(volatile uint32_t *regs, uint8_t reg, uint8_t *val_out, uint32_t *abrt_out) {
    if (!regs || !val_out) return -1;
    (void)o1d_i2c_wait_idle(regs);
    (void)o1d_i2c_rd(regs, IC_CLR_INTR);
    for (unsigned d = 0; d < 64u && o1d_i2c_rd(regs, IC_RXFLR) > 0u; ++d) {
        (void)o1d_i2c_rd(regs, IC_DATA_CMD);
    }

    o1d_i2c_wr(regs, IC_DATA_CMD, (uint32_t)reg);
    o1d_i2c_wr(regs, IC_DATA_CMD, 0x300u); /* READ (0x100) | STOP (0x200); DW auto-ReSTARTs */

    for (unsigned t = 0; t < 2000u; ++t) {
        if (o1d_i2c_rd(regs, IC_RAW_INTR_STAT) & (1u << 6)) {
            uint32_t ab = o1d_i2c_rd(regs, IC_TX_ABRT_SOURCE);
            if (abrt_out) *abrt_out = ab;
            (void)o1d_i2c_rd(regs, IC_CLR_TX_ABRT);
            o1d_i2c_recover(regs);
            return -2;
        }
        if (o1d_i2c_rd(regs, IC_STATUS) & (1u << 3)) { /* RFNE */
            *val_out = (uint8_t)(o1d_i2c_rd(regs, IC_DATA_CMD) & 0xFFu);
            (void)o1d_i2c_wait_idle(regs);
            (void)o1d_i2c_rd(regs, IC_CLR_INTR);
            return 0;
        }
        KeStallExecutionProcessor(5U);
    }
    o1d_i2c_recover(regs);
    return -3;
}

static int o1d_i2c_write_reg8(volatile uint32_t *regs, uint8_t reg, uint8_t val, uint32_t *abrt_out) {
    if (!regs) return -1;
    (void)o1d_i2c_wait_idle(regs);
    (void)o1d_i2c_rd(regs, IC_CLR_INTR);

    o1d_i2c_wr(regs, IC_DATA_CMD, (uint32_t)reg);
    o1d_i2c_wr(regs, IC_DATA_CMD, (uint32_t)val | 0x200u); /* STOP */

    for (unsigned t = 0; t < 2000u; ++t) {
        if (o1d_i2c_rd(regs, IC_RAW_INTR_STAT) & (1u << 6)) {
            uint32_t ab = o1d_i2c_rd(regs, IC_TX_ABRT_SOURCE);
            if (abrt_out) *abrt_out = ab;
            (void)o1d_i2c_rd(regs, IC_CLR_TX_ABRT);
            o1d_i2c_recover(regs);
            return -2;
        }
        uint32_t st = o1d_i2c_rd(regs, IC_STATUS);
        if ((st & (1u << 2)) && !(st & 0x21u)) { /* TFE && idle */
            (void)o1d_i2c_rd(regs, IC_CLR_INTR);
            return 0;
        }
        KeStallExecutionProcessor(5U);
    }
    o1d_i2c_recover(regs);
    return -3;
}

static int o1d_ktz_probe_one(O1DISP_ADAPTER *a, volatile uint32_t *regs, const char *name, uint16_t *boot_bl_out) {
    uint8_t id = 0, cfg1 = 0, lsb = 0, msb = 0, bl_en = 0, opt2 = 0, fsc = 0;
    uint32_t abrt = 0;
    int rc_id  = o1d_i2c_read_reg8(regs, KTZ_REG_DEVICE_ID, &id, &abrt);
    int rc_lsb = (rc_id == 0) ? o1d_i2c_read_reg8(regs, KTZ_REG_BL_BRT_LSB, &lsb, &abrt) : rc_id;
    int rc_msb = (rc_lsb == 0) ? o1d_i2c_read_reg8(regs, KTZ_REG_BL_BRT_MSB, &msb, &abrt) : rc_lsb;
    if (rc_msb == 0) {
        (void)o1d_i2c_read_reg8(regs, KTZ_REG_BL_CFG1, &cfg1, NULL);
        (void)o1d_i2c_read_reg8(regs, KTZ_REG_BL_EN, &bl_en, NULL);
        (void)o1d_i2c_read_reg8(regs, KTZ_REG_BL_OPTION2, &opt2, NULL);
        (void)o1d_i2c_read_reg8(regs, KTZ_REG_FULL_SCALE, &fsc, NULL);
    }
    uint16_t bl11 = o1d_ktz_decode_11bit(lsb, msb);
    if (boot_bl_out && rc_msb == 0) *boot_bl_out = bl11;

    o1d_log_str(a, "KTZ8866A "); o1d_log_str(a, name);
    o1d_log_str(a, " rc="); o1d_log_dec(a, rc_msb);
    if (rc_msb == 0) {
        o1d_log_str(a, " id=0x"); o1d_log_hex(a, id, 2);
        o1d_log_str(a, " cfg1=0x"); o1d_log_hex(a, cfg1, 2);
        o1d_log_str(a, " lsb=0x"); o1d_log_hex(a, lsb, 2);
        o1d_log_str(a, " msb=0x"); o1d_log_hex(a, msb, 2);
        o1d_log_str(a, " bl11=0x"); o1d_log_hex(a, bl11, 3);
        o1d_log_str(a, " en=0x"); o1d_log_hex(a, bl_en, 2);
        o1d_log_str(a, " opt2=0x"); o1d_log_hex(a, opt2, 2);
        o1d_log_str(a, " fsc=0x"); o1d_log_hex(a, fsc, 2);
    } else {
        o1d_log_str(a, " abrt=0x"); o1d_log_hex(a, abrt, 8);
    }
    o1d_log_str(a, "\r\n");
    return (rc_msb == 0) ? 1 : 0;
}

static void o1d_bl_hw_init(O1DISP_ADAPTER *a) {
    if (!a || !a->PeriCrg || !a->PeriIom) return;

    /* Ungate clocks & deassert resets for I2C3 (bit3=0x0008) and I2C11 (bit11=0x0800) via W1S */
    uint32_t mask = O1_CRG_I2C3_MASK | O1_CRG_I2C11_MASK;
    a->PeriCrg[0x010u / 4u] = mask; /* CLKGT1_W1S: pclk_i2c3 | pclk_i2c11 */
    a->PeriCrg[0x020u / 4u] = mask; /* CLKGT2_W1S: clk_i2c3  | clk_i2c11  */
    a->PeriCrg[0x110u / 4u] = mask; /* RST1_W1S:   prst_i2c3 | prst_i2c11 */
    a->PeriCrg[0x120u / 4u] = mask; /* RST2_W1S:   rst_i2c3  | rst_i2c11  */
    __asm__ volatile("dsb sy" ::: "memory");
    KeStallExecutionProcessor(100U);

    /* Mux pins (all NS-safe < 0x800, verified in pinctrl-xr.ko):
     *   I2C3 : GPIO134/135 -> PERI_IOM +0x1C/+0x20 func 1; PERIL_IOC +0x1C/+0x20 bias-disable DS=1
     *   I2C11: GPIO099/100 -> PERI_IOM +0x9C/+0xA0 func 1; PERIR_IOC +0x30/+0x34 bias-disable DS=1 */
    a->PeriIom[0x1Cu / 4u] = (a->PeriIom[0x1Cu / 4u] & ~7u) | 1u;
    a->PeriIom[0x20u / 4u] = (a->PeriIom[0x20u / 4u] & ~7u) | 1u;
    a->PeriIom[0x9Cu / 4u] = (a->PeriIom[0x9Cu / 4u] & ~7u) | 1u;
    a->PeriIom[0xA0u / 4u] = (a->PeriIom[0xA0u / 4u] & ~7u) | 1u;
    if (a->PerilIoc) {
        a->PerilIoc[0x1Cu / 4u] = (a->PerilIoc[0x1Cu / 4u] & ~0xFCu) | (1u << 4);
        a->PerilIoc[0x20u / 4u] = (a->PerilIoc[0x20u / 4u] & ~0xFCu) | (1u << 4);
    }
    if (a->PerirIoc) {
        a->PerirIoc[0x30u / 4u] = (a->PerirIoc[0x30u / 4u] & ~0xFCu) | (1u << 4);
        a->PerirIoc[0x34u / 4u] = (a->PerirIoc[0x34u / 4u] & ~0xFCu) | (1u << 4);
    }
    __asm__ volatile("dsb sy" ::: "memory");

    uint16_t boot_bl3 = 0u, boot_bl11 = 0u;
    if (a->I2c3Regs && o1d_i2c_init_ctrl(a->I2c3Regs, KTZ8866A_I2C_ADDR) == 0) {
        a->BlI2c3Ok = (uint8_t)o1d_ktz_probe_one(a, a->I2c3Regs, "I2C3@0x11", &boot_bl3);
    }
    if (a->I2c11Regs && o1d_i2c_init_ctrl(a->I2c11Regs, KTZ8866A_I2C_ADDR) == 0) {
        a->BlI2c11Ok = (uint8_t)o1d_ktz_probe_one(a, a->I2c11Regs, "I2C11@0x11", &boot_bl11);
    }

    /* Synchronize initial reported brightness to actual boot KTZ8866A level (no startup jolt!) */
    uint16_t boot_bl = a->BlI2c3Ok ? boot_bl3 : (a->BlI2c11Ok ? boot_bl11 : 0u);
    if (boot_bl >= O1_KTZ_BL_MIN && boot_bl <= O1_KTZ_BL_MAX) {
        a->CurrentKtzBl = boot_bl;
        a->BrightnessMillinits = o1d_ktz_to_millinits(boot_bl);
        a->BrightnessPct = (UCHAR)(((uint64_t)(a->BrightnessMillinits - O1_NITS_MIN_MILLI) * 100ULL) /
                                   (uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI));
    }
}

static int o1d_ktz_write_11bit_one(volatile uint32_t *regs, uint16_t bl) {
    uint8_t lsb = 0, msb = 0;
    o1d_ktz_encode_11bit(bl, &lsb, &msb);
    /* KTZ8866A datasheet rule: write LSB (0x04) FIRST, then MSB (0x05) to latch! */
    int rc = o1d_i2c_write_reg8(regs, KTZ_REG_BL_BRT_LSB, lsb, NULL);
    if (rc != 0) return rc;
    return o1d_i2c_write_reg8(regs, KTZ_REG_BL_BRT_MSB, msb, NULL);
}

static void o1d_apply_ktz_hw(O1DISP_ADAPTER *a, uint16_t bl, const char *tag, uint32_t val) {
    if (!a) return;
    if (bl < O1_KTZ_BL_MIN) bl = O1_KTZ_BL_MIN;
    if (bl > O1_KTZ_BL_MAX) bl = O1_KTZ_BL_MAX;

    LARGE_INTEGER to;
    to.QuadPart = -10000000LL; /* 1 s */
    NTSTATUS wst = KeWaitForSingleObject(a->BlMutex, 0, 0, 0, &to);
    if (!NT_SUCCESS(wst) || wst == 0x102) return;

    int r3  = (a->BlI2c3Ok  && a->I2c3Regs)  ? o1d_ktz_write_11bit_one(a->I2c3Regs,  bl) : -99;
    int r11 = (a->BlI2c11Ok && a->I2c11Regs) ? o1d_ktz_write_11bit_one(a->I2c11Regs, bl) : -99;
    a->CurrentKtzBl = bl;

    (void)KeSetEvent(a->BlMutex, 0, 0);

    a->BrightSetCount++;
    if (a->BrightSetCount <= 32u) {
        o1d_log_str(a, tag); o1d_log_dec(a, val);
        o1d_log_str(a, " ktz11=0x"); o1d_log_hex(a, bl, 3);
        o1d_log_str(a, " rc=(i2c3:"); o1d_log_dec(a, r3);
        o1d_log_str(a, ",i2c11:"); o1d_log_dec(a, r11);
        o1d_log_str(a, ")\r\n");
        o1d_log_flush(a);
    }
}

static void o1d_apply_brightness_hw(O1DISP_ADAPTER *a, uint8_t pct) {
    if (!a) return;
    a->BrightnessPct = (pct > 100u) ? 100u : pct;
    a->BrightnessMillinits = O1_NITS_MIN_MILLI +
        (ULONG)(((uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI) * (uint64_t)a->BrightnessPct) / 100ULL);
    uint16_t bl = o1d_brightness_pct_to_ktz(a->BrightnessPct);
    o1d_apply_ktz_hw(a, bl, "BRIGHT pct=", a->BrightnessPct);
}

static void o1d_apply_brightness_millinits_hw(O1DISP_ADAPTER *a, uint32_t millinits) {
    if (!a) return;
    if (millinits < O1_NITS_MIN_MILLI) millinits = O1_NITS_MIN_MILLI;
    if (millinits > O1_NITS_MAX_MILLI) millinits = O1_NITS_MAX_MILLI;
    a->BrightnessMillinits = millinits;
    a->BrightnessPct = (UCHAR)(((uint64_t)(millinits - O1_NITS_MIN_MILLI) * 100ULL) /
                               (uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI));
    uint16_t bl = o1d_millinits_to_ktz(millinits);
    o1d_apply_ktz_hw(a, bl, "BRIGHT3 mNits=", millinits);
}

/* ---------- 120 Hz VSync Notification Timer ---------- */

static void o1d_vsync_tick(O1DISP_ADAPTER *a) {
    if (!a || !a->Started) return;
    a->TimerTicks++;
    if (a->Visible && a->CommandMode) {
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

/* ---------- Brightness Interface Callbacks (v1, v2, v3) ---------- */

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
    *pCaps = 0x05U; /* SmoothBrightness | NitsBrightness */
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
    a->BrightnessPct = 50U;
    a->BrightnessMillinits = O1_NITS_DEFAULT_MILLI;
    a->ActivePixelFormat = D3DDDIFMT_A8R8G8B8;
    a->ActiveRotation    = D3DKMDT_VPPR_IDENTITY;
    KeInitializeEvent(a->BlMutex, 1 /* SynchronizationEvent */, 1 /* Signaled */);
    o1d_build_edid_256(a->Edid);
    o1d_log_str(a, "=== o1disp v1.0.0.13 violin (Pad 7S Pro LCD Video 120Hz/60Hz + Rotation 0/90/180/270 + Dual KTZ8866A) ===\r\n");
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

    /* Map DPU + I2C3/I2C11/CRG/IOM/IOC (all NS-safe; NEVER map WDT0 0xEC00C000 or DSI CRI!) */
    a->DpuMmio   = (volatile uint8_t *)MmMapIoSpace(O1_DPU_PHYS_BASE, O1_DPU_MMIO_SIZE, 0);
    a->PeriCrg   = (volatile uint32_t *)MmMapIoSpace(O1_PERI_CRG_PHYS, 0x1000ULL, 0);
    a->I2c3Regs  = (volatile uint32_t *)MmMapIoSpace(O1_I2C3_PHYS,     0x1000ULL, 0);
    a->I2c11Regs = (volatile uint32_t *)MmMapIoSpace(O1_I2C11_PHYS,    0x1000ULL, 0);
    a->PeriIom   = (volatile uint32_t *)MmMapIoSpace(O1_PERI_IOM_PHYS, 0x1000ULL, 0);
    a->PerilIoc  = (volatile uint32_t *)MmMapIoSpace(O1_PERIL_IOC_PHYS, 0x1000ULL, 0);
    a->PerirIoc  = (volatile uint32_t *)MmMapIoSpace(O1_PERIR_IOC_PHYS, 0x1000ULL, 0);

    o1d_discover_dpu_fb(a);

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

    /* Map framebuffer Write-Combined (fallback NonCached) */
    a->FbSize = (SIZE_T)a->DispInfo.Pitch * (SIZE_T)a->DispInfo.Height;
    if (a->FbSize == 0) a->FbSize = (SIZE_T)O1_DEFAULT_PITCH * (SIZE_T)O1_DEFAULT_HEIGHT;
    a->FbVa = (uint8_t *)MmMapIoSpace((ULONGLONG)a->DispInfo.PhysicAddress.QuadPart, a->FbSize, 2);
    if (!a->FbVa) {
        a->FbVa = (uint8_t *)MmMapIoSpace((ULONGLONG)a->DispInfo.PhysicAddress.QuadPart, a->FbSize, 0);
    }

    /* Probe Dual KTZ8866A backlight drivers (read-only probe at startup!) */
    o1d_bl_hw_init(a);

    *NumberOfVideoPresentSources = 1U;
    *NumberOfChildren = 1U;
    a->Started = 1U;
    a->Visible = 1U;
    a->VSyncEnabled = 0U;
    (void)KeQueryPerformanceCounter(&a->QpcFreq);

    /* Start 120 Hz High-Resolution VSync timer */
    a->VSyncTimer = ExAllocateTimer((PVOID)o1d_vsync_timer_cb, a, EX_TIMER_HIGH_RESOLUTION);
    if (a->VSyncTimer) {
        (void)ExSetTimer(a->VSyncTimer, -g_o1_modes[0].period_100ns, g_o1_modes[0].period_100ns, NULL);
    } else {
        KeInitializeDpc(a->RefreshDpc, (PVOID)o1d_refresh_dpc, a);
        KeInitializeTimer(a->RefreshTimer);
        (void)KeSetTimerEx(a->RefreshTimer, -g_o1_modes[0].period_100ns, (LONG)g_o1_modes[0].timer_ms, a->RefreshDpc);
        a->TimerActive = 1U;
    }

    o1d_log_str(a, "StartDevice OK scene0=0x"); o1d_log_hex(a, a->Scene0Init, 8);
    o1d_log_str(a, " cmd_mode="); o1d_log_dec(a, a->CommandMode);
    o1d_log_str(a, " acq_post=0x"); o1d_log_hex(a, a->AcqPostStatus, 8);
    o1d_log_str(a, " bl_ok=("); o1d_log_dec(a, a->BlI2c3Ok);
    o1d_log_str(a, ","); o1d_log_dec(a, a->BlI2c11Ok);
    o1d_log_str(a, ") pct="); o1d_log_dec(a, a->BrightnessPct);
    o1d_log_str(a, "\r\nFB phys=0x"); o1d_log_hex(a, (uint64_t)a->DispInfo.PhysicAddress.QuadPart, 10);
    o1d_log_str(a, " w="); o1d_log_dec(a, a->DispInfo.Width);
    o1d_log_str(a, " h="); o1d_log_dec(a, a->DispInfo.Height);
    o1d_log_str(a, " pitch="); o1d_log_dec(a, a->DispInfo.Pitch);
    o1d_log_str(a, " va="); o1d_log_hex(a, (uint64_t)(uintptr_t)a->FbVa, 16);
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
    if (a->FbVa)      { MmUnmapIoSpace(a->FbVa, a->FbSize);               a->FbVa = NULL; }
    if (a->PerirIoc)  { MmUnmapIoSpace((PVOID)a->PerirIoc,  0x1000ULL);   a->PerirIoc = NULL; }
    if (a->PerilIoc)  { MmUnmapIoSpace((PVOID)a->PerilIoc,  0x1000ULL);   a->PerilIoc = NULL; }
    if (a->PeriIom)   { MmUnmapIoSpace((PVOID)a->PeriIom,   0x1000ULL);   a->PeriIom = NULL; }
    if (a->I2c11Regs) { MmUnmapIoSpace((PVOID)a->I2c11Regs, 0x1000ULL);   a->I2c11Regs = NULL; }
    if (a->I2c3Regs)  { MmUnmapIoSpace((PVOID)a->I2c3Regs,  0x1000ULL);   a->I2c3Regs = NULL; }
    if (a->PeriCrg)   { MmUnmapIoSpace((PVOID)a->PeriCrg,   0x1000ULL);   a->PeriCrg = NULL; }
    if (a->DpuMmio)   { MmUnmapIoSpace((PVOID)a->DpuMmio,   O1_DPU_MMIO_SIZE); a->DpuMmio = NULL; }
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
    ChildRelations[0].ChildDeviceType = TypeIntegratedDisplay;
    ChildRelations[0].IntegratedDisplay.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    ChildRelations[0].IntegratedDisplay.DescriptorLength = 256U;
    ChildRelations[0].HpdAwareness = HpdAwarenessAlwaysConnected;
    ChildRelations[0].AcpiUid = a->DispInfo.AcpiId;
    ChildRelations[0].ChildUid = 0U;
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
        o1d_log_str(a, "QueryInterface BRIGHTNESS_V3 OK\r\n");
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
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_QueryAdapterInfo(PVOID Context, const DXGKARG_QUERYADAPTERINFO *pQai) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!pQai || !pQai->pOutputData) return STATUS_INVALID_PARAMETER;

    if (pQai->Type == DXGKQAITYPE_DRIVERCAPS) {
        if (pQai->OutputDataSize < 592U) return STATUS_BUFFER_TOO_SMALL;
        uint8_t *caps = (uint8_t *)pQai->pOutputData;
        o1d_memzero(caps, pQai->OutputDataSize);
        *(uint64_t *)(caps + 0)   = 0xFFFFFFFFFFFFFFFFULL;
        *(uint32_t *)(caps + 24)  = 64U;
        *(uint32_t *)(caps + 28)  = 64U;
        *(uint32_t *)(caps + 32)  = 7U;
        *(uint32_t *)(caps + 64)  = 1U;
        *(uint32_t *)(caps + 336) = DXGKDDI_WDDMv2_3;
        *(uint16_t *)(caps + 536) = 0x0101U; /* SupportNonVGA | SupportSmoothRotation */
        return STATUS_SUCCESS;
    }
    if (pQai->Type == DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION) {
        if (pQai->OutputDataSize < 4U) return STATUS_BUFFER_TOO_SMALL;
        *(uint32_t *)pQai->pOutputData = 0x0AU;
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
        return STATUS_SUCCESS;
    }
    if (pQai->Type == DXGKQAITYPE_QUERYCOLORIMETRYOVERRIDES) {
        if (pQai->OutputDataSize < sizeof(DXGK_COLORIMETRY)) return STATUS_BUFFER_TOO_SMALL;
        o1d_fill_colorimetry((DXGK_COLORIMETRY *)pQai->pOutputData);
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1d_SetPointerPosition(PVOID Context, const PVOID pPos) { (void)Context; (void)pPos; return STATUS_NOT_SUPPORTED; }
static NTSTATUS o1d_SetPointerShape(PVOID Context, const PVOID pShape)  { (void)Context; (void)pShape; return STATUS_NOT_SUPPORTED; }
static NTSTATUS o1d_Escape(PVOID Context, const PVOID pEscape)          { (void)Context; (void)pEscape; return STATUS_NOT_SUPPORTED; }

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
    if (st == (NTSTATUS)0xC01E0339L) { numPaths = 0; st = STATUS_SUCCESS; }
    if (!NT_SUCCESS(st)) return st;
    if (numPaths <= 1U) pArg->IsVidPnSupported = 1U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_RecommendFunctionalVidPn(PVOID Context, const DXGKARG_RECOMMENDFUNCTIONALVIDPN *pArg) {
    (void)Context; (void)pArg;
    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

static NTSTATUS o1d_add_one_source_mode(
    HANDLE hSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE *pIf,
    ULONG w, ULONG h, ULONG stride)
{
    D3DKMDT_VIDPN_SOURCE_MODE *pMode = NULL;
    NTSTATUS st = pIf->pfnCreateNewModeInfo(hSet, &pMode);
    if (!NT_SUCCESS(st) || !pMode) return st;
    pMode->Type = D3DKMDT_RMT_GRAPHICS;
    pMode->PrimSurfSize.cx = w;
    pMode->PrimSurfSize.cy = h;
    pMode->VisibleRegionSize.cx = w;
    pMode->VisibleRegionSize.cy = h;
    pMode->Stride = stride;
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

static NTSTATUS o1d_fill_source_modes(O1DISP_ADAPTER *a, HANDLE hSet, const DXGK_VIDPNSOURCEMODESET_INTERFACE *pIf) {
    /* Landscape mode (3200x2136) for Identity / Rotate180 */
    NTSTATUS st = o1d_add_one_source_mode(hSet, pIf, a->DispInfo.Width, a->DispInfo.Height, a->DispInfo.Pitch);
    if (!NT_SUCCESS(st)) return st;
    /* Portrait mode (2136x3200) for Rotate90 / Rotate270 */
    if (a->DispInfo.Width != a->DispInfo.Height) {
        st = o1d_add_one_source_mode(hSet, pIf, a->DispInfo.Height, a->DispInfo.Width, a->DispInfo.Height * 4U);
        if (!NT_SUCCESS(st)) return st;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_fill_target_modes(O1DISP_ADAPTER *a, HANDLE hSet, const DXGK_VIDPNTARGETMODESET_INTERFACE *pIf) {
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

        if (!(pArg->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE && pArg->PivotSourceId == srcId)) {
            HANDLE hSrcSet = NULL;
            const DXGK_VIDPNSOURCEMODESET_INTERFACE *pSrcIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnAcquireSourceModeSet(pArg->hConstrainingVidPn, srcId, &hSrcSet, &pSrcIf))) {
                const D3DKMDT_VIDPN_SOURCE_MODE *pPinned = NULL;
                NTSTATUS pst = pSrcIf->pfnAcquirePinnedModeInfo(hSrcSet, &pPinned);
                if (NT_SUCCESS(pst) && pPinned) {
                    (void)pSrcIf->pfnReleaseModeInfo(hSrcSet, pPinned);
                    (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hSrcSet);
                } else {
                    (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hSrcSet);
                    HANDLE hNewSrc = NULL;
                    const DXGK_VIDPNSOURCEMODESET_INTERFACE *pNewSrcIf = NULL;
                    if (NT_SUCCESS(pVidPnIf->pfnCreateNewSourceModeSet(pArg->hConstrainingVidPn, srcId, &hNewSrc, &pNewSrcIf))) {
                        if (NT_SUCCESS(o1d_fill_source_modes(a, hNewSrc, pNewSrcIf))) {
                            (void)pVidPnIf->pfnAssignSourceModeSet(pArg->hConstrainingVidPn, srcId, hNewSrc);
                        } else {
                            (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hConstrainingVidPn, hNewSrc);
                        }
                    }
                }
            }
        }

        if (!(pArg->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET && pArg->PivotTargetId == tgtId)) {
            HANDLE hTgtSet = NULL;
            const DXGK_VIDPNTARGETMODESET_INTERFACE *pTgtIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnAcquireTargetModeSet(pArg->hConstrainingVidPn, tgtId, &hTgtSet, &pTgtIf))) {
                const D3DKMDT_VIDPN_TARGET_MODE *pPinned = NULL;
                NTSTATUS pst = pTgtIf->pfnAcquirePinnedModeInfo(hTgtSet, &pPinned);
                if (NT_SUCCESS(pst) && pPinned) {
                    (void)pTgtIf->pfnReleaseModeInfo(hTgtSet, pPinned);
                    (void)pVidPnIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hTgtSet);
                } else {
                    (void)pVidPnIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hTgtSet);
                    HANDLE hNewTgt = NULL;
                    const DXGK_VIDPNTARGETMODESET_INTERFACE *pNewTgtIf = NULL;
                    if (NT_SUCCESS(pVidPnIf->pfnCreateNewTargetModeSet(pArg->hConstrainingVidPn, tgtId, &hNewTgt, &pNewTgtIf))) {
                        if (NT_SUCCESS(o1d_fill_target_modes(a, hNewTgt, pNewTgtIf))) {
                            (void)pVidPnIf->pfnAssignTargetModeSet(pArg->hConstrainingVidPn, tgtId, hNewTgt);
                        } else {
                            (void)pVidPnIf->pfnReleaseTargetModeSet(pArg->hConstrainingVidPn, hNewTgt);
                        }
                    }
                }
            }
        }

        D3DKMDT_VIDPN_PRESENT_PATH modPath;
        o1d_memcpy(&modPath, pPath, sizeof(modPath));
        int needUpd = 0;
        NTSTATUS updSt = 1;
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_SCALING &&
              pArg->PivotSourceId == srcId && pArg->PivotTargetId == tgtId)) {
            if (modPath.ContentTransformationScaling == D3DKMDT_VPPS_UNPINNED) {
                modPath.ScalingSupport = 0x1U;
                needUpd = 1;
            }
        }
        if (!(pArg->EnumPivotType == D3DKMDT_EPT_ROTATION &&
              pArg->PivotSourceId == srcId && pArg->PivotTargetId == tgtId)) {
            if (modPath.ContentTransformationRotation == D3DKMDT_VPPR_UNPINNED) {
                modPath.RotationSupport = (modPath.RotationSupport & ~0xFFU) | D3DKMDT_ROTATION_SUPPORT_ALL;
                needUpd = 1;
            }
        }
        if (needUpd) {
            updSt = pTopIf->pfnUpdatePathSupportInfo(hTop, &modPath);
        }
        if (a->CofuncCount < 16U) {
            a->CofuncCount++;
            o1d_log_str(a, "Cofunc piv="); o1d_log_dec(a, pArg->EnumPivotType);
            o1d_log_str(a, " sc="); o1d_log_dec(a, pPath->ContentTransformationScaling);
            o1d_log_str(a, " rt="); o1d_log_dec(a, pPath->ContentTransformationRotation);
            o1d_log_str(a, " rs=0x"); o1d_log_hex(a, modPath.RotationSupport, 2);
            o1d_log_str(a, " u=0x"); o1d_log_hex(a, (uint32_t)updSt, 8);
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
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_CommitVidPn(PVOID Context, const DXGKARG_COMMITVIDPN *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    if (pArg->Flags & 0x2U) return STATUS_SUCCESS;

    uint32_t committed_fmt = a->ActivePixelFormat;
    uint32_t committed_rot = a->ActiveRotation ? a->ActiveRotation : D3DKMDT_VPPR_IDENTITY;
    uint32_t committed_w   = a->DispInfo.Width;
    uint32_t committed_h   = a->DispInfo.Height;
    if (pArg->hFunctionalVidPn && a->DxgkIf.DxgkCbQueryVidPnInterface) {
        const DXGK_VIDPN_INTERFACE *pVidPnIf = NULL;
        if (NT_SUCCESS(a->DxgkIf.DxgkCbQueryVidPnInterface(pArg->hFunctionalVidPn, 1U, &pVidPnIf)) && pVidPnIf) {
            HANDLE hSrcSet = NULL;
            const DXGK_VIDPNSOURCEMODESET_INTERFACE *pSrcIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnAcquireSourceModeSet(pArg->hFunctionalVidPn, 0U, &hSrcSet, &pSrcIf)) && pSrcIf) {
                const D3DKMDT_VIDPN_SOURCE_MODE *pSrcMode = NULL;
                if (NT_SUCCESS(pSrcIf->pfnAcquirePinnedModeInfo(hSrcSet, &pSrcMode)) && pSrcMode) {
                    committed_fmt = pSrcMode->PixelFormat;
                    committed_w   = pSrcMode->PrimSurfSize.cx;
                    committed_h   = pSrcMode->PrimSurfSize.cy;
                    (void)pSrcIf->pfnReleaseModeInfo(hSrcSet, pSrcMode);
                }
                (void)pVidPnIf->pfnReleaseSourceModeSet(pArg->hFunctionalVidPn, hSrcSet);
            }
            HANDLE hTop = NULL;
            const DXGK_VIDPNTOPOLOGY_INTERFACE *pTopIf = NULL;
            if (NT_SUCCESS(pVidPnIf->pfnGetTopology(pArg->hFunctionalVidPn, &hTop, &pTopIf)) && hTop && pTopIf) {
                const D3DKMDT_VIDPN_PRESENT_PATH *pPath = NULL;
                if (NT_SUCCESS(pTopIf->pfnAcquireFirstPathInfo(hTop, &pPath)) && pPath) {
                    committed_rot = o1d_normalize_rotation(pPath->ContentTransformationRotation);
                    (void)pTopIf->pfnReleasePathInfo(hTop, pPath);
                }
            }
        }
    }
    a->ActivePixelFormat = committed_fmt;
    a->ActiveRotation    = committed_rot;
    a->ActiveSrcWidth    = committed_w;
    a->ActiveSrcHeight   = committed_h;
    a->CommitCount++;
    if (a->CommitCount <= 8U) {
        o1d_log_str(a, "CommitVidPn #"); o1d_log_dec(a, a->CommitCount);
        o1d_log_str(a, " fmt="); o1d_log_dec(a, committed_fmt);
        o1d_log_str(a, " rot="); o1d_log_dec(a, committed_rot);
        o1d_log_str(a, " src="); o1d_log_dec(a, committed_w);
        o1d_log_str(a, "x"); o1d_log_dec(a, committed_h);
        o1d_log_str(a, "\r\n");
        o1d_log_flush(a);
    }
    o1d_dpu_kick_flush(a);
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_UpdateActiveVidPnPresentPath(PVOID Context, const PVOID pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (a && pArg) {
        const D3DKMDT_VIDPN_PRESENT_PATH *pPath = (const D3DKMDT_VIDPN_PRESENT_PATH *)pArg;
        uint32_t rot = o1d_normalize_rotation(pPath->ContentTransformationRotation);
        a->ActiveRotation = rot;
        if (rot == D3DKMDT_VPPR_ROTATE90 || rot == D3DKMDT_VPPR_ROTATE270) {
            a->ActiveSrcWidth  = a->DispInfo.Height;
            a->ActiveSrcHeight = a->DispInfo.Width;
        } else {
            a->ActiveSrcWidth  = a->DispInfo.Width;
            a->ActiveSrcHeight = a->DispInfo.Height;
        }
    }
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
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_GetScanLine(PVOID Context, DXGKARG_GETSCANLINE *pArg) {
    O1DISP_ADAPTER *a = (O1DISP_ADAPTER *)Context;
    if (!a || !pArg) return STATUS_INVALID_PARAMETER;
    const O1_DISP_MODE *m = &g_o1_modes[0];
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
    return STATUS_SUCCESS;
}

static NTSTATUS o1d_QueryVidPnHWCapability(PVOID Context, DXGKARG_QUERYVIDPNHWCAPABILITY *pCap) {
    (void)Context;
    if (!pCap) return STATUS_INVALID_PARAMETER;
    pCap->Capabilities = (pCap->Capabilities & ~0x3FU) | 0x09U; /* DriverRotation (bit0) | DriverColorConvert (bit3) */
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
    uint32_t rot = o1d_normalize_rotation(a->ActiveRotation);
    uint32_t sw = a->ActiveSrcWidth ? a->ActiveSrcWidth
                  : ((rot == D3DKMDT_VPPR_ROTATE90 || rot == D3DKMDT_VPPR_ROTATE270) ? h : w);
    uint32_t sh = a->ActiveSrcHeight ? a->ActiveSrcHeight
                  : ((rot == D3DKMDT_VPPR_ROTATE90 || rot == D3DKMDT_VPPR_ROTATE270) ? w : h);

    for (ULONG i = 0; i < pPres->NumMoves; ++i) {
        const RECT *r = &pPres->pMoves[i].DestRect;
        o1d_blit_rect_rotated_32bpp(a->FbVa, a->DispInfo.Pitch, w, h, src, pPres->Pitch,
                                    sw, sh, r->left, r->top, r->right, r->bottom,
                                    rot, a->ActivePixelFormat);
    }

    for (ULONG i = 0; i < pPres->NumDirtyRects; ++i) {
        const RECT *r = &pPres->pDirtyRect[i];
        o1d_blit_rect_rotated_32bpp(a->FbVa, a->DispInfo.Pitch, w, h, src, pPres->Pitch,
                                    sw, sh, r->left, r->top, r->right, r->bottom,
                                    rot, a->ActivePixelFormat);
    }

    o1d_dpu_kick_flush(a);
    a->PresentCount++;
    if (a->PresentCount == 1U || a->PresentCount == 60U) {
        o1d_log_str(a, "Present cnt="); o1d_log_dec(a, a->PresentCount);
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
        st = IoGetDeviceObjectPointer(&usDev, 0xC0000000U, &fileObj, &devObj);
        if (NT_SUCCESS(st)) break;
        if (loadSt != STATUS_IMAGE_ALREADY_LOADED) break;
        LARGE_INTEGER delay;
        delay.QuadPart = -50000LL;
        (void)KeDelayExecutionThread(0, 0, &delay);
    }
    if (!NT_SUCCESS(st) || !devObj) return st;

    __attribute__((aligned(16))) uint8_t ev[64];
    o1d_memzero(ev, sizeof(ev));
    KeInitializeEvent(ev, 0, 0);

    IO_STATUS_BLOCK iosb;
    o1d_memzero(&iosb, sizeof(iosb));
    PFN_DXGK_INIT_DOD pfnInit = NULL;

    PVOID irp = IoBuildDeviceIoControlRequest(
        IOCTL_VIDEO_DDI_INITIALIZE_DISPLAY_ONLY,
        devObj, NULL, 0U, &pfnInit, (ULONG)sizeof(pfnInit),
        1U, ev, &iosb);
    if (!irp) {
        if (fileObj) ObDereferenceObject(fileObj);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    st = IofCallDriver(devObj, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(ev, 0, 0, 0, NULL);
        st = iosb.Status;
    }
    if (fileObj) ObDereferenceObject(fileObj);

    if (!NT_SUCCESS(st) || !pfnInit) {
        return NT_SUCCESS(st) ? STATUS_UNSUCCESSFUL : st;
    }
    return pfnInit(DriverObject, RegistryPath, InitData);
}

static const void * volatile g_o1d_reloc_anchor = (const void *)g_o1_modes;

NTSTATUS DriverEntry(PVOID DriverObject, PUNICODE_STRING RegistryPath) {
    if (!g_o1d_reloc_anchor) return STATUS_UNSUCCESSFUL;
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
