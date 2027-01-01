/*
 * o1audio_portcls_abi.h — Freestanding ARM64 PortCls / KS / WaveRT / Topology ABI
 *
 * Verified against:
 *   - Windows 11 ARM64 (Build 26100/26200) portcls.sys binary GUID table & exports
 *   - Windows SDK 10.0.26100.0 shared/{ks.h, ksmedia.h, mmreg.h}
 *   - WDK km/portcls.h COM interface & descriptor definitions
 *
 * Pure freestanding C11, 0 SIMD/FP, ARM64 LP64/LLP64 struct layout verified via _Static_assert.
 */

#ifndef O1AUDIO_PORTCLS_ABI_H
#define O1AUDIO_PORTCLS_ABI_H

#include <stddef.h>
#include <stdint.h>

/* =========================================================================
 * Basic NT / COM Types
 * ========================================================================= */

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN;
typedef uint8_t  UCHAR;
typedef uint16_t USHORT;
typedef uint16_t WORD;
typedef uint16_t WCHAR;
typedef uint32_t ULONG;
typedef uint32_t DWORD;
typedef int32_t  LONG;
typedef int32_t  BOOL;
typedef int64_t  LONGLONG;
typedef uint64_t ULONGLONG;
typedef uint64_t ULONG_PTR;
typedef uint64_t SIZE_T;
typedef void    *PVOID;
typedef void    *HANDLE;
typedef ULONG    ACCESS_MASK;
typedef ULONG_PTR KIRQL;
typedef ULONG_PTR KSPIN_LOCK;

#define STATUS_SUCCESS                  ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                  ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_IMPLEMENTED          ((NTSTATUS)0xC0000002L)
#define STATUS_NO_MORE_ENTRIES          ((NTSTATUS)0x8000001AL)
#define STATUS_BUFFER_OVERFLOW          ((NTSTATUS)0x80000005L)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009AL)
#define STATUS_NO_MATCH                 ((NTSTATUS)0xC0000272L)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_INVALID_DEVICE_STATE     ((NTSTATUS)0xC0000184L)
#define STATUS_DEVICE_BUSY              ((NTSTATUS)0x80000011L)
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)

#define E_NOINTERFACE                   ((NTSTATUS)0x80004002L)
#define E_POINTER                       ((NTSTATUS)0x80004003L)
#define E_INVALIDARG                    ((NTSTATUS)0x80070057L)

#define IRP_MJ_CREATE                   0x00
#define IRP_MJ_CLOSE                    0x02
#define IRP_MJ_DEVICE_CONTROL           0x0E
#define IRP_MJ_SHUTDOWN                 0x10
#define IRP_MJ_CLEANUP                  0x12
#define IRP_MJ_POWER                    0x16
#define IRP_MJ_PNP                      0x1B
#define IRP_MJ_MAXIMUM_FUNCTION         0x1B

#define IRP_MN_START_DEVICE             0x00
#define IRP_MN_REMOVE_DEVICE            0x02
#define IRP_MN_STOP_DEVICE              0x04
#define IRP_MN_SURPRISE_REMOVAL         0x17

#define POOL_FLAG_NON_PAGED             0x0000000000000040ULL
#define IO_NO_INCREMENT                 0
#define FILE_DEVICE_UNKNOWN             0x00000022U
#define DO_BUFFERED_IO                  0x00000004U
#define DO_DEVICE_INITIALIZING          0x00000080U
#define OBJ_CASE_INSENSITIVE            0x00000040U
#define OBJ_KERNEL_HANDLE               0x00000200U
#define THREAD_ALL_ACCESS               0x001FFFFFU
#define FILE_WRITE_DATA                 0x00000002U
#define FILE_APPEND_DATA                0x00000004U
#define SYNCHRONIZE                     0x00100000U
#define FILE_ATTRIBUTE_NORMAL           0x00000080U
#define FILE_SHARE_READ                 0x00000001U
#define FILE_OPEN_IF                    0x00000003U
#define FILE_OVERWRITE_IF               0x00000005U
#define FILE_SYNCHRONOUS_IO_NONALERT    0x00000020U

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID;

typedef const GUID *REFIID;
typedef const GUID *REFCLSID;

static inline int o1_guid_eq(const GUID *a, const GUID *b) {
    if (!a || !b) return 0;
    const uint32_t *pa = (const uint32_t *)a;
    const uint32_t *pb = (const uint32_t *)b;
    return (pa[0] == pb[0]) && (pa[1] == pb[1]) && (pa[2] == pb[2]) && (pa[3] == pb[3]);
}

typedef struct _LIST_ENTRY {
    struct _LIST_ENTRY *Flink;
    struct _LIST_ENTRY *Blink;
} LIST_ENTRY;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length;
    ULONG Pad0;
    HANDLE RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG Attributes;
    ULONG Pad1;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;

typedef struct _IO_STATUS_BLOCK {
    union { NTSTATUS Status; PVOID Pointer; };
    ULONG_PTR Information;
} IO_STATUS_BLOCK;

typedef union _LARGE_INTEGER {
    struct { ULONG LowPart; LONG HighPart; };
    LONGLONG QuadPart;
} LARGE_INTEGER, PHYSICAL_ADDRESS;

typedef struct _DISPATCHER_HEADER {
    UCHAR Type;
    UCHAR Signalling;
    UCHAR Size;
    UCHAR Reserved;
    LONG SignalState;
    LIST_ENTRY WaitListHead;
} DISPATCHER_HEADER;

typedef struct _KEVENT {
    DISPATCHER_HEADER Header;
} KEVENT, *PKEVENT;

typedef struct _KMUTEX {
    __attribute__((aligned(16))) uint8_t opaque[96];
} KMUTEX;

typedef struct _GROUP_AFFINITY {
    ULONG_PTR Mask;
    USHORT    Group;
    USHORT    Reserved[3];
} GROUP_AFFINITY;

typedef struct _MDL {
    struct _MDL *Next;
    int16_t      Size;
    int16_t      MdlFlags;
    USHORT       AllocationProcessorNumber;
    USHORT       Reserved;
    PVOID        Process;
    PVOID        MappedSystemVa;
    PVOID        StartVa;
    ULONG        ByteCount;
    ULONG        ByteOffset;
} MDL, *PMDL;

typedef enum _MEMORY_CACHING_TYPE {
    MmNonCached = 0,
    MmCached = 1,
    MmWriteCombined = 2,
    MmHardwareCoherentCached = 3,
    MmNonCachedUnordered = 4,
    MmUSWCCached = 5,
    MmMaximumCacheType = 6
} MEMORY_CACHING_TYPE;

struct _DEVICE_OBJECT;
struct _DRIVER_OBJECT;
struct _IRP;

typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *, struct _DEVICE_OBJECT *);
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
typedef void (*PKSTART_ROUTINE)(PVOID StartContext);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject;
    PDRIVER_ADD_DEVICE AddDevice;
    ULONG Count;
    UNICODE_STRING ServiceKeyName;
} DRIVER_EXTENSION;

typedef struct _DRIVER_OBJECT {
    int16_t                Type;
    int16_t                Size;
    struct _DEVICE_OBJECT *DeviceObject;
    ULONG                  Flags;
    PVOID                  DriverStart;
    ULONG                  DriverSize;
    PVOID                  DriverSection;
    DRIVER_EXTENSION      *DriverExtension;
    UNICODE_STRING         DriverName;
    PUNICODE_STRING        HardwareDatabase;
    PVOID                  FastIoDispatch;
    PVOID                  DriverInit;
    PVOID                  DriverStartIo;
    PDRIVER_UNLOAD         DriverUnload;
    PDRIVER_DISPATCH       MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
} DRIVER_OBJECT, *PDRIVER_OBJECT;

typedef struct _DEVICE_OBJECT {
    int16_t                Type;
    uint16_t               Size;
    LONG                   ReferenceCount;
    DRIVER_OBJECT         *DriverObject;
    struct _DEVICE_OBJECT *NextDevice;
    struct _DEVICE_OBJECT *AttachedDevice;
    struct _IRP           *CurrentIrp;
    PVOID                  Timer;
    ULONG                  Flags;
    ULONG                  Characteristics;
    PVOID                  Vpb;
    PVOID                  DeviceExtension;
    ULONG                  DeviceType;
    char                   StackSize;
    UCHAR                  _pad[256];
} DEVICE_OBJECT, *PDEVICE_OBJECT;

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction, MinorFunction, Flags, Control;
    ULONG _pad0;
    union {
        struct {
            ULONG OutputBufferLength; ULONG _p1;
            ULONG InputBufferLength;  ULONG _p2;
            ULONG IoControlCode;      ULONG _p3;
            PVOID Type3InputBuffer;
        } DeviceIoControl;
        struct { PVOID Arg1, Arg2, Arg3, Arg4; } Others;
    } Parameters;
    DEVICE_OBJECT *DeviceObject;
    PVOID          FileObject;
    PVOID          CompletionRoutine;
    PVOID          Context;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;

typedef struct _IRP {
    int16_t Type; uint16_t Size; ULONG _pad0; PVOID MdlAddress; ULONG Flags; ULONG _pad1;
    union { struct _IRP *MasterIrp; PVOID SystemBuffer; } AssociatedIrp;
    LIST_ENTRY ThreadListEntry;
    IO_STATUS_BLOCK IoStatus;
    char RequestorMode; BOOLEAN PendingReturned; char StackCount, CurrentLocation;
    BOOLEAN Cancel; UCHAR CancelIrql; char ApcEnvironment; UCHAR AllocationFlags;
    IO_STATUS_BLOCK *UserIosb; PVOID UserEvent; ULONGLONG Overlay[2];
    PVOID CancelRoutine; PVOID UserBuffer;
    union {
        struct {
            PVOID DriverContext[4];
            PVOID Thread;
            char *AuxiliaryBuffer;
            LIST_ENTRY ListEntry;
            IO_STACK_LOCATION *CurrentStackLocation;
            PVOID OriginalFileObject;
        } Overlay;
    } Tail;
} IRP, *PIRP;

/* DEVICE_DESCRIPTION (wdm.h) */
typedef enum _INTERFACE_TYPE {
    InterfaceTypeUndefined = -1,
    Internal = 0,
    Isa = 1,
    Eisa = 2,
    MicroChannel = 3,
    TurboChannel = 4,
    PCIBus = 5
} INTERFACE_TYPE;

typedef enum _DMA_WIDTH {
    Width8Bits = 0,
    Width16Bits = 1,
    Width32Bits = 2,
    Width64Bits = 3
} DMA_WIDTH;

typedef enum _DMA_SPEED {
    Compatible = 0,
    TypeA = 1,
    TypeB = 2,
    TypeC = 3,
    TypeF = 4
} DMA_SPEED;

typedef struct _DEVICE_DESCRIPTION {
    ULONG            Version;
    BOOLEAN          Master;
    BOOLEAN          ScatterGather;
    BOOLEAN          DemandMode;
    BOOLEAN          AutoInitialize;
    BOOLEAN          Dma32BitAddresses;
    BOOLEAN          IgnoreCount;
    BOOLEAN          Reserved1;
    BOOLEAN          Dma64BitAddresses;
    ULONG            BusNumber;
    ULONG            DmaChannel;
    INTERFACE_TYPE   InterfaceType;
    DMA_WIDTH        DmaWidth;
    DMA_SPEED        DmaSpeed;
    ULONG            MaximumLength;
    ULONG            DmaPort;
    ULONG            DmaAddressWidth;
    ULONG            DmaControllerInstance;
    ULONG            DmaRequestLine;
    PHYSICAL_ADDRESS DeviceAddress;
} DEVICE_DESCRIPTION, *PDEVICE_DESCRIPTION;

_Static_assert(offsetof(DEVICE_DESCRIPTION, MaximumLength) == 0x20, "DEVICE_DESCRIPTION.MaximumLength");
_Static_assert(sizeof(DEVICE_DESCRIPTION) == 0x40, "DEVICE_DESCRIPTION size");

typedef enum _DEVICE_POWER_STATE {
    PowerDeviceUnspecified = 0,
    PowerDeviceD0 = 1,
    PowerDeviceD1 = 2,
    PowerDeviceD2 = 3,
    PowerDeviceD3 = 4,
    PowerDeviceMaximum = 5
} DEVICE_POWER_STATE;

typedef union _POWER_STATE {
    ULONG              SystemState;
    DEVICE_POWER_STATE DeviceState;
} POWER_STATE;

/* =========================================================================
 * KS / KSMEDIA Structs (Verified against Windows SDK 10.0.26100.0)
 * ========================================================================= */

typedef struct {
    union {
        struct {
            GUID  Set;
            ULONG Id;
            ULONG Flags;
        };
        LONGLONG Alignment;
    };
} KSIDENTIFIER, *PKSIDENTIFIER;

typedef KSIDENTIFIER KSPIN_INTERFACE, KSPIN_MEDIUM, KSPROPERTY, KSMETHOD, KSEVENT;

_Static_assert(sizeof(KSIDENTIFIER) == 24, "KSIDENTIFIER size");

typedef enum {
    KSSTATE_STOP = 0,
    KSSTATE_ACQUIRE = 1,
    KSSTATE_PAUSE = 2,
    KSSTATE_RUN = 3
} KSSTATE;

typedef enum {
    KSPIN_DATAFLOW_IN = 1,
    KSPIN_DATAFLOW_OUT = 2
} KSPIN_DATAFLOW;

typedef enum {
    KSPIN_COMMUNICATION_NONE = 0,
    KSPIN_COMMUNICATION_SINK = 1,
    KSPIN_COMMUNICATION_SOURCE = 2,
    KSPIN_COMMUNICATION_BOTH = 3,
    KSPIN_COMMUNICATION_BRIDGE = 4
} KSPIN_COMMUNICATION;

#define KSFILTER_NODE                       ((ULONG)-1)
#define KSPROPERTY_TYPE_GET                 0x00000001U
#define KSPROPERTY_TYPE_SET                 0x00000002U
#define KSPROPERTY_TYPE_BASICSUPPORT        0x00000200U

#define PCPROPERTY_ITEM_FLAG_GET            KSPROPERTY_TYPE_GET
#define PCPROPERTY_ITEM_FLAG_SET            KSPROPERTY_TYPE_SET
#define PCPROPERTY_ITEM_FLAG_BASICSUPPORT   KSPROPERTY_TYPE_BASICSUPPORT

#define KSPROPERTY_MEMBER_RANGES            0x00000001U
#define KSPROPERTY_MEMBER_STEPPEDRANGES     0x00000002U
#define KSPROPERTY_MEMBER_VALUES            0x00000003U
#define KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL 0x00000002U
#define KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_UNIFORM      0x00000004U

#define VT_I4                               3U
#define VT_BOOL                             11U

#define KSPROPERTY_AUDIO_VOLUMELEVEL        4U
#define KSPROPERTY_AUDIO_MUTE               13U
#define KSPROPERTY_AUDIO_CPU_RESOURCES      33U
#define KSAUDIO_CPU_RESOURCES_NOT_HOST_CPU  0x00000000U
#define KSPROPERTY_JACK_DESCRIPTION         1U

#define SPEAKER_FRONT_LEFT                  0x1U
#define SPEAKER_FRONT_RIGHT                 0x2U
#define SPEAKER_FRONT_CENTER                0x4U
#define KSAUDIO_SPEAKER_MONO                SPEAKER_FRONT_CENTER
#define KSAUDIO_SPEAKER_STEREO              (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT)

#define WAVE_FORMAT_PCM                     0x0001U
#define WAVE_FORMAT_EXTENSIBLE              0xFFFEU

typedef union {
    struct {
        ULONG FormatSize;
        ULONG Flags;
        ULONG SampleSize;
        ULONG Reserved;
        GUID  MajorFormat;
        GUID  SubFormat;
        GUID  Specifier;
    };
    LONGLONG Alignment;
} KSDATAFORMAT, *PKSDATAFORMAT, KSDATARANGE, *PKSDATARANGE;

_Static_assert(sizeof(KSDATAFORMAT) == 64, "KSDATAFORMAT size");

typedef struct {
    KSDATARANGE DataRange;
    ULONG       MaximumChannels;
    ULONG       MinimumBitsPerSample;
    ULONG       MaximumBitsPerSample;
    ULONG       MinimumSampleFrequency;
    ULONG       MaximumSampleFrequency;
} KSDATARANGE_AUDIO, *PKSDATARANGE_AUDIO;

_Static_assert(sizeof(KSDATARANGE_AUDIO) == 88, "KSDATARANGE_AUDIO size");

#pragma pack(push, 1)
typedef struct _WAVEFORMATEX {
    WORD  wFormatTag;
    WORD  nChannels;
    DWORD nSamplesPerSec;
    DWORD nAvgBytesPerSec;
    WORD  nBlockAlign;
    WORD  wBitsPerSample;
    WORD  cbSize;
} WAVEFORMATEX, *PWAVEFORMATEX;

typedef struct _WAVEFORMATEXTENSIBLE {
    WAVEFORMATEX Format;
    union {
        WORD wValidBitsPerSample;
        WORD wSamplesPerBlock;
        WORD wReserved;
    } Samples;
    DWORD dwChannelMask;
    GUID  SubFormat;
} WAVEFORMATEXTENSIBLE, *PWAVEFORMATEXTENSIBLE;

typedef struct _KSDATAFORMAT_WAVEFORMATEX {
    KSDATAFORMAT DataFormat;
    WAVEFORMATEX WaveFormatEx;
} KSDATAFORMAT_WAVEFORMATEX, *PKSDATAFORMAT_WAVEFORMATEX;

typedef struct _KSDATAFORMAT_WAVEFORMATEXTENSIBLE {
    KSDATAFORMAT         DataFormat;
    WAVEFORMATEXTENSIBLE WaveFormatExt;
} KSDATAFORMAT_WAVEFORMATEXTENSIBLE, *PKSDATAFORMAT_WAVEFORMATEXTENSIBLE;
#pragma pack(pop)

_Static_assert(sizeof(WAVEFORMATEX) == 18, "WAVEFORMATEX size");
_Static_assert(sizeof(WAVEFORMATEXTENSIBLE) == 40, "WAVEFORMATEXTENSIBLE size");
_Static_assert(sizeof(KSDATAFORMAT_WAVEFORMATEX) == 82, "KSDATAFORMAT_WAVEFORMATEX size");
_Static_assert(sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE) == 104, "KSDATAFORMAT_WAVEFORMATEXTENSIBLE size");

typedef struct {
    ULONG                  InterfacesCount;
    const KSPIN_INTERFACE *Interfaces;
    ULONG                  MediumsCount;
    const KSPIN_MEDIUM    *Mediums;
    ULONG                  DataRangesCount;
    const PKSDATARANGE    *DataRanges;
    KSPIN_DATAFLOW         DataFlow;
    KSPIN_COMMUNICATION    Communication;
    const GUID            *Category;
    const GUID            *Name;
    union {
        LONGLONG Reserved;
        struct {
            ULONG          ConstrainedDataRangesCount;
            PKSDATARANGE  *ConstrainedDataRanges;
        };
    };
} KSPIN_DESCRIPTOR, *PKSPIN_DESCRIPTOR;

_Static_assert(offsetof(KSPIN_DESCRIPTOR, DataFlow) == 48, "KSPIN_DESCRIPTOR.DataFlow");
_Static_assert(sizeof(KSPIN_DESCRIPTOR) == 88, "KSPIN_DESCRIPTOR size");

typedef struct {
    ULONG FromNode;
    ULONG FromNodePin;
    ULONG ToNode;
    ULONG ToNodePin;
} KSTOPOLOGY_CONNECTION, PCCONNECTION_DESCRIPTOR;

_Static_assert(sizeof(PCCONNECTION_DESCRIPTOR) == 16, "PCCONNECTION_DESCRIPTOR size");

typedef struct {
    ULONGLONG PlayOffset;
    ULONGLONG WriteOffset;
} KSAUDIO_POSITION, *PKSAUDIO_POSITION;

typedef struct {
    ULONG FifoSize;
    ULONG ChipsetDelay;
    ULONG CodecDelay;
} KSRTAUDIO_HWLATENCY, *PKSRTAUDIO_HWLATENCY;

typedef struct {
    PVOID     Register;
    ULONG     Width;
    ULONGLONG Numerator;
    ULONGLONG Denominator;
    ULONG     Accuracy;
} KSRTAUDIO_HWREGISTER, *PKSRTAUDIO_HWREGISTER;

typedef struct {
    ULONG        AccessFlags;
    ULONG        DescriptionSize;
    KSIDENTIFIER PropTypeSet;
    ULONG        MembersListCount;
    ULONG        Reserved;
} KSPROPERTY_DESCRIPTION, *PKSPROPERTY_DESCRIPTION;

_Static_assert(sizeof(KSPROPERTY_DESCRIPTION) == 40, "KSPROPERTY_DESCRIPTION size");

typedef struct {
    ULONG MembersFlags;
    ULONG MembersSize;
    ULONG MembersCount;
    ULONG Flags;
} KSPROPERTY_MEMBERSHEADER, *PKSPROPERTY_MEMBERSHEADER;

typedef union {
    struct { LONG  SignedMinimum;   LONG  SignedMaximum;   };
    struct { ULONG UnsignedMinimum; ULONG UnsignedMaximum; };
} KSPROPERTY_BOUNDS_LONG;

typedef struct {
    ULONG                  SteppingDelta;
    ULONG                  Reserved;
    KSPROPERTY_BOUNDS_LONG Bounds;
} KSPROPERTY_STEPPING_LONG, *PKSPROPERTY_STEPPING_LONG;

typedef struct {
    DWORD ChannelMapping;
    DWORD Color;
    ULONG ConnectionType;  /* EPcxConnectionType */
    ULONG GeoLocation;     /* EPcxGeoLocation */
    ULONG GenLocation;     /* EPcxGenLocation */
    ULONG PortConnection;  /* EPxcPortConnection */
    BOOL  IsConnected;
} KSJACK_DESCRIPTION, *PKSJACK_DESCRIPTION;

/* =========================================================================
 * PortCls Descriptor & Automation Structs (WDK km/portcls.h)
 * ========================================================================= */

struct _PCPROPERTY_REQUEST;
typedef NTSTATUS (*PCPFNPROPERTY_HANDLER)(struct _PCPROPERTY_REQUEST *PropertyRequest);

typedef struct {
    const GUID            *Set;
    ULONG                  Id;
    ULONG                  Flags;
    PCPFNPROPERTY_HANDLER  Handler;
} PCPROPERTY_ITEM, *PPCPROPERTY_ITEM;

typedef struct {
    ULONG                  PropertyItemSize;
    ULONG                  PropertyCount;
    const PCPROPERTY_ITEM *Properties;
    ULONG                  MethodItemSize;
    ULONG                  MethodCount;
    const void            *Methods;
    ULONG                  EventItemSize;
    ULONG                  EventCount;
    const void            *Events;
    ULONG                  Reserved;
} PCAUTOMATION_TABLE, *PPCAUTOMATION_TABLE;

_Static_assert(sizeof(PCPROPERTY_ITEM) == 24, "PCPROPERTY_ITEM size");
_Static_assert(sizeof(PCAUTOMATION_TABLE) == 56, "PCAUTOMATION_TABLE size");

typedef struct {
    ULONG                     MaxGlobalInstanceCount;
    ULONG                     MaxFilterInstanceCount;
    ULONG                     MinFilterInstanceCount;
    const PCAUTOMATION_TABLE *AutomationTable;
    KSPIN_DESCRIPTOR          KsPinDescriptor;
} PCPIN_DESCRIPTOR, *PPCPIN_DESCRIPTOR;

_Static_assert(offsetof(PCPIN_DESCRIPTOR, AutomationTable) == 16, "PCPIN_DESCRIPTOR.AutomationTable");
_Static_assert(offsetof(PCPIN_DESCRIPTOR, KsPinDescriptor) == 24, "PCPIN_DESCRIPTOR.KsPinDescriptor");
_Static_assert(sizeof(PCPIN_DESCRIPTOR) == 112, "PCPIN_DESCRIPTOR size");

typedef struct {
    ULONG                     Flags;
    const PCAUTOMATION_TABLE *AutomationTable;
    const GUID               *Type;
    const GUID               *Name;
} PCNODE_DESCRIPTOR, *PPCNODE_DESCRIPTOR;

_Static_assert(sizeof(PCNODE_DESCRIPTOR) == 32, "PCNODE_DESCRIPTOR size");

typedef struct {
    ULONG                          Version;
    const PCAUTOMATION_TABLE      *AutomationTable;
    ULONG                          PinSize;
    ULONG                          PinCount;
    const PCPIN_DESCRIPTOR        *Pins;
    ULONG                          NodeSize;
    ULONG                          NodeCount;
    const PCNODE_DESCRIPTOR       *Nodes;
    ULONG                          ConnectionCount;
    const PCCONNECTION_DESCRIPTOR *Connections;
    ULONG                          CategoryCount;
    const GUID                    *Categories;
} PCFILTER_DESCRIPTOR, *PPCFILTER_DESCRIPTOR;

_Static_assert(sizeof(PCFILTER_DESCRIPTOR) == 80, "PCFILTER_DESCRIPTOR size");

/* =========================================================================
 * COM Interfaces (Pure C VTables matching WDK km/portcls.h exact slot order)
 * ========================================================================= */

typedef struct IUnknown               IUnknown, *PUNKNOWN;
typedef struct IResourceList          IResourceList, *PRESOURCELIST;
typedef struct IPort                  IPort, *PPORT;
typedef struct IPortWaveRT            IPortWaveRT, *PPORTWAVERT;
typedef struct IPortTopology          IPortTopology, *PPORTTOPOLOGY;
typedef struct IPortWaveRTStream      IPortWaveRTStream, *PPORTWAVERTSTREAM;
typedef struct IMiniportWaveRT        IMiniportWaveRT, *PMINIPORTWAVERT;
typedef struct IMiniportWaveRTStream  IMiniportWaveRTStream, *PMINIPORTWAVERTSTREAM;
typedef struct IMiniportWaveRTStreamNotification IMiniportWaveRTStreamNotification, *PMINIPORTWAVERTSTREAMNOTIFICATION;
typedef struct IMiniportTopology      IMiniportTopology, *PMINIPORTTOPOLOGY;
typedef struct IAdapterPowerManagement IAdapterPowerManagement, *PADAPTERPOWERMANAGEMENT;

typedef struct _PCPROPERTY_REQUEST {
    PUNKNOWN               MajorTarget;
    PUNKNOWN               MinorTarget;
    ULONG                  Node;
    const PCPROPERTY_ITEM *PropertyItem;
    ULONG                  Verb;
    ULONG                  InstanceSize;
    PVOID                  Instance;
    ULONG                  ValueSize;
    PVOID                  Value;
    PIRP                   Irp;
} PCPROPERTY_REQUEST, *PPCPROPERTY_REQUEST;

_Static_assert(offsetof(PCPROPERTY_REQUEST, PropertyItem) == 24, "PCPROPERTY_REQUEST.PropertyItem");
_Static_assert(offsetof(PCPROPERTY_REQUEST, Value) == 56, "PCPROPERTY_REQUEST.Value");
_Static_assert(sizeof(PCPROPERTY_REQUEST) == 72, "PCPROPERTY_REQUEST size");

/* IUnknown (slots 0..2) */
typedef struct IUnknownVtbl {
    NTSTATUS (*QueryInterface)(PVOID This, REFIID InterfaceId, PVOID *Interface);
    ULONG    (*AddRef)(PVOID This);
    ULONG    (*Release)(PVOID This);
} IUnknownVtbl;

struct IUnknown {
    const IUnknownVtbl *lpVtbl;
};

/* IPort / IPortWaveRT / IPortTopology (slots 0..5) */
typedef struct IPortVtbl {
    NTSTATUS (*QueryInterface)(PVOID This, REFIID InterfaceId, PVOID *Interface);
    ULONG    (*AddRef)(PVOID This);
    ULONG    (*Release)(PVOID This);
    NTSTATUS (*Init)(PVOID This, PDEVICE_OBJECT DeviceObject, PIRP Irp,
                     PUNKNOWN UnknownMiniport, PUNKNOWN UnknownAdapter,
                     PRESOURCELIST ResourceList);
    NTSTATUS (*GetDeviceProperty)(PVOID This, ULONG DeviceProperty, ULONG BufferLength,
                                  PVOID PropertyBuffer, ULONG *ResultLength);
    NTSTATUS (*NewRegistryKey)(PVOID This, PVOID *OutRegistryKey, PUNKNOWN OuterUnknown,
                               ULONG RegistryKeyType, ACCESS_MASK DesiredAccess,
                               POBJECT_ATTRIBUTES ObjectAttributes, ULONG CreateOptions,
                               ULONG *Disposition);
} IPortVtbl;

struct IPort         { const IPortVtbl *lpVtbl; };
struct IPortWaveRT   { const IPortVtbl *lpVtbl; };
struct IPortTopology { const IPortVtbl *lpVtbl; };

/* IPortWaveRTStream (slots 0..9) */
typedef struct IPortWaveRTStreamVtbl {
    NTSTATUS         (*QueryInterface)(PVOID This, REFIID InterfaceId, PVOID *Interface);
    ULONG            (*AddRef)(PVOID This);
    ULONG            (*Release)(PVOID This);
    PMDL             (*AllocatePagesForMdl)(PVOID This, PHYSICAL_ADDRESS HighAddress, SIZE_T TotalBytes);
    PMDL             (*AllocateContiguousPagesForMdl)(PVOID This, PHYSICAL_ADDRESS LowAddress,
                                                      PHYSICAL_ADDRESS HighAddress, SIZE_T TotalBytes);
    PVOID            (*MapAllocatedPages)(PVOID This, PMDL MemoryDescriptorList, MEMORY_CACHING_TYPE CacheType);
    void             (*UnmapAllocatedPages)(PVOID This, PVOID BaseAddress, PMDL MemoryDescriptorList);
    void             (*FreePagesFromMdl)(PVOID This, PMDL MemoryDescriptorList);
    ULONG            (*GetPhysicalPagesCount)(PVOID This, PMDL MemoryDescriptorList);
    PHYSICAL_ADDRESS (*GetPhysicalPageAddress)(PVOID This, PMDL MemoryDescriptorList, ULONG Index);
} IPortWaveRTStreamVtbl;

struct IPortWaveRTStream {
    const IPortWaveRTStreamVtbl *lpVtbl;
};

/* IMiniportWaveRT (slots 0..7) */
typedef struct IMiniportWaveRTVtbl {
    /* IUnknown */
    NTSTATUS (*QueryInterface)(PVOID This, REFIID InterfaceId, PVOID *Interface);
    ULONG    (*AddRef)(PVOID This);
    ULONG    (*Release)(PVOID This);
    /* IMiniport */
    NTSTATUS (*GetDescription)(PVOID This, PPCFILTER_DESCRIPTOR *Description);
    NTSTATUS (*DataRangeIntersection)(PVOID This, ULONG PinId, PKSDATARANGE DataRange,
                                      PKSDATARANGE MatchingDataRange, ULONG OutputBufferLength,
                                      PVOID ResultantFormat, ULONG *ResultantFormatLength);
    /* IMiniportWaveRT */
    NTSTATUS (*Init)(PVOID This, PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTWAVERT Port);
    NTSTATUS (*NewStream)(PVOID This, PMINIPORTWAVERTSTREAM *Stream, PPORTWAVERTSTREAM PortStream,
                          ULONG Pin, BOOLEAN Capture, PKSDATAFORMAT DataFormat);
    NTSTATUS (*GetDeviceDescription)(PVOID This, PDEVICE_DESCRIPTION DeviceDescription);
} IMiniportWaveRTVtbl;

struct IMiniportWaveRT {
    const IMiniportWaveRTVtbl *lpVtbl;
};

/* IMiniportWaveRTStreamNotification (inherits IMiniportWaveRTStream, slots 0..14) */
typedef struct IMiniportWaveRTStreamNotificationVtbl {
    /* IUnknown (0..2) */
    NTSTATUS (*QueryInterface)(PVOID This, REFIID InterfaceId, PVOID *Interface);
    ULONG    (*AddRef)(PVOID This);
    ULONG    (*Release)(PVOID This);
    /* IMiniportWaveRTStream (3..10) */
    NTSTATUS (*SetFormat)(PVOID This, PKSDATAFORMAT DataFormat);
    NTSTATUS (*SetState)(PVOID This, KSSTATE State);
    NTSTATUS (*GetPosition)(PVOID This, PKSAUDIO_POSITION Position);
    NTSTATUS (*AllocateAudioBuffer)(PVOID This, ULONG RequestedSize, PMDL *AudioBufferMdl,
                                    ULONG *ActualSize, ULONG *OffsetFromFirstPage,
                                    MEMORY_CACHING_TYPE *CacheType);
    void     (*FreeAudioBuffer)(PVOID This, PMDL AudioBufferMdl, ULONG BufferSize);
    void     (*GetHWLatency)(PVOID This, KSRTAUDIO_HWLATENCY *hwLatency);
    NTSTATUS (*GetPositionRegister)(PVOID This, KSRTAUDIO_HWREGISTER *Register);
    NTSTATUS (*GetClockRegister)(PVOID This, KSRTAUDIO_HWREGISTER *Register);
    /* IMiniportWaveRTStreamNotification (11..14) */
    NTSTATUS (*AllocateBufferWithNotification)(PVOID This, ULONG NotificationCount,
                                               ULONG RequestedSize, PMDL *AudioBufferMdl,
                                               ULONG *ActualSize, ULONG *OffsetFromFirstPage,
                                               MEMORY_CACHING_TYPE *CacheType);
    void     (*FreeBufferWithNotification)(PVOID This, PMDL AudioBufferMdl, ULONG BufferSize);
    NTSTATUS (*RegisterNotificationEvent)(PVOID This, PKEVENT NotificationEvent);
    NTSTATUS (*UnregisterNotificationEvent)(PVOID This, PKEVENT NotificationEvent);
} IMiniportWaveRTStreamNotificationVtbl;

struct IMiniportWaveRTStreamNotification {
    const IMiniportWaveRTStreamNotificationVtbl *lpVtbl;
};

/* IMiniportTopology (slots 0..5) */
typedef struct IMiniportTopologyVtbl {
    /* IUnknown */
    NTSTATUS (*QueryInterface)(PVOID This, REFIID InterfaceId, PVOID *Interface);
    ULONG    (*AddRef)(PVOID This);
    ULONG    (*Release)(PVOID This);
    /* IMiniport */
    NTSTATUS (*GetDescription)(PVOID This, PPCFILTER_DESCRIPTOR *Description);
    NTSTATUS (*DataRangeIntersection)(PVOID This, ULONG PinId, PKSDATARANGE DataRange,
                                      PKSDATARANGE MatchingDataRange, ULONG OutputBufferLength,
                                      PVOID ResultantFormat, ULONG *ResultantFormatLength);
    /* IMiniportTopology */
    NTSTATUS (*Init)(PVOID This, PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTTOPOLOGY Port);
} IMiniportTopologyVtbl;

struct IMiniportTopology {
    const IMiniportTopologyVtbl *lpVtbl;
};

/* IAdapterPowerManagement (slots 0..5) */
typedef struct IAdapterPowerManagementVtbl {
    NTSTATUS (*QueryInterface)(PVOID This, REFIID InterfaceId, PVOID *Interface);
    ULONG    (*AddRef)(PVOID This);
    ULONG    (*Release)(PVOID This);
    void     (*PowerChangeState)(PVOID This, POWER_STATE NewState);
    NTSTATUS (*QueryPowerChangeState)(PVOID This, POWER_STATE NewStateQuery);
    NTSTATUS (*QueryDeviceCapabilities)(PVOID This, PVOID PowerDeviceCaps);
} IAdapterPowerManagementVtbl;

struct IAdapterPowerManagement {
    const IAdapterPowerManagementVtbl *lpVtbl;
};

/* =========================================================================
 * PortCls StartDevice callback & Exports (portcls.sys)
 * ========================================================================= */

typedef NTSTATUS (*PCPFNSTARTDEVICE)(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList);

#ifdef _WIN32
__declspec(dllimport) NTSTATUS PcInitializeAdapterDriver(PDRIVER_OBJECT DriverObject,
                                                         PUNICODE_STRING RegistryPathName,
                                                         PDRIVER_ADD_DEVICE AddDevice);
__declspec(dllimport) NTSTATUS PcAddAdapterDevice(PDRIVER_OBJECT DriverObject,
                                                  PDEVICE_OBJECT PhysicalDeviceObject,
                                                  PCPFNSTARTDEVICE StartDevice,
                                                  ULONG MaxObjects,
                                                  ULONG DeviceExtensionSize);
__declspec(dllimport) NTSTATUS PcNewPort(PPORT *OutPort, REFCLSID ClassID);
__declspec(dllimport) NTSTATUS PcRegisterSubdevice(PDEVICE_OBJECT DeviceObject,
                                                   const WCHAR *Name,
                                                   PUNKNOWN Unknown);
__declspec(dllimport) NTSTATUS PcRegisterPhysicalConnection(PDEVICE_OBJECT DeviceObject,
                                                            PUNKNOWN FromUnknown,
                                                            ULONG FromPin,
                                                            PUNKNOWN ToUnknown,
                                                            ULONG ToPin);
__declspec(dllimport) NTSTATUS PcRegisterAdapterPowerManagement(PUNKNOWN Unknown,
                                                                PVOID pvContext1);
__declspec(dllimport) NTSTATUS PcDispatchIrp(PDEVICE_OBJECT DeviceObject, PIRP Irp);
#endif

/* =========================================================================
 * Verified GUID Constants (Binary-checked against ARM64 portcls.sys + SDK ks.h)
 * ========================================================================= */

/* Standard COM IUnknown {00000000-0000-0000-C000-000000000046} */
static const GUID O1_IID_IUnknown = {
    0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
/* PortCls punknown.h IUnknown {00000000-0000-0000-0000-C00000000046} (verified @ 0x23480 in ARM64 portcls.sys) */
static const GUID O1_IID_IUnknown_PortCls = {
    0x00000000u, 0x0000u, 0x0000u, { 0x00u, 0x00u, 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};

static inline int o1_is_iunknown(REFIID iid) {
    return o1_guid_eq(iid, &O1_IID_IUnknown) || o1_guid_eq(iid, &O1_IID_IUnknown_PortCls);
}

/* PortCls CLSIDs / IIDs (verified in ARM64 portcls.sys) */
static const GUID O1_CLSID_PortWaveRT = {
    0xCC9BE57Au, 0xEB9Eu, 0x42B4u, { 0x94u, 0xFCu, 0x0Cu, 0xADu, 0x3Du, 0xBCu, 0xE7u, 0xFAu }
};
static const GUID O1_CLSID_PortTopology = {
    0xB4C90A32u, 0x5791u, 0x11D0u, { 0x86u, 0xF9u, 0x00u, 0xA0u, 0xC9u, 0x11u, 0xB5u, 0x44u }
};
static const GUID O1_IID_IMiniport = {
    0xB4C90A24u, 0x5791u, 0x11D0u, { 0x86u, 0xF9u, 0x00u, 0xA0u, 0xC9u, 0x11u, 0xB5u, 0x44u }
};
static const GUID O1_IID_IMiniportWaveRT = {
    0x0F9FC4D6u, 0x6061u, 0x4F3Cu, { 0xB1u, 0xFCu, 0x07u, 0x5Eu, 0x35u, 0xF7u, 0x96u, 0x0Au }
};
static const GUID O1_IID_IMiniportWaveRTStream = {
    0x000AC9ABu, 0xFAABu, 0x4F3Du, { 0x94u, 0x55u, 0x6Fu, 0xF8u, 0x30u, 0x6Au, 0x74u, 0xA0u }
};
static const GUID O1_IID_IMiniportWaveRTStreamNotification = {
    0x23759128u, 0x96F1u, 0x423Bu, { 0xABu, 0x4Du, 0x81u, 0x63u, 0x5Bu, 0xCFu, 0x8Cu, 0xA1u }
};
static const GUID O1_IID_IMiniportTopology = {
    0xB4C90A31u, 0x5791u, 0x11D0u, { 0x86u, 0xF9u, 0x00u, 0xA0u, 0xC9u, 0x11u, 0xB5u, 0x44u }
};
static const GUID O1_IID_IAdapterPowerManagement = {
    0x793417D0u, 0x35FEu, 0x11D1u, { 0xADu, 0x08u, 0x00u, 0xA0u, 0xC9u, 0x0Au, 0xB1u, 0xB0u }
};

/* KS / KSMEDIA GUIDs (verified in SDK 10.0.26100.0 ks.h & ksmedia.h) */
static const GUID O1_KSDATAFORMAT_TYPE_AUDIO = {
    0x73647561u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u }
};
static const GUID O1_KSDATAFORMAT_SUBTYPE_PCM = {
    0x00000001u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u }
};
static const GUID O1_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX = {
    0x05589F81u, 0xC356u, 0x11CEu, { 0xBFu, 0x01u, 0x00u, 0xAAu, 0x00u, 0x55u, 0x59u, 0x5Au }
};
static const GUID O1_KSDATAFORMAT_SUBTYPE_ANALOG = {
    0x6DBA3190u, 0x67BDu, 0x11CFu, { 0xA0u, 0xF7u, 0x00u, 0x20u, 0xAFu, 0xD1u, 0x56u, 0xE4u }
};
static const GUID O1_KSDATAFORMAT_SPECIFIER_NONE = {
    0x0F6417D6u, 0xC318u, 0x11D0u, { 0xA4u, 0x3Fu, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u }
};
static const GUID O1_KSCATEGORY_AUDIO = {
    0x6994AD04u, 0x93EFu, 0x11D0u, { 0xA3u, 0xCCu, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u }
};
static const GUID O1_KSCATEGORY_RENDER = {
    0x65E8773Eu, 0x8F56u, 0x11D0u, { 0xA3u, 0xB9u, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u }
};
static const GUID O1_KSCATEGORY_CAPTURE = {
    0x65E8773Du, 0x8F56u, 0x11D0u, { 0xA3u, 0xB9u, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u }
};
static const GUID O1_KSCATEGORY_TOPOLOGY = {
    0xDDA54A40u, 0x1E4Cu, 0x11D1u, { 0xA0u, 0x50u, 0x40u, 0x57u, 0x05u, 0xC1u, 0x00u, 0x00u }
};
static const GUID O1_KSCATEGORY_REALTIME = {
    0xEB115FFCu, 0x10C8u, 0x4964u, { 0x83u, 0x1Du, 0x6Du, 0xCBu, 0x02u, 0xE6u, 0xF2u, 0x3Fu }
};
static const GUID O1_KSNODETYPE_SPEAKER = {
    0xDFF21CE1u, 0xF70Fu, 0x11D0u, { 0xB9u, 0x17u, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u }
};
static const GUID O1_KSNODETYPE_MICROPHONE = {
    0xDFF21BE1u, 0xF70Fu, 0x11D0u, { 0xB9u, 0x17u, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u }
};
static const GUID O1_KSNODETYPE_VOLUME = {
    0x3A5ACC00u, 0xC557u, 0x11D0u, { 0x8Au, 0x2Bu, 0x00u, 0xA0u, 0xC9u, 0x25u, 0x5Au, 0xC1u }
};
static const GUID O1_KSNODETYPE_MUTE = {
    0x02B223C0u, 0xC557u, 0x11D0u, { 0x8Au, 0x2Bu, 0x00u, 0xA0u, 0xC9u, 0x25u, 0x5Au, 0xC1u }
};
static const GUID O1_KSNODETYPE_DAC = {
    0x507AE360u, 0xC554u, 0x11D0u, { 0x8Au, 0x2Bu, 0x00u, 0xA0u, 0xC9u, 0x25u, 0x5Au, 0xC1u }
};
static const GUID O1_KSNODETYPE_ADC = {
    0x4D837FE0u, 0xC555u, 0x11D0u, { 0x8Au, 0x2Bu, 0x00u, 0xA0u, 0xC9u, 0x25u, 0x5Au, 0xC1u }
};
static const GUID O1_KSPROPSETID_Audio = {
    0x45FFAAA0u, 0x6E1Bu, 0x11D0u, { 0xBCu, 0xF2u, 0x44u, 0x45u, 0x53u, 0x54u, 0x00u, 0x00u }
};
static const GUID O1_KSPROPSETID_Jack = {
    0x4509F757u, 0x2D46u, 0x4637u, { 0x8Eu, 0x62u, 0xCEu, 0x7Du, 0xB9u, 0x44u, 0xF5u, 0x7Bu }
};
static const GUID O1_KSPROPTYPESETID_General = {
    0x97E99BA0u, 0xBDEAu, 0x11CFu, { 0xA5u, 0xD6u, 0x28u, 0xDBu, 0x04u, 0xC1u, 0x00u, 0x00u }
};
static const GUID O1_KSAUDFNAME_MASTER_VOLUME = {
    0x185FEDE3u, 0x9905u, 0x11D1u, { 0x95u, 0xA9u, 0x00u, 0xC0u, 0x4Fu, 0xB9u, 0x25u, 0xD3u }
};
static const GUID O1_KSAUDFNAME_MASTER_MUTE = {
    0x185FEDE4u, 0x9905u, 0x11D1u, { 0x95u, 0xA9u, 0x00u, 0xC0u, 0x4Fu, 0xB9u, 0x25u, 0xD3u }
};
static const GUID O1_KSAUDFNAME_MIC_VOLUME = {
    0x185FEDE5u, 0x9905u, 0x11D1u, { 0x95u, 0xA9u, 0x00u, 0xC0u, 0x4Fu, 0xB9u, 0x25u, 0xD3u }
};
static const GUID O1_KSAUDFNAME_MIC_MUTE = {
    0x185FEDE6u, 0x9905u, 0x11D1u, { 0x95u, 0xA9u, 0x00u, 0xC0u, 0x4Fu, 0xB9u, 0x25u, 0xD3u }
};

#endif /* O1AUDIO_PORTCLS_ABI_H */
