/*
 * o1touch.c — Xiaomi Pad 7 Ultra (jinghu / XRING O1) Goodix Berlin SPI9
 *             Windows 11 ARM64 HID Minidriver (pure WDM + hidclass, no WDF)
 *
 * Hardware verified against live_fdt.dts + stock kernel modules:
 *   - ACPI HID    : ACPI\XRNG9916
 *   - Bus         : DW APB SSI SPI9 @ 0xE1507000, HW lock @ 0xE1500000
 *   - Pinmux      : PAD_GPIO_077..079 = func 4 (SPI9 CLK/MOSI/MISO)
 *                   PAD_GPIO_080 = func 0 (CS, GPIO2 bit 16 -> DR1 @ 0x0C bit 0!)
 *                   PAD_GPIO_074 = func 0 (RESET, GPIO2 bit 10 -> DR0 @ 0x08 bit 10)
 *                   PAD_GPIO_076 = func 0 (IRQ, GPIO2 bit 12 -> EXT @ 0x50 bit 12, active low)
 *   - PMIC SPMI   : mldo1 1.80V (0x0A0C / 0x0A0F=0x0F)
 *                   hldo5 3.30V (0x0A30 / 0x0A33=0x18)
 *   - FF-A        : xsp1 (0x8001) pinned to CPU 0, serialized with o1wifi via
 *                   \BaseNamedObjects\O1SpmiFfaSync
 *   - Panel       : Goodix Berlin SPI, panel-max-x=21360, panel-max-y=32000 (10x super-res)
 *                   Windows GOP landscape 3200x2136 -> default Rotation=3 (90 deg CCW)
 *   - Diagnostic  : writes bringup & first-frame telemetry to C:\Windows\O1Drivers\o1touch.log
 */

#include <stddef.h>
#include <stdint.h>

/* ---------- Minimal ARM64 WDM & HIDClass ABI (verified on Build 26100/26200) ---------- */

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN;
typedef uint8_t  UCHAR;
typedef uint8_t  KIRQL;
typedef uint16_t USHORT;
typedef uint16_t WCHAR;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef int64_t  LONGLONG;
typedef uint64_t ULONGLONG;
typedef uint64_t ULONG_PTR;
typedef void    *PVOID;
typedef void    *HANDLE;

#define STATUS_SUCCESS                ((NTSTATUS)0x00000000)
#define STATUS_PENDING                ((NTSTATUS)0x00000103)
#define STATUS_UNSUCCESSFUL           ((NTSTATUS)0xC0000001)
#define STATUS_NOT_IMPLEMENTED        ((NTSTATUS)0xC0000002)
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000D)
#define STATUS_NO_SUCH_DEVICE         ((NTSTATUS)0xC000000E)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_NOT_SUPPORTED          ((NTSTATUS)0xC00000BB)
#define STATUS_CANCELLED              ((NTSTATUS)0xC0000120)
#define NT_SUCCESS(s)                 ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                  0x00
#define IRP_MJ_CLOSE                   0x02
#define IRP_MJ_DEVICE_CONTROL          0x0E
#define IRP_MJ_INTERNAL_DEVICE_CONTROL 0x0F
#define IRP_MJ_SHUTDOWN                0x10
#define IRP_MJ_POWER                   0x16
#define IRP_MJ_SYSTEM_CONTROL          0x17
#define IRP_MJ_PNP                     0x1B
#define IRP_MJ_MAXIMUM_FUNCTION        0x1B

#define IRP_MN_START_DEVICE            0x00
#define IRP_MN_QUERY_REMOVE_DEVICE     0x01
#define IRP_MN_REMOVE_DEVICE           0x02
#define IRP_MN_CANCEL_REMOVE_DEVICE    0x03
#define IRP_MN_STOP_DEVICE             0x04
#define IRP_MN_QUERY_STOP_DEVICE       0x05
#define IRP_MN_CANCEL_STOP_DEVICE      0x06
#define IRP_MN_SURPRISE_REMOVAL        0x17

#define DO_DEVICE_INITIALIZING         0x00000080u
#define DO_POWER_PAGABLE               0x00002000u

#define POOL_FLAG_NON_PAGED            0x0000000000000040ULL
#define IO_NO_INCREMENT                0
#define IO_KEYBOARD_INCREMENT          6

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

#define HID_STRING_ID_IMANUFACTURER  0x0Eu
#define HID_STRING_ID_IPRODUCT       0x0Fu
#define HID_STRING_ID_ISERIALNUMBER  0x10u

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
    HANDLE RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
} IO_STATUS_BLOCK;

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
} KEVENT;

typedef struct _GROUP_AFFINITY {
    ULONG_PTR Mask;
    USHORT Group;
    USHORT Reserved[3];
} GROUP_AFFINITY;

typedef struct _KEY_VALUE_PARTIAL_INFORMATION {
    ULONG TitleIndex;
    ULONG Type;
    ULONG DataLength;
    UCHAR Data[1];
} KEY_VALUE_PARTIAL_INFORMATION;

struct _DEVICE_OBJECT;
struct _DRIVER_OBJECT;
struct _IRP;

typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *, struct _DEVICE_OBJECT *);
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
typedef void (*PDRIVER_CANCEL)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *, struct _IRP *, PVOID);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject;
    PDRIVER_ADD_DEVICE AddDevice;
    ULONG Count;
    UNICODE_STRING ServiceKeyName;
} DRIVER_EXTENSION;

typedef struct _DRIVER_OBJECT {
    int16_t Type;
    int16_t Size;
    struct _DEVICE_OBJECT *DeviceObject;
    ULONG Flags;
    PVOID DriverStart;
    ULONG DriverSize;
    PVOID DriverSection;
    DRIVER_EXTENSION *DriverExtension;
    UNICODE_STRING DriverName;
    PUNICODE_STRING HardwareDatabase;
    PVOID FastIoDispatch;
    PVOID DriverInit;
    PVOID DriverStartIo;
    PDRIVER_UNLOAD DriverUnload;
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
} DRIVER_OBJECT;

typedef struct _DEVICE_OBJECT {
    int16_t Type;
    uint16_t Size;
    LONG ReferenceCount;
    DRIVER_OBJECT *DriverObject;
    struct _DEVICE_OBJECT *NextDevice;
    struct _DEVICE_OBJECT *AttachedDevice;
    struct _IRP *CurrentIrp;
    PVOID Timer;
    ULONG Flags;
    ULONG Characteristics;
    PVOID Vpb;
    PVOID DeviceExtension;
    ULONG DeviceType;
    char StackSize;
    UCHAR _pad[256];
} DEVICE_OBJECT;

#pragma pack(push, 8)
typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR Flags;
    UCHAR Control;
    union {
        struct {
            ULONG OutputBufferLength;
            ULONG _pad0;
            ULONG InputBufferLength;
            ULONG _pad1;
            ULONG IoControlCode;
            ULONG _pad2;
            PVOID Type3InputBuffer;
        } DeviceIoControl;
        struct {
            PVOID Arg1;
            PVOID Arg2;
            PVOID Arg3;
            PVOID Arg4;
        } Others;
    } Parameters;
    DEVICE_OBJECT *DeviceObject;
    PVOID FileObject;
    PIO_COMPLETION_ROUTINE CompletionRoutine;
    PVOID Context;
} IO_STACK_LOCATION;
#pragma pack(pop)

typedef struct _IRP {
    int16_t Type;
    uint16_t Size;
    PVOID MdlAddress;
    ULONG Flags;
    union {
        struct _IRP *MasterIrp;
        LONG IrpCount;
        PVOID SystemBuffer;
    } AssociatedIrp;
    LIST_ENTRY ThreadListEntry;
    IO_STATUS_BLOCK IoStatus;
    char RequestorMode;
    BOOLEAN PendingReturned;
    char StackCount;
    char CurrentLocation;
    BOOLEAN Cancel;
    KIRQL CancelIrql;
    char ApcEnvironment;
    UCHAR AllocationFlags;
    IO_STATUS_BLOCK *UserIosb;
    KEVENT *UserEvent;
    union {
        struct {
            PVOID UserApcRoutine;
            PVOID UserApcContext;
        } AsynchronousParameters;
        LONGLONG AllocationSize;
    } Overlay;
    PDRIVER_CANCEL CancelRoutine;
    PVOID UserBuffer;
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
} IRP;

#pragma pack(push, 1)
typedef struct _HID_DESCRIPTOR {
    UCHAR bLength;
    UCHAR bDescriptorType;
    USHORT bcdHID;
    UCHAR bCountry;
    UCHAR bNumDescriptors;
    struct {
        UCHAR bReportType;
        USHORT wReportLength;
    } DescriptorList[1];
} HID_DESCRIPTOR;
#pragma pack(pop)

typedef struct _HID_DEVICE_ATTRIBUTES {
    ULONG Size;
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
    USHORT Reserved[11];
} HID_DEVICE_ATTRIBUTES;

typedef struct _HID_XFER_PACKET {
    UCHAR *reportBuffer;
    ULONG reportBufferLen;
    UCHAR reportId;
} HID_XFER_PACKET;

typedef struct _HID_MINIDRIVER_REGISTRATION {
    ULONG Revision;
    DRIVER_OBJECT *DriverObject;
    PUNICODE_STRING RegistryPath;
    ULONG DeviceExtensionSize;
    BOOLEAN DevicesArePolled;
    UCHAR Reserved[3];
} HID_MINIDRIVER_REGISTRATION;

typedef struct _HID_DEVICE_EXTENSION {
    DEVICE_OBJECT *PhysicalDeviceObject;
    DEVICE_OBJECT *NextDeviceObject;
    PVOID MiniDeviceExtension;
} HID_DEVICE_EXTENSION;

#ifndef O1TOUCH_HOST_TEST
_Static_assert(offsetof(IRP, AssociatedIrp) == 0x18, "IRP.AssociatedIrp offset");
_Static_assert(offsetof(IRP, IoStatus) == 0x30, "IRP.IoStatus offset");
_Static_assert(offsetof(IRP, CancelRoutine) == 0x68, "IRP.CancelRoutine offset");
_Static_assert(offsetof(IRP, UserBuffer) == 0x70, "IRP.UserBuffer offset");
_Static_assert(offsetof(IRP, Tail.Overlay.CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation offset");
_Static_assert(sizeof(IO_STACK_LOCATION) == 0x48, "IO_STACK_LOCATION size");
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.DeviceIoControl.IoControlCode) == 0x18, "IoControlCode offset");
_Static_assert(offsetof(IO_STACK_LOCATION, CompletionRoutine) == 0x38, "CompletionRoutine offset");
_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction) == 0x70, "MajorFunction offset");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DeviceExtension offset");
_Static_assert(sizeof(HID_DESCRIPTOR) == 9, "HID_DESCRIPTOR size");
_Static_assert(sizeof(HID_DEVICE_ATTRIBUTES) == 32, "HID_DEVICE_ATTRIBUTES size");

__declspec(dllimport) NTSTATUS HidRegisterMinidriver(HID_MINIDRIVER_REGISTRATION *Reg);
__declspec(dllimport) PVOID ExAllocatePool2(ULONGLONG Flags, size_t NumberOfBytes, ULONG Tag);
__declspec(dllimport) void ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) PVOID MmMapIoSpace(LONGLONG PhysicalAddress, size_t NumberOfBytes, ULONG CacheType);
__declspec(dllimport) void MmUnmapIoSpace(PVOID BaseAddress, size_t NumberOfBytes);
__declspec(dllimport) void KeInitializeSpinLock(ULONG_PTR *SpinLock);
__declspec(dllimport) KIRQL KeAcquireSpinLockRaiseToDpc(ULONG_PTR *SpinLock);
__declspec(dllimport) void KeReleaseSpinLock(ULONG_PTR *SpinLock, KIRQL NewIrql);
__declspec(dllimport) void KeInitializeEvent(KEVENT *Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG Reason, char Mode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char Mode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) LONGLONG KeQueryPerformanceCounter(LONGLONG *PerformanceFrequency);
__declspec(dllimport) void KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) void KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) KEVENT *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) void RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInfo);
__declspec(dllimport) void ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS ZwOpenKey(HANDLE *KeyHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes);
__declspec(dllimport) NTSTATUS ZwQueryValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG InfoClass, PVOID Info, ULONG Length, ULONG *ResultLength);
__declspec(dllimport) NTSTATUS ZwSetValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG TitleIndex, ULONG Type, PVOID Data, ULONG DataSize);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LONGLONG *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LONGLONG *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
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
 * Xiaomi Pad 7 Ultra (jinghu): 14.0" 3:2 landscape (296.0 mm x 197.6 mm, 3200x2136)
 * Input Report ID 1 (64 bytes total):
 *   Byte 0      : Report ID = 1
 *   Bytes 1..60 : 10 finger collections x 6 bytes each:
 *                   byte +0: bit0=Tip Switch, bit1=Confidence, bits2..7=padding(0)
 *                   byte +1: Contact Identifier (0..255)
 *                   bytes +2..3: X (uint16 LE, 0..32767, physical 0..2960 = 296.0 mm)
 *                   bytes +4..5: Y (uint16 LE, 0..32767, physical 0..1976 = 197.6 mm)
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
    0x46, 0x90, 0x0B,             /*   Physical Maximum (2960 = 296.0 mm) */ \
    0x81, 0x02,                   /*   Input (Data,Var,Abs) */ \
    0x09, 0x31,                   /*   Usage (Y) */ \
    0x46, 0xB8, 0x07,             /*   Physical Maximum (1976 = 197.6 mm) */ \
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
    0x05, 0x0D,                   /* Usage Page (Digitizers) */
    0x09, 0x56,                   /* Usage (Scan Time) */
    0x15, 0x00,                   /*   Logical Minimum (0) */
    0x27, 0xFF, 0xFF, 0x00, 0x00, /*   Logical Maximum (65535) */
    0x55, 0x0C,                   /*   Unit Exponent (-4 -> 100 us) */
    0x66, 0x01, 0x10,             /*   Unit (SI Lin: Time s) */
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

/* ---------- Goodix Berlin SPI Protocol Core (self-contained, host-testable) ---------- */

#define GTP_SLOTS               10u
#define GTP_PANEL_MAX_X         21360u /* 0x5370 from live_fdt.dts (10x super-res of 2136) */
#define GTP_PANEL_MAX_Y         32000u /* 0x7D00 from live_fdt.dts (10x super-res of 3200) */
#define GTP_SPI_FLAG_WRITE      0xF0u
#define GTP_SPI_FLAG_READ       0xF1u
#define GTP_SPI_RD_PREFIX_LEN   8u     /* [0xF1, addr3..0, 0xFF, 0xFF, 0xFF] */
#define GTP_SPI_WR_PREFIX_LEN   5u     /* [0xF0, addr3..0] */
#define GTP_REG_SPI_MODE        0x0000C981u
#define GTP_REG_DEV_CONFIRM     0x00010000u
#define GTP_IC_INFO_ADDR_BRLD   0x00010070u
#define GTP_IC_INFO_ADDR_BRLA   0x00010068u
#define GTP_IC_INFO_MAX_LEN     1024u
#define GTP_TOUCH_HEAD_BYTES    8u
#define GTP_TOUCH_FIRST_READ    26u    /* 8B head + 2*8B points + 2B checksum */
#define GTP_TOUCH_POINT_BYTES   8u
#define GTP_TOUCH_BUF_MAX       128u
#define GTP_THP_MAX_ROWS        64u
#define GTP_THP_MAX_COLS        96u
#define GTP_THP_MAX_NODES       (GTP_THP_MAX_ROWS * GTP_THP_MAX_COLS)
#define GTP_THP_DEF_ROWS        51u    /* hal_row_num=51 from ic_info[28] & jinghu_goodix_thp_config.ini */
#define GTP_THP_DEF_COLS        76u    /* hal_col_num=76 from ic_info[29] & jinghu_goodix_thp_config.ini */
#define GTP_THP_HDR_LEN         16u
#define GTP_THP_SUB_TYPE_MUTUAL 10u    /* 0x000A mutual capacitance 51x76 int16 matrix */
#define GTP_THP_SUB_MUTUAL_HDR  12u
#define GTP_THP_DEF_SUB2_OFF    0x00BAu
#define GTP_THP_FULL_FRAME_MAX  9600u  /* fits full 9048B jinghu THP frame + 32-bit checksum */
#define GTP_SPI_XFER_BUF_MAX    10240u /* fits 8B prefix + full 9048B frame in one burst */
#define GTP_CMD_BUF_LEN         16u
#define GTP_CMD_ACK_OK          0x80u
#define GTP_CMD_HTC_RAW         0x90u  /* goodix_htc_enable_touch_raw(0/1) */
#define GTP_CMD_HTC_COORD       0x91u  /* goodix_htc_enable_touch_coord(0/1) */
#define GTP_CMD_HTC_SCAN_RATE   0x9Du  /* goodix_htc_set_active_scan_rate: 3=60Hz, 0=68Hz, 1=120Hz, 2=135Hz */
#define GTP_SCAN_RATE_60HZ      0x03u
#define GTP_COORD_SUPER_RES_EN  0x81u

typedef struct _GTP_CONTACT {
    uint8_t  down;
    uint16_t x; /* normalized 0..32767 */
    uint16_t y; /* normalized 0..32767 */
    uint16_t raw_x;
    uint16_t raw_y;
    uint16_t w;
} GTP_CONTACT;

typedef struct _GTP_FRAME {
    GTP_CONTACT contact[GTP_SLOTS];
    uint8_t     touch_num;
} GTP_FRAME;

typedef struct _GTP_IC_INFO {
    uint16_t length;
    uint8_t  version_valid;
    uint32_t ic_info_addr;
    uint32_t cmd_addr;
    uint32_t fw_buf_addr;
    uint32_t touch_data_addr;
    uint32_t frame_data_addr;
    uint32_t max_x;
    uint32_t max_y;
    uint8_t  drv_num; /* rows (51 on jinghu) */
    uint8_t  sen_num; /* cols (76 on jinghu) */
    uint8_t  pid[8];
} GTP_IC_INFO;

typedef struct _GTP_THP_STATE {
    uint32_t mutual_addr;
    uint32_t mutual_off;
    uint16_t frame_len;
    uint8_t  nsub;
    uint8_t  rows;
    uint8_t  cols;
    uint16_t nodes;
    uint8_t  tlv_ready;
    uint8_t  use_full_frame;
    uint8_t  have_seq;
    uint8_t  last_seq;
    uint8_t  calibrated;
    uint16_t cal_frames;
    int8_t   polarity;       /* Fixed -1 (diff = base - raw, proven on jinghu 7997F) */
    uint8_t  polarity_logged;
    int32_t  base_avg;
    int32_t  base_min;
    int32_t  base_max;
    int32_t  cal_noise_max;
    int32_t  max_row_med;
    int32_t  max_col_med;
    int32_t  last_peak;
    int32_t  last_sum;
    uint8_t  last_peak_r;
    uint8_t  last_peak_c;
    int32_t  seen_max_pos;
    int32_t  seen_max_neg;
    uint32_t good_frames;
    uint32_t bad_hdr_cnt;
    uint32_t bad_csum_cnt;
    uint32_t bad_raw_cnt;
    uint32_t tear_cnt;
    uint32_t line_burst_cnt;
    uint16_t neg_hold_frames;
    uint16_t idle_quiet_frames;
    uint8_t  slot_active[GTP_SLOTS]; /* 0=free, 1=candidate(1 frame), 2=active(>=2 frames, emitted) */
    uint16_t slot_x[GTP_SLOTS];
    uint16_t slot_y[GTP_SLOTS];
    uint16_t slot_raw_x[GTP_SLOTS];
    uint16_t slot_raw_y[GTP_SLOTS];
    uint16_t slot_w[GTP_SLOTS];
    int32_t  slot_peak[GTP_SLOTS];
    int32_t  slot_sum[GTP_SLOTS];
    uint8_t  slot_pr[GTP_SLOTS];
    uint8_t  slot_pc[GTP_SLOTS];
    int32_t  base_q4[GTP_THP_MAX_NODES];
    int16_t  raw_mat[GTP_THP_MAX_NODES];
    int16_t  diff_mat[GTP_THP_MAX_NODES];
} GTP_THP_STATE;

typedef struct _GTP_BUS {
    /* Full-duplex single-CS SPI transaction: tx (len bytes) -> rx (len bytes, optional) */
    int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    /* Read IRQ pin: 0 = asserted (active low), 1 = idle */
    int (*irq_level)(void *ctx);
    void (*wait_us)(void *ctx, unsigned us);
    void (*wait_ms)(void *ctx, unsigned ms);
    void *ctx;
} GTP_BUS;

typedef struct _GTP_STATE {
    GTP_BUS     bus;
    GTP_IC_INFO info;
    uint8_t     spi_dummy_bytes; /* 3 for BerlinB/D (8B prefix), 4 fallback if needed */
    int         spi_mode_rc;
    int         confirm_rc;
    int         htc_raw_rc;
    uint8_t     htc_raw_ack;
    int         htc_coord_rc;
    uint8_t     htc_coord_ack;
    uint8_t     tx_buf[GTP_SPI_XFER_BUF_MAX];
    uint8_t     rx_buf[GTP_SPI_XFER_BUF_MAX];
    uint8_t     ic_raw[GTP_IC_INFO_MAX_LEN];
    uint8_t     touch_buf[GTP_TOUCH_BUF_MAX];
    uint8_t     thp_hdr[GTP_THP_HDR_LEN];
    uint8_t     thp_full[GTP_THP_FULL_FRAME_MAX];
    GTP_THP_STATE thp;
} GTP_STATE;

static uint16_t gtp_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t gtp_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* Goodix Berlin checksum_cmp(..., mode=0): sum of first (len-2) bytes == le16(data[len-2..len-1]) */
static int gtp_checksum_ok(const uint8_t *data, size_t len)
{
    if (!data || len < 3u) return 0;
    uint32_t sum = 0;
    for (size_t i = 0; i + 2u < len; ++i) sum += data[i];
    uint16_t expected = gtp_le16(data + len - 2u);
    return ((uint16_t)(sum & 0xFFFFu) == expected) ? 1 : 0;
}

/* Goodix Berlin checksum_cmp(..., mode=1) from goodix_core_jinghu.ko (0xf290..0xf388):
 * 32-bit sum of u16 LE words over data[0 .. len-5] == le32(data[len-4 .. len-1]). */
static int gtp_checksum32_ok(const uint8_t *data, size_t len)
{
    if (!data || len < 6u || (len & 1u) != 0u) return 0;
    uint32_t sum = 0;
    for (size_t i = 0; i + 4u < len; i += 2u) {
        sum += (uint32_t)gtp_le16(data + i);
    }
    uint32_t expected = gtp_le32(data + len - 4u);
    return (sum == expected) ? 1 : 0;
}

static int gtp_is_risk_data(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return 1;
    uint8_t first = data[0];
    if (first != 0x00u && first != 0xFFu) return 0;
    size_t check = (len < 16u) ? len : 16u;
    for (size_t i = 1u; i < check; ++i) {
        if (data[i] != first) return 0;
    }
    return 1;
}

static int gtp_spi_read(GTP_STATE *gtp, uint32_t addr, uint8_t *out, size_t len)
{
    if (!gtp || !out || len == 0 || len > (GTP_SPI_XFER_BUF_MAX - 16u)) return -1;
    size_t prefix = 5u + (size_t)(gtp->spi_dummy_bytes ? gtp->spi_dummy_bytes : 3u);
    size_t total = prefix + len;
    if (total > sizeof(gtp->tx_buf)) return -1;

    gtp->tx_buf[0] = GTP_SPI_FLAG_READ;
    gtp->tx_buf[1] = (uint8_t)((addr >> 24) & 0xFFu);
    gtp->tx_buf[2] = (uint8_t)((addr >> 16) & 0xFFu);
    gtp->tx_buf[3] = (uint8_t)((addr >> 8) & 0xFFu);
    gtp->tx_buf[4] = (uint8_t)(addr & 0xFFu);
    for (size_t i = 5u; i < total; ++i) gtp->tx_buf[i] = 0xFFu;

    int rc = gtp->bus.xfer(gtp->bus.ctx, gtp->tx_buf, gtp->rx_buf, total);
    if (rc != 0) return rc;
    o1_memcpy(out, gtp->rx_buf + prefix, len);
    return 0;
}

static int gtp_spi_write(GTP_STATE *gtp, uint32_t addr, const uint8_t *data, size_t len)
{
    if (!gtp || !data || len == 0 || len > (GTP_SPI_XFER_BUF_MAX - 16u)) return -1;
    size_t total = GTP_SPI_WR_PREFIX_LEN + len;
    if (total > sizeof(gtp->tx_buf)) return -1;

    gtp->tx_buf[0] = GTP_SPI_FLAG_WRITE;
    gtp->tx_buf[1] = (uint8_t)((addr >> 24) & 0xFFu);
    gtp->tx_buf[2] = (uint8_t)((addr >> 16) & 0xFFu);
    gtp->tx_buf[3] = (uint8_t)((addr >> 8) & 0xFFu);
    gtp->tx_buf[4] = (uint8_t)(addr & 0xFFu);
    o1_memcpy(gtp->tx_buf + GTP_SPI_WR_PREFIX_LEN, data, len);

    return gtp->bus.xfer(gtp->bus.ctx, gtp->tx_buf, NULL, total);
}

/*
 * Exact binary parser matching brl_get_ic_info (0xca14..0xcea4 in goodix_core_jinghu.ko):
 *   raw[0..1]   : ic_info length (u16 LE)
 *   raw[2..31]  : version/feature fixed header (30 bytes)
 *   raw[32]     : c0 <= 5  -> skip c0 * 2 bytes
 *   next byte   : c1 <= 10 -> skip c1 * 2 bytes
 *   next byte   : c2 <= 10 -> skip c2 * 2 bytes
 *   next byte   : c3 <= 10 -> skip c3 * 2 bytes
 *   next byte   : c4 <= 8  -> skip c4 * 2 bytes
 *   misc_base   : x8 (mapped to struct offset +123):
 *     misc_base + 0   (off 123): cmd_addr (u32 LE)
 *     misc_base + 18  (off 141): fw_buf_addr (u32 LE)
 *     misc_base + 44  (off 167): touch_data_addr (u32 LE)  <-- brl_event_handler [x20,#211] = ic_info@44 + 167!
 *     misc_base + 24  (off 147): frame_data_addr (u32 LE)  <-- brl_event_handler [x20,#191] = ic_info@44 + 147!
 */
static int gtp_parse_ic_info(const uint8_t *raw, size_t len, GTP_IC_INFO *out)
{
    if (!raw || !out || len < 160u || len > GTP_IC_INFO_MAX_LEN) return -1;
    if (gtp_is_risk_data(raw, len)) return -2;
    if (!gtp_checksum_ok(raw, len)) return -3;

    uint16_t decl_len = gtp_le16(raw);
    if (decl_len < 160u || decl_len > len) return -4;

    size_t pos = 32u;
    static const uint8_t max_counts[5] = { 5u, 10u, 10u, 10u, 8u };
    for (unsigned i = 0; i < 5u; ++i) {
        if (pos >= len) return -5;
        uint8_t cnt = raw[pos++];
        if (cnt > max_counts[i]) return -6;
        pos += (size_t)cnt * 2u;
    }
    /* Need at least 124 bytes from misc_base */
    if (pos + 124u > len) return -7;

    const uint8_t *misc = raw + pos;
    uint32_t cmd_addr        = gtp_le32(misc + 0u);
    uint32_t fw_buf_addr     = gtp_le32(misc + 18u);
    uint32_t frame_data_addr = gtp_le32(misc + 24u);
    uint32_t touch_data_addr = gtp_le32(misc + 44u);
    if (cmd_addr == 0u || fw_buf_addr == 0u || touch_data_addr == 0u) return -8;

    out->length          = decl_len;
    out->version_valid   = 1u;
    out->cmd_addr        = cmd_addr;
    out->fw_buf_addr     = fw_buf_addr;
    out->frame_data_addr = frame_data_addr;
    out->touch_data_addr = touch_data_addr;
    out->max_x           = GTP_PANEL_MAX_X;
    out->max_y           = GTP_PANEL_MAX_Y;
    /* BerlinD ic_info[28..29]: drv_num (rows=51) & sen_num (cols=76) verified live on jinghu */
    uint8_t drv = raw[28];
    uint8_t sen = raw[29];
    if (drv >= 10u && drv <= GTP_THP_MAX_ROWS && sen >= 10u && sen <= GTP_THP_MAX_COLS &&
        ((uint32_t)drv * (uint32_t)sen) <= GTP_THP_MAX_NODES) {
        out->drv_num = drv;
        out->sen_num = sen;
    } else {
        out->drv_num = GTP_THP_DEF_ROWS;
        out->sen_num = GTP_THP_DEF_COLS;
    }
    /* raw[2..9] carries product/version metadata */
    o1_memcpy(out->pid, raw + 2u, 8u);
    return 0;
}

static int gtp_select_spi_mode(GTP_STATE *gtp)
{
    uint8_t mode = 0x70u;
    uint8_t rb = 0u;
    for (unsigned t = 0; t < 3u; ++t) {
        if (gtp_spi_write(gtp, GTP_REG_SPI_MODE, &mode, 1u) == 0 &&
            gtp_spi_read(gtp, GTP_REG_SPI_MODE, &rb, 1u) == 0 &&
            rb == mode) {
            return 0;
        }
        if (gtp->bus.wait_ms) gtp->bus.wait_ms(gtp->bus.ctx, 5u);
    }
    return -1;
}

static int gtp_dev_confirm(GTP_STATE *gtp)
{
    uint8_t tx[8];
    uint8_t rx[8];
    for (unsigned i = 0; i < 8u; ++i) tx[i] = 0xAAu;
    for (unsigned t = 0; t < 3u; ++t) {
        o1_memzero(rx, sizeof(rx));
        if (gtp_spi_write(gtp, GTP_REG_DEV_CONFIRM, tx, 8u) == 0 &&
            gtp_spi_read(gtp, GTP_REG_DEV_CONFIRM, rx, 8u) == 0) {
            int ok = 1;
            for (unsigned i = 0; i < 8u; ++i) {
                if (rx[i] != 0xAAu) { ok = 0; break; }
            }
            if (ok) return 0;
        }
        if (gtp->bus.wait_ms) gtp->bus.wait_ms(gtp->bus.ctx, 10u);
    }
    return -1;
}

static int gtp_fetch_ic_info_at(GTP_STATE *gtp, uint32_t base_addr)
{
    for (unsigned t = 0; t < 3u; ++t) {
        uint8_t len_raw[2] = { 0, 0 };
        if (gtp_spi_read(gtp, base_addr, len_raw, 2u) != 0) continue;
        uint16_t ilen = gtp_le16(len_raw);
        if (ilen < 160u || ilen >= GTP_IC_INFO_MAX_LEN) continue;
        o1_memzero(gtp->ic_raw, sizeof(gtp->ic_raw));
        if (gtp_spi_read(gtp, base_addr, gtp->ic_raw, ilen) != 0) continue;
        if (gtp_parse_ic_info(gtp->ic_raw, ilen, &gtp->info) == 0) {
            gtp->info.ic_info_addr = base_addr;
            return 0;
        }
        if (gtp->bus.wait_ms) gtp->bus.wait_ms(gtp->bus.ctx, 15u);
    }
    return -1;
}

static int gtp_setup(GTP_STATE *gtp)
{
    gtp->spi_dummy_bytes = 3u;
    gtp->spi_mode_rc = gtp_select_spi_mode(gtp);
    gtp->confirm_rc  = gtp_dev_confirm(gtp);
    /* Try BerlinD (0x10070) first, then BerlinA/B (0x10068) */
    if (gtp_fetch_ic_info_at(gtp, GTP_IC_INFO_ADDR_BRLD) == 0) return 0;
    if (gtp_fetch_ic_info_at(gtp, GTP_IC_INFO_ADDR_BRLA) == 0) return 0;
    return (gtp->confirm_rc == 0) ? -2 : -1;
}

/*
 * Exact Goodix Berlin command protocol matching brl_send_cmd (0xb650 in goodix_core_jinghu.ko):
 *   cmd_buf[0]       = 0x00 (state)
 *   cmd_buf[1]       = 0x00 (ack)
 *   cmd_buf[2]       = len = 4 + dlen (includes len, cmd, data[0..dlen-1], and 2B csum)
 *   cmd_buf[3]       = cmd
 *   cmd_buf[4..3+dl] = data[0..dlen-1]
 *   cmd_buf[4+dl..5+dl] = 16-bit LE byte sum of cmd_buf[2 .. 3+dlen]
 * Writes 16B to cmd_addr (0x10174), polls rx[1] up to 6x per attempt (up to 6 attempts)
 * until rx[1] == 0x80 (ACK OK), then waits 15 ms.
 */
static void gtp_build_cmd_packet(uint8_t cmd, const uint8_t *data, uint8_t dlen,
                                 uint8_t out_buf[GTP_CMD_BUF_LEN])
{
    o1_memzero(out_buf, GTP_CMD_BUF_LEN);
    if (dlen > 10u) dlen = 10u;
    uint8_t total_len = (uint8_t)(4u + dlen);
    out_buf[0] = 0x00u;
    out_buf[1] = 0x00u;
    out_buf[2] = total_len;
    out_buf[3] = cmd;
    for (uint8_t i = 0; i < dlen; ++i) {
        out_buf[4u + i] = data ? data[i] : 0x00u;
    }
    uint32_t sum = 0;
    for (uint8_t i = 0; i < (uint8_t)(total_len - 2u); ++i) {
        sum += out_buf[2u + i];
    }
    out_buf[2u + (total_len - 2u)] = (uint8_t)(sum & 0xFFu);
    out_buf[3u + (total_len - 2u)] = (uint8_t)((sum >> 8) & 0xFFu);
}

static int gtp_send_cmd(GTP_STATE *gtp, uint8_t cmd, const uint8_t *data, uint8_t dlen,
                        uint8_t *ack_out)
{
    if (!gtp || gtp->info.cmd_addr == 0u || dlen > 10u) return -1;
    uint8_t tx[GTP_CMD_BUF_LEN];
    uint8_t rx[GTP_CMD_BUF_LEN];
    gtp_build_cmd_packet(cmd, data, dlen, tx);

    uint8_t last_ack = 0xFFu;
    for (unsigned attempt = 0; attempt < 6u; ++attempt) {
        if (gtp_spi_write(gtp, gtp->info.cmd_addr, tx, GTP_CMD_BUF_LEN) != 0) {
            if (ack_out) *ack_out = last_ack;
            return -2;
        }
        for (unsigned poll = 0; poll < 6u; ++poll) {
            o1_memzero(rx, sizeof(rx));
            if (gtp_spi_read(gtp, gtp->info.cmd_addr, rx, GTP_CMD_BUF_LEN) != 0) {
                if (ack_out) *ack_out = last_ack;
                return -3;
            }
            last_ack = rx[1];
            if (rx[1] == GTP_CMD_ACK_OK) {
                if (gtp->bus.wait_ms) gtp->bus.wait_ms(gtp->bus.ctx, 15u);
                if (ack_out) *ack_out = last_ack;
                return 0;
            }
            if (rx[1] == 0x00u || rx[1] == 0x02u) {
                if (gtp->bus.wait_ms) gtp->bus.wait_ms(gtp->bus.ctx, 2u);
                continue;
            }
            if (rx[1] == 0x03u) {
                if (gtp->bus.wait_ms) gtp->bus.wait_ms(gtp->bus.ctx, 10u);
            }
            if (gtp->bus.wait_ms) gtp->bus.wait_ms(gtp->bus.ctx, 2u);
            break;
        }
    }
    if (ack_out) *ack_out = last_ack;
    return -4;
}

/*
 * jinghu Goodix 7997F flash firmware boots into Xiaomi THP raw-frame mode (0x1036C) by default,
 * leaving firmware touch coordinates at touch_data_addr (0x10274) disabled (all zeros).
 * Switch out of THP raw mode and enable 10x super-resolution on-chip coordinate reporting,
 * matching goodix_htc_enable(0) in goodix_core_jinghu.ko (0x8bd4 -> 0x23044 + 0x2327c).
 */
static int __attribute__((unused)) gtp_enable_coord_mode(GTP_STATE *gtp)
{
    uint8_t raw_off = 0x00u;
    uint8_t coord_on = GTP_COORD_SUPER_RES_EN;
    gtp->htc_raw_ack = 0xFFu;
    gtp->htc_coord_ack = 0xFFu;
    gtp->htc_raw_rc = gtp_send_cmd(gtp, GTP_CMD_HTC_RAW, &raw_off, 1u, &gtp->htc_raw_ack);
    gtp->htc_coord_rc = gtp_send_cmd(gtp, GTP_CMD_HTC_COORD, &coord_on, 1u, &gtp->htc_coord_ack);
    return (gtp->htc_coord_rc == 0) ? 0 : gtp->htc_coord_rc;
}

static uint16_t gtp_scale_coord(uint32_t v, uint32_t max_v)
{
    if (max_v == 0u) return 0u;
    if (v >= max_v) return 32767u;
    return (uint16_t)((v * 32767u + (max_v / 2u)) / max_v);
}

/*
 * Decode touch packet buffer laid out as:
 *   buf[0..7]             : 8B header (checksum at buf[6..7]),
 *                           buf[0] bit7 = touch event, buf[2] & 0x0F = touch_num (0..10)
 *   buf[8 .. 8+n*8-1]     : n touch records x 8 bytes:
 *                             p[0] >> 4 = tracking id (0..9)
 *                             le16(p+2) = x (0..21360)
 *                             le16(p+4) = y (0..32000)
 *                             le16(p+6) = w
 *   buf[8+n*8 .. 8+n*8+1] : 2B body checksum (when touch_num > 0; if touch_num == 1 and
 *                           (buf[8] & 0x0D) == 1, checksum covers 18B matching brl_event_handler)
 * Returns: 1 if valid touch frame decoded, 0 if non-touch / idle, < 0 on checksum/format error.
 */
static int gtp_decode_touch_buf(const uint8_t *buf, size_t len, uint32_t max_x, uint32_t max_y, GTP_FRAME *out)
{
    if (!buf || !out || len < GTP_TOUCH_FIRST_READ) return -1;
    if (!gtp_checksum_ok(buf, GTP_TOUCH_HEAD_BYTES)) return -2;
    if ((buf[0] & 0x80u) == 0u) return 0;

    uint8_t touch_num = buf[2] & 0x0Fu;
    if (touch_num > GTP_SLOTS) return -3;

    o1_memzero(out, sizeof(*out));
    out->touch_num = touch_num;
    if (touch_num == 0u) return 1;

    size_t body_len = (size_t)touch_num * GTP_TOUCH_POINT_BYTES + 2u;
    /* Stock brl_event_handler (0xd3f0..0xd418): for 1-point stylus/special subtype ((buf[8] & 0x0D) == 1),
     * body checksum covers 18 bytes (buf[8..25]); otherwise covers touch_num * 8 + 2 bytes. */
    size_t csum_len = (touch_num <= 2u && ((buf[8] & 0x0Du) == 0x01u)) ? 18u : body_len;
    if (GTP_TOUCH_HEAD_BYTES + csum_len > len) return -4;
    if (!gtp_checksum_ok(buf + GTP_TOUCH_HEAD_BYTES, csum_len)) {
        /* Fallback: if special 18B failed for touch_num==1, also allow standard 10B checksum */
        if (csum_len == body_len || !gtp_checksum_ok(buf + GTP_TOUCH_HEAD_BYTES, body_len)) {
            return -5;
        }
    }

    for (unsigned i = 0; i < touch_num; ++i) {
        const uint8_t *p = buf + GTP_TOUCH_HEAD_BYTES + (size_t)i * GTP_TOUCH_POINT_BYTES;
        uint8_t id = (uint8_t)(p[0] >> 4);
        if (id >= GTP_SLOTS) continue;
        uint16_t rx = gtp_le16(p + 2u);
        uint16_t ry = gtp_le16(p + 4u);
        uint16_t rw = gtp_le16(p + 6u);
        out->contact[id].down  = 1u;
        out->contact[id].raw_x = rx;
        out->contact[id].raw_y = ry;
        out->contact[id].w     = rw;
        out->contact[id].x     = gtp_scale_coord(rx, max_x);
        out->contact[id].y     = gtp_scale_coord(ry, max_y);
    }
    return 1;
}

static int __attribute__((unused)) gtp_read_and_clear_event(GTP_STATE *gtp, GTP_FRAME *out)
{
    uint32_t addr = gtp->info.touch_data_addr;
    if (addr == 0u) return -1;

    o1_memzero(gtp->touch_buf, GTP_TOUCH_FIRST_READ);
    if (gtp_spi_read(gtp, addr, gtp->touch_buf, GTP_TOUCH_FIRST_READ) != 0) return -2;
    /* Fast idle check: byte 0 == 0 means no new touch/event latched */
    if (gtp->touch_buf[0] == 0u) return 0;

    size_t total_len = GTP_TOUCH_FIRST_READ;
    int rc = 0;
    if (gtp_checksum_ok(gtp->touch_buf, GTP_TOUCH_HEAD_BYTES) && (gtp->touch_buf[0] & 0x80u)) {
        uint8_t touch_num = gtp->touch_buf[2] & 0x0Fu;
        if (touch_num > 2u && touch_num <= GTP_SLOTS) {
            size_t rem = (size_t)touch_num * GTP_TOUCH_POINT_BYTES - 6u;
            if (GTP_TOUCH_FIRST_READ + rem <= sizeof(gtp->touch_buf)) {
                if (gtp_spi_read(gtp, addr + GTP_TOUCH_FIRST_READ,
                                 gtp->touch_buf + GTP_TOUCH_FIRST_READ, rem) == 0) {
                    total_len = GTP_TOUCH_FIRST_READ + rem;
                }
            }
        }
        rc = gtp_decode_touch_buf(gtp->touch_buf, total_len, gtp->info.max_x, gtp->info.max_y, out);
    } else if (gtp->touch_buf[0] != 0u) {
        rc = -3;
    }

    /* Clear event flag register (brl_after_event_handler: write 1B 0x00 to touch_data_addr) */
    uint8_t zero = 0u;
    (void)gtp_spi_write(gtp, addr, &zero, 1u);
    return rc;
}

/* ---------- Goodix 7997F Native THP Raw-Frame Multi-Touch Engine (pure integer, host-testable) ---------- */

static void gtp_thp_init(GTP_THP_STATE *thp, uint8_t rows, uint8_t cols)
{
    o1_memzero(thp, sizeof(*thp));
    if (rows < 10u || rows > GTP_THP_MAX_ROWS || cols < 10u || cols > GTP_THP_MAX_COLS ||
        ((uint32_t)rows * (uint32_t)cols) > GTP_THP_MAX_NODES) {
        rows = GTP_THP_DEF_ROWS;
        cols = GTP_THP_DEF_COLS;
    }
    thp->rows       = rows;
    thp->cols       = cols;
    thp->nodes      = (uint16_t)((uint32_t)rows * (uint32_t)cols);
    thp->mutual_off = GTP_THP_DEF_SUB2_OFF + GTP_THP_SUB_MUTUAL_HDR;
    thp->polarity   = -1; /* Proven on jinghu 7997F: finger touch lowers mutual raw (base - raw > 0) */
}

/*
 * Parse 16-byte Goodix 7997F THP frame header @ frame_data_addr (0x1036C):
 *   hdr[0]      : bit7 = frame ready (0x80)
 *   hdr[1]      : rolling frame sequence counter (0..255)
 *   hdr[3..4]   : total frame length (u16 LE, 9026 = 0x2342 on jinghu)
 *   hdr[10]     : number of TLV sub-blocks (6 on jinghu)
 *   hdr[14..15] : u16 LE byte sum of hdr[0..13]
 */
static int gtp_parse_thp_hdr(const uint8_t hdr[GTP_THP_HDR_LEN], uint16_t *flen_out,
                             uint8_t *nsub_out, uint8_t *seq_out)
{
    if (!hdr) return -1;
    if ((hdr[0] & 0x80u) == 0u) return 0;
    if (!gtp_checksum_ok(hdr, GTP_THP_HDR_LEN)) return -2;
    uint16_t flen = gtp_le16(hdr + 3u);
    uint8_t nsub = hdr[10];
    if (flen < 64u || flen > 16384u || nsub == 0u || nsub > 16u) return -3;
    if (flen_out) *flen_out = flen;
    if (nsub_out) *nsub_out = nsub;
    if (seq_out)  *seq_out  = hdr[1];
    return 1;
}

static int gtp_thp_discover_tlv(GTP_STATE *gtp)
{
    GTP_THP_STATE *thp = &gtp->thp;
    uint32_t faddr = gtp->info.frame_data_addr;
    if (faddr == 0u) return -1;

    uint16_t flen = 0;
    uint8_t nsub = 0, seq = 0;
    int hrc = gtp_parse_thp_hdr(gtp->thp_hdr, &flen, &nsub, &seq);
    if (hrc != 1) return hrc;

    thp->frame_len = flen;
    thp->nsub = nsub;
    uint32_t off = GTP_THP_HDR_LEN;
    uint32_t need_bytes = (uint32_t)thp->nodes * 2u;
    for (unsigned i = 0; i < nsub && i < 16u; ++i) {
        uint8_t sh[4] = { 0, 0, 0, 0 };
        if (gtp_spi_read(gtp, faddr + off, sh, 4u) != 0) break;
        uint16_t slen = gtp_le16(sh + 0u);
        uint16_t stype = gtp_le16(sh + 2u);
        if (slen < 4u || off + (uint32_t)slen > (uint32_t)flen + 16u) break;
        if (stype == GTP_THP_SUB_TYPE_MUTUAL && slen >= GTP_THP_SUB_MUTUAL_HDR + need_bytes) {
            thp->mutual_off  = off + GTP_THP_SUB_MUTUAL_HDR;
            thp->mutual_addr = faddr + thp->mutual_off;
            thp->tlv_ready = 1u;
            return 1;
        }
        off += (uint32_t)slen;
    }
    /* Verified fallback offset for jinghu 7997F (0x1036C + 0x00BA + 12 = 0x10432) */
    thp->mutual_off  = GTP_THP_DEF_SUB2_OFF + GTP_THP_SUB_MUTUAL_HDR;
    thp->mutual_addr = faddr + thp->mutual_off;
    thp->tlv_ready = 1u;
    return 1;
}

typedef struct _GTP_THP_PEAK {
    uint8_t  r;
    uint8_t  c;
    int32_t  val;
} GTP_THP_PEAK;

typedef struct _GTP_THP_BLOB {
    uint16_t x;     /* normalized 0..32767 */
    uint16_t y;     /* normalized 0..32767 */
    uint16_t raw_x; /* 0..21360 */
    uint16_t raw_y; /* 0..32000 */
    int32_t  peak;
    int32_t  wsum;
    uint8_t  pr;
    uint8_t  pc;
    uint8_t  cells;
    uint8_t  matched;
} GTP_THP_BLOB;

/* Pure-integer median of up to 96 int16 samples (insertion sort, 192B stack, zero SIMD) */
static int32_t gtp_median_i16(const int16_t *src, unsigned n)
{
    int16_t tmp[GTP_THP_MAX_COLS];
    if (n == 0u) return 0;
    if (n > GTP_THP_MAX_COLS) n = GTP_THP_MAX_COLS;
    for (unsigned i = 0; i < n; ++i) {
        int16_t v = src[i];
        unsigned j = i;
        while (j > 0u && tmp[j - 1u] > v) {
            tmp[j] = tmp[j - 1u];
            --j;
        }
        tmp[j] = v;
    }
    if (n & 1u) return (int32_t)tmp[n >> 1];
    return ((int32_t)tmp[(n >> 1) - 1u] + (int32_t)tmp[n >> 1]) >> 1;
}

/*
 * Two-pass per-row + per-column median common-mode rejection (AppLcdDenoise equivalent):
 *   - Pass 1 subtracts each row's median across all 76 cols -> eliminates 100% of AMOLED
 *     horizontal scanline interference bands & global/freq-hop DC offsets while preserving
 *     up to 5+ fingers on the same row.
 *   - Pass 2 subtracts each col's median across all 51 rows -> eliminates vertical RX line noise.
 */
static void gtp_thp_subtract_common_mode(GTP_THP_STATE *thp)
{
    uint32_t rows = thp->rows;
    uint32_t cols = thp->cols;
    int16_t col_buf[GTP_THP_MAX_ROWS];

    for (uint32_t r = 0; r < rows; ++r) {
        int16_t *row_ptr = thp->diff_mat + r * cols;
        int32_t med = gtp_median_i16(row_ptr, cols);
        int32_t amed = (med < 0) ? -med : med;
        if (amed > thp->max_row_med) thp->max_row_med = amed;
        if (med != 0) {
            for (uint32_t c = 0; c < cols; ++c) {
                int32_t v = (int32_t)row_ptr[c] - med;
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                row_ptr[c] = (int16_t)v;
            }
        }
    }

    for (uint32_t c = 0; c < cols; ++c) {
        for (uint32_t r = 0; r < rows; ++r) {
            col_buf[r] = thp->diff_mat[r * cols + c];
        }
        int32_t med = gtp_median_i16(col_buf, rows);
        int32_t amed = (med < 0) ? -med : med;
        if (amed > thp->max_col_med) thp->max_col_med = amed;
        if (med != 0) {
            for (uint32_t r = 0; r < rows; ++r) {
                int32_t v = (int32_t)thp->diff_mat[r * cols + c] - med;
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                thp->diff_mat[r * cols + c] = (int16_t)v;
            }
        }
    }
}

/*
 * Process one 51x76 int16 mutual-capacitance matrix into up to 10 tracked touch contacts.
 * Returns: 1 if valid post-calibration frame processed (out populated),
 *          0 if still calibrating / frame skipped,
 *         <0 if corrupt raw matrix rejected.
 */
static int gtp_thp_process_matrix(GTP_THP_STATE *thp, const int16_t *raw,
                                  uint32_t max_x, uint32_t max_y, GTP_FRAME *out)
{
    if (!thp || !raw || !out || thp->nodes == 0u) return -1;
    uint32_t n = thp->nodes;
    uint32_t rows = thp->rows;
    uint32_t cols = thp->cols;

    /* 1. Strict per-cell sanity check: reject ANY torn/zeroed/0xFFFF SPI burst before it can
     *    poison calibration or HID output (healthy resting panel is ~9700..10150). */
    int64_t sum_all = 0;
    int32_t rmin = 32767, rmax = -32768;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t v = (int32_t)raw[i];
        sum_all += v;
        if (v < rmin) rmin = v;
        if (v > rmax) rmax = v;
    }
    int32_t avg = (int32_t)(sum_all / (int64_t)n);
    if (avg < 4000 || avg > 24000 || rmin < 3000 || rmax > 25000 || rmin == rmax) {
        thp->bad_raw_cnt++;
        return -2;
    }

    /* 2. Startup baseline calibration (skip 2 frames, average 8 frames, measure 2 post-CM noise frames) */
    if (!thp->calibrated) {
        uint16_t cf = thp->cal_frames++;
        if (cf < 2u) {
            return 0;
        }
        if (cf < 10u) {
            for (uint32_t i = 0; i < n; ++i) {
                thp->base_q4[i] += (int32_t)raw[i];
            }
            if (cf == 9u) {
                int64_t bsum = 0;
                int32_t bmin = 32767, bmax = -32768;
                for (uint32_t i = 0; i < n; ++i) {
                    int32_t b = thp->base_q4[i] >> 3; /* sum of 8 frames / 8 */
                    thp->base_q4[i] = thp->base_q4[i] << 1; /* (sum / 8) * 16 == sum * 2 */
                    bsum += b;
                    if (b < bmin) bmin = b;
                    if (b > bmax) bmax = b;
                }
                thp->base_avg = (int32_t)(bsum / (int64_t)n);
                thp->base_min = bmin;
                thp->base_max = bmax;
            }
            return 0;
        }
        /* Post-CM noise estimation frames 10..11 */
        for (uint32_t i = 0; i < n; ++i) {
            int32_t d = (thp->base_q4[i] >> 4) - (int32_t)raw[i];
            if (d > 32767) d = 32767;
            if (d < -32768) d = -32768;
            thp->diff_mat[i] = (int16_t)d;
        }
        gtp_thp_subtract_common_mode(thp);
        for (uint32_t i = 0; i < n; ++i) {
            int32_t d = (int32_t)thp->diff_mat[i];
            if (d < 0) d = -d;
            if (d > thp->cal_noise_max) thp->cal_noise_max = d;
        }
        if (cf >= 11u) {
            thp->calibrated = 1u;
        }
        return 0;
    }

    /* 3. Compute raw delta, reject impossible excursions, apply physical polarity (diff = base - raw),
     *    and run two-pass per-row + per-col median common-mode rejection. */
    int32_t raw_max_pos = 0, raw_max_neg = 0;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t d = (int32_t)raw[i] - (thp->base_q4[i] >> 4);
        if (d > raw_max_pos) raw_max_pos = d;
        if (-d > raw_max_neg) raw_max_neg = -d;
        int32_t sig = (thp->polarity < 0) ? -d : d;
        if (sig > 32767) sig = 32767;
        if (sig < -32768) sig = -32768;
        thp->diff_mat[i] = (int16_t)sig;
    }
    if (raw_max_pos > 4500 || raw_max_neg > 4500) {
        thp->bad_raw_cnt++;
        return -3;
    }
    if (raw_max_pos > thp->seen_max_pos) thp->seen_max_pos = raw_max_pos;
    if (raw_max_neg > thp->seen_max_neg) thp->seen_max_neg = raw_max_neg;

    gtp_thp_subtract_common_mode(thp);

    int32_t max_sig = 0, min_sig = 0;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t v = (int32_t)thp->diff_mat[i];
        if (v > max_sig) max_sig = v;
        if (v < min_sig) min_sig = v;
    }

    int32_t noise_floor = thp->cal_noise_max;
    if (noise_floor < 20) noise_floor = 20;
    if (noise_floor > 75) noise_floor = 75;
    int32_t peak_down_thd = noise_floor * 5;
    if (peak_down_thd < 300) peak_down_thd = 300;
    int32_t peak_hold_thd = (peak_down_thd * 3) / 5;
    if (peak_hold_thd < 170) peak_hold_thd = 170;
    int32_t cell_thd = (noise_floor * 5) / 4;
    if (cell_thd < 65) cell_thd = 65;

    /* 4. Safe delayed recovery ONLY for sustained opposite-sign depressions (boot-on-touch lift) */
    if (max_sig < 100 && min_sig <= -180) {
        if (thp->neg_hold_frames < 1000u) thp->neg_hold_frames++;
        if (thp->neg_hold_frames >= 15u) {
            for (uint32_t i = 0; i < n; ++i) {
                if (thp->diff_mat[i] <= -160) {
                    int32_t d_raw = (int32_t)raw[i] - (thp->base_q4[i] >> 4);
                    thp->base_q4[i] += (d_raw >> 1);
                }
            }
        }
    } else {
        thp->neg_hold_frames = 0u;
    }

    /* 5. Find local maxima >= peak_hold_thd across the 51x76 grid */
    GTP_THP_PEAK cands[32];
    unsigned ncands = 0;
    if (max_sig >= peak_hold_thd) {
        for (uint32_t r = 0; r < rows; ++r) {
            uint32_t r0 = (r > 0u) ? (r - 1u) : 0u;
            uint32_t r1 = (r + 1u < rows) ? (r + 1u) : (rows - 1u);
            for (uint32_t c = 0; c < cols; ++c) {
                uint32_t idx = r * cols + c;
                int32_t v = (int32_t)thp->diff_mat[idx];
                if (v < peak_hold_thd) continue;
                uint32_t c0 = (c > 0u) ? (c - 1u) : 0u;
                uint32_t c1 = (c + 1u < cols) ? (c + 1u) : (cols - 1u);
                int is_max = 1;
                for (uint32_t nr = r0; nr <= r1 && is_max; ++nr) {
                    for (uint32_t nc = c0; nc <= c1; ++nc) {
                        uint32_t nidx = nr * cols + nc;
                        if (nidx == idx) continue;
                        int32_t nv = (int32_t)thp->diff_mat[nidx];
                        if (nv > v || (nv == v && nidx < idx)) {
                            is_max = 0;
                            break;
                        }
                    }
                }
                if (!is_max) continue;
                if (ncands < 32u) {
                    cands[ncands].r = (uint8_t)r;
                    cands[ncands].c = (uint8_t)c;
                    cands[ncands].val = v;
                    ncands++;
                } else {
                    unsigned min_k = 0;
                    for (unsigned k = 1u; k < 32u; ++k) {
                        if (cands[k].val < cands[min_k].val) min_k = k;
                    }
                    if (v > cands[min_k].val) {
                        cands[min_k].r = (uint8_t)r;
                        cands[min_k].c = (uint8_t)c;
                        cands[min_k].val = v;
                    }
                }
            }
        }
    }

    /* Sort candidate peaks descending by amplitude */
    for (unsigned i = 0; i < ncands; ++i) {
        for (unsigned j = i + 1u; j < ncands; ++j) {
            if (cands[j].val > cands[i].val) {
                GTP_THP_PEAK tmp = cands[i];
                cands[i] = cands[j];
                cands[j] = tmp;
            }
        }
    }

    /* Non-maximum suppression: minimum 3-cell (~11.6 mm) center spacing between distinct fingers */
    GTP_THP_PEAK kept[GTP_SLOTS];
    unsigned nkept = 0;
    for (unsigned i = 0; i < ncands && nkept < GTP_SLOTS; ++i) {
        int too_close = 0;
        for (unsigned k = 0; k < nkept; ++k) {
            int32_t dr = (int32_t)cands[i].r - (int32_t)kept[k].r;
            int32_t dc = (int32_t)cands[i].c - (int32_t)kept[k].c;
            if (dr * dr + dc * dc < 9) {
                too_close = 1;
                break;
            }
        }
        if (!too_close) kept[nkept++] = cands[i];
    }

    /* 6. Compute Voronoi-partitioned 5x5 sub-pixel weighted centroids (pure integer Q8) */
    GTP_THP_BLOB blobs[GTP_SLOTS];
    unsigned nblobs = 0;
    uint8_t row_blob_cnt[GTP_THP_MAX_ROWS];
    o1_memzero(row_blob_cnt, sizeof(row_blob_cnt));
    int32_t edge_margin = 64; /* 0.25 cell edge reach compensation */
    int32_t row_span = (int32_t)(rows - 1u) * 256 - 2 * edge_margin;
    int32_t col_span = (int32_t)(cols - 1u) * 256 - 2 * edge_margin;
    if (row_span < 256) row_span = 256;
    if (col_span < 256) col_span = 256;

    for (unsigned k = 0; k < nkept; ++k) {
        int32_t pr = (int32_t)kept[k].r;
        int32_t pc = (int32_t)kept[k].c;
        int32_t wmin = kept[k].val / 6;
        if (wmin < cell_thd) wmin = cell_thd;

        int32_t r0 = (pr > 2) ? (pr - 2) : 0;
        int32_t r1 = (pr + 2 < (int32_t)rows) ? (pr + 2) : ((int32_t)rows - 1);
        int32_t c0 = (pc > 2) ? (pc - 2) : 0;
        int32_t c1 = (pc + 2 < (int32_t)cols) ? (pc + 2) : ((int32_t)cols - 1);

        int64_t wsum = 0, rsum = 0, csum = 0;
        uint8_t cells = 0;
        for (int32_t r = r0; r <= r1; ++r) {
            for (int32_t c = c0; c <= c1; ++c) {
                int32_t w = (int32_t)thp->diff_mat[(uint32_t)r * cols + (uint32_t)c];
                if (w < wmin) continue;
                /* Voronoi split: exclude cells strictly closer to another surviving peak */
                int32_t dself = (r - pr) * (r - pr) + (c - pc) * (c - pc);
                int closer_other = 0;
                for (unsigned j = 0; j < nkept; ++j) {
                    if (j == k) continue;
                    int32_t dr = r - (int32_t)kept[j].r;
                    int32_t dc = c - (int32_t)kept[j].c;
                    if (dr * dr + dc * dc < dself) {
                        closer_other = 1;
                        break;
                    }
                }
                if (closer_other) continue;
                wsum += w;
                rsum += (int64_t)r * w;
                csum += (int64_t)c * w;
                if (cells < 255u) cells++;
            }
        }
        /* Reject single-pixel impulse spikes (require >= 2 supporting cells & wsum >= 280) */
        if (cells < 2u || wsum < 280) continue;

        int32_t row_q8 = (int32_t)((rsum << 8) / wsum);
        int32_t col_q8 = (int32_t)((csum << 8) / wsum);
        int32_t rx = (int32_t)(((int64_t)(row_q8 - edge_margin) * (int64_t)max_x + (row_span / 2)) / row_span);
        int32_t ry = (int32_t)(((int64_t)(col_q8 - edge_margin) * (int64_t)max_y + (col_span / 2)) / col_span);
        if (rx < 0) rx = 0;
        if (rx > (int32_t)max_x) rx = (int32_t)max_x;
        if (ry < 0) ry = 0;
        if (ry > (int32_t)max_y) ry = (int32_t)max_y;

        blobs[nblobs].raw_x   = (uint16_t)rx;
        blobs[nblobs].raw_y   = (uint16_t)ry;
        blobs[nblobs].x       = gtp_scale_coord((uint32_t)rx, max_x);
        blobs[nblobs].y       = gtp_scale_coord((uint32_t)ry, max_y);
        blobs[nblobs].peak    = kept[k].val;
        blobs[nblobs].wsum    = (int32_t)((wsum > 0x7FFFFFFFLL) ? 0x7FFFFFFFLL : wsum);
        blobs[nblobs].pr      = kept[k].r;
        blobs[nblobs].pc      = kept[k].c;
        blobs[nblobs].cells   = cells;
        blobs[nblobs].matched = 0u;
        if (kept[k].r < GTP_THP_MAX_ROWS) row_blob_cnt[kept[k].r]++;
        nblobs++;
    }

    /* Same-row burst guard: 5+ distinct peaks aligned on one exact TX row = residual line burst */
    for (uint32_t r = 0; r < rows; ++r) {
        if (row_blob_cnt[r] >= 5u) {
            thp->line_burst_cnt++;
            return 0;
        }
    }

    /* 7. Nearest-neighbor slot tracking with 2-frame contact-down debounce & jitter smoothing:
     *    slot_active[s]: 0=free, 1=candidate (1st frame, suppressed), 2=active (>=2 frames, emitted). */
    uint8_t next_state[GTP_SLOTS];
    o1_memzero(next_state, sizeof(next_state));

    /* Phase A: match existing candidate(1) or active(2) slots to nearest valid blob -> promote to active(2) */
    for (unsigned s = 0; s < GTP_SLOTS; ++s) {
        if (thp->slot_active[s] == 0u) continue;
        int best_b = -1;
        int64_t best_d2 = 6000LL * 6000LL;
        for (unsigned b = 0; b < nblobs; ++b) {
            if (blobs[b].matched) continue;
            int64_t dx = (int64_t)blobs[b].x - (int64_t)thp->slot_x[s];
            int64_t dy = (int64_t)blobs[b].y - (int64_t)thp->slot_y[s];
            int64_t d2 = dx * dx + dy * dy;
            if (d2 < best_d2) {
                best_d2 = d2;
                best_b = (int)b;
            }
        }
        if (best_b >= 0) {
            blobs[best_b].matched = 1u;
            next_state[s] = 2u;
            uint16_t nx = blobs[best_b].x;
            uint16_t ny = blobs[best_b].y;
            if (thp->slot_active[s] == 2u) {
                if (best_d2 < 18LL * 18LL) {
                    nx = thp->slot_x[s];
                    ny = thp->slot_y[s];
                } else if (best_d2 < 80LL * 80LL) {
                    nx = (uint16_t)(((uint32_t)thp->slot_x[s] + 3u * (uint32_t)nx) >> 2);
                    ny = (uint16_t)(((uint32_t)thp->slot_y[s] + 3u * (uint32_t)ny) >> 2);
                }
            }
            thp->slot_x[s]     = nx;
            thp->slot_y[s]     = ny;
            thp->slot_raw_x[s] = blobs[best_b].raw_x;
            thp->slot_raw_y[s] = blobs[best_b].raw_y;
            thp->slot_w[s]     = (uint16_t)((blobs[best_b].peak > 65535) ? 65535 : blobs[best_b].peak);
            thp->slot_peak[s]  = blobs[best_b].peak;
            thp->slot_sum[s]   = blobs[best_b].wsum;
            thp->slot_pr[s]    = blobs[best_b].pr;
            thp->slot_pc[s]    = blobs[best_b].pc;
        }
    }

    /* Phase B: assign unmatched strong blobs (peak >= peak_down_thd, wsum >= 550, cells >= 2) as CANDIDATE(1) */
    for (unsigned b = 0; b < nblobs; ++b) {
        if (blobs[b].matched) continue;
        if (blobs[b].peak < peak_down_thd || blobs[b].wsum < 550 || blobs[b].cells < 2u) continue;
        for (unsigned s = 0; s < GTP_SLOTS; ++s) {
            if (next_state[s] == 0u) {
                next_state[s]      = 1u;
                thp->slot_x[s]     = blobs[b].x;
                thp->slot_y[s]     = blobs[b].y;
                thp->slot_raw_x[s] = blobs[b].raw_x;
                thp->slot_raw_y[s] = blobs[b].raw_y;
                thp->slot_w[s]     = (uint16_t)((blobs[b].peak > 65535) ? 65535 : blobs[b].peak);
                thp->slot_peak[s]  = blobs[b].peak;
                thp->slot_sum[s]   = blobs[b].wsum;
                thp->slot_pr[s]    = blobs[b].pr;
                thp->slot_pc[s]    = blobs[b].pc;
                blobs[b].matched   = 1u;
                break;
            }
        }
    }

    o1_memzero(out, sizeof(*out));
    uint8_t active_cnt = 0;
    uint8_t cand_cnt = 0;
    for (unsigned s = 0; s < GTP_SLOTS; ++s) {
        thp->slot_active[s] = next_state[s];
        if (next_state[s] == 2u) {
            out->contact[s].down  = 1u;
            out->contact[s].x     = thp->slot_x[s];
            out->contact[s].y     = thp->slot_y[s];
            out->contact[s].raw_x = thp->slot_raw_x[s];
            out->contact[s].raw_y = thp->slot_raw_y[s];
            out->contact[s].w     = thp->slot_w[s];
            active_cnt++;
        } else if (next_state[s] == 1u) {
            cand_cnt++;
        }
    }
    out->touch_num = active_cnt;

    /* 8. Slowly adapt baseline ONLY when completely idle (no active or candidate finger, post-CM quiet) */
    if (active_cnt == 0u && cand_cnt == 0u && max_sig < 90 && min_sig > -90) {
        if (thp->idle_quiet_frames < 1000u) thp->idle_quiet_frames++;
        if (raw_max_pos < 100 && raw_max_neg < 100) {
            for (uint32_t i = 0; i < n; ++i) {
                int32_t d_raw = (int32_t)raw[i] - (thp->base_q4[i] >> 4);
                if (d_raw > -90 && d_raw < 90) {
                    int32_t step = (d_raw > 0) ? ((d_raw + 3) >> 2) : -(((-d_raw) + 3) >> 2);
                    thp->base_q4[i] += step;
                }
            }
        } else if (thp->idle_quiet_frames >= 20u) {
            /* Re-center cleanly after global DC shift (e.g. TX frequency hop while idle) */
            for (uint32_t i = 0; i < n; ++i) {
                int32_t d_raw = (int32_t)raw[i] - (thp->base_q4[i] >> 4);
                int32_t step = d_raw >> 2;
                if (step > 64) step = 64;
                if (step < -64) step = -64;
                thp->base_q4[i] += step;
            }
        }
    } else {
        thp->idle_quiet_frames = 0u;
    }

    thp->good_frames++;
    return 1;
}

/*
 * wait_mode:
 *   2 = force-clear aging latched frame, then wait for brand-new 0x80 edge (idle / slow SPI)
 *   1 = do NOT discard already-cleared/fresh frame; poll until 0x80 rises (120Hz zero-lag drag!)
 *   0 = non-blocking immediate read
 */
static int gtp_thp_read_and_process(GTP_STATE *gtp, GTP_FRAME *out, int wait_mode)
{
    uint32_t faddr = gtp->info.frame_data_addr;
    if (faddr == 0u) return -1;

    if (wait_mode == 2) {
        /* Clear any aging latched frame and catch the brand-new 0x80 edge within <=250us */
        uint8_t zero = 0u;
        (void)gtp_spi_write(gtp, faddr, &zero, 1u);
        int got = 0;
        for (unsigned w = 0; w < 150u; ++w) { /* up to ~37.5 ms (covers 120Hz/60Hz/30Hz) */
            if (gtp->bus.wait_us) gtp->bus.wait_us(gtp->bus.ctx, 250u);
            o1_memzero(gtp->thp_hdr, GTP_THP_HDR_LEN);
            if (gtp_spi_read(gtp, faddr, gtp->thp_hdr, GTP_THP_HDR_LEN) == 0 &&
                (gtp->thp_hdr[0] & 0x80u) != 0u) {
                got = 1;
                break;
            }
        }
        if (!got) return 0;
    } else if (wait_mode == 1) {
        /* Active 120Hz fast-path: previous read already cleared faddr; catch next 0x80 immediately! */
        int got = 0;
        for (unsigned w = 0; w < 200u; ++w) { /* up to ~20 ms */
            o1_memzero(gtp->thp_hdr, GTP_THP_HDR_LEN);
            if (gtp_spi_read(gtp, faddr, gtp->thp_hdr, GTP_THP_HDR_LEN) == 0 &&
                (gtp->thp_hdr[0] & 0x80u) != 0u) {
                got = 1;
                break;
            }
            if (gtp->bus.wait_us) gtp->bus.wait_us(gtp->bus.ctx, 100u);
        }
        if (!got) return 0;
    } else {
        o1_memzero(gtp->thp_hdr, GTP_THP_HDR_LEN);
        if (gtp_spi_read(gtp, faddr, gtp->thp_hdr, GTP_THP_HDR_LEN) != 0) return -2;
    }

    uint16_t flen = 0;
    uint8_t nsub = 0, seq_pre = 0;
    int hrc = gtp_parse_thp_hdr(gtp->thp_hdr, &flen, &nsub, &seq_pre);
    if (hrc == 0) return 0; /* not ready yet */
    if (hrc < 0) {
        gtp->thp.bad_hdr_cnt++;
        uint8_t zero = 0u;
        (void)gtp_spi_write(gtp, faddr, &zero, 1u);
        return hrc;
    }

    if (!gtp->thp.tlv_ready) {
        (void)gtp_thp_discover_tlv(gtp);
    }

    if (wait_mode != 2 && gtp->thp.have_seq && seq_pre == gtp->thp.last_seq) {
        uint8_t zero = 0u;
        (void)gtp_spi_write(gtp, faddr, &zero, 1u);
        return 0;
    }

    size_t mbytes = (size_t)gtp->thp.nodes * 2u;
    if (gtp->thp.use_full_frame && flen <= GTP_THP_FULL_FRAME_MAX &&
        gtp->thp.mutual_off + mbytes <= (size_t)flen) {
        /* Fast SPI9 (>=10 MHz): read ENTIRE flen-byte frame in ~4.7ms & verify Goodix's 32-bit
         * end-to-end word checksum (goodix_core_jinghu.ko checksum_cmp mode=1) -> 0% tear leakage! */
        int rrc = gtp_spi_read(gtp, faddr, gtp->thp_full, (size_t)flen);
        uint8_t zero = 0u;
        (void)gtp_spi_write(gtp, faddr, &zero, 1u);
        if (rrc != 0) return -4;
        uint16_t flen2 = 0;
        uint8_t nsub2 = 0, seq2 = 0;
        if (gtp_parse_thp_hdr(gtp->thp_full, &flen2, &nsub2, &seq2) != 1 ||
            flen2 != flen || seq2 != seq_pre) {
            gtp->thp.tear_cnt++;
            return -5;
        }
        if (!gtp_checksum32_ok(gtp->thp_full, (size_t)flen)) {
            gtp->thp.bad_csum_cnt++;
            return -6;
        }
        o1_memcpy(gtp->thp.raw_mat, gtp->thp_full + gtp->thp.mutual_off, mbytes);
    } else {
        int rrc = gtp_spi_read(gtp, gtp->thp.mutual_addr, (uint8_t *)gtp->thp.raw_mat, mbytes);
        uint8_t post_hdr[2] = { 0, 0 };
        int prc = gtp_spi_read(gtp, faddr, post_hdr, 2u);
        uint8_t zero = 0u;
        (void)gtp_spi_write(gtp, faddr, &zero, 1u);
        if (rrc != 0) return -4;
        if (prc == 0 && (((post_hdr[0] & 0x80u) == 0u) || post_hdr[1] != seq_pre)) {
            gtp->thp.tear_cnt++;
            return -5;
        }
    }

    gtp->thp.have_seq = 1u;
    gtp->thp.last_seq = seq_pre;
    return gtp_thp_process_matrix(&gtp->thp, gtp->thp.raw_mat,
                                  gtp->info.max_x, gtp->info.max_y, out);
}

/* ---------- Coordinate Transform & HID Input Report Builder ---------- */

typedef struct _O1_TOUCH_FILTER {
    uint8_t  prev_down[GTP_SLOTS];
    uint16_t prev_x[GTP_SLOTS];
    uint16_t prev_y[GTP_SLOTS];
    uint32_t rotation; /* Default 3 (90 deg CCW: 2136x3200 portrait -> 3200x2136 landscape) */
    uint32_t swap_xy;
    uint32_t invert_x;
    uint32_t invert_y;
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

static int o1_build_hid_touch_report(O1_TOUCH_FILTER *flt, const GTP_FRAME *frame,
                                     uint16_t scan_time_100us,
                                     uint8_t report[O1_HID_INPUT_REPORT_BYTES])
{
    uint8_t  cur_down[GTP_SLOTS];
    uint16_t cur_x[GTP_SLOTS];
    uint16_t cur_y[GTP_SLOTS];
    o1_memzero(cur_down, sizeof(cur_down));
    o1_memzero(cur_x, sizeof(cur_x));
    o1_memzero(cur_y, sizeof(cur_y));

    for (unsigned s = 0; s < GTP_SLOTS; ++s) {
        if (frame->contact[s].down) {
            cur_down[s] = 1u;
            o1_apply_transform(flt, frame->contact[s].x, frame->contact[s].y, &cur_x[s], &cur_y[s]);
        }
    }

    o1_memzero(report, O1_HID_INPUT_REPORT_BYTES);
    report[0] = O1_HID_REPORT_ID_TOUCH;
    unsigned count = 0;
    for (unsigned s = 0; s < GTP_SLOTS; ++s) {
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

/* ---------- jinghu Hardware MMIO, SPMI, FF-A (CPU0-pinned), SPI9 ---------- */

#define O1_SPMI_PHYS          0xE0001000ULL
#define O1_DW_GPIO2_PAGE      0xE000C000ULL
#define O1_DW_GPIO2_OFF       0x100u
#define O1_LPIS_LOCK_PHYS     0xE1500000ULL
#define O1_SPI9_PHYS          0xE1507000ULL

/* jinghu GPIO2 lines (verified from live_fdt.dts: phandle 0x34 = GPIO_064..GPIO_080) */
#define GPIO2_RESET_BIT       10u  /* PAD_GPIO_074 -> DR0 (0x08) bit 10 */
#define GPIO2_IRQ_BIT         12u  /* PAD_GPIO_076 -> EXT (0x50) bit 12 (active low) */
#define GPIO2_CS_BIT          16u  /* PAD_GPIO_080 -> DR1 (0x0C) bit 0! */

#define DW_GPIO_DDR           0x04u
#define DW_GPIO_DR0           0x08u /* bits 0..15  with write-enable mask in bits 16..31 */
#define DW_GPIO_DR1           0x0Cu /* bits 16..31 with write-enable mask in bits 16..31 */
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

/* jinghu PMIC rails (verified from xr_regulator.ko): mldo1=1.80V, hldo5=3.30V */
#define PMIC_MLDO1_EN         0x0A0Cu
#define PMIC_MLDO1_VSEL       0x0A0Fu
#define PMIC_MLDO1_1V80       0x0Fu
#define PMIC_HLDO5_EN         0x0A30u
#define PMIC_HLDO5_VSEL_CFG   0x0A32u
#define PMIC_HLDO5_VSEL       0x0A33u
#define PMIC_HLDO5_3V30       0x18u /* (3300 - 2700) / 25 = 24 = 0x18 */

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
    ULONG_PTR Lock;
    DEVICE_OBJECT *Fdo;
    DEVICE_OBJECT *LowerDevice;

    volatile LONG StopFlag;
    PVOID WorkerThreadObj;

    HANDLE SpmiFfaEventHandle;
    KEVENT *SpmiFfaEvent;

    PVOID Gpio2MapBase;
    volatile uint32_t *Gpio2Regs;
    volatile uint32_t *SpiRegs;
    volatile uint32_t *LockRegs;
    volatile uint32_t *SpmiRegs;

    uint32_t SpiFifoLen;
    uint16_t FfaHostId;
    LONGLONG QpcFreq;
    LONGLONG QpcStart;

    IRP *PendingIrps[O1_PENDING_IRP_MAX];
    uint32_t PendingCount;
    uint8_t ReportRing[O1_REPORT_Q_SIZE][O1_HID_INPUT_REPORT_BYTES];
    uint32_t RingHead;
    uint32_t RingTail;
    uint32_t RingCount;

    O1_TOUCH_FILTER Filter;
    GTP_STATE *Gtp;
    volatile uint32_t HidDescCnt;
    volatile uint32_t HidRdescCnt;
    volatile uint32_t HidFeatCnt;
    volatile uint32_t HidReadIrpCnt;
    volatile uint32_t HidReadLastLen;
    volatile uint32_t HidDeliverCnt;
    volatile uint32_t HidQueueCnt;
    char LogBuf[4096];
    uint32_t LogLen;
} O1_TOUCH_EXT;

/* ---------- Simple buffered diagnostic log -> C:\Windows\O1Drivers\o1touch.log ---------- */

static void o1_log_str(O1_TOUCH_EXT *ext, const char *s)
{
    if (!ext || !s) return;
    while (*s && ext->LogLen + 1u < sizeof(ext->LogBuf)) {
        ext->LogBuf[ext->LogLen++] = *s++;
    }
}

static void o1_log_hex(O1_TOUCH_EXT *ext, uint64_t v, unsigned digits)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) {
        tmp[digits - 1u - i] = hx[(v >> (i * 4u)) & 0xFu];
    }
    tmp[digits] = '\0';
    o1_log_str(ext, "0x");
    o1_log_str(ext, tmp);
}

static void o1_log_dec(O1_TOUCH_EXT *ext, int64_t v)
{
    char tmp[24];
    unsigned p = 0;
    uint64_t u;
    if (v < 0) {
        o1_log_str(ext, "-");
        u = (uint64_t)(-v);
    } else {
        u = (uint64_t)v;
    }
    if (u == 0) {
        o1_log_str(ext, "0");
        return;
    }
    while (u > 0 && p < 22u) {
        tmp[p++] = (char)('0' + (u % 10u));
        u /= 10u;
    }
    while (p > 0 && ext->LogLen + 1u < sizeof(ext->LogBuf)) {
        ext->LogBuf[ext->LogLen++] = tmp[--p];
    }
}

static void o1_log_flush(O1_TOUCH_EXT *ext)
{
    if (!ext || ext->LogLen == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1touch.log");
    OBJECT_ATTRIBUTES oa;
    o1_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    IO_STATUS_BLOCK iosb;
    o1_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    /* GENERIC_WRITE | SYNCHRONIZE = 0x40100000, FILE_OVERWRITE_IF = 5, FILE_SYNCHRONOUS_IO_NONALERT = 0x20 */
    if (NT_SUCCESS(ZwCreateFile(&hf, 0x40100000u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x20u, NULL, 0u))) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, ext->LogBuf, ext->LogLen, NULL, NULL);
        ZwClose(hf);
    }
}

static void o1_sleep_ms(uint32_t ms)
{
    LONGLONG interval = -((LONGLONG)ms * 10000LL);
    (void)KeDelayExecutionThread(0, 0, &interval);
}

static uint64_t o1_now_ms(O1_TOUCH_EXT *ext)
{
    LONGLONG now = KeQueryPerformanceCounter(NULL);
    if (ext->QpcFreq <= 0) return 0;
    return (uint64_t)(((now - ext->QpcStart) * 1000LL) / ext->QpcFreq);
}

static uint16_t o1_scan_time_100us(O1_TOUCH_EXT *ext)
{
    LONGLONG now = KeQueryPerformanceCounter(NULL);
    if (ext->QpcFreq <= 0) return 0;
    return (uint16_t)((((now - ext->QpcStart) * 10000LL) / ext->QpcFreq) & 0xFFFFULL);
}

static void o1_lock_spmi_ffa(O1_TOUCH_EXT *ext)
{
    if (ext->SpmiFfaEvent) {
        LONGLONG timeout = -50000000LL; /* 5s */
        (void)KeWaitForSingleObject(ext->SpmiFfaEvent, 0, 0, 0, &timeout);
    }
}

static void o1_unlock_spmi_ffa(O1_TOUCH_EXT *ext)
{
    if (ext->SpmiFfaEvent) {
        (void)KeSetEvent(ext->SpmiFfaEvent, 0, 0);
    }
}

static void o1_smc_cpu0(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
                        uint64_t out[8])
{
    GROUP_AFFINITY aff, prev;
    o1_memzero(&aff, sizeof(aff));
    o1_memzero(&prev, sizeof(prev));
    aff.Mask = 1ULL;
    aff.Group = 0;
    KeSetSystemGroupAffinityThread(&aff, &prev);
    register uint64_t r0 __asm__("x0") = a0;
    register uint64_t r1 __asm__("x1") = a1;
    register uint64_t r2 __asm__("x2") = a2;
    register uint64_t r3 __asm__("x3") = a3;
    register uint64_t r4 __asm__("x4") = a4;
    register uint64_t r5 __asm__("x5") = a5;
    register uint64_t r6 __asm__("x6") = a6;
    register uint64_t r7 __asm__("x7") = a7;
    __asm__ volatile("smc #0"
                     : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3),
                       "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7)
                     :
                     : "memory");
    KeRevertToUserGroupAffinityThread(&prev);
    if (out) {
        out[0] = r0; out[1] = r1; out[2] = r2; out[3] = r3;
        out[4] = r4; out[5] = r5; out[6] = r6; out[7] = r7;
    }
}

static int o1_ffa_init(O1_TOUCH_EXT *ext)
{
    uint64_t out[8];
    o1_smc_cpu0(FFA_VERSION_32, 0x00010001ULL, 0, 0, 0, 0, 0, 0, out);
    if ((int32_t)(uint32_t)out[0] < 0) {
        o1_smc_cpu0(FFA_VERSION_32, 0x00010000ULL, 0, 0, 0, 0, 0, 0, out);
        if ((int32_t)(uint32_t)out[0] < 0) return -1;
    }
    o1_smc_cpu0(FFA_ID_GET_32, 0, 0, 0, 0, 0, 0, 0, out);
    if ((uint32_t)out[0] != (uint32_t)FFA_SUCCESS_32) return -2;
    ext->FfaHostId = (uint16_t)(out[2] & 0xFFFFu);
    return 0;
}

static int o1_ffa_req(O1_TOUCH_EXT *ext, uint64_t fid, uint64_t d0, uint64_t d1,
                      uint64_t d2, uint64_t d3, uint64_t *r0, uint64_t *r2)
{
    uint64_t ids = (((uint64_t)ext->FfaHostId) << 16) | (uint64_t)FFA_XSP1_ID;
    uint64_t out[8];
    o1_smc_cpu0(FFA_DIRECT_REQ_64, ids, 0, fid, d0, d1, d2, d3, out);
    for (unsigned i = 0; i < 64u && (uint32_t)out[0] == (uint32_t)FFA_INTERRUPT_32; ++i) {
        o1_smc_cpu0(FFA_RUN_32, out[1], 0, 0, 0, 0, 0, 0, out);
    }
    if (out[0] != FFA_DIRECT_RESP_64) return -1;
    if (r0) *r0 = out[3];
    if (r2) *r2 = out[5];
    return 0;
}

static int o1_spmi_xfer(O1_TOUCH_EXT *ext, uint16_t reg, uint8_t *val, int write)
{
    if (!ext->SpmiRegs || !val) return -1;
    volatile uint32_t *entry = (volatile uint32_t *)((volatile UCHAR *)ext->SpmiRegs + SPMI_CH1_ENTRY);
    volatile uint32_t *data  = (volatile uint32_t *)((volatile UCHAR *)ext->SpmiRegs + SPMI_CH1_DATA);
    /* XRING O1 SPMI CH1 command format (verified working in o1wifi.c):
     *   bit 31     = 1 (trigger/valid)
     *   bits 27:24 = SID (15)
     *   bits 23:8  = 16-bit PMIC register address
     *   bits 7:0   = opcode (0x30 = EXT_WRITEL, 0x38 = EXT_READL) */
    uint32_t cmd = 0x80000000u |
                   ((uint32_t)SPMI_SID << 24) |
                   ((uint32_t)reg << 8) |
                   (write ? SPMI_EXT_WRITEL : SPMI_EXT_READL);
    if (write) {
        __asm__ volatile("dsb st" ::: "memory");
        *data = (uint32_t)(*val);
    }
    __asm__ volatile("dsb st" ::: "memory");
    *entry = cmd;
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned t = 0; t < 2000u; ++t) {
        uint32_t st = *entry;
        __asm__ volatile("dsb ld" ::: "memory");
        if (st & SPMI_ERR) return -2;
        if (st & SPMI_END) {
            if (!write) {
                uint32_t v = *data;
                __asm__ volatile("dsb ld" ::: "memory");
                *val = (uint8_t)(v & 0xFFu);
            }
            return 0;
        }
        KeStallExecutionProcessor(10);
    }
    return -3;
}

/*
 * CRITICAL FOR JINGHU:
 * DW GPIO bank has 16-bit write-masked data registers:
 *   bits  0..15 -> DR0 (offset 0x08): mask = (1u << (bit + 16)), data = (high << bit)
 *   bits 16..31 -> DR1 (offset 0x0C): b = bit - 16, mask = (1u << (b + 16)), data = (high << b)
 * jinghu CS is PAD_GPIO_080 = GPIO2 bit 16 -> MUST write DR1 (0x0C) with bit 0!
 */
static void o1_gpio2_set(O1_TOUCH_EXT *ext, uint32_t bit, int high)
{
    uint32_t reg_off = (bit < 16u) ? DW_GPIO_DR0 : DW_GPIO_DR1;
    uint32_t b = bit & 15u;
    uint32_t val = (1u << (b + 16u)) | ((high ? 1u : 0u) << b);
    __asm__ volatile("dsb st" ::: "memory");
    ext->Gpio2Regs[reg_off / 4u] = val;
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
    /* Match xr_spi_mmio.ko dw_spi_update_config (0x1158..0x1198): RX_SAMPLE_DLY = BAUDR >> 1 */
    o1_spi9_wr(ext, DW_SPI_RX_SAMPLE_DLY, baudr >> 1);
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

static int o1_gtp_bus_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len)
{
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)ctx;
    int locked = o1_hwlock_acquire(ext);
    uint32_t max_in = ext->SpiFifoLen / 2u;
    if (max_in < 1u) max_in = 1u;
    if (max_in > 32u) max_in = 32u;

    volatile uint32_t *sr_reg = ext->SpiRegs + (DW_SPI_SR / 4u);
    volatile uint32_t *dr_reg = ext->SpiRegs + (DW_SPI_DR / 4u);
    for (unsigned d = 0; d < 256u && (*sr_reg & SPI_SR_RFNE); ++d)
        (void)*dr_reg;

    o1_gpio2_set(ext, GPIO2_CS_BIT, 0);
    KeStallExecutionProcessor(2);

    size_t txd = 0, rxd = 0;
    unsigned stalls = 0;
    int rc = 0;
    while (rxd < len) {
        int prog = 0;
        uint32_t sr = *sr_reg;
        while (txd < len && (txd - rxd) < max_in && (sr & SPI_SR_TFNF)) {
            *dr_reg = tx ? (uint32_t)tx[txd] : 0xFFu;
            ++txd; prog = 1;
            sr = *sr_reg;
        }
        while (rxd < txd && (sr & SPI_SR_RFNE)) {
            uint8_t b = (uint8_t)(*dr_reg & 0xFFu);
            if (rx) rx[rxd] = b;
            ++rxd; prog = 1;
            sr = *sr_reg;
        }
        if (prog) {
            stalls = 0;
        } else if (++stalls > 200000u) {
            rc = -2;
            break;
        }
    }
    for (unsigned w = 0; w < 200000u; ++w) {
        uint32_t sr = *sr_reg;
        if ((sr & SPI_SR_TFE) && !(sr & SPI_SR_BUSY)) break;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    KeStallExecutionProcessor(2);
    o1_gpio2_set(ext, GPIO2_CS_BIT, 1);
    if (locked) o1_hwlock_release(ext);
    return rc;
}

static int o1_gtp_bus_irq(void *ctx)
{
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)ctx;
    uint32_t v = ext->Gpio2Regs[DW_GPIO_EXT / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    return (int)((v >> GPIO2_IRQ_BIT) & 1u);
}

static void o1_gtp_bus_wait_us(void *ctx, unsigned us)
{
    (void)ctx;
    if (us > 0) KeStallExecutionProcessor(us);
}

static void o1_gtp_bus_wait_ms(void *ctx, unsigned ms)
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
        __atomic_fetch_add(&ext->HidQueueCnt, 1u, __ATOMIC_RELAXED);
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    if (complete_irp) {
        IO_STACK_LOCATION *sp = complete_irp->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (complete_irp->UserBuffer && out_len >= O1_HID_INPUT_REPORT_BYTES) {
            o1_memcpy(complete_irp->UserBuffer, rep, O1_HID_INPUT_REPORT_BYTES);
            complete_irp->IoStatus.Status = STATUS_SUCCESS;
            complete_irp->IoStatus.Information = O1_HID_INPUT_REPORT_BYTES;
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
        } else {
            complete_irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            complete_irp->IoStatus.Information = 0;
        }
        IofCompleteRequest(complete_irp, IO_KEYBOARD_INCREMENT);
    }
}

static int o1_load_reg_params(O1_TOUCH_EXT *ext, int is_boot)
{
    uint32_t rot  = is_boot ? 3u : ext->Filter.rotation;
    uint32_t swap = is_boot ? 0u : ext->Filter.swap_xy;
    uint32_t invx = is_boot ? 0u : ext->Filter.invert_x;
    uint32_t invy = is_boot ? 0u : ext->Filter.invert_y;

    UNICODE_STRING key_path;
    RtlInitUnicodeString(&key_path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\o1touch\\Parameters");
    OBJECT_ATTRIBUTES oa;
    o1_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &key_path;
    oa.Attributes = 0x00000240u;
    HANDLE hkey = NULL;
    int writable = 0;
    if (is_boot && NT_SUCCESS(ZwOpenKey(&hkey, 0x0002001Fu /* KEY_READ | KEY_WRITE */, &oa))) {
        writable = 1;
    } else if (!NT_SUCCESS(ZwOpenKey(&hkey, 0x00020019u /* KEY_READ */, &oa))) {
        if (is_boot) {
            ext->Filter.rotation = rot;
            ext->Filter.swap_xy  = swap;
            ext->Filter.invert_x = invx;
            ext->Filter.invert_y = invy;
        }
        return 0;
    }

    struct { const WCHAR *name; uint32_t *dst; } items[4] = {
        { L"Rotation", &rot  },
        { L"SwapXY",   &swap },
        { L"InvertX",  &invx },
        { L"InvertY",  &invy },
    };
    UCHAR buf[64];
    for (unsigned i = 0; i < 4u; ++i) {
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

    /* One-time migration on Run 4: restore landscape default Rotation=3 if stale 0 was left
     * from earlier non-working debug runs, while letting user changes via WiFi连接器.exe stick. */
    if (is_boot && writable) {
        UNICODE_STRING vinit;
        RtlInitUnicodeString(&vinit, L"RotV4Init");
        ULONG rlen = 0;
        if (!NT_SUCCESS(ZwQueryValueKey(hkey, &vinit, 2u, buf, sizeof(buf), &rlen))) {
            if (rot == 0u && swap == 0u && invx == 0u && invy == 0u) {
                rot = 3u;
                UNICODE_STRING vrot;
                RtlInitUnicodeString(&vrot, L"Rotation");
                (void)ZwSetValueKey(hkey, &vrot, 0u, 4u, &rot, sizeof(rot));
            }
            uint32_t one = 1u;
            (void)ZwSetValueKey(hkey, &vinit, 0u, 4u, &one, sizeof(one));
        }
    }
    ZwClose(hkey);

    int changed = (rot != ext->Filter.rotation || swap != ext->Filter.swap_xy ||
                   invx != ext->Filter.invert_x || invy != ext->Filter.invert_y);
    ext->Filter.rotation = rot;
    ext->Filter.swap_xy  = swap;
    ext->Filter.invert_x = invx;
    ext->Filter.invert_y = invy;
    return changed;
}

static void o1_pulse_reset(O1_TOUCH_EXT *ext)
{
    o1_gpio2_set(ext, GPIO2_RESET_BIT, 0);
    ext->Gpio2Regs[DW_GPIO_DDR / 4u] |= (1u << GPIO2_RESET_BIT);
    __asm__ volatile("dsb sy" ::: "memory");
    o1_sleep_ms(12);
    o1_gpio2_set(ext, GPIO2_RESET_BIT, 1);
    o1_sleep_ms(180);
}

/* ---------- Touch Hardware Worker Thread ---------- */

static void o1_log_hid_stats(O1_TOUCH_EXT *ext, const char *tag)
{
    o1_log_str(ext, tag);
    o1_log_str(ext, " d=");   o1_log_dec(ext, __atomic_load_n(&ext->HidDescCnt, __ATOMIC_RELAXED));
    o1_log_str(ext, " rd=");  o1_log_dec(ext, __atomic_load_n(&ext->HidRdescCnt, __ATOMIC_RELAXED));
    o1_log_str(ext, " f=");   o1_log_dec(ext, __atomic_load_n(&ext->HidFeatCnt, __ATOMIC_RELAXED));
    o1_log_str(ext, " r=");   o1_log_dec(ext, __atomic_load_n(&ext->HidReadIrpCnt, __ATOMIC_RELAXED));
    o1_log_str(ext, " rl=");  o1_log_dec(ext, __atomic_load_n(&ext->HidReadLastLen, __ATOMIC_RELAXED));
    o1_log_str(ext, " dlv="); o1_log_dec(ext, __atomic_load_n(&ext->HidDeliverCnt, __ATOMIC_RELAXED));
    o1_log_str(ext, " q=");   o1_log_dec(ext, __atomic_load_n(&ext->HidQueueCnt, __ATOMIC_RELAXED));
    o1_log_str(ext, "\r\n");
}

static void o1_touch_worker(PVOID ctx)
{
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)ctx;
    (void)o1_load_reg_params(ext, 1);
    o1_log_str(ext, "o1touch jinghu Goodix 7997F THP v7 start rot=");
    o1_log_dec(ext, (int64_t)ext->Filter.rotation);
    o1_log_str(ext, " swap="); o1_log_dec(ext, (int64_t)ext->Filter.swap_xy);
    o1_log_str(ext, " invX="); o1_log_dec(ext, (int64_t)ext->Filter.invert_x);
    o1_log_str(ext, " invY="); o1_log_dec(ext, (int64_t)ext->Filter.invert_y);
    o1_log_str(ext, "\r\n");

    o1_sleep_ms(400);
    if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) goto done;

    ext->Gpio2MapBase = MmMapIoSpace((LONGLONG)O1_DW_GPIO2_PAGE, 0x1000u, 0);
    ext->SpiRegs      = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_SPI9_PHYS, 0x1000u, 0);
    ext->LockRegs     = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_LPIS_LOCK_PHYS, 0x1000u, 0);
    ext->SpmiRegs     = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_SPMI_PHYS, 0x1000u, 0);
    if (!ext->Gpio2MapBase || !ext->SpiRegs) {
        o1_log_str(ext, "ERR: MmMapIoSpace failed\r\n");
        o1_log_flush(ext);
        goto done;
    }
    ext->Gpio2Regs = (volatile uint32_t *)((UCHAR *)ext->Gpio2MapBase + O1_DW_GPIO2_OFF);

    o1_lock_spmi_ffa(ext);
    int ffa_rc = o1_ffa_init(ext);

    /* 1. SPMI rails: mldo1 1.80V (0x0A0C/0x0A0F=0x0F), hldo5 3.30V (0x0A30/0x0A33=0x18) */
    uint8_t m1_pwr = 0, h5_pwr = 0;
    int spmi_rc1 = o1_spmi_xfer(ext, PMIC_MLDO1_EN, &m1_pwr, 0);
    int spmi_rc2 = o1_spmi_xfer(ext, PMIC_HLDO5_EN, &h5_pwr, 0);
    int turned_on = 0;
    if (spmi_rc1 == 0 && (m1_pwr & 0x80u) == 0u) {
        uint8_t v = PMIC_MLDO1_1V80; (void)o1_spmi_xfer(ext, PMIC_MLDO1_VSEL, &v, 1);
        v = 0x01u; (void)o1_spmi_xfer(ext, PMIC_MLDO1_EN, &v, 1);
        KeStallExecutionProcessor(300);
        turned_on = 1;
    }
    if (spmi_rc2 == 0 && (h5_pwr & 0x80u) == 0u) {
        uint8_t v = PMIC_HLDO5_3V30;
        (void)o1_spmi_xfer(ext, PMIC_HLDO5_VSEL_CFG, &v, 1);
        (void)o1_spmi_xfer(ext, PMIC_HLDO5_VSEL, &v, 1);
        v = 0x01u; (void)o1_spmi_xfer(ext, PMIC_HLDO5_EN, &v, 1);
        KeStallExecutionProcessor(300);
        turned_on = 1;
    }
    if (turned_on) o1_sleep_ms(50);
    uint8_t m1_after = 0, h5_after = 0;
    (void)o1_spmi_xfer(ext, PMIC_MLDO1_EN, &m1_after, 0);
    (void)o1_spmi_xfer(ext, PMIC_HLDO5_EN, &h5_after, 0);

    o1_log_str(ext, "ffa="); o1_log_dec(ext, ffa_rc);
    o1_log_str(ext, " rc=("); o1_log_dec(ext, spmi_rc1); o1_log_str(ext, ","); o1_log_dec(ext, spmi_rc2); o1_log_str(ext, ")");
    o1_log_str(ext, " m1="); o1_log_hex(ext, m1_pwr, 2); o1_log_str(ext, "->"); o1_log_hex(ext, m1_after, 2);
    o1_log_str(ext, " h5="); o1_log_hex(ext, h5_pwr, 2); o1_log_str(ext, "->"); o1_log_hex(ext, h5_after, 2);
    o1_log_str(ext, " on="); o1_log_dec(ext, turned_on);
    o1_log_str(ext, "\r\n");

    /* 2. GPIO2 CS (bit 16 in DR1), RESET (bit 10 in DR0), IRQ (bit 12 input) */
    uint32_t pre_ext = ext->Gpio2Regs[DW_GPIO_EXT / 4u];
    uint32_t pre_ddr = ext->Gpio2Regs[DW_GPIO_DDR / 4u];
    o1_gpio2_set(ext, GPIO2_CS_BIT, 1);
    o1_gpio2_set(ext, GPIO2_RESET_BIT, 1);
    ext->Gpio2Regs[DW_GPIO_INTMASK / 4u] |= (1u << GPIO2_IRQ_BIT);
    ext->Gpio2Regs[DW_GPIO_INTEN / 4u]   &= ~(1u << GPIO2_IRQ_BIT);
    ext->Gpio2Regs[DW_GPIO_DDR / 4u] =
        (pre_ddr | (1u << GPIO2_CS_BIT) | (1u << GPIO2_RESET_BIT)) & ~(1u << GPIO2_IRQ_BIT);
    __asm__ volatile("dsb sy" ::: "memory");

    /* 3. EL3 SMC + FF-A SPI9 pinmux / clocks / LPIS reset deassert */
    uint64_t clk_div_pre = 31ULL;
    uint64_t clk_div = 15ULL;
    if (ffa_rc == 0) {
        uint64_t out[8];
        o1_smc_cpu0(SMC_FID_SPI_PINCTRL, 0ULL, 0, 0, 0, 0, 0, 0, out);
        o1_smc_cpu0(SMC_FID_SPI_PINCTRL, 0ULL, 9ULL, 0, 0, 0, 0, 0, out);
        /* jinghu pinmux verified from live_fdt.dts + pinctrl-xr.ko:
         *   77=SPI9_CLK(func4,ds3), 78=SPI9_MOSI(func4,ds3), 79=SPI9_MISO(func4,ds4)
         *   80=CS(func0,ds4), 74=RESET(func0,ds1), 76=IRQ(func0,ds1,bias=0/input) */
        static const struct { uint32_t grp, func, ds, pull; } pins[6] = {
            {77u, 4u, 3u, 0u}, {78u, 4u, 3u, 0u}, {79u, 4u, 4u, 0u},
            {80u, 0u, 4u, 0u}, {74u, 0u, 1u, 0u}, {76u, 0u, 1u, 0u},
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
        if (o1_ffa_req(ext, FFA_FID_CLK_SECDIV, 0ULL, 0ULL, 0, 0, &r, NULL) == 0) {
            clk_div_pre = r;
            clk_div = r;
        }
        /* Try lowering CRG divider to 15 (491.52MHz/16=30.72MHz -> BAUDR=2 gives 15.36MHz SPI9,
         * well inside live_fdt.dts crg-div-min=5 & spi-max-frequency=25MHz -> 4.7ms full frame!) */
        if (clk_div > 15ULL) {
            (void)o1_ffa_req(ext, FFA_FID_CLK_SECDIV, 0ULL, 1ULL, 15ULL, 0, &r, NULL);
            if (o1_ffa_req(ext, FFA_FID_CLK_SECDIV, 0ULL, 0ULL, 0, 0, &r, NULL) == 0 && r <= 63ULL) {
                clk_div = r;
            }
        }
        /* LPIS SPI9 reset bits verified in xr_ip_reset.ko: prst=0x0820 bit8, rst=0x0820 bit19 */
        uint32_t prst = (1u << 24) | (0x0820u << 8) | 8u;
        uint32_t srst = (1u << 24) | (0x0820u << 8) | 19u;
        (void)o1_ffa_req(ext, FFA_FID_RESET_SET, 1ULL, 0ULL, prst, 0, &r, NULL);
        (void)o1_ffa_req(ext, FFA_FID_RESET_SET, 1ULL, 0ULL, srst, 0, &r, NULL);
    }
    o1_unlock_spmi_ffa(ext);

    /* Always perform a clean hardware reset pulse so 7997F exits any Android sleep/doze state
     * and starts streaming fresh THP raw frames at frame_data_addr (0x1036C). */
    o1_pulse_reset(ext);

    /* 4. Allocate Goodix state and bring up SPI9 */
    ext->Gtp = (GTP_STATE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(GTP_STATE), O1_POOL_TAG);
    if (!ext->Gtp) {
        o1_log_str(ext, "ERR: ExAllocatePool2 failed\r\n");
        o1_log_flush(ext);
        goto done;
    }
    o1_memzero(ext->Gtp, sizeof(GTP_STATE));
    ext->Gtp->bus.xfer      = o1_gtp_bus_xfer;
    ext->Gtp->bus.irq_level = o1_gtp_bus_irq;
    ext->Gtp->bus.wait_us   = o1_gtp_bus_wait_us;
    ext->Gtp->bus.wait_ms   = o1_gtp_bus_wait_ms;
    ext->Gtp->bus.ctx       = ext;

    uint64_t div_num = (clk_div <= 63ULL) ? (clk_div + 1ULL) : 16ULL;
    uint64_t in_hz = 491520000ULL / div_num;
    /* Try up to ~16 MHz (4.7ms full-frame), fall back to ~8 MHz, then ~4 MHz */
    uint32_t b16 = (uint32_t)(((in_hz + 15999999ULL) / 16000000ULL + 1ULL) & ~1ULL);
    if (b16 < 2u) b16 = 2u;
    uint32_t b8  = (uint32_t)(((in_hz + 7999999ULL) / 8000000ULL + 1ULL) & ~1ULL);
    if (b8 < 2u) b8 = 2u;
    uint32_t b4  = (uint32_t)(((in_hz + 3999999ULL) / 4000000ULL + 1ULL) & ~1ULL);
    if (b4 < 4u) b4 = 4u;
    uint32_t try_baudrs[3] = { b16, b8, b4 };

    uint32_t used_baudr = b4;
    int setup_rc = -1;
    int used_endian = -1;
    for (unsigned pass = 0; pass < 3u && setup_rc != 0 && !__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE); ++pass) {
        if (pass > 0u) o1_pulse_reset(ext);
        for (unsigned bi = 0; bi < 3u && setup_rc != 0; ++bi) {
            uint32_t b = try_baudrs[bi];
            if (bi > 0u && b == try_baudrs[bi - 1u]) continue;
            for (int endian = 1; endian >= 0; --endian) {
                o1_spi9_init(ext, b, endian);
                int rc = gtp_setup(ext->Gtp);
                /* Only accept fast BAUDR if confirm_rc == 0 (8B loopback 100% clean) */
                if (rc == 0 && (bi == 2u || ext->Gtp->confirm_rc == 0)) {
                    setup_rc = 0;
                    used_baudr = b;
                    used_endian = endian;
                    break;
                }
            }
        }
    }
    uint64_t sclk_hz = (used_baudr > 0u) ? (in_hz / (uint64_t)used_baudr) : 0ULL;

    o1_log_str(ext, "clk_div="); o1_log_dec(ext, (int64_t)clk_div_pre);
    o1_log_str(ext, "->"); o1_log_dec(ext, (int64_t)clk_div);
    o1_log_str(ext, " baudr="); o1_log_dec(ext, (int64_t)used_baudr);
    o1_log_str(ext, " sclk_khz="); o1_log_dec(ext, (int64_t)(sclk_hz / 1000ULL));
    o1_log_str(ext, " fifo="); o1_log_dec(ext, (int64_t)ext->SpiFifoLen);
    o1_log_str(ext, " setup_rc="); o1_log_dec(ext, setup_rc);
    o1_log_str(ext, " endian="); o1_log_dec(ext, used_endian);
    o1_log_str(ext, " spim="); o1_log_dec(ext, ext->Gtp->spi_mode_rc);
    o1_log_str(ext, " cfm="); o1_log_dec(ext, ext->Gtp->confirm_rc);
    o1_log_str(ext, "\r\n");
    if (setup_rc == 0) {
        o1_log_str(ext, "ic_info_addr="); o1_log_hex(ext, ext->Gtp->info.ic_info_addr, 8);
        o1_log_str(ext, " len="); o1_log_dec(ext, ext->Gtp->info.length);
        o1_log_str(ext, " rows="); o1_log_dec(ext, ext->Gtp->info.drv_num);
        o1_log_str(ext, " cols="); o1_log_dec(ext, ext->Gtp->info.sen_num);
        o1_log_str(ext, " cmd="); o1_log_hex(ext, ext->Gtp->info.cmd_addr, 8);
        o1_log_str(ext, " frame="); o1_log_hex(ext, ext->Gtp->info.frame_data_addr, 8);
        o1_log_str(ext, "\r\n");
    } else {
        o1_log_str(ext, "ERR: Goodix bringup failed, pre_ext=");
        o1_log_hex(ext, pre_ext, 8);
        o1_log_str(ext, " cur_ext=");
        o1_log_hex(ext, ext->Gpio2Regs[DW_GPIO_EXT / 4u], 8);
        uint8_t probe_c[8] = {0}, probe_i[8] = {0};
        (void)gtp_spi_read(ext->Gtp, GTP_REG_DEV_CONFIRM, probe_c, 8u);
        (void)gtp_spi_read(ext->Gtp, GTP_IC_INFO_ADDR_BRLD, probe_i, 8u);
        o1_log_str(ext, " r10000=");
        for (unsigned k = 0; k < 4u; ++k) o1_log_hex(ext, probe_c[k], 2);
        o1_log_str(ext, " r10070=");
        for (unsigned k = 0; k < 4u; ++k) o1_log_hex(ext, probe_i[k], 2);
        o1_log_str(ext, "\r\n");
    }
    o1_log_flush(ext);
    if (setup_rc != 0) goto cleanup_gtp;

    /* Initialize THP host touch engine for 7997F (native 51x76 mutual raw frames @ 0x1036C) */
    gtp_thp_init(&ext->Gtp->thp, ext->Gtp->info.drv_num, ext->Gtp->info.sen_num);
    ext->Gtp->thp.use_full_frame = (sclk_hz >= 10000000ULL) ? 1u : 0u;

    /* At fast SPI9 (>=14 MHz, 4.7ms full-frame + 32-bit checksum), keep native 120 Hz scan rate
     * for zero-lag dragging! Only downgrade to 60 Hz when SPI9 fell back to slow clock (<14 MHz). */
    if (sclk_hz < 14000000ULL) {
        uint8_t rate60 = GTP_SCAN_RATE_60HZ;
        uint8_t rack = 0xFFu;
        int src = gtp_send_cmd(ext->Gtp, GTP_CMD_HTC_SCAN_RATE, &rate60, 1u, &rack);
        o1_log_str(ext, "scan60 rc="); o1_log_dec(ext, src);
        o1_log_str(ext, " ack="); o1_log_hex(ext, rack, 2);
        o1_log_str(ext, "\r\n");
    } else {
        o1_log_str(ext, "scan_rate=native_120hz\r\n");
    }

    /* Clear any pre-scan60 latched frame, then wait for a fresh post-scan60 THP frame (up to 150ms,
     * else kick 0x90=0x01) so sub0 cur_hz reflects the live scan rate! */
    {
        uint8_t zero = 0u;
        (void)gtp_spi_write(ext->Gtp, ext->Gtp->info.frame_data_addr, &zero, 1u);
        int got_hdr = 0;
        for (unsigned w = 0; w < 15u; ++w) {
            o1_sleep_ms(10);
            if (gtp_spi_read(ext->Gtp, ext->Gtp->info.frame_data_addr, ext->Gtp->thp_hdr, GTP_THP_HDR_LEN) == 0 &&
                gtp_parse_thp_hdr(ext->Gtp->thp_hdr, NULL, NULL, NULL) == 1) {
                got_hdr = 1;
                break;
            }
        }
        if (!got_hdr) {
            uint8_t raw_on = 0x01u;
            uint8_t ack = 0xFFu;
            int krc = gtp_send_cmd(ext->Gtp, GTP_CMD_HTC_RAW, &raw_on, 1u, &ack);
            o1_log_str(ext, "thp_kick rc="); o1_log_dec(ext, krc);
            o1_log_str(ext, " ack="); o1_log_hex(ext, ack, 2);
            o1_log_str(ext, "\r\n");
            o1_sleep_ms(30);
            (void)gtp_spi_read(ext->Gtp, ext->Gtp->info.frame_data_addr, ext->Gtp->thp_hdr, GTP_THP_HDR_LEN);
        }
        (void)gtp_thp_discover_tlv(ext->Gtp);
        uint8_t sub0[12] = {0};
        (void)gtp_spi_read(ext->Gtp, ext->Gtp->info.frame_data_addr + 16u, sub0, 12u);
        o1_log_str(ext, "thp_tlv ready="); o1_log_dec(ext, ext->Gtp->thp.tlv_ready);
        o1_log_str(ext, " full="); o1_log_dec(ext, ext->Gtp->thp.use_full_frame);
        o1_log_str(ext, " flen="); o1_log_dec(ext, ext->Gtp->thp.frame_len);
        o1_log_str(ext, " nsub="); o1_log_dec(ext, ext->Gtp->thp.nsub);
        o1_log_str(ext, " sub2="); o1_log_hex(ext, ext->Gtp->thp.mutual_addr, 8);
        o1_log_str(ext, " hz="); o1_log_dec(ext, sub0[8]);
        o1_log_str(ext, " hf="); o1_log_hex(ext, sub0[9], 2);
        o1_log_str(ext, " h0="); o1_log_hex(ext, ext->Gtp->thp_hdr[0], 2);
        o1_log_str(ext, " seq="); o1_log_hex(ext, ext->Gtp->thp_hdr[1], 2);
        o1_log_str(ext, "\r\n");
        o1_log_hid_stats(ext, "HID_INIT");
        o1_log_flush(ext);
    }

    /* 5. Main tear-free 60 Hz THP loop:
     *    Always syncs to fresh 0x80 frame edge (preventing mid-read tearing), verifies pre/post seq
     *    and strict per-cell bounds [3000..25000], computes baseline diff + sub-pixel centroids, and
     *    delivers HID touch reports. Runs unthrottled at 60Hz during calibration/active touch and
     *    sleeps 16ms (~30-60Hz) when idle. */
    uint64_t loop_start_ms = o1_now_ms(ext);
    uint64_t last_active_ms = 0;
    uint64_t last_reg_poll_ms = loop_start_ms;
    int prev_active = 0;
    int logged_cal = 0;
    int logged_heartbeat = 0;
    uint32_t logged_frames = 0;
    uint32_t logged_errs = 0;
    while (!__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) {
        GTP_FRAME frame;
        int wmode = (ext->Gtp->thp.use_full_frame && (prev_active || !ext->Gtp->thp.calibrated)) ? 1 : 2;
        int ev = gtp_thp_read_and_process(ext->Gtp, &frame, wmode);
        if (!logged_cal && ext->Gtp->thp.calibrated) {
            logged_cal = 1;
            o1_log_str(ext, "thp_cal avg="); o1_log_dec(ext, ext->Gtp->thp.base_avg);
            o1_log_str(ext, " min="); o1_log_dec(ext, ext->Gtp->thp.base_min);
            o1_log_str(ext, " max="); o1_log_dec(ext, ext->Gtp->thp.base_max);
            o1_log_str(ext, " noise="); o1_log_dec(ext, ext->Gtp->thp.cal_noise_max);
            o1_log_str(ext, "\r\n");
            o1_log_flush(ext);
        }
        if (ext->Gtp->thp.polarity != 0 && !ext->Gtp->thp.polarity_logged) {
            ext->Gtp->thp.polarity_logged = 1u;
            o1_log_str(ext, "THP_POL="); o1_log_dec(ext, ext->Gtp->thp.polarity);
            o1_log_str(ext, " pos="); o1_log_dec(ext, ext->Gtp->thp.seen_max_pos);
            o1_log_str(ext, " neg="); o1_log_dec(ext, ext->Gtp->thp.seen_max_neg);
            o1_log_str(ext, "\r\n");
            o1_log_flush(ext);
        }
        if (ev == 1) {
            uint8_t rep[O1_HID_INPUT_REPORT_BYTES];
            uint64_t now = o1_now_ms(ext);
            if (o1_build_hid_touch_report(&ext->Filter, &frame, o1_scan_time_100us(ext), rep)) {
                last_active_ms = now;
                o1_deliver_report(ext, rep);
                if (logged_frames < 8u && frame.touch_num > 0u) {
                    for (unsigned s = 0; s < GTP_SLOTS; ++s) {
                        if (frame.contact[s].down) {
                            o1_log_str(ext, "TOUCH#"); o1_log_dec(ext, logged_frames);
                            o1_log_str(ext, " n="); o1_log_dec(ext, frame.touch_num);
                            o1_log_str(ext, " id="); o1_log_dec(ext, s);
                            o1_log_str(ext, " pk="); o1_log_dec(ext, ext->Gtp->thp.slot_peak[s]);
                            o1_log_str(ext, " sm="); o1_log_dec(ext, ext->Gtp->thp.slot_sum[s]);
                            o1_log_str(ext, " rc=("); o1_log_dec(ext, ext->Gtp->thp.slot_pr[s]);
                            o1_log_str(ext, ","); o1_log_dec(ext, ext->Gtp->thp.slot_pc[s]);
                            o1_log_str(ext, ") raw=("); o1_log_dec(ext, frame.contact[s].raw_x);
                            o1_log_str(ext, ","); o1_log_dec(ext, frame.contact[s].raw_y);
                            o1_log_str(ext, ") hid=("); o1_log_dec(ext, ext->Filter.prev_x[s]);
                            o1_log_str(ext, ","); o1_log_dec(ext, ext->Filter.prev_y[s]);
                            o1_log_str(ext, ") rot="); o1_log_dec(ext, ext->Filter.rotation);
                            o1_log_str(ext, " dlv="); o1_log_dec(ext, __atomic_load_n(&ext->HidDeliverCnt, __ATOMIC_RELAXED));
                            o1_log_str(ext, "\r\n");
                            break;
                        }
                    }
                    ++logged_frames;
                    o1_log_flush(ext);
                }
            }
            int any = 0;
            for (unsigned s = 0; s < GTP_SLOTS; ++s) {
                if (ext->Filter.prev_down[s] || ext->Gtp->thp.slot_active[s] != 0u) any = 1;
            }
            prev_active = any;
        } else if (ev < 0 && logged_errs < 4u) {
            o1_log_str(ext, "THP_ERR="); o1_log_dec(ext, ev);
            o1_log_str(ext, " h0="); o1_log_hex(ext, ext->Gtp->thp_hdr[0], 2);
            o1_log_str(ext, " h1="); o1_log_hex(ext, ext->Gtp->thp_hdr[1], 2);
            o1_log_str(ext, "\r\n");
            ++logged_errs;
            o1_log_flush(ext);
        }

        uint64_t now = o1_now_ms(ext);
        if (!logged_heartbeat && now >= loop_start_ms + 8000ULL) {
            logged_heartbeat = 1;
            o1_log_hid_stats(ext, "HID_8S");
            o1_log_str(ext, "THP_8S frm="); o1_log_dec(ext, ext->Gtp->thp.good_frames);
            o1_log_str(ext, " bh="); o1_log_dec(ext, ext->Gtp->thp.bad_hdr_cnt);
            o1_log_str(ext, " cs="); o1_log_dec(ext, ext->Gtp->thp.bad_csum_cnt);
            o1_log_str(ext, " br="); o1_log_dec(ext, ext->Gtp->thp.bad_raw_cnt);
            o1_log_str(ext, " tear="); o1_log_dec(ext, ext->Gtp->thp.tear_cnt);
            o1_log_str(ext, " bst="); o1_log_dec(ext, ext->Gtp->thp.line_burst_cnt);
            o1_log_str(ext, " rmed="); o1_log_dec(ext, ext->Gtp->thp.max_row_med);
            o1_log_str(ext, " cmed="); o1_log_dec(ext, ext->Gtp->thp.max_col_med);
            o1_log_str(ext, " pos="); o1_log_dec(ext, ext->Gtp->thp.seen_max_pos);
            o1_log_str(ext, " neg="); o1_log_dec(ext, ext->Gtp->thp.seen_max_neg);
            o1_log_str(ext, "\r\n");
            o1_log_flush(ext);
        }
        if (!prev_active && now >= last_reg_poll_ms + 1500ULL) {
            last_reg_poll_ms = now;
            if (o1_load_reg_params(ext, 0)) {
                o1_log_str(ext, "REG_RELOAD rot="); o1_log_dec(ext, ext->Filter.rotation);
                o1_log_str(ext, " swap="); o1_log_dec(ext, ext->Filter.swap_xy);
                o1_log_str(ext, " invX="); o1_log_dec(ext, ext->Filter.invert_x);
                o1_log_str(ext, " invY="); o1_log_dec(ext, ext->Filter.invert_y);
                o1_log_str(ext, "\r\n");
                o1_log_flush(ext);
            }
        }
        uint64_t idle = (last_active_ms && now >= last_active_ms) ? (now - last_active_ms) : 10000ULL;
        if (ext->Gtp->thp.calibrated && !prev_active && idle >= 2000ULL) {
            o1_sleep_ms(16u);
        }
    }

cleanup_gtp:
    if (ext->Gtp) {
        ExFreePoolWithTag(ext->Gtp, O1_POOL_TAG);
        ext->Gtp = NULL;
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
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return (NTSTATUS)0xC0000016; /* STATUS_MORE_PROCESSING_REQUIRED */
}

static NTSTATUS o1_forward_sync(DEVICE_OBJECT *lower, IRP *irp)
{
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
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
    if (ext->WorkerThreadObj) {
        KeWaitForSingleObject(ext->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(ext->WorkerThreadObj);
        ext->WorkerThreadObj = NULL;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    IRP *to_cancel[O1_PENDING_IRP_MAX];
    uint32_t n = 0;
    for (uint32_t i = 0; i < ext->PendingCount; ++i) {
        IRP *irp = ext->PendingIrps[i];
        if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            to_cancel[n++] = irp;
        }
    }
    ext->PendingCount = 0;
    KeReleaseSpinLock(&ext->Lock, irql);
    for (uint32_t i = 0; i < n; ++i) {
        to_cancel[i]->IoStatus.Status = STATUS_CANCELLED;
        to_cancel[i]->IoStatus.Information = 0;
        IofCompleteRequest(to_cancel[i], IO_NO_INCREMENT);
    }
}

static NTSTATUS o1_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_TOUCH_EXT *ext = (O1_TOUCH_EXT *)hde->MiniDeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1_forward_sync(hde->NextDeviceObject, irp);
        if (NT_SUCCESS(st) && !ext->WorkerThreadObj) {
            __atomic_store_n(&ext->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            st = PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, o1_touch_worker, ext);
            if (NT_SUCCESS(st)) {
                (void)ObReferenceObjectByHandle(th, 0x001F03FFu, NULL, 0, &ext->WorkerThreadObj, NULL);
                ZwClose(th);
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_REMOVE_DEVICE) {
        o1_stop_worker(ext);
        if (minor == IRP_MN_REMOVE_DEVICE && ext->SpmiFfaEventHandle) {
            ZwClose(ext->SpmiFfaEventHandle);
            ext->SpmiFfaEventHandle = NULL;
            ext->SpmiFfaEvent = NULL;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1_pass_through(dev, irp);
    }
    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1_pass_through(dev, irp);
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
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        __atomic_fetch_add(&ext->HidDescCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < sizeof(HID_DESCRIPTOR)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DESCRIPTOR hd;
            o1_memzero(&hd, sizeof(hd));
            hd.bLength = sizeof(HID_DESCRIPTOR);
            hd.bDescriptorType = 0x21u;
            hd.bcdHID = 0x0100u;
            hd.bCountry = 0u;
            hd.bNumDescriptors = 1u;
            hd.DescriptorList[0].bReportType = 0x22u;
            hd.DescriptorList[0].wReportLength = (USHORT)sizeof(g_o1touch_report_desc);
            o1_memcpy(irp->UserBuffer, &hd, sizeof(hd));
            info = sizeof(hd);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        __atomic_fetch_add(&ext->HidRdescCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < sizeof(g_o1touch_report_desc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1_memcpy(irp->UserBuffer, g_o1touch_report_desc, sizeof(g_o1touch_report_desc));
            info = sizeof(g_o1touch_report_desc);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (!irp->UserBuffer || out_len < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DEVICE_ATTRIBUTES attr;
            o1_memzero(&attr, sizeof(attr));
            attr.Size = sizeof(attr);
            attr.VendorID = 0x27C6u;  /* Goodix */
            attr.ProductID = 0x9916u; /* jinghu Goodix Berlin */
            attr.VersionNumber = 0x0100u;
            o1_memcpy(irp->UserBuffer, &attr, sizeof(attr));
            info = sizeof(attr);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_STRING: {
        ULONG sid = (ULONG)((ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFu);
        const WCHAR *ws = L"Xiaomi Pad 7 Ultra Touch";
        if (sid == HID_STRING_ID_IMANUFACTURER) ws = L"Xiaomi / Goodix";
        else if (sid == HID_STRING_ID_IPRODUCT) ws = L"Xiaomi Pad 7 Ultra Goodix Berlin Touch Screen";
        else if (sid == HID_STRING_ID_ISERIALNUMBER) ws = L"XRNG9916-0001";
        size_t wlen = 0;
        while (ws[wlen]) ++wlen;
        size_t bytes = (wlen + 1u) * sizeof(WCHAR);
        if (!irp->UserBuffer || out_len < bytes) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1_memcpy(irp->UserBuffer, ws, bytes);
            info = bytes;
            st = STATUS_SUCCESS;
        }
        break;
    }

    case IOCTL_HID_GET_FEATURE: {
        __atomic_fetch_add(&ext->HidFeatCnt, 1u, __ATOMIC_RELAXED);
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (pkt && pkt->reportBuffer && pkt->reportBufferLen >= O1_HID_FEATURE_REPORT_BYTES &&
            pkt->reportId == O1_HID_REPORT_ID_MAXCOUNT) {
            pkt->reportBuffer[0] = O1_HID_REPORT_ID_MAXCOUNT;
            pkt->reportBuffer[1] = O1_HID_MAX_CONTACTS;
            info = O1_HID_FEATURE_REPORT_BYTES;
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }

    case IOCTL_HID_SET_FEATURE:
    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    case IOCTL_HID_READ_REPORT: {
        __atomic_fetch_add(&ext->HidReadIrpCnt, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&ext->HidReadLastLen, out_len, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < O1_HID_INPUT_REPORT_BYTES) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        if (ext->RingCount > 0) {
            o1_memcpy(irp->UserBuffer, ext->ReportRing[ext->RingHead], O1_HID_INPUT_REPORT_BYTES);
            ext->RingHead = (ext->RingHead + 1u) % O1_REPORT_Q_SIZE;
            ext->RingCount--;
            KeReleaseSpinLock(&ext->Lock, irql);
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
            info = O1_HID_INPUT_REPORT_BYTES;
            st = STATUS_SUCCESS;
            break;
        }
        if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE) || ext->PendingCount >= O1_PENDING_IRP_MAX) {
            KeReleaseSpinLock(&ext->Lock, irql);
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        sp->Control |= 0x01u; /* SL_PENDING_RETURNED */
        __atomic_store_n(&irp->CancelRoutine, o1_cancel_read_irp, __ATOMIC_RELEASE);
        if (irp->Cancel) {
            if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
                KeReleaseSpinLock(&ext->Lock, irql);
                st = STATUS_CANCELLED;
                break;
            }
        }
        ext->PendingIrps[ext->PendingCount++] = irp;
        KeReleaseSpinLock(&ext->Lock, irql);
        return STATUS_PENDING;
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
    KeInitializeSpinLock(&ext->Lock);
    ext->Fdo = fdo;
    ext->LowerDevice = hde->NextDeviceObject;
    ext->QpcStart = KeQueryPerformanceCounter(&ext->QpcFreq);

    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->SpmiFfaEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SpmiFfaEventHandle);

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
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = o1_pass_through;
    }
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = o1_dispatch_internal_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = o1_dispatch_pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = o1_dispatch_power;
    DriverObject->DriverExtension->AddDevice                    = o1_add_device;
    DriverObject->DriverUnload                                  = o1_driver_unload;

    HID_MINIDRIVER_REGISTRATION reg;
    o1_memzero(&reg, sizeof(reg));
    reg.Revision = 1u;
    reg.DriverObject = DriverObject;
    reg.RegistryPath = RegistryPath;
    reg.DeviceExtensionSize = (ULONG)sizeof(O1_TOUCH_EXT);
    reg.DevicesArePolled = 0;
    return HidRegisterMinidriver(&reg);
}

#endif /* !O1TOUCH_HOST_TEST */
