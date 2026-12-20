/*
 * o1touch.c — Xiaomi 15S Pro (dijun / XRING O1) Synaptics S3910 SPI9 Touch Screen
 * Pure WDM HID Minidriver for Windows 11 ARM64 (Build 26100)
 *
 * Hardware bring-up path (verified on dijun):
 *   - SPMI Ch1 SID 0xF (0xE0001000): MLDO1 1.80V + HLDO7 3.30V
 *   - FF-A xsp1 (0x8001) + EL3 SMC 0xC3002C00 (affinity-pinned to CPU 0):
 *     SPI9 pinctrl (GPIO 67..70, 74, 76), secure clocks, LPIS reset deassert
 *   - LPIS HWLOCK (0xE1500000) + DW-APB-SSI SPI9 (0xE1507000) + DW-GPIO2 (0xE000C100)
 *   - Synaptics TCM v1: IDENTIFY -> APP_INFO -> GET_CONFIG -> disable 0xC0 -> enable 0x11
 *   - Curved-edge palm/grip rejection + 10-point Windows 11 HID Touch Screen reports
 */

#include <stddef.h>
#include <stdint.h>

/* ---------- Minimal ARM64 Windows Kernel / HIDClass ABI ---------- */

typedef int32_t NTSTATUS;
typedef uint8_t BOOLEAN;
typedef uint8_t UCHAR;
typedef uint16_t USHORT;
typedef uint16_t WCHAR;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef uint64_t ULONG_PTR;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef uint64_t KAFFINITY;
typedef void *PVOID;
typedef void *HANDLE;
typedef UCHAR KIRQL;
typedef ULONG_PTR KSPIN_LOCK;

#define STATUS_SUCCESS              ((NTSTATUS)0x00000000)
#define STATUS_PENDING              ((NTSTATUS)0x00000103)
#define STATUS_UNSUCCESSFUL         ((NTSTATUS)0xC0000001)
#define STATUS_NOT_IMPLEMENTED      ((NTSTATUS)0xC0000002)
#define STATUS_INVALID_PARAMETER    ((NTSTATUS)0xC000000D)
#define STATUS_NO_SUCH_DEVICE       ((NTSTATUS)0xC000000E)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)
#define STATUS_BUFFER_TOO_SMALL     ((NTSTATUS)0xC0000023)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_NOT_SUPPORTED        ((NTSTATUS)0xC00000BB)
#define STATUS_CANCELLED            ((NTSTATUS)0xC0000120)
#define NT_SUCCESS(s)               ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE               0x00
#define IRP_MJ_CLOSE                0x02
#define IRP_MJ_DEVICE_CONTROL       0x0E
#define IRP_MJ_INTERNAL_DEVICE_CONTROL 0x0F
#define IRP_MJ_SHUTDOWN             0x10
#define IRP_MJ_POWER                0x16
#define IRP_MJ_SYSTEM_CONTROL       0x17
#define IRP_MJ_PNP                  0x1B
#define IRP_MJ_MAXIMUM_FUNCTION     0x1B

#define IRP_MN_START_DEVICE         0x00
#define IRP_MN_QUERY_REMOVE_DEVICE  0x01
#define IRP_MN_REMOVE_DEVICE        0x02
#define IRP_MN_CANCEL_REMOVE_DEVICE 0x03
#define IRP_MN_STOP_DEVICE          0x04
#define IRP_MN_QUERY_STOP_DEVICE    0x05
#define IRP_MN_CANCEL_STOP_DEVICE   0x06
#define IRP_MN_SURPRISE_REMOVAL     0x17

#define DO_DEVICE_INITIALIZING      0x00000080u
#define DO_POWER_PAGABLE            0x00002000u

#define POOL_FLAG_NON_PAGED         0x0000000000000040ULL
#define IO_NO_INCREMENT             0
#define IO_KEYBOARD_INCREMENT       6

#define IOCTL_HID_GET_DEVICE_DESCRIPTOR     0x000B0003u
#define IOCTL_HID_GET_REPORT_DESCRIPTOR     0x000B0007u
#define IOCTL_HID_READ_REPORT               0x000B000Bu
#define IOCTL_HID_WRITE_REPORT              0x000B000Fu
#define IOCTL_HID_GET_STRING                0x000B0013u
#define IOCTL_HID_ACTIVATE_DEVICE           0x000B001Fu
#define IOCTL_HID_DEACTIVATE_DEVICE         0x000B0023u
#define IOCTL_HID_GET_DEVICE_ATTRIBUTES     0x000B0027u
#define IOCTL_HID_SET_FEATURE               0x000B0191u
#define IOCTL_HID_GET_FEATURE               0x000B0192u
#define IOCTL_HID_SET_OUTPUT_REPORT         0x000B0195u
#define IOCTL_HID_GET_INPUT_REPORT          0x000B01A2u
#define IOCTL_HID_GET_INDEXED_STRING        0x000B01E2u

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length;
    HANDLE RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

typedef struct _LIST_ENTRY {
    struct _LIST_ENTRY *Flink;
    struct _LIST_ENTRY *Blink;
} LIST_ENTRY;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
} IO_STATUS_BLOCK;

typedef struct _GROUP_AFFINITY {
    KAFFINITY Mask;
    USHORT Group;
    USHORT Reserved[3];
} GROUP_AFFINITY;

typedef struct _KEVENT {
    UCHAR Opaque[24];
} KEVENT;

typedef struct _DEVICE_OBJECT DEVICE_OBJECT;
typedef struct _DRIVER_OBJECT DRIVER_OBJECT;
typedef struct _IRP IRP;

typedef struct _DRIVER_EXTENSION {
    DRIVER_OBJECT *DriverObject;
    NTSTATUS (*AddDevice)(DRIVER_OBJECT *, DEVICE_OBJECT *);
    ULONG Count;
    UNICODE_STRING ServiceKeyName;
} DRIVER_EXTENSION;

struct _DRIVER_OBJECT {
    short Type;
    short Size;
    DEVICE_OBJECT *DeviceObject;
    ULONG Flags;
    PVOID DriverStart;
    ULONG DriverSize;
    PVOID DriverSection;
    DRIVER_EXTENSION *DriverExtension; /* +0x30 (48) */
    UNICODE_STRING DriverName;         /* +0x38 */
    PUNICODE_STRING HardwareDatabase;  /* +0x48 */
    PVOID FastIoDispatch;              /* +0x50 */
    PVOID DriverInit;                  /* +0x58 */
    PVOID DriverStartIo;               /* +0x60 */
    void (*DriverUnload)(DRIVER_OBJECT *); /* +0x68 (104) */
    NTSTATUS (*MajorFunction[28])(DEVICE_OBJECT *, IRP *); /* +0x70 (112) */
};

struct _DEVICE_OBJECT {
    short Type;
    USHORT Size;
    int32_t ReferenceCount;
    DRIVER_OBJECT *DriverObject;
    DEVICE_OBJECT *NextDevice;
    DEVICE_OBJECT *AttachedDevice;
    IRP *CurrentIrp;
    PVOID Timer;
    ULONG Flags;                       /* +0x30 (48) */
    ULONG Characteristics;
    PVOID Vpb;
    PVOID DeviceExtension;             /* +0x40 (64) */
    ULONG DeviceType;
    char StackSize;                    /* +0x4C (76) */
};

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;               /* +0x00 */
    UCHAR MinorFunction;               /* +0x01 */
    UCHAR Flags;                       /* +0x02 */
    UCHAR Control;                     /* +0x03 */
    ULONG Pad0;                        /* +0x04 */
    union {
        struct {
            ULONG OutputBufferLength;  /* +0x08 */
            ULONG Pad1;
            ULONG InputBufferLength;   /* +0x10 */
            ULONG Pad2;
            ULONG IoControlCode;       /* +0x18 */
            ULONG Pad3;
            PVOID Type3InputBuffer;    /* +0x20 */
        } DeviceIoControl;
        struct {
            ULONG_PTR Arg1;
            ULONG_PTR Arg2;
            ULONG_PTR Arg3;
            ULONG_PTR Arg4;
        } Others;
    } Parameters;
    DEVICE_OBJECT *DeviceObject;       /* +0x28 */
    PVOID FileObject;                  /* +0x30 */
    NTSTATUS (*CompletionRoutine)(DEVICE_OBJECT *, IRP *, PVOID); /* +0x38 */
    PVOID Context;                     /* +0x40 */
} IO_STACK_LOCATION;

struct _IRP {
    short Type;
    USHORT Size;
    ULONG Pad0;
    PVOID MdlAddress;                  /* +0x08 */
    ULONG Flags;                       /* +0x10 */
    ULONG Pad1;
    PVOID SystemBuffer;                /* +0x18 */
    LIST_ENTRY ThreadListEntry;        /* +0x20 */
    IO_STATUS_BLOCK IoStatus;          /* +0x30 (48) */
    char RequestorMode;                /* +0x40 */
    BOOLEAN PendingReturned;           /* +0x41 */
    char StackCount;                   /* +0x42 */
    char CurrentLocation;              /* +0x43 */
    BOOLEAN Cancel;                    /* +0x44 */
    KIRQL CancelIrql;                  /* +0x45 */
    UCHAR ApcEnvironment;              /* +0x46 */
    UCHAR AllocationFlags;             /* +0x47 */
    PVOID UserIosb;                    /* +0x48 */
    PVOID UserEvent;                   /* +0x50 */
    ULONG_PTR Overlay[2];              /* +0x58 */
    void (*CancelRoutine)(DEVICE_OBJECT *, IRP *); /* +0x68 (104) */
    PVOID UserBuffer;                  /* +0x70 (112) */
    union {
        struct {
            ULONG_PTR DriverContext[4];/* +0x78 */
            PVOID Thread;              /* +0x98 */
            PVOID AuxiliaryBuffer;     /* +0xA0 */
            LIST_ENTRY ListEntry;      /* +0xA8 */
            IO_STACK_LOCATION *CurrentStackLocation; /* +0xB8 (184) */
        } Overlay;
    } Tail;
};

typedef struct _HID_MINIDRIVER_REGISTRATION {
    ULONG Revision;                    /* +0x00 = 1 */
    BOOLEAN DevicesArePolled;          /* +0x04 = 0 */
    UCHAR Pad[3];
    DRIVER_OBJECT *DriverObject;       /* +0x08 */
    PUNICODE_STRING RegistryPath;      /* +0x10 */
    ULONG DeviceExtensionSize;         /* +0x18 */
    ULONG Pad2;
} HID_MINIDRIVER_REGISTRATION;

typedef struct _HID_DEVICE_EXTENSION {
    DEVICE_OBJECT *PhysicalDeviceObject; /* +0x00 */
    DEVICE_OBJECT *NextDeviceObject;     /* +0x08 */
    PVOID MiniDeviceExtension;           /* +0x10 */
} HID_DEVICE_EXTENSION;

typedef struct _HID_DEVICE_ATTRIBUTES {
    ULONG Size;
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
    USHORT Reserved[11];
} HID_DEVICE_ATTRIBUTES;

typedef struct _HID_XFER_PACKET {
    UCHAR *reportBuffer;               /* +0x00 */
    ULONG reportBufferLen;             /* +0x08 */
    UCHAR reportId;                    /* +0x0C */
    UCHAR Pad[3];
} HID_XFER_PACKET;

#pragma pack(push, 1)
typedef struct _HID_DESCRIPTOR {
    UCHAR bLength;
    UCHAR bDescriptorType;
    USHORT bcdHID;
    UCHAR bCountry;
    UCHAR bNumDescriptors;
    UCHAR bReportType;
    USHORT wReportLength;
} HID_DESCRIPTOR;
#pragma pack(pop)

typedef struct _KEY_VALUE_PARTIAL_INFORMATION {
    ULONG TitleIndex;
    ULONG Type;
    ULONG DataLength;
    UCHAR Data[1];
} KEY_VALUE_PARTIAL_INFORMATION;

_Static_assert(offsetof(DRIVER_OBJECT, DriverExtension) == 0x30, "DriverExtension offset");
_Static_assert(offsetof(DRIVER_OBJECT, DriverUnload) == 0x68, "DriverUnload offset");
_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction) == 0x70, "MajorFunction offset");
_Static_assert(offsetof(DEVICE_OBJECT, Flags) == 0x30, "DO Flags offset");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DeviceExtension offset");
_Static_assert(offsetof(IRP, IoStatus) == 0x30, "IRP IoStatus offset");
_Static_assert(offsetof(IRP, CancelRoutine) == 0x68, "IRP CancelRoutine offset");
_Static_assert(offsetof(IRP, UserBuffer) == 0x70, "IRP UserBuffer offset");
_Static_assert(offsetof(IRP, Tail.Overlay.CurrentStackLocation) == 0xB8, "IRP IoStack offset");
_Static_assert(sizeof(IO_STACK_LOCATION) == 72, "IO_STACK_LOCATION size");
_Static_assert(sizeof(HID_MINIDRIVER_REGISTRATION) == 32, "HID_MINIDRIVER_REGISTRATION size");
_Static_assert(sizeof(HID_DEVICE_ATTRIBUTES) == 32, "HID_DEVICE_ATTRIBUTES size");
_Static_assert(sizeof(HID_DESCRIPTOR) == 9, "HID_DESCRIPTOR size");
_Static_assert(offsetof(HID_XFER_PACKET, reportBufferLen) == 8, "HID_XFER_PACKET len offset");
_Static_assert(offsetof(HID_XFER_PACKET, reportId) == 12, "HID_XFER_PACKET id offset");

/* ---------- Kernel & HIDClass Imports ---------- */

#ifndef O1TOUCH_HOST_TEST
__declspec(dllimport) NTSTATUS HidRegisterMinidriver(HID_MINIDRIVER_REGISTRATION *Reg);

__declspec(dllimport) PVOID ExAllocatePool2(ULONGLONG Flags, size_t NumberOfBytes, ULONG Tag);
__declspec(dllimport) void ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) void KeInitializeSpinLock(KSPIN_LOCK *Lock);
__declspec(dllimport) KIRQL KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *Lock);
__declspec(dllimport) void KeReleaseSpinLock(KSPIN_LOCK *Lock, KIRQL NewIrql);
__declspec(dllimport) void KeInitializeEvent(KEVENT *Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, char WaitMode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) void KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) void KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) LONGLONG KeQueryPerformanceCounter(LONGLONG *PerformanceFrequency);
__declspec(dllimport) PVOID MmMapIoSpace(LONGLONG PhysicalAddress, size_t NumberOfBytes, ULONG CacheType);
__declspec(dllimport) void MmUnmapIoSpace(PVOID BaseAddress, size_t NumberOfBytes);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInformation);
__declspec(dllimport) void ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) NTSTATUS ZwOpenKey(HANDLE *KeyHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes);
__declspec(dllimport) NTSTATUS ZwQueryValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG KeyValueInformationClass, PVOID KeyValueInformation, ULONG Length, ULONG *ResultLength);
__declspec(dllimport) void RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) KEVENT *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) NTSTATUS IofCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) void PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) NTSTATUS PoCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void IoReleaseCancelSpinLock(KIRQL Irql);
#endif

/* ---------- Freestanding memory helpers ---------- */

static void o1_memzero(void *dst, size_t n)
{
    volatile UCHAR *p = (volatile UCHAR *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

static void o1_memcpy(void *dst, const void *src, size_t n)
{
    UCHAR *d = (UCHAR *)dst;
    const UCHAR *s = (const UCHAR *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

#ifndef O1TOUCH_HOST_TEST
void *memcpy(void *dst, const void *src, size_t n)
{
    volatile UCHAR *d = (volatile UCHAR *)dst;
    const volatile UCHAR *s = (const volatile UCHAR *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

void *memset(void *dst, int v, size_t n)
{
    volatile UCHAR *d = (volatile UCHAR *)dst;
    for (size_t i = 0; i < n; ++i) d[i] = (UCHAR)v;
    return dst;
}
#endif

/* ---------- Windows 11 10-Point Touch Screen HID Report Descriptor ---------- */

/*
 * Input Report ID 1 (64 bytes total):
 *   Byte 0      : Report ID = 1
 *   Bytes 1..60 : 10 finger collections x 6 bytes each:
 *                   byte +0: bit0=Tip Switch, bit1=Confidence, bits2..7=padding(0)
 *                   byte +1: Contact Identifier (0..255)
 *                   bytes +2..3: X (uint16 LE, 0..32767, physical 0..695 = 69.5mm)
 *                   bytes +4..5: Y (uint16 LE, 0..32767, physical 0..1545 = 154.5mm)
 *   Bytes 61..62: Scan Time (uint16 LE, 100us units, 0..65535)
 *   Byte 63     : Contact Count (uint8, 0..10)
 *
 * Feature Report ID 2 (2 bytes total):
 *   Byte 0      : Report ID = 2
 *   Byte 1      : Contact Count Maximum (uint8, 10)
 */

#define O1_HID_REPORT_ID_TOUCH      1u
#define O1_HID_REPORT_ID_MAXCOUNT   2u
#define O1_HID_MAX_CONTACTS         10u
#define O1_HID_INPUT_REPORT_BYTES   64u
#define O1_HID_FEATURE_REPORT_BYTES 2u

#define FINGER_COLLECTION_BYTES \
    0x05, 0x0D,                   /* Usage Page (Digitizers) */ \
    0x09, 0x22,                   /* Usage (Finger) */ \
    0xA1, 0x02,                   /* Collection (Logical) */ \
    0x09, 0x42,                   /*   Usage (Tip Switch) */ \
    0x09, 0x47,                   /*   Usage (Confidence) */ \
    0x15, 0x00,                   /*   Logical Minimum (0) */ \
    0x25, 0x01,                   /*   Logical Maximum (1) */ \
    0x75, 0x01,                   /*   Report Size (1) */ \
    0x95, 0x02,                   /*   Report Count (2) */ \
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */ \
    0x75, 0x06,                   /*   Report Size (6) */ \
    0x95, 0x01,                   /*   Report Count (1) */ \
    0x81, 0x03,                   /*   Input (Const,Var,Abs) */ \
    0x09, 0x51,                   /*   Usage (Contact Identifier) */ \
    0x75, 0x08,                   /*   Report Size (8) */ \
    0x95, 0x01,                   /*   Report Count (1) */ \
    0x26, 0xFF, 0x00,             /*   Logical Maximum (255) */ \
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */ \
    0x05, 0x01,                   /*   Usage Page (Generic Desktop) */ \
    0x09, 0x30,                   /*   Usage (X) */ \
    0x75, 0x10,                   /*   Report Size (16) */ \
    0x95, 0x01,                   /*   Report Count (1) */ \
    0x15, 0x00,                   /*   Logical Minimum (0) */ \
    0x26, 0xFF, 0x7F,             /*   Logical Maximum (32767) */ \
    0x55, 0x0E,                   /*   Unit Exponent (-2 -> 0.01 cm = 0.1 mm) */ \
    0x65, 0x11,                   /*   Unit (SI Lin: cm) */ \
    0x35, 0x00,                   /*   Physical Minimum (0) */ \
    0x46, 0xB7, 0x02,             /*   Physical Maximum (695 = 69.5 mm) */ \
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */ \
    0x09, 0x31,                   /*   Usage (Y) */ \
    0x46, 0x09, 0x06,             /*   Physical Maximum (1545 = 154.5 mm) */ \
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */ \
    0x55, 0x00,                   /*   Unit Exponent (0) */ \
    0x65, 0x00,                   /*   Unit (None) */ \
    0x45, 0x00,                   /*   Physical Maximum (0) */ \
    0xC0                          /* End Collection */

static const UCHAR g_o1touch_report_desc[] = {
    0x05, 0x0D,                   /* Usage Page (Digitizers) */
    0x09, 0x04,                   /* Usage (Touch Screen) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, O1_HID_REPORT_ID_TOUCH, /*   Report ID (1) */
    FINGER_COLLECTION_BYTES,      /*   Finger 0 */
    FINGER_COLLECTION_BYTES,      /*   Finger 1 */
    FINGER_COLLECTION_BYTES,      /*   Finger 2 */
    FINGER_COLLECTION_BYTES,      /*   Finger 3 */
    FINGER_COLLECTION_BYTES,      /*   Finger 4 */
    FINGER_COLLECTION_BYTES,      /*   Finger 5 */
    FINGER_COLLECTION_BYTES,      /*   Finger 6 */
    FINGER_COLLECTION_BYTES,      /*   Finger 7 */
    FINGER_COLLECTION_BYTES,      /*   Finger 8 */
    FINGER_COLLECTION_BYTES,      /*   Finger 9 */
    0x05, 0x0D,                   /*   Usage Page (Digitizers) */
    0x09, 0x56,                   /*   Usage (Scan Time) */
    0x15, 0x00,                   /*   Logical Minimum (0) */
    0x27, 0xFF, 0xFF, 0x00, 0x00, /*   Logical Maximum (65535) */
    0x55, 0x0C,                   /*   Unit Exponent (-4 -> 100 us) */ \
    0x66, 0x01, 0x10,             /*   Unit (SI Lin: Time s) */ \
    0x75, 0x10,                   /*   Report Size (16) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */
    0x55, 0x00,                   /*   Unit Exponent (0) */
    0x65, 0x00,                   /*   Unit (None) */
    0x09, 0x54,                   /*   Usage (Contact Count) */
    0x15, 0x00,                   /*   Logical Minimum (0) */
    0x25, 0x0A,                   /*   Logical Maximum (10) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */
    0x85, O1_HID_REPORT_ID_MAXCOUNT, /* Report ID (2) */
    0x09, 0x55,                   /*   Usage (Contact Count Maximum) */
    0x15, 0x00,                   /*   Logical Minimum (0) */
    0x25, 0x0A,                   /*   Logical Maximum (10) */
    0x75, 0x08,                   /*   Report Size (8) */
    0x95, 0x01,                   /*   Report Count (1) */
    0xB1, 0x02,                   /*   Feature (Data,Var,Abs) */
    0xC0                          /* End Collection */
};

/* ---------- Synaptics S3910 TCM v1 Core (self-contained, testable on host) ---------- */

#define TCM_SLOTS         10u
#define TCM_PAYLOAD_MAX   8192u
#define TCM_CONFIG_MAX    512u
#define TCM_READ_MAX      (TCM_PAYLOAD_MAX + 3u)

#define TCM_IDLE          0x00u
#define TCM_OK            0x01u
#define TCM_CONTINUED     0x03u
#define TCM_NO_REPORT     0x04u
#define TCM_ACK           0x07u
#define TCM_IDENTIFY      0x10u
#define TCM_TOUCH         0x11u
#define TCM_THP_RAW       0xC0u
#define TCM_MARKER        0xA5u
#define TCM_CORRUPTED     0xFEu

#define TCM_CMD_IDENTIFY       0x02u
#define TCM_CMD_ENABLE_REPORT  0x05u
#define TCM_CMD_DISABLE_REPORT 0x06u
#define TCM_CMD_GET_APP_INFO   0x20u
#define TCM_CMD_GET_CONFIG     0x25u

typedef struct _TCM_FORMAT {
    uint16_t max_x, max_y;
    uint16_t max_report;
    uint16_t length;
    uint16_t first, last;
    uint8_t slots;
    uint8_t has_count;
    uint8_t bytes[TCM_CONFIG_MAX];
} TCM_FORMAT;

typedef struct _TCM_CONTACT {
    uint16_t x, y;
    uint8_t down;
} TCM_CONTACT;

typedef struct _TCM_FRAME {
    TCM_CONTACT contact[TCM_SLOTS];
} TCM_FRAME;

typedef struct _TCM_BUS {
    int (*transfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    int (*attention)(void *ctx);
    void (*wait_us)(void *ctx, unsigned us);
    void (*wait_ms)(void *ctx, unsigned ms);
    void *ctx;
} TCM_BUS;

typedef struct _TCM_STATE {
    TCM_BUS bus;
    TCM_FORMAT format;
    uint16_t pkt_len;
    uint8_t pkt_code;
    uint32_t build_id;
    uint16_t max_write;
    uint8_t payload[TCM_PAYLOAD_MAX];
    uint8_t tx[TCM_READ_MAX];
    uint8_t rx[TCM_READ_MAX];
} TCM_STATE;

static uint16_t tcm_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((unsigned)p[1] << 8));
}

static unsigned tcm_bit_width(unsigned v)
{
    unsigned w = 0;
    for (; v; v >>= 1) ++w;
    return w;
}

static int tcm_parse_header(const uint8_t raw[4], uint8_t *code, uint16_t *len)
{
    uint8_t wc = raw[1];
    uint16_t wl = tcm_le16(raw + 2);
    if (raw[0] != TCM_MARKER || wc == TCM_CONTINUED || wc >= TCM_CORRUPTED ||
        wl > TCM_PAYLOAD_MAX ||
        ((wc == TCM_IDLE || wc == TCM_NO_REPORT) && wl != 0))
        return -2;
    *code = wc;
    *len = wl;
    return 0;
}

static int tcm_read_spi(TCM_STATE *tcm, size_t len)
{
    for (size_t i = 0; i < len; ++i) tcm->tx[i] = 0xFFu;
    return tcm->bus.transfer(tcm->bus.ctx, tcm->tx, tcm->rx, len);
}

static int tcm_read_packet(TCM_STATE *tcm)
{
    tcm->pkt_len = 0;
    tcm->pkt_code = 0xFFu;
    if (tcm_read_spi(tcm, 4) != 0)
        return -1;
    if (tcm->rx[0] == TCM_MARKER && tcm->rx[1] == TCM_CONTINUED) {
        tcm->bus.wait_us(tcm->bus.ctx, 100);
        (void)tcm_read_spi(tcm, 512);
        return -2;
    }
    uint8_t code = 0;
    uint16_t len = 0;
    int rc = tcm_parse_header(tcm->rx, &code, &len);
    if (rc != 0) return rc;
    if (len != 0) {
        size_t wire_sz = (size_t)len + 3u;
        tcm->bus.wait_us(tcm->bus.ctx, 100);
        if (tcm_read_spi(tcm, wire_sz) != 0)
            return -1;
        if (tcm->rx[0] != TCM_MARKER || tcm->rx[1] != TCM_CONTINUED)
            return -2;
        o1_memcpy(tcm->payload, tcm->rx + 2, len);
    }
    tcm->pkt_len = len;
    tcm->pkt_code = code;
    return 0;
}

static int tcm_parse_format(TCM_FORMAT *fmt, const uint8_t *app, size_t app_len,
                            const uint8_t *cfg, size_t cfg_len)
{
    if (app_len < 38 || tcm_le16(app + 2) != 0 || !cfg_len ||
        cfg_len > TCM_CONFIG_MAX || cfg_len > tcm_le16(app + 12))
        return -3;

    TCM_FORMAT next;
    o1_memzero(&next, sizeof(next));
    next.max_report = tcm_le16(app + 14);
    next.max_x = tcm_le16(app + 32);
    next.max_y = tcm_le16(app + 34);
    uint16_t slots = tcm_le16(app + 36);
    if (!next.max_x || !next.max_y || !slots || !next.max_report ||
        next.max_report > TCM_PAYLOAD_MAX || slots > TCM_SLOTS)
        return -3;
    next.slots = (uint8_t)slots;

    unsigned fields = 0;
    int in_loop = 0;
    for (unsigned i = 0; i < cfg_len;) {
        unsigned op = cfg[i++];
        if (op == 0u) {
            if (!next.last || (fields & 14u) != 14u ||
                (cfg[next.first] == 1u && !(fields & 1u)))
                return -3;
            next.length = (uint16_t)i;
            o1_memcpy(next.bytes, cfg, i);
            *fmt = next;
            return 0;
        }
        if (op == 1u || op == 2u) {
            if (in_loop || next.last) return -3;
            next.first = (uint16_t)(i - 1u);
            in_loop = 1;
            continue;
        }
        if (op == 3u) {
            if (!in_loop) return -3;
            next.last = (uint16_t)(i - 1u);
            in_loop = 0;
            continue;
        }
        if (op == 4u) continue;
        if (i >= cfg_len || !cfg[i]) return -3;
        unsigned width = cfg[i++];
        if (next.last && cfg[next.first] == 1u && !next.has_count)
            return -3;
        if (op >= 6u && op <= 9u) {
            unsigned bit = 1u << (op - 6u);
            unsigned min_w = (op == 8u) ? tcm_bit_width(next.max_x) :
                             (op == 9u) ? tcm_bit_width(next.max_y) :
                             (op == 6u) ? tcm_bit_width(slots - 1u) : 2u;
            if (!in_loop || (fields & bit) || width > 32u || width < min_w)
                return -3;
            fields |= bit;
        }
        if (op == 0x18u) {
            if (in_loop || next.last || next.has_count || width > 32u)
                return -3;
            next.has_count = 1;
        }
    }
    return -3;
}

typedef struct _TCM_BITS {
    const uint8_t *data;
    size_t pos;
    size_t len;
} TCM_BITS;

static int tcm_read_bits(TCM_BITS *b, unsigned width, uint32_t *val)
{
    if (width > b->len - b->pos) {
        if (val) *val = 0;
        b->pos = b->len;
        return 1;
    }
    if (val) {
        uint32_t acc = 0;
        for (unsigned i = 0; i < width; ++i) {
            size_t p = b->pos + i;
            acc |= (uint32_t)((b->data[p / 8u] >> (p % 8u)) & 1u) << i;
        }
        *val = acc;
    }
    b->pos += width;
    return 1;
}

static int tcm_read_fields(const uint8_t *bytes, unsigned start, unsigned end,
                           TCM_BITS *bits, uint32_t vals[4], uint32_t *count)
{
    for (unsigned i = start; i < end;) {
        uint8_t op = bytes[i++];
        if (op == 4u) {
            tcm_read_bits(bits, (8u - (unsigned)(bits->pos & 7u)) & 7u, NULL);
            continue;
        }
        uint32_t *dst = NULL;
        if (op >= 6u && op <= 9u && vals) dst = &vals[op - 6u];
        if (op == 0x18u) dst = count;
        tcm_read_bits(bits, bytes[i++], dst);
    }
    return 1;
}

static int tcm_decode_frame(const TCM_FORMAT *f, const uint8_t *data, size_t len, TCM_FRAME *out)
{
    if (!f->length || len > TCM_PAYLOAD_MAX) return -3;
    TCM_FRAME next;
    o1_memzero(&next, sizeof(next));
    TCM_BITS bits = { data, 0, len * 8u };
    uint32_t count = 0;
    uint32_t seen = 0;
    tcm_read_fields(f->bytes, 0, f->first, &bits, NULL, &count);
    int active = (f->bytes[f->first] == 1u);
    if (active && f->has_count && count > f->slots) count = f->slots;
    unsigned limit = (!active || !f->has_count) ? f->slots : count;
    for (unsigned n = 0; n < limit; ++n) {
        if (bits.pos >= bits.len || (active && !f->has_count && bits.len - bits.pos < 8u))
            break;
        uint32_t v[4] = { n, 0, 0, 0 };
        tcm_read_fields(f->bytes, f->first + 1u, f->last, &bits, v, NULL);
        if (v[0] >= f->slots || (seen & (1u << v[0])))
            continue;
        seen |= (1u << v[0]);
        if (v[1] >= 1u && v[1] <= 3u) {
            uint32_t rx = (v[2] > f->max_x) ? f->max_x : v[2];
            uint32_t ry = (v[3] > f->max_y) ? f->max_y : v[3];
            next.contact[v[0]].x = (uint16_t)((rx * 32767u + f->max_x / 2u) / f->max_x);
            next.contact[v[0]].y = (uint16_t)((ry * 32767u + f->max_y / 2u) / f->max_y);
            next.contact[v[0]].down = 1;
        }
    }
    *out = next;
    return 0;
}

static int tcm_send_query(TCM_STATE *tcm, uint8_t code)
{
    const uint8_t req[3] = { code, 0, 0 };
    if (tcm->max_write && sizeof(req) > tcm->max_write) return -4;
    if (tcm->bus.transfer(tcm->bus.ctx, req, NULL, sizeof(req)) != 0) return -1;
    for (unsigned i = 0; i < 150u; ++i) {
        tcm->bus.wait_ms(tcm->bus.ctx, 2u);
        int attn = tcm->bus.attention(tcm->bus.ctx);
        if (attn < 0) return -1;
        if (attn != 0) continue;
        int rc = tcm_read_packet(tcm);
        if (rc != 0) return rc;
        uint8_t resp = tcm->pkt_code;
        if (resp == TCM_OK || (code == TCM_CMD_IDENTIFY && resp == TCM_IDENTIFY))
            return 0;
        if (resp == TCM_IDENTIFY ||
            (resp < TCM_IDENTIFY && resp != TCM_IDLE && resp != TCM_NO_REPORT && resp != TCM_ACK))
            return -4;
    }
    return -5;
}

static int tcm_configure_app(TCM_STATE *tcm)
{
    if (tcm->pkt_len < 24u || tcm->payload[0] != 1u || tcm->payload[1] != 1u)
        return -5;
    tcm->build_id = (uint32_t)tcm_le16(tcm->payload + 18) | ((uint32_t)tcm_le16(tcm->payload + 20) << 16);
    tcm->max_write = tcm_le16(tcm->payload + 22);
    int rc = tcm_send_query(tcm, TCM_CMD_GET_APP_INFO);
    if (rc != 0) return rc;
    if (tcm->pkt_len < 38u) return -3;
    uint8_t app[38];
    o1_memcpy(app, tcm->payload, sizeof(app));
    rc = tcm_send_query(tcm, TCM_CMD_GET_CONFIG);
    if (rc != 0) return rc;
    return tcm_parse_format(&tcm->format, app, sizeof(app), tcm->payload, tcm->pkt_len);
}

static int tcm_setup(TCM_STATE *tcm)
{
    tcm->format.length = 0;
    tcm->max_write = 0;
    tcm->build_id = 0;
    int attn = tcm->bus.attention(tcm->bus.ctx);
    if (attn < 0) return -1;
    if (attn == 0) {
        int rc = tcm_read_packet(tcm);
        if (rc != 0) return rc;
    }
    if (attn != 0 || tcm->pkt_code != TCM_IDENTIFY) {
        int rc = tcm_send_query(tcm, TCM_CMD_IDENTIFY);
        if (rc != 0) return rc;
    }
    return tcm_configure_app(tcm);
}

static int tcm_set_report(TCM_STATE *tcm, uint8_t report_code, int enable)
{
    for (unsigned d = 0; d < 8u; ++d) {
        if (tcm->bus.attention(tcm->bus.ctx) != 0) break;
        (void)tcm_read_packet(tcm);
        tcm->bus.wait_us(tcm->bus.ctx, 200u);
    }
    const uint8_t req[4] = {
        (uint8_t)(enable ? TCM_CMD_ENABLE_REPORT : TCM_CMD_DISABLE_REPORT),
        0x01u, 0x00u, report_code
    };
    if (tcm->max_write && sizeof(req) > tcm->max_write) return -4;
    if (tcm->bus.transfer(tcm->bus.ctx, req, NULL, sizeof(req)) != 0) return -1;
    for (unsigned i = 0; i < 150u; ++i) {
        tcm->bus.wait_ms(tcm->bus.ctx, 2u);
        int attn = tcm->bus.attention(tcm->bus.ctx);
        if (attn < 0) return -1;
        if (attn != 0) continue;
        if (tcm_read_packet(tcm) != 0) continue;
        if (tcm->pkt_code == TCM_OK) return 0;
        if (tcm->pkt_code == TCM_IDENTIFY) return -5;
    }
    return -5;
}

/* ---------- Curved-edge grip filter + HID Input Report builder ---------- */

typedef struct _O1_TOUCH_FILTER {
    uint8_t slot_was_down[TCM_SLOTS];
    uint8_t slot_grip_suppressed[TCM_SLOTS];
    int32_t slot_start_x[TCM_SLOTS];
    int32_t slot_start_y[TCM_SLOTS];
    uint64_t slot_down_ms[TCM_SLOTS];
    uint8_t prev_down[TCM_SLOTS];
    uint16_t prev_x[TCM_SLOTS];
    uint16_t prev_y[TCM_SLOTS];
    uint32_t rotation;
    uint32_t swap_xy;
    uint32_t invert_x;
    uint32_t invert_y;
    uint32_t edge_grip_filter; /* Default 0 (disabled) so landscape taskbar & titlebar work seamlessly */
} O1_TOUCH_FILTER;

static void o1_apply_transform(const O1_TOUCH_FILTER *flt, uint16_t in_x, uint16_t in_y,
                               uint16_t *out_x, uint16_t *out_y)
{
    uint16_t x = in_x;
    uint16_t y = in_y;
    if (flt->swap_xy) {
        uint16_t t = x; x = y; y = t;
    }
    if (flt->invert_x) x = (uint16_t)(32767u - x);
    if (flt->invert_y) y = (uint16_t)(32767u - y);
    switch (flt->rotation & 3u) {
    case 1u: { uint16_t nx = (uint16_t)(32767u - y); uint16_t ny = x; x = nx; y = ny; break; }
    case 2u: { x = (uint16_t)(32767u - x); y = (uint16_t)(32767u - y); break; }
    case 3u: { uint16_t nx = y; uint16_t ny = (uint16_t)(32767u - x); x = nx; y = ny; break; }
    default: break;
    }
    *out_x = x;
    *out_y = y;
}

/*
 * Builds a 64-byte Windows 11 HID Touch Screen Input Report (ID 1).
 * Returns 1 if report should be emitted (active contacts or finger-up transitions), 0 otherwise.
 */
static int o1_build_hid_touch_report(O1_TOUCH_FILTER *flt, const TCM_FRAME *frame,
                                     uint64_t now_ms, uint16_t scan_time_100us,
                                     uint8_t report[O1_HID_INPUT_REPORT_BYTES])
{
    unsigned interior_down = 0;
    for (unsigned s = 0; s < TCM_SLOTS; ++s) {
        if (frame->contact[s].down) {
            int32_t rx = (int32_t)frame->contact[s].x;
            if (rx >= 3800 && rx <= 28967) ++interior_down;
        }
    }

    uint8_t cur_down[TCM_SLOTS];
    uint16_t cur_x[TCM_SLOTS];
    uint16_t cur_y[TCM_SLOTS];
    o1_memzero(cur_down, sizeof(cur_down));
    o1_memzero(cur_x, sizeof(cur_x));
    o1_memzero(cur_y, sizeof(cur_y));

    for (unsigned s = 0; s < TCM_SLOTS; ++s) {
        if (frame->contact[s].down) {
            int32_t cx = (int32_t)frame->contact[s].x;
            int32_t cy = (int32_t)frame->contact[s].y;
            if (!flt->slot_was_down[s]) {
                flt->slot_was_down[s] = 1;
                flt->slot_start_x[s] = cx;
                flt->slot_start_y[s] = cy;
                flt->slot_down_ms[s] = now_ms;
                flt->slot_grip_suppressed[s] =
                    (flt->edge_grip_filter && (cx < 2100 || cx > 30667) && cy > 1800 && cy < 31200) ? 1u : 0u;
            } else if (flt->slot_grip_suppressed[s]) {
                int32_t swipe_dx = cx - flt->slot_start_x[s];
                if (swipe_dx < 0) swipe_dx = -swipe_dx;
                if (interior_down == 0 &&
                    (now_ms - flt->slot_down_ms[s]) <= 400ULL &&
                    cx >= 2500 && cx <= 30267 && swipe_dx >= 1100) {
                    flt->slot_grip_suppressed[s] = 0;
                }
            }
            if (flt->slot_grip_suppressed[s]) continue;
            if (flt->edge_grip_filter && interior_down > 0 &&
                (flt->slot_start_x[s] < 3800 || flt->slot_start_x[s] > 28967) &&
                cy > 1800 && cy < 31200 &&
                (cx < 3800 || cx > 28967)) {
                int32_t pdx = cx - flt->slot_start_x[s]; if (pdx < 0) pdx = -pdx;
                int32_t pdy = cy - flt->slot_start_y[s]; if (pdy < 0) pdy = -pdy;
                if (pdx < 1100 && pdy < 1800) continue;
            }
            cur_down[s] = 1;
            o1_apply_transform(flt, frame->contact[s].x, frame->contact[s].y, &cur_x[s], &cur_y[s]);
        } else {
            flt->slot_was_down[s] = 0;
            flt->slot_grip_suppressed[s] = 0;
        }
    }

    o1_memzero(report, O1_HID_INPUT_REPORT_BYTES);
    report[0] = O1_HID_REPORT_ID_TOUCH;
    unsigned count = 0;
    for (unsigned s = 0; s < TCM_SLOTS; ++s) {
        if (cur_down[s] || flt->prev_down[s]) {
            uint8_t *slot_buf = &report[1u + count * 6u];
            uint16_t tx = cur_down[s] ? cur_x[s] : flt->prev_x[s];
            uint16_t ty = cur_down[s] ? cur_y[s] : flt->prev_y[s];
            slot_buf[0] = (uint8_t)((cur_down[s] ? 0x01u : 0x00u) | 0x02u); /* Tip + Confidence */
            slot_buf[1] = (uint8_t)(s + 1u);
            slot_buf[2] = (uint8_t)(tx & 0xFFu);
            slot_buf[3] = (uint8_t)(tx >> 8);
            slot_buf[4] = (uint8_t)(ty & 0xFFu);
            slot_buf[5] = (uint8_t)(ty >> 8);
            ++count;
        }
        flt->prev_down[s] = cur_down[s];
        if (cur_down[s]) {
            flt->prev_x[s] = cur_x[s];
            flt->prev_y[s] = cur_y[s];
        }
    }
    report[61] = (uint8_t)(scan_time_100us & 0xFFu);
    report[62] = (uint8_t)(scan_time_100us >> 8);
    report[63] = (uint8_t)count;
    return (count > 0) ? 1 : 0;
}

#ifndef O1TOUCH_HOST_TEST

/* ---------- Hardware MMIO, SPMI, FF-A (CPU0-pinned), SPI9 ---------- */

#define O1_SPMI_PHYS          0xE0001000ULL
#define O1_DW_GPIO2_PAGE      0xE000C000ULL
#define O1_DW_GPIO2_OFF       0x100u
#define O1_LPIS_LOCK_PHYS     0xE1500000ULL
#define O1_SPI9_PHYS          0xE1507000ULL

#define GPIO2_CS_BIT          6u
#define GPIO2_RESET_BIT       10u
#define GPIO2_ATTN_BIT        12u
#define DW_GPIO_DDR           0x04u
#define DW_GPIO_DR0           0x08u
#define DW_GPIO_INTEN         0x30u
#define DW_GPIO_INTMASK       0x34u
#define DW_GPIO_EXT           0x50u

#define SPI9_LOCK_REQ         0x00001003u
#define SPI9_LOCK_REL         0x00100003u
#define SPI9_LOCK_MASTER      3u

#define DW_SPI_CTRLR0         0x00u
#define DW_SPI_CTRLR1         0x04u
#define DW_SPI_SSIENR         0x08u
#define DW_SPI_SER            0x10u
#define DW_SPI_BAUDR          0x14u
#define DW_SPI_TXFTLR         0x18u
#define DW_SPI_RXFTLR         0x1Cu
#define DW_SPI_SR             0x28u
#define DW_SPI_IMR            0x2Cu
#define DW_SPI_ICR            0x48u
#define DW_SPI_DMACR          0x4Cu
#define DW_SPI_DR             0x60u
#define DW_SPI_RX_SAMPLE_DLY  0xF0u
#define SPI_DMA_WRAP_SEL      0x160u
#define SPI_DMA_WRAP_INT_MASK 0x180u

#define SPI_SR_BUSY           (1u << 0)
#define SPI_SR_TFNF           (1u << 1)
#define SPI_SR_TFE            (1u << 2)
#define SPI_SR_RFNE           (1u << 3)
#define SPI_CTRLR0_DFS8_32    (7u << 16)
#define SPI_CTRLR0_ENDIANNESS (1u << 25)

#define SPMI_CH1_DATA         0x1A0u
#define SPMI_CH1_ENTRY        0x1B0u
#define SPMI_SID              15u
#define SPMI_EXT_WRITEL       0x30u
#define SPMI_EXT_READL        0x38u
#define SPMI_END              (1u << 29)
#define SPMI_ERR              (1u << 30)

#define FFA_SUCCESS_32        0x84000061ULL
#define FFA_INTERRUPT_32      0x84000062ULL
#define FFA_VERSION_32        0x84000063ULL
#define FFA_ID_GET_32         0x84000069ULL
#define FFA_RUN_32            0x8400006DULL
#define FFA_DIRECT_REQ_64     0xC400006FULL
#define FFA_DIRECT_RESP_64    0xC4000070ULL
#define FFA_XSP1_ID           0x8001u

#define FFA_FID_RESET_SET     0xC3001400ULL
#define FFA_FID_IOC_CFG_GET   0xC3001D00ULL
#define FFA_FID_IOC_CFG_SET   0xC3001D01ULL
#define FFA_FID_IOC_FUNC_GET  0xC3001D02ULL
#define FFA_FID_IOC_FUNC_SET  0xC3001D03ULL
#define FFA_FID_CLK_SECDIV    0xC3002803ULL
#define FFA_FID_CLK_SECGATE   0xC3002804ULL
#define SMC_FID_SPI_PINCTRL   0xC3002C00ULL

#define O1_REPORT_Q_SIZE      16u
#define O1_PENDING_IRP_MAX    8u
#define O1_POOL_TAG           0x68635431u /* '1Tch' */

typedef struct _O1_TOUCH_EXT {
    DEVICE_OBJECT *Fdo;
    DEVICE_OBJECT *LowerDo;
    volatile uint32_t *SpiRegs;
    volatile uint32_t *Gpio2Regs;
    volatile uint32_t *LockRegs;
    volatile uint32_t *SpmiRegs;
    PVOID Gpio2MapBase;
    uint32_t SpiFifoLen;
    uint16_t FfaSenderId;
    int FfaReady;

    KSPIN_LOCK Lock;
    IRP *PendingIrps[O1_PENDING_IRP_MAX];
    uint32_t PendingCount;
    uint8_t ReportRing[O1_REPORT_Q_SIZE][O1_HID_INPUT_REPORT_BYTES];
    uint32_t RingHead;
    uint32_t RingTail;
    uint32_t RingCount;

    HANDLE SharedSyncHandle;
    KEVENT *SharedSyncEvent;

    HANDLE ThreadHandle;
    PVOID ThreadObj;
    volatile LONG StopFlag;
    volatile LONG Started;

    O1_TOUCH_FILTER Filter;
    TCM_STATE *Tcm;
    LONGLONG PerfFreq;
} O1_TOUCH_EXT;

static void o1_sleep_ms(uint32_t ms)
{
    LONGLONG interval = -((LONGLONG)ms * 10000LL);
    KeDelayExecutionThread(0, 0, &interval);
}

static uint64_t o1_now_ms(O1_TOUCH_EXT *ext)
{
    LONGLONG cnt = KeQueryPerformanceCounter(NULL);
    if (ext->PerfFreq <= 0) return 0;
    return (uint64_t)((cnt * 1000LL) / ext->PerfFreq);
}

static uint16_t o1_scan_time_100us(O1_TOUCH_EXT *ext)
{
    LONGLONG cnt = KeQueryPerformanceCounter(NULL);
    if (ext->PerfFreq <= 0) return 0;
    return (uint16_t)(((uint64_t)cnt * 10000ULL) / (uint64_t)ext->PerfFreq);
}

static void o1_lock_spmi_ffa(O1_TOUCH_EXT *ext)
{
    if (ext->SharedSyncEvent) {
        LONGLONG timeout = -50000000LL; /* 5s safety cap */
        KeWaitForSingleObject(ext->SharedSyncEvent, 0, 0, 0, &timeout);
    }
}

static void o1_unlock_spmi_ffa(O1_TOUCH_EXT *ext)
{
    if (ext->SharedSyncEvent) {
        KeSetEvent(ext->SharedSyncEvent, 0, 0);
    }
}

static void o1_smc_cpu0(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
                        uint64_t out[8])
{
    GROUP_AFFINITY aff, prev;
    o1_memzero(&aff, sizeof(aff));
    o1_memzero(&prev, sizeof(prev));
    aff.Mask = 1ULL; /* CPU 0 */
    aff.Group = 0;
    KeSetSystemGroupAffinityThread(&aff, &prev);
    {
        register uint64_t x0 __asm__("x0") = a0;
        register uint64_t x1 __asm__("x1") = a1;
        register uint64_t x2 __asm__("x2") = a2;
        register uint64_t x3 __asm__("x3") = a3;
        register uint64_t x4 __asm__("x4") = a4;
        register uint64_t x5 __asm__("x5") = a5;
        register uint64_t x6 __asm__("x6") = a6;
        register uint64_t x7 __asm__("x7") = a7;
        __asm__ volatile(
            "smc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
              "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :
            : "memory");
        out[0] = x0; out[1] = x1; out[2] = x2; out[3] = x3;
        out[4] = x4; out[5] = x5; out[6] = x6; out[7] = x7;
    }
    KeRevertToUserGroupAffinityThread(&prev);
}

static int o1_ffa_init(O1_TOUCH_EXT *ext)
{
    uint64_t out[8];
    o1_memzero(out, sizeof(out));
    o1_smc_cpu0(FFA_VERSION_32, 0x00010000ULL, 0, 0, 0, 0, 0, 0, out);
    if ((uint32_t)out[0] == 0xFFFFFFFFu || (uint32_t)out[0] < 0x00010000u)
        return -2;
    o1_memzero(out, sizeof(out));
    o1_smc_cpu0(FFA_ID_GET_32, 0, 0, 0, 0, 0, 0, 0, out);
    if ((uint32_t)out[0] != (uint32_t)FFA_SUCCESS_32)
        return -3;
    ext->FfaSenderId = (uint16_t)(out[2] & 0xFFFFu);
    ext->FfaReady = 1;
    return 0;
}

static int o1_ffa_req(O1_TOUCH_EXT *ext, uint64_t fid, uint64_t d0, uint64_t d1,
                      uint64_t d2, uint64_t d3, uint64_t *ret_out, uint64_t *r1_out)
{
    if (!ext->FfaReady) return -1;
    uint64_t ep = ((uint64_t)ext->FfaSenderId << 16) | (uint64_t)FFA_XSP1_ID;
    uint64_t out[8];
    o1_memzero(out, sizeof(out));
    o1_smc_cpu0(FFA_DIRECT_REQ_64, ep, 0, fid, d0, d1, d2, d3, out);
    for (unsigned r = 0; r < 64u && (uint32_t)out[0] == (uint32_t)FFA_INTERRUPT_32; ++r) {
        uint64_t tgt = out[1];
        o1_memzero(out, sizeof(out));
        o1_smc_cpu0(FFA_RUN_32, tgt, 0, 0, 0, 0, 0, 0, out);
    }
    if (out[0] != FFA_DIRECT_RESP_64) return -2;
    if (ret_out) *ret_out = out[3];
    if (r1_out) *r1_out = out[5];
    return 0;
}

static int o1_spmi_xfer(O1_TOUCH_EXT *ext, uint16_t reg, uint8_t *val, int write)
{
    if (!ext->SpmiRegs) return -1;
    uint32_t cmd = 0x80000000u | ((uint32_t)SPMI_SID << 24) |
                   ((uint32_t)reg << 8) | (write ? SPMI_EXT_WRITEL : SPMI_EXT_READL);
    __asm__ volatile("dsb st" ::: "memory");
    if (write) {
        ext->SpmiRegs[SPMI_CH1_DATA / 4u] = *val;
        __asm__ volatile("dsb sy" ::: "memory");
    }
    ext->SpmiRegs[SPMI_CH1_ENTRY / 4u] = cmd;
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned i = 0; i < 400u; ++i) {
        uint32_t st = ext->SpmiRegs[SPMI_CH1_ENTRY / 4u] & (SPMI_END | SPMI_ERR);
        __asm__ volatile("dsb ld" ::: "memory");
        if (!st) {
            KeStallExecutionProcessor(5);
            continue;
        }
        if (st == SPMI_END) {
            if (!write) {
                *val = (uint8_t)ext->SpmiRegs[SPMI_CH1_DATA / 4u];
                __asm__ volatile("dsb ld" ::: "memory");
            }
            return 0;
        }
        return -2;
    }
    return -3;
}

static void o1_gpio2_set(O1_TOUCH_EXT *ext, uint32_t bit, int high)
{
    uint32_t val = (1u << (bit + 16u)) | ((high ? 1u : 0u) << bit);
    __asm__ volatile("dsb st" ::: "memory");
    ext->Gpio2Regs[DW_GPIO_DR0 / 4u] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t o1_spi9_rd(O1_TOUCH_EXT *ext, uint32_t off)
{
    uint32_t v = ext->SpiRegs[off / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static void o1_spi9_wr(O1_TOUCH_EXT *ext, uint32_t off, uint32_t v)
{
    __asm__ volatile("dsb st" ::: "memory");
    ext->SpiRegs[off / 4u] = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int o1_spi9_init(O1_TOUCH_EXT *ext, uint32_t baudr, int endian_bit)
{
    o1_gpio2_set(ext, GPIO2_CS_BIT, 1);
    o1_spi9_wr(ext, DW_SPI_SSIENR, 0u);
    o1_spi9_wr(ext, DW_SPI_IMR, 0u);
    o1_spi9_wr(ext, SPI_DMA_WRAP_INT_MASK, 0x3u);
    o1_spi9_wr(ext, SPI_DMA_WRAP_SEL, 0u);
    o1_spi9_wr(ext, DW_SPI_DMACR, 0u);
    (void)o1_spi9_rd(ext, DW_SPI_ICR);
    o1_spi9_wr(ext, DW_SPI_SER, 0u);

    uint32_t fifo = 1u;
    for (; fifo < 64u; ++fifo) {
        o1_spi9_wr(ext, DW_SPI_TXFTLR, fifo);
        if (o1_spi9_rd(ext, DW_SPI_TXFTLR) != fifo) break;
    }
    o1_spi9_wr(ext, DW_SPI_TXFTLR, 0u);
    o1_spi9_wr(ext, DW_SPI_RXFTLR, 0u);
    ext->SpiFifoLen = (fifo <= 1u) ? 16u : fifo;

    uint32_t cr0 = SPI_CTRLR0_DFS8_32 | (endian_bit ? SPI_CTRLR0_ENDIANNESS : 0u);
    o1_spi9_wr(ext, DW_SPI_CTRLR0, cr0);
    o1_spi9_wr(ext, DW_SPI_CTRLR1, 0u);
    o1_spi9_wr(ext, DW_SPI_BAUDR, baudr);
    o1_spi9_wr(ext, DW_SPI_RX_SAMPLE_DLY, 0u);
    o1_spi9_wr(ext, DW_SPI_SER, 1u);
    o1_spi9_wr(ext, DW_SPI_SSIENR, 1u);
    return 0;
}

static int o1_hwlock_acquire(O1_TOUCH_EXT *ext)
{
    if (!ext->LockRegs) return 0;
    for (unsigned i = 0; i < 20u; ++i) {
        uint32_t owner = ext->LockRegs[2] & 0xFFu;
        __asm__ volatile("dsb ld" ::: "memory");
        if (owner == 0u) {
            __asm__ volatile("dsb st" ::: "memory");
            ext->LockRegs[0] = SPI9_LOCK_REQ;
            __asm__ volatile("dsb sy" ::: "memory");
            owner = ext->LockRegs[2] & 0xFFu;
            __asm__ volatile("dsb ld" ::: "memory");
            if (owner == SPI9_LOCK_MASTER) return 1;
        } else if (owner == 0xFFu) {
            return 0;
        }
        KeStallExecutionProcessor(50);
    }
    return 0;
}

static void o1_hwlock_release(O1_TOUCH_EXT *ext)
{
    if (!ext->LockRegs) return;
    __asm__ volatile("dsb st" ::: "memory");
    ext->LockRegs[0] = SPI9_LOCK_REL;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int o1_tcm_bus_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len)
{
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)ctx;
    int locked = o1_hwlock_acquire(ext);
    uint32_t max_in = ext->SpiFifoLen / 2u;
    if (max_in < 1u) max_in = 1u;
    if (max_in > 16u) max_in = 16u;

    for (unsigned d = 0; d < 256u && (o1_spi9_rd(ext, DW_SPI_SR) & SPI_SR_RFNE); ++d)
        (void)o1_spi9_rd(ext, DW_SPI_DR);

    o1_gpio2_set(ext, GPIO2_CS_BIT, 0);
    KeStallExecutionProcessor(1);

    size_t txd = 0, rxd = 0;
    unsigned stalls = 0;
    int rc = 0;
    while (rxd < len) {
        int prog = 0;
        uint32_t sr = o1_spi9_rd(ext, DW_SPI_SR);
        while (txd < len && (txd - rxd) < max_in && (sr & SPI_SR_TFNF)) {
            o1_spi9_wr(ext, DW_SPI_DR, tx ? tx[txd] : 0u);
            ++txd; prog = 1;
            sr = o1_spi9_rd(ext, DW_SPI_SR);
        }
        while (rxd < txd && (sr & SPI_SR_RFNE)) {
            uint8_t b = (uint8_t)(o1_spi9_rd(ext, DW_SPI_DR) & 0xFFu);
            if (rx) rx[rxd] = b;
            ++rxd; prog = 1;
            sr = o1_spi9_rd(ext, DW_SPI_SR);
        }
        if (prog) {
            stalls = 0;
        } else if (++stalls > 200000u) {
            rc = -2;
            break;
        }
    }
    for (unsigned w = 0; w < 200000u; ++w) {
        uint32_t sr = o1_spi9_rd(ext, DW_SPI_SR);
        if ((sr & SPI_SR_TFE) && !(sr & SPI_SR_BUSY)) break;
    }
    KeStallExecutionProcessor(1);
    o1_gpio2_set(ext, GPIO2_CS_BIT, 1);
    if (locked) o1_hwlock_release(ext);
    return rc;
}

static int o1_tcm_bus_attn(void *ctx)
{
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)ctx;
    uint32_t v = ext->Gpio2Regs[DW_GPIO_EXT / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    return (int)((v >> GPIO2_ATTN_BIT) & 1u);
}

static void o1_tcm_bus_wait_us(void *ctx, unsigned us)
{
    (void)ctx;
    if (us > 0) KeStallExecutionProcessor(us);
}

static void o1_tcm_bus_wait_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    if (ms > 0) o1_sleep_ms(ms);
}

/* ---------- Pending Read-Report Queue & Delivery ---------- */

static void o1_cancel_read_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)hde->MiniDeviceExtension;
    IoReleaseCancelSpinLock(irp->CancelIrql);

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    for (uint32_t i = 0; i < ext->PendingCount; ++i) {
        if (ext->PendingIrps[i] == irp) {
            for (uint32_t j = i + 1u; j < ext->PendingCount; ++j)
                ext->PendingIrps[j - 1u] = ext->PendingIrps[j];
            ext->PendingCount--;
            break;
        }
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
}

static void o1_deliver_report(O1_TOUCH_EXT *ext, const uint8_t rep[O1_HID_INPUT_REPORT_BYTES])
{
    IRP *complete_irp = NULL;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    while (ext->PendingCount > 0) {
        IRP *cand = ext->PendingIrps[0];
        for (uint32_t j = 1u; j < ext->PendingCount; ++j)
            ext->PendingIrps[j - 1u] = ext->PendingIrps[j];
        ext->PendingCount--;
        void *old_cancel = __atomic_exchange_n(&cand->CancelRoutine, NULL, __ATOMIC_ACQ_REL);
        if (old_cancel != NULL) {
            complete_irp = cand;
            break;
        }
    }
    if (!complete_irp) {
        if (ext->RingCount == O1_REPORT_Q_SIZE) {
            ext->RingHead = (ext->RingHead + 1u) % O1_REPORT_Q_SIZE;
            ext->RingCount--;
        }
        o1_memcpy(ext->ReportRing[ext->RingTail], rep, O1_HID_INPUT_REPORT_BYTES);
        ext->RingTail = (ext->RingTail + 1u) % O1_REPORT_Q_SIZE;
        ext->RingCount++;
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    if (complete_irp) {
        IO_STACK_LOCATION *sp = complete_irp->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (complete_irp->UserBuffer && out_len >= O1_HID_INPUT_REPORT_BYTES) {
            o1_memcpy(complete_irp->UserBuffer, rep, O1_HID_INPUT_REPORT_BYTES);
            complete_irp->IoStatus.Status = STATUS_SUCCESS;
            complete_irp->IoStatus.Information = O1_HID_INPUT_REPORT_BYTES;
        } else {
            complete_irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            complete_irp->IoStatus.Information = 0;
        }
        IofCompleteRequest(complete_irp, IO_KEYBOARD_INCREMENT);
    }
}

static void o1_load_reg_params(O1_TOUCH_EXT *ext)
{
    UNICODE_STRING key_path;
    RtlInitUnicodeString(&key_path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\o1touch\\Parameters");
    OBJECT_ATTRIBUTES oa;
    o1_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &key_path;
    oa.Attributes = 0x00000240u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    HANDLE hkey = NULL;
    if (!NT_SUCCESS(ZwOpenKey(&hkey, 0x00020019u, &oa))) return;

    struct { const WCHAR *name; uint32_t *dst; } items[5] = {
        { L"Rotation", &ext->Filter.rotation },
        { L"SwapXY",   &ext->Filter.swap_xy },
        { L"InvertX",  &ext->Filter.invert_x },
        { L"InvertY",  &ext->Filter.invert_y },
        { L"EdgeGripFilter", &ext->Filter.edge_grip_filter },
    };
    UCHAR buf[64];
    for (unsigned i = 0; i < 5u; ++i) {
        UNICODE_STRING vn;
        RtlInitUnicodeString(&vn, items[i].name);
        ULONG rlen = 0;
        if (NT_SUCCESS(ZwQueryValueKey(hkey, &vn, 2u, buf, sizeof(buf), &rlen))) {
            KEY_VALUE_PARTIAL_INFORMATION *kv = (KEY_VALUE_PARTIAL_INFORMATION *)buf;
            if (kv->Type == 4u && kv->DataLength >= 4u) {
                uint32_t v = 0;
                o1_memcpy(&v, kv->Data, 4u);
                *(items[i].dst) = v;
            }
        }
    }
    ZwClose(hkey);
}

/* ---------- Touch Hardware Worker Thread ---------- */

static void o1_pulse_reset(O1_TOUCH_EXT *ext)
{
    o1_gpio2_set(ext, GPIO2_RESET_BIT, 0);
    ext->Gpio2Regs[DW_GPIO_DDR / 4u] |= (1u << GPIO2_RESET_BIT);
    __asm__ volatile("dsb sy" ::: "memory");
    o1_sleep_ms(12);
    o1_gpio2_set(ext, GPIO2_RESET_BIT, 1);
    o1_sleep_ms(200);
}

static void o1_touch_worker(PVOID ctx)
{
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)ctx;
    o1_load_reg_params(ext);
    o1_sleep_ms(500);
    if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) goto done;

    ext->Gpio2MapBase = MmMapIoSpace((LONGLONG)O1_DW_GPIO2_PAGE, 0x1000u, 0);
    ext->SpiRegs      = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_SPI9_PHYS, 0x1000u, 0);
    ext->LockRegs     = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_LPIS_LOCK_PHYS, 0x1000u, 0);
    ext->SpmiRegs     = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_SPMI_PHYS, 0x1000u, 0);
    if (!ext->Gpio2MapBase || !ext->SpiRegs) goto done;
    ext->Gpio2Regs = (volatile uint32_t *)((UCHAR *)ext->Gpio2MapBase + O1_DW_GPIO2_OFF);

    o1_lock_spmi_ffa(ext);
    int ffa_rc = o1_ffa_init(ext);

    /* 1. SPMI power rails: MLDO1 1.80V (0x0A0C/0A0F=0x0F), HLDO7 3.30V (0x0A38/0A3B=0x18) */
    uint8_t m1_pwr = 0, h7_pwr = 0;
    int turned_on = 0;
    if (o1_spmi_xfer(ext, 0x0A0Cu, &m1_pwr, 0) == 0 && o1_spmi_xfer(ext, 0x0A38u, &h7_pwr, 0) == 0) {
        if ((m1_pwr & 0x80u) == 0) {
            uint8_t v = 0x0Fu; (void)o1_spmi_xfer(ext, 0x0A0Fu, &v, 1);
            v = 0x01u; (void)o1_spmi_xfer(ext, 0x0A0Cu, &v, 1);
            KeStallExecutionProcessor(300);
            turned_on = 1;
        }
        if ((h7_pwr & 0x80u) == 0) {
            uint8_t v = 0x18u; (void)o1_spmi_xfer(ext, 0x0A3Bu, &v, 1);
            v = 0x01u; (void)o1_spmi_xfer(ext, 0x0A38u, &v, 1);
            KeStallExecutionProcessor(300);
            turned_on = 1;
        }
    }
    if (turned_on) o1_sleep_ms(50);

    /* 2. GPIO2 CS/RESET/ATTN setup */
    uint32_t pre_ext = ext->Gpio2Regs[DW_GPIO_EXT / 4u];
    uint32_t pre_ddr = ext->Gpio2Regs[DW_GPIO_DDR / 4u];
    o1_gpio2_set(ext, GPIO2_CS_BIT, 1);
    o1_gpio2_set(ext, GPIO2_RESET_BIT, 1);
    ext->Gpio2Regs[DW_GPIO_INTMASK / 4u] |= (1u << GPIO2_ATTN_BIT);
    ext->Gpio2Regs[DW_GPIO_INTEN / 4u]   &= ~(1u << GPIO2_ATTN_BIT);
    ext->Gpio2Regs[DW_GPIO_DDR / 4u] = (pre_ddr | (1u << GPIO2_CS_BIT) | (1u << GPIO2_RESET_BIT)) & ~(1u << GPIO2_ATTN_BIT);
    __asm__ volatile("dsb sy" ::: "memory");

    /* 3. EL3 SMC + FF-A SPI9 pinmux / clocks / LPIS reset deassert */
    uint64_t clk_div = 15ULL;
    if (ffa_rc == 0) {
        uint64_t out[8];
        o1_smc_cpu0(SMC_FID_SPI_PINCTRL, 0ULL, 0, 0, 0, 0, 0, 0, out);
        static const struct { uint32_t grp, func, ds, pull; } pins[6] = {
            {67u, 3u, 1u, 0u}, {68u, 3u, 1u, 0u}, {69u, 3u, 1u, 0u},
            {70u, 0u, 1u, 0u}, {74u, 0u, 1u, 0u}, {76u, 0u, 1u, 2u},
        };
        for (unsigned i = 0; i < 6u; ++i) {
            uint64_t r = 0, val = 0;
            if (o1_ffa_req(ext, FFA_FID_IOC_FUNC_GET, pins[i].grp, 0, 0, 0, &r, &val) == 0 && r == 0) {
                uint32_t nv = ((uint32_t)val & ~7u) | (pins[i].func & 7u);
                (void)o1_ffa_req(ext, FFA_FID_IOC_FUNC_SET, pins[i].grp, nv, 0, 0, &r, NULL);
            }
            if (o1_ffa_req(ext, FFA_FID_IOC_CFG_GET, pins[i].grp, 0, 0, 0, &r, &val) == 0 && r == 0) {
                uint32_t nv = ((uint32_t)val & ~0xFCu) | ((pins[i].ds & 0xFu) << 4) | ((pins[i].pull & 3u) << 2);
                (void)o1_ffa_req(ext, FFA_FID_IOC_CFG_SET, pins[i].grp, nv, 0, 0, &r, NULL);
            }
        }
        uint64_t r = 0;
        (void)o1_ffa_req(ext, FFA_FID_CLK_SECGATE, 6ULL, 1ULL, 1ULL, 0, &r, NULL);
        (void)o1_ffa_req(ext, FFA_FID_CLK_SECGATE, 8ULL, 1ULL, 1ULL, 0, &r, NULL);
        if (o1_ffa_req(ext, FFA_FID_CLK_SECDIV, 0ULL, 0ULL, 0, 0, &r, NULL) == 0) clk_div = r;
        uint32_t prst = (1u << 24) | (0x0820u << 8) | 8u;
        uint32_t srst = (1u << 24) | (0x0820u << 8) | 19u;
        (void)o1_ffa_req(ext, FFA_FID_RESET_SET, 1ULL, 0ULL, prst, 0, &r, NULL);
        (void)o1_ffa_req(ext, FFA_FID_RESET_SET, 1ULL, 0ULL, srst, 0, &r, NULL);
    }
    o1_unlock_spmi_ffa(ext);

    if (turned_on || ((pre_ext & (1u << GPIO2_RESET_BIT)) == 0))
        o1_pulse_reset(ext);

    /* 4. Allocate TCM state and bring up S3910 */
    ext->Tcm = (TCM_STATE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(TCM_STATE), O1_POOL_TAG);
    if (!ext->Tcm) goto done;
    o1_memzero(ext->Tcm, sizeof(TCM_STATE));
    ext->Tcm->bus.transfer  = o1_tcm_bus_xfer;
    ext->Tcm->bus.attention = o1_tcm_bus_attn;
    ext->Tcm->bus.wait_us   = o1_tcm_bus_wait_us;
    ext->Tcm->bus.wait_ms   = o1_tcm_bus_wait_ms;
    ext->Tcm->bus.ctx       = ext;

    uint64_t div_num = (clk_div <= 63ULL) ? (clk_div + 1ULL) : 16ULL;
    uint64_t in_hz = 491520000ULL / div_num;
    uint32_t baudr = (uint32_t)(((in_hz + 9999999ULL) / 10000000ULL + 1ULL) & ~1ULL);
    if (baudr < 4u) baudr = 4u;

    int setup_rc = -1;
    for (unsigned pass = 0; pass < 2u && setup_rc != 0 && !__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE); ++pass) {
        if (pass == 1u) o1_pulse_reset(ext);
        for (int endian = 1; endian >= 0; --endian) {
            o1_spi9_init(ext, baudr, endian);
            setup_rc = tcm_setup(ext->Tcm);
            if (setup_rc == 0) break;
        }
    }
    if (setup_rc != 0) goto cleanup_tcm;

    (void)tcm_set_report(ext->Tcm, TCM_THP_RAW, 0);
    (void)tcm_set_report(ext->Tcm, TCM_TOUCH, 1);

    /* 5. Main adaptive polling loop */
    uint64_t last_active_ms = 0;
    int prev_active = 0;
    while (!__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) {
        if (o1_tcm_bus_attn(ext) != 0) {
            uint64_t now = o1_now_ms(ext);
            uint64_t idle = (last_active_ms && now >= last_active_ms) ? (now - last_active_ms) : 10000ULL;
            uint32_t slp = (prev_active || idle < 1500ULL) ? 1u : (idle < 5000ULL ? 6u : 20u);
            o1_sleep_ms(slp);
            continue;
        }
        for (unsigned drain = 0; drain < 6u && !__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE); ++drain) {
            if (drain > 0 && o1_tcm_bus_attn(ext) != 0) break;
            if (tcm_read_packet(ext->Tcm) != 0) break;
            if (ext->Tcm->pkt_code == TCM_THP_RAW) {
                (void)tcm_set_report(ext->Tcm, TCM_THP_RAW, 0);
                (void)tcm_set_report(ext->Tcm, TCM_TOUCH, 1);
                break;
            }
            if (ext->Tcm->pkt_code == TCM_TOUCH) {
                TCM_FRAME frame;
                if (tcm_decode_frame(&ext->Tcm->format, ext->Tcm->payload, ext->Tcm->pkt_len, &frame) == 0) {
                    uint8_t rep[O1_HID_INPUT_REPORT_BYTES];
                    uint64_t now = o1_now_ms(ext);
                    if (o1_build_hid_touch_report(&ext->Filter, &frame, now, o1_scan_time_100us(ext), rep)) {
                        last_active_ms = now;
                        o1_deliver_report(ext, rep);
                    }
                    int any = 0;
                    for (unsigned s = 0; s < TCM_SLOTS; ++s) if (ext->Filter.prev_down[s]) any = 1;
                    int edge = (any != prev_active);
                    prev_active = any;
                    if (edge) break;
                }
            } else if (ext->Tcm->pkt_code == TCM_IDENTIFY) {
                if (tcm_setup(ext->Tcm) == 0) {
                    (void)tcm_set_report(ext->Tcm, TCM_THP_RAW, 0);
                    (void)tcm_set_report(ext->Tcm, TCM_TOUCH, 1);
                }
                break;
            } else if (ext->Tcm->pkt_code == TCM_IDLE || ext->Tcm->pkt_code == TCM_NO_REPORT) {
                break;
            }
        }
        if (o1_tcm_bus_attn(ext) != 0) o1_sleep_ms(prev_active ? 1u : 2u);
    }

cleanup_tcm:
    if (ext->Tcm) {
        ExFreePoolWithTag(ext->Tcm, O1_POOL_TAG);
        ext->Tcm = NULL;
    }
done:
    if (ext->SpiRegs) {
        o1_spi9_wr(ext, DW_SPI_SSIENR, 0u);
        MmUnmapIoSpace((PVOID)ext->SpiRegs, 0x1000u);
        ext->SpiRegs = NULL;
    }
    if (ext->Gpio2MapBase) {
        MmUnmapIoSpace(ext->Gpio2MapBase, 0x1000u);
        ext->Gpio2MapBase = NULL;
        ext->Gpio2Regs = NULL;
    }
    if (ext->LockRegs) {
        MmUnmapIoSpace((PVOID)ext->LockRegs, 0x1000u);
        ext->LockRegs = NULL;
    }
    if (ext->SpmiRegs) {
        MmUnmapIoSpace((PVOID)ext->SpmiRegs, 0x1000u);
        ext->SpmiRegs = NULL;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------- WDM / HIDClass Dispatch Routines ---------- */

static void o1_skip_and_pass(DEVICE_OBJECT *dev, IRP *irp)
{
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
    (void)dev;
}

static NTSTATUS o1_pass_through(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    o1_skip_and_pass(dev, irp);
    return IofCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS o1_dispatch_power(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    o1_skip_and_pass(dev, irp);
    return PoCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS o1_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx)
{
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, IO_NO_INCREMENT, 0);
    return (NTSTATUS)0xC0000016; /* STATUS_MORE_PROCESSING_REQUIRED */
}

static NTSTATUS o1_forward_sync(DEVICE_OBJECT *lower, IRP *irp)
{
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1_memcpy(nxt, cur, 56u);
    nxt->Control = 0xE0u; /* SL_INVOKE_ON_SUCCESS | SL_INVOKE_ON_ERROR | SL_INVOKE_ON_CANCEL */
    nxt->CompletionRoutine = o1_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void o1_stop_worker(O1_TOUCH_EXT *ext)
{
    __atomic_store_n(&ext->StopFlag, 1, __ATOMIC_RELEASE);
    if (ext->ThreadObj) {
        KeWaitForSingleObject(ext->ThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(ext->ThreadObj);
        ext->ThreadObj = NULL;
    }
    if (ext->ThreadHandle) {
        ZwClose(ext->ThreadHandle);
        ext->ThreadHandle = NULL;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    while (ext->PendingCount > 0) {
        IRP *p = ext->PendingIrps[--ext->PendingCount];
        void *old_c = __atomic_exchange_n(&p->CancelRoutine, NULL, __ATOMIC_ACQ_REL);
        if (old_c) {
            KeReleaseSpinLock(&ext->Lock, irql);
            p->IoStatus.Status = STATUS_CANCELLED;
            p->IoStatus.Information = 0;
            IofCompleteRequest(p, IO_NO_INCREMENT);
            irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        }
    }
    KeReleaseSpinLock(&ext->Lock, irql);
}

static NTSTATUS o1_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)hde->MiniDeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1_forward_sync(hde->NextDeviceObject, irp);
        if (NT_SUCCESS(st) && !__atomic_exchange_n(&ext->Started, 1, __ATOMIC_ACQ_REL)) {
            __atomic_store_n(&ext->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, o1_touch_worker, ext))) {
                ext->ThreadHandle = th;
                (void)ObReferenceObjectByHandle(th, 0x001F03FFu, NULL, 0, &ext->ThreadObj, NULL);
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_REMOVE_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_STOP_DEVICE) {
        o1_stop_worker(ext);
        if (minor == IRP_MN_REMOVE_DEVICE && ext->SharedSyncHandle) {
            ZwClose(ext->SharedSyncHandle);
            ext->SharedSyncHandle = NULL;
            ext->SharedSyncEvent = NULL;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1_pass_through(dev, irp);
    }
    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
    }
    return o1_pass_through(dev, irp);
}

static NTSTATUS o1_dispatch_internal_ioctl(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)hde->MiniDeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (!irp->UserBuffer || out_len < sizeof(HID_DESCRIPTOR)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DESCRIPTOR hd;
            hd.bLength = sizeof(HID_DESCRIPTOR);
            hd.bDescriptorType = 0x21u;
            hd.bcdHID = 0x0100u;
            hd.bCountry = 0x00u;
            hd.bNumDescriptors = 1u;
            hd.bReportType = 0x22u;
            hd.wReportLength = (USHORT)sizeof(g_o1touch_report_desc);
            o1_memcpy(irp->UserBuffer, &hd, sizeof(hd));
            info = sizeof(hd);
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (!irp->UserBuffer || out_len < sizeof(g_o1touch_report_desc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1_memcpy(irp->UserBuffer, g_o1touch_report_desc, sizeof(g_o1touch_report_desc));
            info = sizeof(g_o1touch_report_desc);
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (!irp->UserBuffer || out_len < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DEVICE_ATTRIBUTES attr;
            o1_memzero(&attr, sizeof(attr));
            attr.Size = sizeof(HID_DEVICE_ATTRIBUTES);
            attr.VendorID = 0x06CBu;  /* Synaptics */
            attr.ProductID = 0x3910u; /* S3910 */
            attr.VersionNumber = 0x0100u;
            o1_memcpy(irp->UserBuffer, &attr, sizeof(attr));
            info = sizeof(attr);
        }
        break;

    case IOCTL_HID_READ_REPORT: {
        if (!irp->UserBuffer || out_len < O1_HID_INPUT_REPORT_BYTES) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        uint8_t queued[O1_HID_INPUT_REPORT_BYTES];
        int has_queued = 0;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        if (ext->RingCount > 0) {
            o1_memcpy(queued, ext->ReportRing[ext->RingHead], O1_HID_INPUT_REPORT_BYTES);
            ext->RingHead = (ext->RingHead + 1u) % O1_REPORT_Q_SIZE;
            ext->RingCount--;
            has_queued = 1;
        } else if (ext->PendingCount < O1_PENDING_IRP_MAX && !irp->Cancel) {
            sp->Control |= 0x01u; /* SL_PENDING_RETURNED */
            __atomic_store_n(&irp->CancelRoutine, o1_cancel_read_irp, __ATOMIC_RELEASE);
            ext->PendingIrps[ext->PendingCount++] = irp;
            KeReleaseSpinLock(&ext->Lock, irql);
            return STATUS_PENDING;
        } else {
            st = STATUS_INSUFFICIENT_RESOURCES;
        }
        KeReleaseSpinLock(&ext->Lock, irql);
        if (has_queued) {
            o1_memcpy(irp->UserBuffer, queued, O1_HID_INPUT_REPORT_BYTES);
            info = O1_HID_INPUT_REPORT_BYTES;
            st = STATUS_SUCCESS;
        }
        break;
    }

    case IOCTL_HID_GET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer) {
            st = STATUS_INVALID_PARAMETER;
        } else if (pkt->reportId == O1_HID_REPORT_ID_MAXCOUNT && pkt->reportBufferLen >= 2u) {
            pkt->reportBuffer[0] = O1_HID_REPORT_ID_MAXCOUNT;
            pkt->reportBuffer[1] = O1_HID_MAX_CONTACTS;
            info = 2u;
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_DEVICE_REQUEST;
        }
        break;
    }

    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    case IOCTL_HID_GET_STRING:
    case IOCTL_HID_GET_INDEXED_STRING: {
        static const WCHAR str_desc[] = L"Xiaomi 15S Pro Synaptics S3910 Touch Screen";
        ULONG bytes = sizeof(str_desc);
        if (!irp->UserBuffer || out_len < bytes) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1_memcpy(irp->UserBuffer, str_desc, bytes);
            info = bytes;
        }
        break;
    }

    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS o1_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *fdo)
{
    (void)drv;
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)fdo->DeviceExtension;
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)hde->MiniDeviceExtension;
    o1_memzero(ext, sizeof(*ext));
    ext->Fdo = fdo;
    ext->LowerDo = hde->NextDeviceObject;
    KeInitializeSpinLock(&ext->Lock);
    (void)KeQueryPerformanceCounter(&ext->PerfFreq);

    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->SharedSyncEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SharedSyncHandle);

    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    fdo->Flags |= DO_POWER_PAGABLE;
    return STATUS_SUCCESS;
}

static void o1_driver_unload(DRIVER_OBJECT *drv)
{
    (void)drv;
}

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i)
        DriverObject->MajorFunction[i] = o1_pass_through;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = o1_dispatch_internal_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = o1_dispatch_pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = o1_dispatch_power;
    DriverObject->DriverExtension->AddDevice = o1_add_device;
    DriverObject->DriverUnload = o1_driver_unload;

    HID_MINIDRIVER_REGISTRATION reg;
    o1_memzero(&reg, sizeof(reg));
    reg.Revision = 1u;
    reg.DevicesArePolled = 0;
    reg.DriverObject = DriverObject;
    reg.RegistryPath = RegistryPath;
    reg.DeviceExtensionSize = (ULONG)sizeof(O1_TOUCH_EXT);
    return HidRegisterMinidriver(&reg);
}

#endif /* !O1TOUCH_HOST_TEST */
