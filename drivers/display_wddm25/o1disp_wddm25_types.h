/*
 * o1disp_wddm25_types.h - Kernel ABI Types, XRING O1 Display HW Constants & Pure Helpers
 *                         for jinghu Full WDDM 2.5+ Native HDR10 Driver (Display + Render)
 */

#ifndef O1DISP_WDDM25_TYPES_H
#define O1DISP_WDDM25_TYPES_H

#include "o1disp_wddm25_core.h"

#ifdef O1DISP_HOST_TEST
#include <string.h>
#endif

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
typedef uint8_t  KIRQL;
typedef uint64_t KSPIN_LOCK;

#define STATUS_SUCCESS                                   ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                                   ((NTSTATUS)0x00000103L)
#define STATUS_TIMEOUT                                   ((NTSTATUS)0x00000102L)
#define STATUS_UNSUCCESSFUL                              ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_IMPLEMENTED                           ((NTSTATUS)0xC0000002L)
#define STATUS_INVALID_PARAMETER                         ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST                    ((NTSTATUS)0xC0000010L)
#define STATUS_NO_MEMORY                                 ((NTSTATUS)0xC0000017L)
#define STATUS_BUFFER_TOO_SMALL                          ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES                    ((NTSTATUS)0xC000009AL)
#define STATUS_NOT_SUPPORTED                             ((NTSTATUS)0xC00000BBL)
#define STATUS_IMAGE_ALREADY_LOADED                      ((NTSTATUS)0xC000010EL)
#define STATUS_DEVICE_REMOVED                            ((NTSTATUS)0xC01E0200L)
#define STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET      ((NTSTATUS)0x401E0305L)
#define STATUS_GRAPHICS_DATASET_IS_EMPTY                 ((NTSTATUS)0x401E0306L)
#define STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET          ((NTSTATUS)0xC01E0314L)
#define STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN  ((NTSTATUS)0xC01E0323L)
#define STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA           ((NTSTATUS)0xC01D0008L)
#define STATUS_GRAPHICS_SOURCE_NOT_IN_TOPOLOGY           ((NTSTATUS)0xC01E0339L)

#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define O1W_POOL_TAG        0x5731444FU /* 'OD1W' */
#define POOL_FLAG_NON_PAGED 0x0000000000000040ULL
#define POOL_FLAG_PAGED     0x0000000000000100ULL
#define EX_TIMER_HIGH_RESOLUTION 0x00000004U
#define O1W_USER_VA_MIN     0x0000000000010000ULL
#define O1W_USER_VA_MAX     0x00007FFFFFFF0000ULL

#define O1W_MAX_NODES       62U
#define O1W_MAX_CTX_EVENTS  16U
#define O1W_CMD_RING_SIZE   8192U
#define O1W_LOG_CAP         24576U

typedef struct _GUID { uint32_t Data1; uint16_t Data2; uint16_t Data3; uint8_t Data4[8]; } GUID;
typedef struct _UNICODE_STRING { USHORT Length; USHORT MaximumLength; WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink; struct _LIST_ENTRY *Blink; } LIST_ENTRY;
typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length; ULONG Pad0; HANDLE RootDirectory; PUNICODE_STRING ObjectName;
    ULONG Attributes; ULONG Pad1; PVOID SecurityDescriptor; PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;
typedef struct _IO_STATUS_BLOCK { union { NTSTATUS Status; PVOID Pointer; }; ULONGLONG Information; } IO_STATUS_BLOCK;
typedef union _LARGE_INTEGER { struct { ULONG LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct _POINT { LONG x; LONG y; } POINT;
typedef struct _RECT  { LONG left; LONG top; LONG right; LONG bottom; } RECT;
typedef struct _INTERFACE {
    USHORT Size; USHORT Version; PVOID Context;
    void (*InterfaceReference)(PVOID Context);
    void (*InterfaceDereference)(PVOID Context);
} INTERFACE;

typedef struct _O1W_MDL {
    struct _O1W_MDL *Next;   /* +0x00 */
    USHORT Size;             /* +0x08 */
    USHORT MdlFlags;         /* +0x0A: 0x01=MappedToSysVa, 0x04=NonPagedPool */
    ULONG  AllocProcPad;     /* +0x0C */
    PVOID  Process;          /* +0x10 */
    PVOID  MappedSystemVa;   /* +0x18 */
    PVOID  StartVa;          /* +0x20 */
    ULONG  ByteCount;        /* +0x28 */
    ULONG  ByteOffset;       /* +0x2C */
} O1W_MDL;

/* ---------- Display / VidPN Constants & Structs ---------- */

#define D3DDDIFMT_A8R8G8B8          21U
#define D3DDDIFMT_X8R8G8B8          22U
#define D3DDDIFMT_A2B10G10R10       31U
#define D3DDDIFMT_A16B16G16R16F     113U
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

#define DXGK_MONITORLINKINFO_CAP_WIDECOLORSPACE      0x0002U
#define DXGK_MONITORLINKINFO_CAP_HIGHCOLORSPACE      0x0004U
#define DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORSPACE   0x0008U
#define DXGK_MONITORLINKINFO_CAP_DYNAMICBPC          0x0010U
#define DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORFMT     0x0020U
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
#define D3DKMDT_VPPS_UNPINNED       254U
#define D3DKMDT_VPPR_IDENTITY       1U
#define D3DKMDT_VPPR_UNPINNED       254U
#define D3DKMDT_EPT_VIDPNSOURCE     1U
#define D3DKMDT_EPT_VIDPNTARGET     2U
#define D3DKMDT_EPT_SCALING         3U
#define D3DKMDT_EPT_ROTATION        4U

typedef struct _DXGK_START_INFO {
    ULONG RequiredDmaQueueEntry; GUID AdapterGuid; ULONGLONG AdapterLuid; ULONG Flags; ULONG Pad0;
} DXGK_START_INFO;

typedef struct _DXGK_DISPLAY_INFORMATION {
    ULONG Width; ULONG Height; ULONG Pitch; ULONG ColorFormat;
    LARGE_INTEGER PhysicAddress; ULONG TargetId; ULONG AcpiId;
} DXGK_DISPLAY_INFORMATION;
_Static_assert(sizeof(DXGK_DISPLAY_INFORMATION) == 32, "DXGK_DISPLAY_INFORMATION == 32B");

typedef struct _DXGK_CHILD_DESCRIPTOR {
    ULONG ChildDeviceType;
    struct { ULONG InterfaceTechnology; USHORT DescriptorLength; USHORT Pad0; ULONG Pad1; } IntegratedDisplay;
    ULONG HpdAwareness; ULONG AcpiUid; ULONG ChildUid;
} DXGK_CHILD_DESCRIPTOR;
_Static_assert(sizeof(DXGK_CHILD_DESCRIPTOR) == 28, "DXGK_CHILD_DESCRIPTOR == 28B");

typedef struct _DXGK_CHILD_STATUS {
    ULONG Type; ULONG ChildUid;
    union { struct { BOOLEAN Connected; } HotPlug; struct { UCHAR Angle; } Rotation; ULONG Raw; };
} DXGK_CHILD_STATUS;

typedef struct _DXGK_DEVICE_DESCRIPTOR {
    ULONG DescriptorOffset; ULONG DescriptorLength; PVOID DescriptorBuffer;
} DXGK_DEVICE_DESCRIPTOR;

typedef struct _DXGKARG_QUERYADAPTERINFO {
    ULONG Type; ULONG Pad0; PVOID pInputData; ULONG InputDataSize; ULONG Pad1;
    PVOID pOutputData; ULONG OutputDataSize; ULONG Flags; HANDLE hKmdProcessHandle;
} DXGKARG_QUERYADAPTERINFO;

typedef struct _DXGK_QUERY_INTERFACE {
    const GUID *InterfaceType; USHORT Size; USHORT Version; ULONG Pad0;
    INTERFACE *Interface; PVOID InterfaceSpecificData;
} DXGK_QUERY_INTERFACE;

typedef struct _DXGKARG_ISSUPPORTEDVIDPN { HANDLE hDesiredVidPn; BOOLEAN IsVidPnSupported; UCHAR Pad[7]; } DXGKARG_ISSUPPORTEDVIDPN;
typedef struct _DXGKARG_ENUMVIDPNCOFUNCMODALITY { HANDLE hConstrainingVidPn; ULONG EnumPivotType; ULONG PivotSourceId; ULONG PivotTargetId; ULONG Pad0; } DXGKARG_ENUMVIDPNCOFUNCMODALITY;
typedef struct _DXGKARG_SETVIDPNSOURCEVISIBILITY { ULONG VidPnSourceId; BOOLEAN Visible; UCHAR Pad[3]; } DXGKARG_SETVIDPNSOURCEVISIBILITY;
typedef struct _DXGKARG_COMMITVIDPN {
    HANDLE hFunctionalVidPn; ULONG AffectedVidPnSourceId; ULONG MonitorConnectivityChecks;
    HANDLE hPrimaryAllocation; ULONG Flags; ULONG Pad0;
} DXGKARG_COMMITVIDPN;
typedef struct _DXGKARG_QUERYVIDPNHWCAPABILITY { HANDLE hFunctionalVidPn; ULONG SourceId; ULONG TargetId; ULONG Capabilities; ULONG Pad0; } DXGKARG_QUERYVIDPNHWCAPABILITY;
typedef struct _DXGKARG_GETSCANLINE { ULONG VidPnTargetId; BOOLEAN InVerticalBlank; UCHAR Pad[3]; ULONG ScanLine; } DXGKARG_GETSCANLINE;

typedef struct _DXGKARG_SETVIDPNSOURCEADDRESS {
    ULONG         VidPnSourceId;   /* +0x00 */
    ULONG         PrimarySegment;  /* +0x04 */
    LARGE_INTEGER PrimaryAddress;  /* +0x08 */
    HANDLE        hAllocation;     /* +0x10 */
    ULONG         ContextCount;    /* +0x18 */
} DXGKARG_SETVIDPNSOURCEADDRESS;
_Static_assert(offsetof(DXGKARG_SETVIDPNSOURCEADDRESS, PrimaryAddress) == 8, "PrimaryAddress +8");
_Static_assert(offsetof(DXGKARG_SETVIDPNSOURCEADDRESS, hAllocation) == 16, "hAllocation +16");

typedef struct _DXGKARG_UPDATEMONITORLINKINFO {
    ULONG TargetId;         /* +0x00 (in) */
    ULONG UsageHints;       /* +0x04 (in) */
    ULONG Capabilities;     /* +0x08 (out) */
    ULONG DitheringSupport; /* +0x0C (out) */
} DXGKARG_UPDATEMONITORLINKINFO;
_Static_assert(sizeof(DXGKARG_UPDATEMONITORLINKINFO) == 16, "UPDATEMONITORLINKINFO == 16B");

typedef struct _DXGKARGCB_NOTIFY_INTERRUPT_DATA {
    ULONG InterruptType; /* +0x00 */
    ULONG Pad0;          /* +0x04 */
    union {
        struct { ULONG SubmissionFenceId; ULONG NodeOrdinal; ULONG EngineOrdinal; } DmaCompleted;
        struct { ULONG PreemptionFenceId; ULONG LastCompletedFenceId; ULONG NodeOrdinal; ULONG EngineOrdinal; } DmaPreempted;
        struct { ULONG VidPnTargetId; ULONG Pad; LARGE_INTEGER PhysicalAddress; ULONG PhysicalAdapterMask; } CrtcVsync;
        struct { ULONG VidPnTargetId; } DisplayOnlyVsync;
        uint64_t Raw[10];
    };
} DXGKARGCB_NOTIFY_INTERRUPT_DATA;
_Static_assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, DmaCompleted.NodeOrdinal) == 0x0C, "DmaCompleted.NodeOrdinal");
_Static_assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, DmaPreempted.NodeOrdinal) == 0x10, "DmaPreempted.NodeOrdinal");
_Static_assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, CrtcVsync.PhysicalAddress) == 0x10, "CrtcVsync.PhysAddr");

typedef struct _DXGKARGCB_GETHANDLEDATA { ULONG hObject; ULONG Type; ULONG Flags; } DXGKARGCB_GETHANDLEDATA;
typedef struct _DXGKARGCB_RELEASEHANDLEDATA { PVOID ReleaseHandle; ULONG Type; ULONG Pad; } DXGKARGCB_RELEASEHANDLEDATA;
_Static_assert(sizeof(DXGKARGCB_RELEASEHANDLEDATA) == 16, "RELEASEHANDLEDATA == 16B");

typedef struct _D3DKMDT_2DREGION { ULONG cx; ULONG cy; } D3DKMDT_2DREGION;
typedef struct _D3DDDI_RATIONAL  { ULONG Numerator; ULONG Denominator; } D3DDDI_RATIONAL;
typedef struct _D3DKMDT_VIDEO_SIGNAL_INFO {
    ULONG VideoStandard; D3DKMDT_2DREGION TotalSize; D3DKMDT_2DREGION ActiveSize;
    D3DDDI_RATIONAL VSyncFreq; D3DDDI_RATIONAL HSyncFreq; SIZE_T PixelRate;
    ULONG AdditionalSignalInfo; ULONG Pad0;
} D3DKMDT_VIDEO_SIGNAL_INFO;
_Static_assert(sizeof(D3DKMDT_VIDEO_SIGNAL_INFO) == 56, "VSI == 56B");

typedef struct _DXGK_COLORIMETRY {
    D3DKMDT_2DREGION RedPoint; D3DKMDT_2DREGION GreenPoint; D3DKMDT_2DREGION BluePoint; D3DKMDT_2DREGION WhitePoint;
    ULONG MinLuminance; ULONG MaxLuminance; ULONG MaxFullFrameLuminance;
    ULONG FormatBitDepths; ULONG StandardColorimetryFlags;
} DXGK_COLORIMETRY;
_Static_assert(sizeof(DXGK_COLORIMETRY) == 52, "COLORIMETRY == 52B");

typedef struct _DXGK_QUERYINTEGRATEDDISPLAYOUT2 {
    ULONG Flags; ULONG Pad0; D3DKMDT_VIDEO_SIGNAL_INFO NativeTiming;
    ULONG LinkCapabilities; DXGK_COLORIMETRY Colorimetry;
    UCHAR NativeOrientation; UCHAR DisplayTechnology; UCHAR BuiltInPanelIndex; UCHAR DescriptorType;
    ULONG DitheringSupport;
} DXGK_QUERYINTEGRATEDDISPLAYOUT2;
_Static_assert(sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2) == 128, "INTEGRATEDDISPLAYOUT2 == 128B");

typedef struct _D3DKMDT_VIDPN_SOURCE_MODE {
    ULONG Id; ULONG Type; D3DKMDT_2DREGION PrimSurfSize; D3DKMDT_2DREGION VisibleRegionSize;
    ULONG Stride; ULONG PixelFormat; ULONG ColorBasis; ULONG PixelValueAccessMode;
} D3DKMDT_VIDPN_SOURCE_MODE;

typedef struct _D3DKMDT_VIDPN_TARGET_MODE {
    ULONG Id; ULONG Pad0; D3DKMDT_VIDEO_SIGNAL_INFO VideoSignalInfo;
    ULONG WireFormatAndPreference; ULONG MinimumVSyncFreq;
} D3DKMDT_VIDPN_TARGET_MODE;

typedef struct _D3DKMDT_MONITOR_SOURCE_MODE {
    ULONG Id; ULONG Pad0; D3DKMDT_VIDEO_SIGNAL_INFO VideoSignalInfo;
    ULONG ColorBasis; ULONG RedDynamicRange; ULONG GreenDynamicRange; ULONG BlueDynamicRange; ULONG FourthDynamicRange;
    ULONG Origin; ULONG Preference;
} D3DKMDT_MONITOR_SOURCE_MODE;

typedef struct _D3DKMDT_VIDPN_PRESENT_PATH {
    ULONG VidPnSourceId; ULONG VidPnTargetId; ULONG ImportanceOrdinal;
    ULONG ContentTransformationScaling; ULONG ScalingSupport;
    ULONG ContentTransformationRotation; ULONG RotationSupport;
    UCHAR Rest[360 - 28];
} D3DKMDT_VIDPN_PRESENT_PATH;

typedef struct _DXGK_MONITORSOURCEMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE, SIZE_T *);
    NTSTATUS (*pfnAcquirePreferredModeInfo)(HANDLE, const D3DKMDT_MONITOR_SOURCE_MODE **);
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE, const D3DKMDT_MONITOR_SOURCE_MODE **);
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE, const D3DKMDT_MONITOR_SOURCE_MODE *, const D3DKMDT_MONITOR_SOURCE_MODE **);
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE, D3DKMDT_MONITOR_SOURCE_MODE **);
    NTSTATUS (*pfnAddMode)(HANDLE, D3DKMDT_MONITOR_SOURCE_MODE *);
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE, const D3DKMDT_MONITOR_SOURCE_MODE *);
} DXGK_MONITORSOURCEMODESET_INTERFACE;

typedef struct _DXGKARG_RECOMMENDMONITORMODES {
    ULONG VideoPresentTargetId; ULONG Pad0; HANDLE hMonitorSourceModeSet;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *pMonitorSourceModeSetInterface;
} DXGKARG_RECOMMENDMONITORMODES;

typedef struct _DXGK_VIDPNSOURCEMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE, SIZE_T *);
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE, const D3DKMDT_VIDPN_SOURCE_MODE **);
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE, const D3DKMDT_VIDPN_SOURCE_MODE *, const D3DKMDT_VIDPN_SOURCE_MODE **);
    NTSTATUS (*pfnAcquirePinnedModeInfo)(HANDLE, const D3DKMDT_VIDPN_SOURCE_MODE **);
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE, const D3DKMDT_VIDPN_SOURCE_MODE *);
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE, D3DKMDT_VIDPN_SOURCE_MODE **);
    NTSTATUS (*pfnAddMode)(HANDLE, D3DKMDT_VIDPN_SOURCE_MODE *);
    NTSTATUS (*pfnPinMode)(HANDLE, ULONG);
} DXGK_VIDPNSOURCEMODESET_INTERFACE;

typedef struct _DXGK_VIDPNTARGETMODESET_INTERFACE {
    NTSTATUS (*pfnGetNumModes)(HANDLE, SIZE_T *);
    NTSTATUS (*pfnAcquireFirstModeInfo)(HANDLE, const D3DKMDT_VIDPN_TARGET_MODE **);
    NTSTATUS (*pfnAcquireNextModeInfo)(HANDLE, const D3DKMDT_VIDPN_TARGET_MODE *, const D3DKMDT_VIDPN_TARGET_MODE **);
    NTSTATUS (*pfnAcquirePinnedModeInfo)(HANDLE, const D3DKMDT_VIDPN_TARGET_MODE **);
    NTSTATUS (*pfnReleaseModeInfo)(HANDLE, const D3DKMDT_VIDPN_TARGET_MODE *);
    NTSTATUS (*pfnCreateNewModeInfo)(HANDLE, D3DKMDT_VIDPN_TARGET_MODE **);
    NTSTATUS (*pfnAddMode)(HANDLE, D3DKMDT_VIDPN_TARGET_MODE *);
    NTSTATUS (*pfnPinMode)(HANDLE, ULONG);
} DXGK_VIDPNTARGETMODESET_INTERFACE;

typedef struct _DXGK_VIDPNTOPOLOGY_INTERFACE {
    NTSTATUS (*pfnGetNumPaths)(HANDLE, SIZE_T *);
    NTSTATUS (*pfnGetNumPathsFromSource)(HANDLE, ULONG, SIZE_T *);
    NTSTATUS (*pfnEnumPathTargetsFromSource)(HANDLE, ULONG, SIZE_T, ULONG *);
    NTSTATUS (*pfnGetPathSourceFromTarget)(HANDLE, ULONG, ULONG *);
    NTSTATUS (*pfnAcquirePathInfo)(HANDLE, ULONG, ULONG, const D3DKMDT_VIDPN_PRESENT_PATH **);
    NTSTATUS (*pfnAcquireFirstPathInfo)(HANDLE, const D3DKMDT_VIDPN_PRESENT_PATH **);
    NTSTATUS (*pfnAcquireNextPathInfo)(HANDLE, const D3DKMDT_VIDPN_PRESENT_PATH *, const D3DKMDT_VIDPN_PRESENT_PATH **);
    NTSTATUS (*pfnUpdatePathSupportInfo)(HANDLE, const D3DKMDT_VIDPN_PRESENT_PATH *);
    NTSTATUS (*pfnReleasePathInfo)(HANDLE, const D3DKMDT_VIDPN_PRESENT_PATH *);
    NTSTATUS (*pfnCreateNewPathInfo)(HANDLE, D3DKMDT_VIDPN_PRESENT_PATH **);
    NTSTATUS (*pfnAddPath)(HANDLE, D3DKMDT_VIDPN_PRESENT_PATH *);
    NTSTATUS (*pfnRemovePath)(HANDLE, ULONG, ULONG);
} DXGK_VIDPNTOPOLOGY_INTERFACE;

typedef struct _DXGK_VIDPN_INTERFACE {
    ULONG Version; ULONG Pad0;
    NTSTATUS (*pfnGetTopology)(HANDLE, HANDLE *, const DXGK_VIDPNTOPOLOGY_INTERFACE **);
    NTSTATUS (*pfnAcquireSourceModeSet)(HANDLE, ULONG, HANDLE *, const DXGK_VIDPNSOURCEMODESET_INTERFACE **);
    NTSTATUS (*pfnReleaseSourceModeSet)(HANDLE, HANDLE);
    NTSTATUS (*pfnCreateNewSourceModeSet)(HANDLE, ULONG, HANDLE *, const DXGK_VIDPNSOURCEMODESET_INTERFACE **);
    NTSTATUS (*pfnAssignSourceModeSet)(HANDLE, ULONG, HANDLE);
    NTSTATUS (*pfnAssignMultisamplingMethodSet)(HANDLE, ULONG, SIZE_T, PVOID);
    NTSTATUS (*pfnAcquireTargetModeSet)(HANDLE, ULONG, HANDLE *, const DXGK_VIDPNTARGETMODESET_INTERFACE **);
    NTSTATUS (*pfnReleaseTargetModeSet)(HANDLE, HANDLE);
    NTSTATUS (*pfnCreateNewTargetModeSet)(HANDLE, ULONG, HANDLE *, const DXGK_VIDPNTARGETMODESET_INTERFACE **);
    NTSTATUS (*pfnAssignTargetModeSet)(HANDLE, ULONG, HANDLE);
} DXGK_VIDPN_INTERFACE;

/* Full DXGKRNL_INTERFACE (576B, verified anchors vs BasicDisplay + BasicRender + dxgkrnl Build 26200) */
typedef struct _DXGKRNL_INTERFACE {
    ULONG  Size;         /* +0x000 */
    ULONG  Version;      /* +0x004 */
    HANDLE DeviceHandle; /* +0x008 */
    PVOID  DxgkCbEvalAcpiMethod;       /* +0x010 */
    NTSTATUS (*DxgkCbGetDeviceInformation)(HANDLE, PVOID); /* +0x018 */
    NTSTATUS (*DxgkCbIndicateChildStatus)(HANDLE, DXGK_CHILD_STATUS *); /* +0x020 */
    PVOID  DxgkCbMapMemory;            /* +0x028 */
    BOOLEAN (*DxgkCbQueueDpc)(HANDLE); /* +0x030 */
    NTSTATUS (*DxgkCbQueryServices)(HANDLE, ULONG, INTERFACE *); /* +0x038 */
    PVOID  DxgkCbReadDeviceSpace;      /* +0x040 */
    NTSTATUS (*DxgkCbSynchronizeExecution)(HANDLE, BOOLEAN (*)(PVOID), PVOID, ULONG, BOOLEAN *); /* +0x048 */
    PVOID  DxgkCbUnmapMemory;          /* +0x050 */
    PVOID  DxgkCbWriteDeviceSpace;     /* +0x058 */
    PVOID  DxgkCbIsDevicePresent;      /* +0x060 */
    PVOID  DxgkCbGetHandleData;        /* +0x068 */
    PVOID  DxgkCbGetHandleParent;      /* +0x070 */
    PVOID  DxgkCbEnumHandleChildren;   /* +0x078 */
    void (*DxgkCbNotifyInterrupt)(HANDLE, const DXGKARGCB_NOTIFY_INTERRUPT_DATA *); /* +0x080 */
    void (*DxgkCbNotifyDpc)(HANDLE);   /* +0x088 */
    NTSTATUS (*DxgkCbQueryVidPnInterface)(HANDLE, ULONG, const DXGK_VIDPN_INTERFACE **); /* +0x090 */
    PVOID  Reserved98[8];              /* +0x098..+0x0D7 */
    NTSTATUS (*DxgkCbAcquirePostDisplayOwnership)(HANDLE, DXGK_DISPLAY_INFORMATION *); /* +0x0D8 */
    PVOID  ReservedE0[8];              /* +0x0E0..+0x11F */
    PVOID (*DxgkCbAcquireHandleData)(const DXGKARGCB_GETHANDLEDATA *, DXGKARGCB_RELEASEHANDLEDATA *); /* +0x120 */
    void  (*DxgkCbReleaseHandleData)(DXGKARGCB_RELEASEHANDLEDATA);                                    /* +0x128 */
    UCHAR  Rest[576 - 0x130];
} DXGKRNL_INTERFACE;
_Static_assert(sizeof(DXGKRNL_INTERFACE) == 576, "DXGKRNL_INTERFACE == 576B");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbQueueDpc) == 0x30, "QueueDpc +0x30");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbSynchronizeExecution) == 0x48, "SyncExec +0x48");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbNotifyInterrupt) == 0x80, "NotifyIntr +0x80");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbNotifyDpc) == 0x88, "NotifyDpc +0x88");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbAcquirePostDisplayOwnership) == 0xD8, "AcqPost +0xD8");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbAcquireHandleData) == 0x120, "AcqHandle +0x120");
_Static_assert(offsetof(DXGKRNL_INTERFACE, DxgkCbReleaseHandleData) == 0x128, "RelHandle +0x128");

/* Brightness Interfaces v1 / v2 / v3 */
typedef struct _DXGK_BRIGHTNESS_INTERFACE {
    INTERFACE Header;
    NTSTATUS (*GetPossibleBrightness)(PVOID, ULONG, UCHAR *, UCHAR *);
    NTSTATUS (*SetBrightness)(PVOID, UCHAR);
    NTSTATUS (*GetBrightness)(PVOID, UCHAR *);
} DXGK_BRIGHTNESS_INTERFACE;

typedef struct _DXGK_BRIGHTNESS_INTERFACE_2 {
    INTERFACE Header;
    NTSTATUS (*GetPossibleBrightness)(PVOID, ULONG, UCHAR *, UCHAR *);
    NTSTATUS (*SetBrightness)(PVOID, UCHAR);
    NTSTATUS (*GetBrightness)(PVOID, UCHAR *);
    NTSTATUS (*GetBrightnessCaps)(PVOID, ULONG *);
    NTSTATUS (*SetBrightnessState)(PVOID, ULONG);
    NTSTATUS (*SetBacklightOptimization)(PVOID, ULONG);
    NTSTATUS (*GetBacklightReduction)(PVOID, PVOID);
} DXGK_BRIGHTNESS_INTERFACE_2;

typedef struct _DXGK_BRIGHTNESS_SET_IN { ULONG BrightnessMillinits; ULONG TransitionTimeMs; } DXGK_BRIGHTNESS_SET_IN;
typedef struct _DXGK_BRIGHTNESS_GET_OUT { ULONG CurrentBrightnessMillinits; ULONG TargetBrightnessMillinits; } DXGK_BRIGHTNESS_GET_OUT;
typedef struct _DXGK_BRIGHTNESS_NIT_RANGE { ULONG MinimumLevelMillinit; ULONG MaximumLevelMillinit; ULONG StepSizeMillinit; } DXGK_BRIGHTNESS_NIT_RANGE;
typedef struct _DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT {
    ULONG NormalRangeCount; ULONG RangeCount; ULONG PreferredMaximumBrightness;
    DXGK_BRIGHTNESS_NIT_RANGE SupportedRanges[16];
} DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT;
typedef struct _DXGK_BRIGHTNESS_INTERFACE_3 {
    INTERFACE Header;
    NTSTATUS (*SetBrightness3)(PVOID, ULONG, DXGK_BRIGHTNESS_SET_IN *);
    NTSTATUS (*GetBrightness3)(PVOID, ULONG, DXGK_BRIGHTNESS_GET_OUT *);
    NTSTATUS (*GetCaps3)(PVOID, ULONG, ULONG *);
    NTSTATUS (*GetNitRanges3)(PVOID, ULONG, DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT *);
    NTSTATUS (*SetBacklightOptimization3)(PVOID, ULONG, ULONG);
} DXGK_BRIGHTNESS_INTERFACE_3;

/* ---------- XRING O1 (jinghu) DPU & Dual-DSI2 Hardware Constants ---------- */

#define O1_NITS_MIN_MILLI      2000U
#define O1_NITS_MAX_MILLI      800000U
#define O1_NITS_STEP_MILLI     1000U
#define O1_NITS_DEFAULT_MILLI  450000U

#define O1_DPU_PHYS_BASE       0x00000000E7000000ULL
#define O1_DPU_MMIO_SIZE       0x20000ULL
#define O1_DPU_SCENE_OFF       0x300U
#define O1_DPU_MIXER_WH_OFF    0x18004U

#define O1_DSI0_PHYS_BASE      0x00000000E8081000ULL
#define O1_DSI1_PHYS_BASE      0x00000000E8181000ULL
#define O1_DSI_MMIO_SIZE       0x1000ULL
#define O1_DSI_REG_CORE_STATUS 0x020U
#define O1_DSI_REG_CRI_TX_HDR  0x2C0U
#define O1_DSI_REG_CRI_TX_PLD  0x2C4U
#define O1_DSI_CRI_BUSY_MASK   0x00010000U

#define O1_DEFAULT_FB_PHYS     0x0000000029BFF000ULL
#define O1_DEFAULT_WIDTH       3200U
#define O1_DEFAULT_HEIGHT      2136U
#define O1_DEFAULT_PITCH       (3200U * 4U)
#define O1_DBV_MIN             0x000FU
#define O1_DBV_MAX             0x1FFFU
#define O1_DSI_HDR_LP_BIT      0x01000000U
#define O1_DCS_COMMIT_6C_HS    0x00006C05U
#define O1_DCS_COMMIT_6C_LP    0x01006C05U

typedef struct _O1_DISP_MODE {
    uint32_t width, height, h_total, v_total, refresh_hz;
    uint8_t  dcs_2f_code, need_5a00, preferred, pad0;
    uint16_t timer_ms, pad1;
    int64_t  period_100ns;
} O1_DISP_MODE;

static const O1_DISP_MODE g_o1_modes[3] = {
    { 3200U, 2136U, 3250U, 2160U, 120U, 0x03U, 0U, 1U, 0U,  8U, 0U,  83333LL },
    { 3200U, 2136U, 3250U, 2160U,  90U, 0x02U, 0U, 0U, 0U, 11U, 0U, 111111LL },
    { 3200U, 2136U, 3250U, 2160U,  60U, 0x33U, 1U, 0U, 0U, 16U, 0U, 166667LL },
};
#define O1_NUM_MODES 3U
static const uint32_t g_o1_rch_offsets[10] = {
    0x1000U,0x2000U,0x3000U,0x4000U,0x5000U,0x6000U,0x7000U,0x8000U,0x9000U,0xA000U
};

/* ---------- Pure C Helpers (Freestanding & Host-Testable) ---------- */

static inline void o1d_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static inline void o1d_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n >= 8u && ((((uintptr_t)d) | ((uintptr_t)s)) & 7u) == 0u) {
        *(uint64_t *)d = *(const uint64_t *)s; d += 8; s += 8; n -= 8;
    }
    while (n >= 4u && ((((uintptr_t)d) | ((uintptr_t)s)) & 3u) == 0u) {
        *(uint32_t *)d = *(const uint32_t *)s; d += 4; s += 4; n -= 4;
    }
    while (n--) *d++ = *s++;
}

static inline int o1d_guid_eq(const GUID *a, const GUID *b) {
    if (!a || !b) return 0;
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3) return 0;
    for (int i = 0; i < 8; ++i) if (a->Data4[i] != b->Data4[i]) return 0;
    return 1;
}

static inline int o1w_is_valid_user_va(const void *p, size_t len) {
    uintptr_t a = (uintptr_t)p;
    if (a < O1W_USER_VA_MIN || a >= O1W_USER_VA_MAX) return 0;
    if (len > (size_t)(O1W_USER_VA_MAX - a)) return 0;
    return 1;
}

static inline uint16_t o1d_brightness_pct_to_dbv(uint8_t pct) {
    if (pct > 100u) pct = 100u;
    if (pct == 0u) return O1_DBV_MIN;
    uint32_t p = (uint32_t)pct;
    uint32_t curved = (p * p * 3u + p * 100u) / 400u;
    uint32_t dbv = O1_DBV_MIN + ((O1_DBV_MAX - O1_DBV_MIN) * curved) / 100u;
    return (uint16_t)(dbv < O1_DBV_MIN ? O1_DBV_MIN : (dbv > O1_DBV_MAX ? O1_DBV_MAX : dbv));
}

static inline uint16_t o1d_millinits_to_dbv(uint32_t millinits) {
    if (millinits <= O1_NITS_MIN_MILLI) return O1_DBV_MIN;
    if (millinits >= O1_NITS_MAX_MILLI) return O1_DBV_MAX;
    uint64_t num = (uint64_t)(millinits - O1_NITS_MIN_MILLI) * (uint64_t)(O1_DBV_MAX - O1_DBV_MIN);
    uint32_t dbv = O1_DBV_MIN + (uint32_t)(num / (uint64_t)(O1_NITS_MAX_MILLI - O1_NITS_MIN_MILLI));
    return (uint16_t)(dbv < O1_DBV_MIN ? O1_DBV_MIN : (dbv > O1_DBV_MAX ? O1_DBV_MAX : dbv));
}

static inline void o1d_build_dcs_backlight_pkt(uint16_t dbv, uint32_t *hdr, uint32_t *pld) {
    *pld = 0x51u | ((uint32_t)((dbv >> 8) & 0x3Fu) << 8) | ((uint32_t)(dbv & 0xFFu) << 16);
    *hdr = 0x39u | (3u << 8);
}

static inline void o1d_build_dcs_long2_lp(uint8_t reg, uint8_t val, uint32_t *hdr, uint32_t *pld) {
    *pld = (uint32_t)reg | ((uint32_t)val << 8);
    *hdr = 0x39u | (2u << 8) | O1_DSI_HDR_LP_BIT;
}

static inline uint32_t o1d_find_mode_index(uint32_t hz) {
    for (uint32_t i = 0; i < O1_NUM_MODES; ++i) if (g_o1_modes[i].refresh_hz == hz) return i;
    return 0u;
}

static inline void o1d_fill_signal_info(D3DKMDT_VIDEO_SIGNAL_INFO *vsi, const O1_DISP_MODE *m, uint32_t w, uint32_t h) {
    uint32_t ht = (m->h_total >= w) ? m->h_total : w;
    uint32_t vt = (m->v_total >= h) ? m->v_total : h;
    vsi->VideoStandard = D3DKMDT_VSS_OTHER;
    vsi->TotalSize.cx = ht; vsi->TotalSize.cy = vt;
    vsi->ActiveSize.cx = w; vsi->ActiveSize.cy = h;
    vsi->VSyncFreq.Numerator = m->refresh_hz; vsi->VSyncFreq.Denominator = 1U;
    vsi->HSyncFreq.Numerator = vt * m->refresh_hz; vsi->HSyncFreq.Denominator = 1U;
    vsi->PixelRate = (SIZE_T)ht * (SIZE_T)vt * (SIZE_T)m->refresh_hz;
    vsi->AdditionalSignalInfo = D3DDDI_VSSLO_PROGRESSIVE;
}

static inline void o1d_fill_colorimetry(DXGK_COLORIMETRY *c) {
    o1d_memzero(c, sizeof(*c));
    c->RedPoint.cx = 696U; c->RedPoint.cy = 328U;
    c->GreenPoint.cx = 271U; c->GreenPoint.cy = 707U;
    c->BluePoint.cx = 154U; c->BluePoint.cy = 61U;
    c->WhitePoint.cx = 320U; c->WhitePoint.cy = 337U;
    c->MinLuminance = 500U; c->MaxLuminance = 8000000U; c->MaxFullFrameLuminance = 6000000U;
    c->FormatBitDepths = D3DKMDT_WIRE_RGB_BPC8 | D3DKMDT_WIRE_RGB_BPC10;
    c->StandardColorimetryFlags = DXGK_COLORIMETRY_FLAG_BT2020RGB | DXGK_COLORIMETRY_FLAG_ST2084;
}

static inline void o1d_fill_integrated_display_out2(DXGK_QUERYINTEGRATEDDISPLAYOUT2 *out, uint32_t w, uint32_t h) {
    o1d_memzero(out, sizeof(*out));
    o1d_fill_signal_info(&out->NativeTiming, &g_o1_modes[0], w, h);
    out->LinkCapabilities = DXGK_MONITORLINKINFO_CAP_WIDECOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_HIGHCOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORSPACE |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICBPC |
                            DXGK_MONITORLINKINFO_CAP_DYNAMICCOLORFMT;
    o1d_fill_colorimetry(&out->Colorimetry);
    out->NativeOrientation = (UCHAR)D3DKMDT_VPPR_IDENTITY;
    out->DisplayTechnology = DXGK_DISPLAY_TECH_OLED;
    out->BuiltInPanelIndex = 0U;
    out->DescriptorType    = DXGK_DISPLAY_DESCRIPTOR_TYPE_EDID;
    out->DitheringSupport  = 0U;
}

static inline void o1d_pack_edid_dtd(
    uint8_t d[18], uint16_t pclk_10khz, uint16_t ha, uint16_t hb, uint16_t hfp, uint16_t hsw,
    uint16_t va, uint16_t vb, uint16_t vfp, uint16_t vsw, uint16_t pw, uint16_t ph)
{
    d[0] = (uint8_t)(pclk_10khz & 0xFFu); d[1] = (uint8_t)(pclk_10khz >> 8);
    d[2] = (uint8_t)(ha & 0xFFu); d[3] = (uint8_t)(hb & 0xFFu);
    d[4] = (uint8_t)((((ha >> 8) & 0xFu) << 4) | ((hb >> 8) & 0xFu));
    d[5] = (uint8_t)(va & 0xFFu); d[6] = (uint8_t)(vb & 0xFFu);
    d[7] = (uint8_t)((((va >> 8) & 0xFu) << 4) | ((vb >> 8) & 0xFu));
    d[8] = (uint8_t)(hfp & 0xFFu); d[9] = (uint8_t)(hsw & 0xFFu);
    d[10] = (uint8_t)(((vfp & 0xFu) << 4) | (vsw & 0xFu));
    d[11] = (uint8_t)((((hfp >> 8) & 3u) << 6) | (((hsw >> 8) & 3u) << 4) | (((vfp >> 4) & 3u) << 2) | ((vsw >> 4) & 3u));
    d[12] = (uint8_t)(pw & 0xFFu); d[13] = (uint8_t)(ph & 0xFFu);
    d[14] = (uint8_t)((((pw >> 8) & 0xFu) << 4) | ((ph >> 8) & 0xFu));
    d[15] = 0u; d[16] = 0u; d[17] = 0x1Eu;
}

static inline uint8_t o1d_edid_checksum(const uint8_t blk[128]) {
    uint32_t s = 0u;
    for (int i = 0; i < 127; ++i) s += blk[i];
    return (uint8_t)((256u - (s & 0xFFu)) & 0xFFu);
}

static inline void o1d_build_edid_256(uint8_t edid[256]) {
    o1d_memzero(edid, 256u);
    uint8_t *b0 = edid;
    b0[1] = b0[2] = b0[3] = b0[4] = b0[5] = b0[6] = 0xFFu;
    b0[8] = 0x61u; b0[9] = 0x21u; /* 'XIA' */
    b0[11] = 0x08u; b0[12] = 0x01u; b0[16] = 50u; b0[17] = 36u;
    b0[18] = 0x01u; b0[19] = 0x04u; b0[20] = 0xB5u; /* EDID 1.4, Digital 10bpc DP */
    b0[21] = 30u; b0[22] = 20u; b0[23] = 120u; b0[24] = 0x02u;
    uint16_t rx = 696u, ry = 328u, gx = 271u, gy = 707u, bx = 154u, by = 61u, wx = 320u, wy = 337u;
    b0[25] = (uint8_t)(((rx & 3u) << 6) | ((ry & 3u) << 4) | ((gx & 3u) << 2) | (gy & 3u));
    b0[26] = (uint8_t)(((bx & 3u) << 6) | ((by & 3u) << 4) | ((wx & 3u) << 2) | (wy & 3u));
    b0[27] = (uint8_t)(rx >> 2); b0[28] = (uint8_t)(ry >> 2);
    b0[29] = (uint8_t)(gx >> 2); b0[30] = (uint8_t)(gy >> 2);
    b0[31] = (uint8_t)(bx >> 2); b0[32] = (uint8_t)(by >> 2);
    b0[33] = (uint8_t)(wx >> 2); b0[34] = (uint8_t)(wy >> 2);
    for (int i = 38; i < 54; ++i) b0[i] = 0x01u;
    o1d_pack_edid_dtd(&b0[54], 42120u, 3200u, 50u, 16u, 16u, 2136u, 24u, 4u, 4u, 295u, 197u);
    o1d_pack_edid_dtd(&b0[72], 63180u, 3200u, 50u, 16u, 16u, 2136u, 24u, 4u, 4u, 295u, 197u);
    b0[93] = 0xFCu;
    static const char kMonName[13] = "MiPad7Ultra\n ";
    for (int i = 0; i < 13; ++i) b0[95 + i] = (uint8_t)kMonName[i];
    b0[111] = 0xFEu;
    static const char kMonStr[13] = "XRING O1 OLED";
    for (int i = 0; i < 13; ++i) b0[113 + i] = (uint8_t)kMonStr[i];
    b0[126] = 1u;
    b0[127] = o1d_edid_checksum(b0);

    uint8_t *b1 = edid + 128;
    b1[0] = 0x02u; b1[1] = 0x03u; b1[2] = 15u; b1[3] = 0x00u;
    b1[4] = 0xE3u; b1[5] = 0x05u; b1[6] = 0xC0u; b1[7] = 0x80u;
    b1[8] = 0xE6u; b1[9] = 0x06u; b1[10] = 0x07u; b1[11] = 0x01u;
    b1[12] = 0x7Au; b1[13] = 0x68u; b1[14] = 0x0Au;
    b1[127] = o1d_edid_checksum(b1);
}

/* =========================================================================
 * Windows Kernel Imports & Runtime State (Excluded under O1DISP_HOST_TEST)
 * ========================================================================= */
#ifndef O1DISP_HOST_TEST

__declspec(dllimport) extern PVOID ExEventObjectType;
__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) PVOID    MmMapIoSpace(ULONGLONG PhysicalAddress, SIZE_T NumberOfBytes, int CacheType);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) PVOID    IoAllocateMdl(PVOID Va, ULONG Len, BOOLEAN Sec, BOOLEAN Quota, PVOID Irp);
__declspec(dllimport) void     IoFreeMdl(PVOID Mdl);
__declspec(dllimport) void     MmProbeAndLockPages(PVOID Mdl, char AccessMode, int Operation);
__declspec(dllimport) void     MmUnlockPages(PVOID Mdl);
__declspec(dllimport) PVOID    MmMapLockedPagesSpecifyCache(PVOID Mdl, char AccessMode, int CacheType, PVOID ReqAddr, ULONG BugCheck, ULONG Priority);
__declspec(dllimport) void     MmUnmapLockedPages(PVOID BaseAddr, PVOID Mdl);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING Dst, const WCHAR *Src);
__declspec(dllimport) NTSTATUS ZwLoadDriver(PUNICODE_STRING Svc);
__declspec(dllimport) NTSTATUS IoGetDeviceObjectPointer(PUNICODE_STRING Name, ULONG Access, PVOID *FileObj, PVOID *DevObj);
__declspec(dllimport) PVOID    IoBuildDeviceIoControlRequest(ULONG Ioctl, PVOID DevObj, PVOID InBuf, ULONG InLen, PVOID OutBuf, ULONG OutLen, BOOLEAN Internal, PVOID Event, IO_STATUS_BLOCK *Iosb);
__declspec(dllimport) NTSTATUS IofCallDriver(PVOID DevObj, PVOID Irp);
__declspec(dllimport) void     ObfReferenceObject(PVOID Object);
__declspec(dllimport) void     ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG Access, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID Info);
__declspec(dllimport) NTSTATUS ObReferenceObjectByPointer(PVOID Object, ULONG Access, PVOID ObjectType, char AccessMode);
__declspec(dllimport) NTSTATUS ObOpenObjectByPointer(PVOID Object, ULONG HandleAttrs, PVOID AccessState, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, HANDLE *Handle);
__declspec(dllimport) void     KeInitializeEvent(PVOID Event, int Type, BOOLEAN State);
__declspec(dllimport) LONG     KeSetEvent(PVOID Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) LONG     KeResetEvent(PVOID Event);
__declspec(dllimport) void     KeInitializeSpinLock(KSPIN_LOCK *Lock);
__declspec(dllimport) KIRQL    KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *Lock);
__declspec(dllimport) void     KeReleaseSpinLock(KSPIN_LOCK *Lock, KIRQL OldIrql);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Obj, int Reason, char Mode, BOOLEAN Alertable, LARGE_INTEGER *Timeout);
__declspec(dllimport) NTSTATUS KeWaitForMultipleObjects(ULONG Count, PVOID *Objects, int WaitType, int Reason, char Mode, BOOLEAN Alertable, LARGE_INTEGER *Timeout, PVOID WaitBlockArray);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char Mode, BOOLEAN Alertable, LARGE_INTEGER *Interval);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) void     KeStackAttachProcess(PVOID Process, PVOID ApcState);
__declspec(dllimport) void     KeUnstackDetachProcess(PVOID ApcState);
__declspec(dllimport) PVOID    PsGetCurrentProcess(void);
__declspec(dllimport) PVOID    KeGetCurrentThread(void);
__declspec(dllimport) LONG     KeSetPriorityThread(PVOID Thread, LONG Priority);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG Access, OBJECT_ATTRIBUTES *Oa, HANDLE ProcHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) ULONG    KeQueryActiveProcessorCountEx(USHORT GroupNumber);
__declspec(dllimport) PVOID    ExAllocateTimer(PVOID Cb, PVOID Ctx, ULONG Attrs);
__declspec(dllimport) BOOLEAN  ExSetTimer(PVOID Timer, LONGLONG Due, LONGLONG Period, PVOID Params);
__declspec(dllimport) BOOLEAN  ExDeleteTimer(PVOID Timer, BOOLEAN Cancel, BOOLEAN Wait, PVOID Params);
__declspec(dllimport) LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *Freq);
__declspec(dllimport) void     KeInitializeTimer(PVOID Timer);
__declspec(dllimport) void     KeInitializeDpc(PVOID Dpc, PVOID Routine, PVOID Ctx);
__declspec(dllimport) BOOLEAN  KeSetTimerEx(PVOID Timer, LONGLONG Due, LONG Period, PVOID Dpc);
__declspec(dllimport) BOOLEAN  KeCancelTimer(PVOID Timer);
__declspec(dllimport) NTSTATUS ZwCreateEvent(HANDLE *EventHandle, ULONG Access, OBJECT_ATTRIBUTES *Oa, int Type, BOOLEAN InitialState);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG Access, OBJECT_ATTRIBUTES *Oa, IO_STATUS_BLOCK *Iosb, LARGE_INTEGER *AllocSz, ULONG FileAttrs, ULONG Share, ULONG Disp, ULONG Opts, PVOID Ea, ULONG EaLen);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID Apc, PVOID ApcCtx, IO_STATUS_BLOCK *Iosb, PVOID Buf, ULONG Len, LARGE_INTEGER *Off, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) NTSTATUS ZwWaitForSingleObject(HANDLE Handle, BOOLEAN Alertable, LARGE_INTEGER *Timeout);
__declspec(dllimport) NTSTATUS ZwQuerySystemInformation(ULONG InfoClass, PVOID Buf, ULONG BufLen, ULONG *RetLen);
__declspec(dllimport) NTSTATUS ZwAllocateVirtualMemory(HANDLE Proc, PVOID *Base, SIZE_T ZeroBits, SIZE_T *RegionSize, ULONG AllocType, ULONG Protect);

struct _O1W_ADAPTER;
struct _O1W_DEVICE;
struct _O1W_CONTEXT;
struct _O1W_ALLOC;

typedef struct _O1W_ALLOC {
    O1W_ALLOC_PRIV     Priv;             /* +0x00..+0x5F */
    struct _O1W_ADAPTER *Adapter;
    O1W_MDL           *LockedMdl;        /* Non-null only when IoAllocateMdl + MmProbeAndLockPages used */
    uint8_t           *SysVa;            /* CPU-accessible VA mapped by BuildPagingBuffer(5) */
    BOOLEAN            PagesLocked;
    volatile BOOLEAN   Unmapping;
    volatile LONG      PinCount;
    __attribute__((aligned(16))) uint8_t UnmapReadyEvent[64];
    PVOID              PrimaryEvt0;      /* Object-Manager KEVENT* (Flags & 0x01 or 0x10) */
    PVOID              PrimaryEvt1;
} O1W_ALLOC;

typedef struct _O1W_OPEN_ALLOC {
    struct _O1W_DEVICE *Dev;
    O1W_ALLOC          *Alloc;
    ULONG               DxgkHandle;
    ULONG               CreatedFlag;
    ULONG               ReadOnlyFlag;
} O1W_OPEN_ALLOC;

typedef struct _O1W_DEVICE {
    struct _O1W_ADAPTER *Adapter;
    HANDLE              DxgkHandle;
    PVOID               Process;         /* Referenced EPROCESS* */
    ULONG               Flags;
    ULONG               DeviceStateFlags;
    PVOID               UserSharedPage;  /* Escape 0 */
    ULONG               UserSharedSize;
    uint64_t            UserCookie;
} O1W_DEVICE;

typedef struct _O1W_DMA_PRIV {
    LIST_ENTRY          Link;            /* +0x00 */
    PVOID               CmdBuf;          /* +0x10 */
    ULONG               CmdLen;          /* +0x18 */
    ULONG               StartOff;        /* +0x1C */
    ULONG               EndOff;          /* +0x20 */
    ULONG               CurOff;          /* +0x24 */
    ULONG               FenceId;         /* +0x28 */
    ULONG               NodeOrdinal;     /* +0x2C */
    PVOID               ActiveCmdPtr;    /* +0x30 (Escape 14/15) */
    ULONG               Flags;           /* +0x38 */
    ULONG               Pad3C;           /* +0x3C */
    O1W_DEVICE         *Dev;             /* +0x40 */
    struct _O1W_CONTEXT *Ctx;            /* +0x48 */
    /* +0x100..+0x12F belongs to d3d10warp.dll SubmitCommandVirtual input payload! */
} O1W_DMA_PRIV;
_Static_assert(sizeof(O1W_DMA_PRIV) <= 0x100, "O1W_DMA_PRIV header must fit before +0x100");

typedef struct _O1W_CONTEXT {
    O1W_DEVICE         *Dev;
    HANDLE              DxgkHandle;
    ULONG               NodeOrdinal;
    ULONG               Flags;
    PVOID               UserSharedPage;  /* Escape 4/5/7 */
    ULONG               UserSharedSize;
    uint64_t            UserCookie;
    uint8_t            *CmdRing;         /* Non-paged ring for SubmitCommandVirtual SyncCmds */
    ULONG               CmdRingSize;
    ULONG               CmdRingPos;
    ULONG               EvtCount;        /* Escape 5 (<= 16) */
    PVOID               StartEvts[O1W_MAX_CTX_EVENTS];
    PVOID               DoneEvts[O1W_MAX_CTX_EVENTS];
    O1W_DMA_PRIV       *ActiveDma;       /* Escape 14/15 */
    BOOLEAN             Tainted;
} O1W_CONTEXT;

typedef struct _O1W_NODE {
    LIST_ENTRY          Queue;
    O1W_DMA_PRIV       *ActiveDma;
    PVOID               WaitObj;         /* &IdleEvent or active SyncCmd->pDoneEvt */
    ULONG               NodeOrdinal;
    volatile ULONG      CompletedFence;
    volatile ULONG      PendingPreemptFence;
    volatile BOOLEAN    PreemptPending;
    __attribute__((aligned(16))) uint8_t IdleEvent[64];
} O1W_NODE;

typedef struct _O1W_ADAPTER {
    PVOID               PhysicalDeviceObject;
    DXGKRNL_INTERFACE   DxgkIf;
    DXGK_START_INFO     StartInfo;
    BOOLEAN             Started;
    BOOLEAN             Visible;
    UCHAR               BrightnessPct;
    UCHAR               CurrentModeIdx;
    ULONG               BrightnessMillinits;
    ULONG               ActivePixelFormat;
    uint64_t            TotalRamBytes;

    DXGK_DISPLAY_INFORMATION DispInfo;
    volatile uint8_t   *DpuMmio;
    volatile uint8_t   *Dsi0Mmio;
    volatile uint8_t   *Dsi1Mmio;
    uint8_t            *FbVa;
    SIZE_T              FbSize;

    ULONG               Dsi0StatusInit;
    ULONG               Dsi1StatusInit;
    ULONG               AcqPostStatus;
    ULONG               CommitCount;
    ULONG               FlipCount;
    ULONG               BlitCount;
    ULONG               SubmitCount;
    ULONG               SubmitVirtCount;
    ULONG               EscapeCount;
    ULONG               AllocCount;
    ULONG               BrightSetCount;
    ULONG               QaiCount;
    ULONG               PerfQaiCount;
    ULONG               QiCount;
    ULONG               DescCount;
    ULONG               SuppCount;
    ULONG               CofuncCount;
    ULONG               CtrlIntCount;
    ULONG               TimerTicks;
    ULONG               VSyncTicks;
    volatile ULONG      VSyncEnabled;
    LARGE_INTEGER       QpcFreq;
    uint8_t             Edid[256];

    /* Display Flip Thread & Synchronized Primary Tracking */
    KSPIN_LOCK          DispLock;
    O1W_ALLOC          *ActivePrimaryAlloc;
    LARGE_INTEGER       ActivePrimaryAddress;
    volatile BOOLEAN    PendingFlip;
    HANDLE              FlipThreadHandle;
    __attribute__((aligned(16))) uint8_t FlipWakeEvent[64];

    /* Render Scheduler Thread & Per-Node Queues */
    KSPIN_LOCK          SchedLock;
    ULONG               NodeCount;
    volatile ULONG      NextPrefNode;
    volatile BOOLEAN    StopThreads;
    volatile BOOLEAN    ResetPending;
    volatile LONG       ResetNodeOrdinal; /* -1 = all nodes */
    volatile ULONG      ResetLastAbortedFence;
    HANDLE              RenderThreadHandle;
    __attribute__((aligned(16))) uint8_t SchedWakeEvent[64];
    __attribute__((aligned(16))) uint8_t PreemptEvent[64];
    __attribute__((aligned(16))) uint8_t ResetDoneEvent[64];
    O1W_NODE            Nodes[O1W_MAX_NODES];

    /* VSync High-Resolution Timer */
    PVOID               VSyncTimer;
    __attribute__((aligned(16))) uint8_t RefreshTimer[128];
    __attribute__((aligned(16))) uint8_t RefreshDpc[128];
    BOOLEAN             TimerActive;

    /* Buffered Diagnostic Log */
    KSPIN_LOCK          LogLock;
    uint32_t            LogLen;
    char                LogBuf[O1W_LOG_CAP];
} O1W_ADAPTER;

/* ---------- List & Logger Helpers ---------- */

static inline void o1w_list_init(LIST_ENTRY *h) { h->Flink = h; h->Blink = h; }
static inline int  o1w_list_empty(const LIST_ENTRY *h) { return h->Flink == h; }
static inline void o1w_list_push_tail(LIST_ENTRY *h, LIST_ENTRY *e) {
    LIST_ENTRY *b = h->Blink; e->Flink = h; e->Blink = b; b->Flink = e; h->Blink = e;
}
static inline LIST_ENTRY *o1w_list_pop_head(LIST_ENTRY *h) {
    if (h->Flink == h) return NULL;
    LIST_ENTRY *e = h->Flink; LIST_ENTRY *n = e->Flink; h->Flink = n; n->Blink = h; e->Flink = e->Blink = NULL;
    return e;
}

static void o1d_log_char(O1W_ADAPTER *a, char c) {
    if (!a || a->LogLen + 1u >= O1W_LOG_CAP) return;
    a->LogBuf[a->LogLen++] = c;
}
static void o1d_log_str(O1W_ADAPTER *a, const char *s) {
    if (!a || !s) return;
    while (*s) o1d_log_char(a, *s++);
}
static void o1d_log_hex(O1W_ADAPTER *a, uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789abcdef";
    for (int i = (int)digits - 1; i >= 0; --i) o1d_log_char(a, hx[(v >> (i * 4)) & 0xFu]);
}
static void o1d_log_dec(O1W_ADAPTER *a, int64_t v) {
    char tmp[24]; int n = 0; uint64_t u;
    if (v < 0) { o1d_log_char(a, '-'); u = (uint64_t)(-v); } else u = (uint64_t)v;
    if (u == 0) { o1d_log_char(a, '0'); return; }
    while (u && n < 22) { tmp[n++] = (char)('0' + (u % 10ULL)); u /= 10ULL; }
    while (n > 0) o1d_log_char(a, tmp[--n]);
}
static void o1d_log_flush(O1W_ADAPTER *a) {
    if (!a || a->LogLen == 0u) return;
    static const WCHAR kLogPath[] = L"\\??\\C:\\Windows\\O1Drivers\\o1disp.log";
    UNICODE_STRING us; RtlInitUnicodeString(&us, kLogPath);
    OBJECT_ATTRIBUTES oa; o1d_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa); oa.ObjectName = &us; oa.Attributes = 0x00000240U;
    IO_STATUS_BLOCK iosb; o1d_memzero(&iosb, sizeof(iosb));
    HANDLE hFile = NULL;
    if (NT_SUCCESS(ZwCreateFile(&hFile, 0x40100080U, &oa, &iosb, NULL, 0x80U, 0x3U, 5U, 0x20U, NULL, 0U)) && hFile) {
        LARGE_INTEGER off; off.QuadPart = 0;
        (void)ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, a->LogBuf, a->LogLen, &off, NULL);
        (void)ZwClose(hFile);
    }
}

/* Forward decls for hardware flush & synchronized interrupt notification */
static inline void o1d_dpu_kick_flush(O1W_ADAPTER *a);
static void o1w_notify_interrupt(O1W_ADAPTER *a, const DXGKARGCB_NOTIFY_INTERRUPT_DATA *ni);

#endif /* !O1DISP_HOST_TEST */
#endif /* O1DISP_WDDM25_TYPES_H */
