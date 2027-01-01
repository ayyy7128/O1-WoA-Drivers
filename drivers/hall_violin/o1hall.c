/*
 * o1hall.c — Xiaomi Pad 7S Pro (violin / O81A, XRING O1) Magnetic Hall Cover
 *            HID Minidriver (Pure WDM + HIDCLASS + Sideband CDO \\.\O1Hall)
 *
 * Verified Hardware Facts (device/fdt_tree.txt + pinctrl-xr.ko + hall_key.ko + XrDsdt-full.asl):
 *   - ACPI HID   : ACPI\XRNG0D01 (Device HAL0, _STA = 0x0F)
 *   - GPIO Bank  : LPIS GPIO0 (DW-APB-GPIO @ 0xE000C000, size 0x80, phandle 0x12f)
 *                    SWPORTA_DDR = +0x04 (0 = input)
 *                    EXT_PORTA   = +0x50
 *   - Pins       : lid_hall   = GPIO_004 (bit 4),  active-LOW (0 = cover closed, 1 = open)
 *                  table_hall = GPIO_010 (bit 10), active-LOW (0 = cover folded behind, 1 = normal)
 *   - Pinctrl    : Verified from pinctrl-xr.ko o1_groups[4] & o1_groups[10] + o1_tiles:
 *                    PAD_GPIO_004: LPIS_IOC (0xE000D000) + 0x002C, LPIS_IOM (0xE1506000) + 0x002C
 *                    PAD_GPIO_010: LPIS_IOC (0xE000D000) + 0x0040, LPIS_IOM (0xE1506000) + 0x0040
 *                    Both offsets are strictly < 0x0800 (ioc-non-secure-size = 0x800, PRJ-060 NS-safe).
 *                    Pull-up bias in LPIS_IOC is bits [3:2] = 0b10 (0x08); mux GPIO in LPIS_IOM is [2:0] = 0.
 *
 * HID Collections (VID 0x2717, PID 0x0B04, Ver 0x0100):
 *   - Report ID 1 (9B Keyboard):
 *       * Lid Close (CloseAction=1, default): Win+L (Left GUI 0x08 + 'L' 0x0F, hold 40ms, release)
 *       * Lid Open  (WakeOnOpen=1, default) : Left Shift (0x02, hold 30ms, release) harmless wake tap
 *   - Report ID 2 (2B System Control):
 *       * Lid Close (CloseAction=2)         : System Sleep (Usage 0x82, momentary press+release)
 *   - Feature Report ID 3 (8B Vendor status snapshot)
 *
 * Hard Gates:
 *   - Pure freestanding C11, -mgeneral-regs-only, 0 SIMD/FP instructions
 *   - PRJ-060 Red Line: NEVER accesses LPIS_IOC / LPIS_IOM >= 0x800 (hard runtime & test guard)
 */

#include <stddef.h>
#include <stdint.h>

#include "o1hall_ioctl.h"

#define O1HALL_HID_VID                  0x2717u /* Xiaomi */
#define O1HALL_HID_PID                  0x0B04u /* violin Magnetic Hall Cover */
#define O1HALL_HID_VER                  0x0100u

#define O1HALL_PROD_WSTR                L"Xiaomi Pad 7S Pro Magnetic Hall Cover (XRING O1)"
#define O1HALL_SERIAL_WSTR              L"XRNG0D01-VIOLIN"

/* =========================================================================
 * Minimal Windows ARM64 WDM & HIDClass ABI (Verified Build 26100/26200)
 * ========================================================================= */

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

#define STATUS_SUCCESS                  ((NTSTATUS)0x00000000)
#define STATUS_PENDING                  ((NTSTATUS)0x00000103)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000D)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009A)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BB)
#define STATUS_CANCELLED                ((NTSTATUS)0xC0000120)
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                   0x00
#define IRP_MJ_CLOSE                    0x02
#define IRP_MJ_DEVICE_CONTROL           0x0E
#define IRP_MJ_INTERNAL_DEVICE_CONTROL  0x0F
#define IRP_MJ_CLEANUP                  0x12
#define IRP_MJ_POWER                    0x16
#define IRP_MJ_PNP                      0x1B
#define IRP_MJ_MAXIMUM_FUNCTION         0x1B

#define IRP_MN_START_DEVICE             0x00
#define IRP_MN_QUERY_REMOVE_DEVICE      0x01
#define IRP_MN_REMOVE_DEVICE            0x02
#define IRP_MN_CANCEL_REMOVE_DEVICE     0x03
#define IRP_MN_STOP_DEVICE              0x04
#define IRP_MN_QUERY_STOP_DEVICE        0x05
#define IRP_MN_CANCEL_STOP_DEVICE       0x06
#define IRP_MN_SURPRISE_REMOVAL         0x17

#define DO_BUFFERED_IO                  0x00000004u
#define DO_DEVICE_INITIALIZING          0x00000080u
#define DO_POWER_PAGABLE                0x00002000u
#define FILE_DEVICE_UNKNOWN             0x00000022u

#define IO_NO_INCREMENT                 0
#define IO_KEYBOARD_INCREMENT           6

#define IOCTL_HID_GET_DEVICE_DESCRIPTOR 0x000B0003u
#define IOCTL_HID_GET_REPORT_DESCRIPTOR 0x000B0007u
#define IOCTL_HID_READ_REPORT           0x000B000Bu
#define IOCTL_HID_GET_STRING            0x000B0013u
#define IOCTL_HID_ACTIVATE_DEVICE       0x000B001Fu
#define IOCTL_HID_DEACTIVATE_DEVICE     0x000B0023u
#define IOCTL_HID_GET_DEVICE_ATTRIBUTES 0x000B0027u
#define IOCTL_HID_SET_FEATURE           0x000B0191u
#define IOCTL_HID_GET_FEATURE           0x000B0192u

#define HID_STRING_ID_IMANUFACTURER     0x0Eu
#define HID_STRING_ID_IPRODUCT          0x0Fu
#define HID_STRING_ID_ISERIALNUMBER     0x10u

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

typedef struct _KEY_VALUE_PARTIAL_INFORMATION {
    ULONG TitleIndex;
    ULONG Type;
    ULONG DataLength;
    UCHAR Data[1];
} KEY_VALUE_PARTIAL_INFORMATION;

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

#ifndef O1HALL_HOST_TEST
_Static_assert(offsetof(IRP, AssociatedIrp) == 0x18, "IRP.AssociatedIrp offset");
_Static_assert(offsetof(IRP, IoStatus) == 0x30, "IRP.IoStatus offset");
_Static_assert(offsetof(IRP, CancelRoutine) == 0x68, "IRP.CancelRoutine offset");
_Static_assert(offsetof(IRP, UserBuffer) == 0x70, "IRP.UserBuffer offset");
_Static_assert(offsetof(IRP, Tail.Overlay.CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation offset");
_Static_assert(sizeof(IO_STACK_LOCATION) == 0x48, "IO_STACK_LOCATION size");
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.DeviceIoControl.IoControlCode) == 0x18, "IoControlCode offset");
_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction) == 0x70, "MajorFunction offset");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DeviceExtension offset");
_Static_assert(sizeof(HID_DESCRIPTOR) == 9, "HID_DESCRIPTOR size");
_Static_assert(sizeof(HID_DEVICE_ATTRIBUTES) == 32, "HID_DEVICE_ATTRIBUTES size");

__declspec(dllimport) NTSTATUS HidRegisterMinidriver(HID_MINIDRIVER_REGISTRATION *Reg);
__declspec(dllimport) PVOID MmMapIoSpace(LONGLONG PhysicalAddress, size_t NumberOfBytes, ULONG CacheType);
__declspec(dllimport) void MmUnmapIoSpace(PVOID BaseAddress, size_t NumberOfBytes);
__declspec(dllimport) NTSTATUS IoCreateDevice(DRIVER_OBJECT *, ULONG, PUNICODE_STRING, ULONG, ULONG, BOOLEAN, DEVICE_OBJECT **);
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING, PUNICODE_STRING);
__declspec(dllimport) void IoDeleteDevice(DEVICE_OBJECT *);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING);
__declspec(dllimport) void KeInitializeSpinLock(ULONG_PTR *SpinLock);
__declspec(dllimport) KIRQL KeAcquireSpinLockRaiseToDpc(ULONG_PTR *SpinLock);
__declspec(dllimport) void KeReleaseSpinLock(ULONG_PTR *SpinLock, KIRQL NewIrql);
__declspec(dllimport) void KeInitializeEvent(KEVENT *Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG Reason, char Mode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char Mode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *, ULONG, OBJECT_ATTRIBUTES *, HANDLE, PVOID, void (*)(PVOID), PVOID);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE, ULONG, PVOID, char, PVOID *, PVOID);
__declspec(dllimport) void ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS ZwOpenKey(HANDLE *, ULONG, OBJECT_ATTRIBUTES *);
__declspec(dllimport) NTSTATUS ZwQueryValueKey(HANDLE, PUNICODE_STRING, ULONG, PVOID, ULONG, ULONG *);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *, ULONG, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, LONGLONG *, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE, HANDLE, PVOID, PVOID, IO_STATUS_BLOCK *, PVOID, ULONG, LONGLONG *, ULONG *);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) NTSTATUS IofCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) void PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) NTSTATUS PoCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void IoReleaseCancelSpinLock(KIRQL Irql);
#endif

/* ---------- Freestanding 0-SIMD Memory Helpers ---------- */

static inline void o1hall_memzero(void *dst, size_t n)
{
    volatile UCHAR *p = (volatile UCHAR *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static inline void o1hall_memcpy(void *dst, const void *src, size_t n)
{
    UCHAR *d = (UCHAR *)dst;
    const UCHAR *s = (const UCHAR *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

#ifndef O1HALL_HOST_TEST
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

/* =========================================================================
 * HID Report Descriptor: Keyboard (ID 1) + System Control (ID 2) + Feature (ID 3)
 * ========================================================================= */

#define O1HALL_HID_REPORT_ID_KEYBOARD   1u
#define O1HALL_HID_REPORT_ID_SYSTEM     2u
#define O1HALL_HID_REPORT_ID_FEATURE    3u

#define O1HALL_HID_KBD_REPORT_BYTES     9u
#define O1HALL_HID_SYS_REPORT_BYTES     2u
#define O1HALL_HID_MAX_REPORT_BYTES     9u
#define O1HALL_HID_FEATURE_REPORT_BYTES 8u

#define O1HALL_HID_KBD_MOD_LSHIFT       (1u << 1) /* 0x02 = Left Shift (harmless wake tap) */
#define O1HALL_HID_KBD_MOD_LGUI         (1u << 3) /* 0x08 = Left GUI / Win */
#define O1HALL_HID_KBD_KEY_L            0x0Fu     /* HID Usage 0x0F = 'L' */

#define O1HALL_HID_SYS_SLEEP            (1u << 0) /* Usage 0x82 = System Sleep */
#define O1HALL_HID_SYS_WAKE             (1u << 1) /* Usage 0x83 = System Wake Up */

static const UCHAR g_o1hall_report_desc[] = {
    /* --- Top-Level Collection 1: Standard HID Keyboard (Report ID 1, 9B) --- */
    0x05, 0x01,                         /* Usage Page (Generic Desktop) */
    0x09, 0x06,                         /* Usage (Keyboard) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, O1HALL_HID_REPORT_ID_KEYBOARD,/*   Report ID (1) */
    0x05, 0x07,                         /*   Usage Page (Keyboard/Keypad) */
    0x19, 0xE0,                         /*   Usage Minimum (Left Control) */
    0x29, 0xE7,                         /*   Usage Maximum (Right GUI) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, 0x01,                         /*   Logical Maximum (1) */
    0x75, 0x01,                         /*   Report Size (1) */
    0x95, 0x08,                         /*   Report Count (8) */
    0x81, 0x02,                         /*   Input (Data,Var,Abs) -- Modifiers */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x03,                         /*   Input (Const,Var,Abs) -- Reserved */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, 0x65,                         /*   Logical Maximum (101) */
    0x05, 0x07,                         /*   Usage Page (Keyboard/Keypad) */
    0x19, 0x00,                         /*   Usage Minimum (0) */
    0x29, 0x65,                         /*   Usage Maximum (101) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x06,                         /*   Report Count (6) */
    0x81, 0x00,                         /*   Input (Data,Array,Abs) -- 6-key array */
    /*   Feature Report ID 3: Vendor Hall Status Snapshot (7 payload bytes) */
    0x85, O1HALL_HID_REPORT_ID_FEATURE, /*   Report ID (3) */
    0x06, 0x00, 0xFF,                   /*   Usage Page (Vendor Defined 0xFF00) */
    0x09, 0x01,                         /*   Usage (0x01) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,                   /*   Logical Maximum (255) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x07,                         /*   Report Count (7) */
    0xB1, 0x02,                         /*   Feature (Data,Var,Abs) */
    0xC0,                               /* End Collection */

    /* --- Top-Level Collection 2: System Control (Report ID 2, 2B) --- */
    0x05, 0x01,                         /* Usage Page (Generic Desktop) */
    0x09, 0x80,                         /* Usage (System Control) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, O1HALL_HID_REPORT_ID_SYSTEM,  /*   Report ID (2) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, 0x01,                         /*   Logical Maximum (1) */
    0x75, 0x01,                         /*   Report Size (1) */
    0x95, 0x02,                         /*   Report Count (2) */
    0x09, 0x82,                         /*   Usage (System Sleep) */
    0x09, 0x83,                         /*   Usage (System Wake Up) */
    0x81, 0x02,                         /*   Input (Data,Var,Abs) */
    0x75, 0x06,                         /*   Report Size (6) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x03,                         /*   Input (Const,Var,Abs) */
    0xC0                                /* End Collection */
};

/* =========================================================================
 * XRING O1 LPIS GPIO0 & NS Pinctrl Constants (PRJ-060 Enforced)
 * ========================================================================= */

#define O1HALL_LPIS_GPIO0_PHYS          0xE000C000ULL
#define O1HALL_LPIS_GPIO0_SIZE          0x0080u
#define O1HALL_LPIS_GPIO0_MAP_SIZE      0x1000u
#define O1HALL_DW_GPIO_DDR_OFF          0x0004u /* SWPORTA_DDR (0=input, 1=output) */
#define O1HALL_DW_GPIO_EXT_OFF          0x0050u /* EXT_PORTA (live pin levels) */

#define O1HALL_LID_GPIO_BIT             4u      /* GPIO_004: active-LOW (0=closed) */
#define O1HALL_TABLE_GPIO_BIT           10u     /* GPIO_010: active-LOW (0=folded behind) */

#define O1HALL_LPIS_IOC_PHYS            0xE000D000ULL
#define O1HALL_LPIS_IOM_PHYS            0xE1506000ULL
#define O1HALL_PRJ060_NS_LIMIT          0x0800u /* Hard TrustZone non-secure boundary */

/* Verified from pinctrl-xr.ko o1_groups[4] & o1_groups[10]: both < 0x800 (NS-safe!) */
#define O1HALL_LPIS_OFF_GPIO_004        0x002Cu
#define O1HALL_LPIS_OFF_GPIO_010        0x0040u

/* LPIS_IOC pull bias field: bits [3:2] (0=none, 1=pull-down, 2=pull-up, 3=bus-hold) */
#define O1HALL_IOC_PULL_MASK            (0x3u << 2)
#define O1HALL_IOC_PULL_UP              (0x2u << 2)
#define O1HALL_IOM_FUNC_MASK            0x7u
#define O1HALL_IOM_FUNC_GPIO            0x0u

#define O1HALL_DEFAULT_POLL_MS          20u
#define O1HALL_DEFAULT_DEBOUNCE_MS      80u
#define O1HALL_DEFAULT_COOLDOWN_MS      1000u
#define O1HALL_LOCK_HOLD_MS             40u
#define O1HALL_WAKE_HOLD_MS             30u
#define O1HALL_MAX_EVENTS_PER_TICK      4u

static inline int o1hall_ns_mmio_off_is_safe(uint32_t off)
{
    return (off < O1HALL_PRJ060_NS_LIMIT && ((off & 3u) == 0u)) ? 1 : 0;
}

static inline int o1hall_gpio_mmio_off_is_safe(uint32_t off)
{
    return (off < O1HALL_LPIS_GPIO0_SIZE && ((off & 3u) == 0u)) ? 1 : 0;
}

/* =========================================================================
 * Hall Sensor State Machine (100% Host-Testable)
 * ========================================================================= */

typedef struct _O1HALL_HID_REPORT {
    uint8_t len;
    uint8_t bytes[O1HALL_HID_MAX_REPORT_BYTES];
} O1HALL_HID_REPORT;

typedef struct _O1HALL_LOGIC {
    uint8_t  initialized;
    uint8_t  boot_suppressed;       /* 1 if booted with lid closed; cleared on first debounced open */
    uint8_t  lid_stable;            /* Debounced lid state: 1=closed, 0=open */
    uint8_t  table_stable;          /* Debounced table state: 1=folded behind, 0=normal */
    uint8_t  lid_raw;               /* Last raw active-LOW lid state */
    uint8_t  table_raw;             /* Last raw active-LOW table state */

    uint32_t lid_debounce_ms;
    uint32_t table_debounce_ms;
    uint32_t close_cooldown_ms_left;
    uint32_t kbd_hold_ms_left;      /* >0 while a keyboard HID report is held */

    /* Policy configuration */
    uint32_t close_action;          /* O1HALL_CLOSE_ACTION_* (default 1 = Win+L) */
    uint32_t wake_on_open;          /* default 1 = Left Shift wake tap */
    uint32_t ignore_when_table;     /* default 1 = ignore lid_hall while table_hall active */
    uint32_t debounce_ms;           /* default 80 */
    uint32_t cooldown_ms;           /* default 1000 */
    uint32_t poll_interval_ms;      /* default 20 */

    /* Telemetry counters */
    uint32_t close_count;
    uint32_t open_count;
    uint32_t table_count;
    uint32_t close_suppressed_table_cnt;
    uint32_t close_suppressed_cooldown_cnt;
} O1HALL_LOGIC;

static void o1hall_logic_init(O1HALL_LOGIC *st)
{
    o1hall_memzero(st, sizeof(*st));
    st->close_action      = O1HALL_CLOSE_ACTION_LOCK_WIN_L;
    st->wake_on_open      = 1u;
    st->ignore_when_table = 1u;
    st->debounce_ms       = O1HALL_DEFAULT_DEBOUNCE_MS;
    st->cooldown_ms       = O1HALL_DEFAULT_COOLDOWN_MS;
    st->poll_interval_ms  = O1HALL_DEFAULT_POLL_MS;
}

static void o1hall_emit_kbd(O1HALL_HID_REPORT *out, uint32_t *cnt, uint32_t cap, uint8_t mods, uint8_t key0)
{
    if (*cnt >= cap) return;
    o1hall_memzero(&out[*cnt], sizeof(out[*cnt]));
    out[*cnt].len      = O1HALL_HID_KBD_REPORT_BYTES;
    out[*cnt].bytes[0] = O1HALL_HID_REPORT_ID_KEYBOARD;
    out[*cnt].bytes[1] = mods;
    out[*cnt].bytes[3] = key0;
    (*cnt)++;
}

static void o1hall_emit_sys(O1HALL_HID_REPORT *out, uint32_t *cnt, uint32_t cap, uint8_t bits)
{
    if (*cnt >= cap) return;
    o1hall_memzero(&out[*cnt], sizeof(out[*cnt]));
    out[*cnt].len      = O1HALL_HID_SYS_REPORT_BYTES;
    out[*cnt].bytes[0] = O1HALL_HID_REPORT_ID_SYSTEM;
    out[*cnt].bytes[1] = bits;
    (*cnt)++;
}

static void o1hall_decode_ext_porta(uint32_t ext_porta, uint8_t *out_lid_raw, uint8_t *out_table_raw)
{
    /* Active-LOW: bit==0 means magnet near (lid closed / table active) */
    uint8_t lid   = ((ext_porta & (1u << O1HALL_LID_GPIO_BIT))   == 0u) ? 1u : 0u;
    uint8_t table = ((ext_porta & (1u << O1HALL_TABLE_GPIO_BIT)) == 0u) ? 1u : 0u;
    if (out_lid_raw)   *out_lid_raw   = lid;
    if (out_table_raw) *out_table_raw = table;
}

/*
 * Feed one EXT_PORTA sample at tick delta_ms.
 * Generates 0..O1HALL_MAX_EVENTS_PER_TICK HID input reports in out_reps[].
 */
static uint32_t o1hall_logic_step(
    O1HALL_LOGIC *st, uint32_t ext_porta, uint32_t delta_ms,
    O1HALL_HID_REPORT out_reps[O1HALL_MAX_EVENTS_PER_TICK])
{
    uint32_t nrep = 0u;
    uint8_t lid_raw = 0u, table_raw = 0u;
    o1hall_decode_ext_porta(ext_porta, &lid_raw, &table_raw);
    st->lid_raw   = lid_raw;
    st->table_raw = table_raw;

    /* 1. First sample: seed state & suppress close if already closed at boot */
    if (!st->initialized) {
        st->initialized       = 1u;
        st->lid_stable        = lid_raw;
        st->table_stable      = table_raw;
        st->boot_suppressed   = lid_raw ? 1u : 0u;
        st->lid_debounce_ms   = 0u;
        st->table_debounce_ms = 0u;
        return 0u;
    }

    /* 2. Advance active timers (cooldown + keyboard hold auto-release) */
    if (st->close_cooldown_ms_left > 0u) {
        if (delta_ms >= st->close_cooldown_ms_left) st->close_cooldown_ms_left = 0u;
        else st->close_cooldown_ms_left -= delta_ms;
    }

    if (st->kbd_hold_ms_left > 0u) {
        if (delta_ms >= st->kbd_hold_ms_left) {
            st->kbd_hold_ms_left = 0u;
            o1hall_emit_kbd(out_reps, &nrep, O1HALL_MAX_EVENTS_PER_TICK, 0x00u, 0x00u);
        } else {
            st->kbd_hold_ms_left -= delta_ms;
        }
    }

    uint32_t deb_ms = st->debounce_ms;
    if (deb_ms < 20u) deb_ms = 20u;

    /* 3. Debounce table_hall FIRST so simultaneous fold-back suppresses lid_hall */
    if (table_raw == st->table_stable) {
        st->table_debounce_ms = 0u;
    } else {
        st->table_debounce_ms += delta_ms;
        if (st->table_debounce_ms >= deb_ms) {
            st->table_debounce_ms = 0u;
            st->table_stable = table_raw;
            if (table_raw) {
                st->table_count++;
            }
        }
    }

    /* 4. Debounce lid_hall and handle Open <-> Closed edges */
    if (lid_raw == st->lid_stable) {
        st->lid_debounce_ms = 0u;
    } else {
        st->lid_debounce_ms += delta_ms;
        if (st->lid_debounce_ms >= deb_ms) {
            st->lid_debounce_ms = 0u;
            uint8_t prev_lid = st->lid_stable;
            st->lid_stable = lid_raw;

            if (!prev_lid && lid_raw) {
                /* --- Debounced Lid Close edge (0 -> 1) --- */
                st->close_count++;
                if (st->ignore_when_table && st->table_stable) {
                    st->close_suppressed_table_cnt++;
                } else if (st->close_cooldown_ms_left > 0u) {
                    st->close_suppressed_cooldown_cnt++;
                } else if (st->close_action == O1HALL_CLOSE_ACTION_LOCK_WIN_L) {
                    if (st->kbd_hold_ms_left > 0u) {
                        o1hall_emit_kbd(out_reps, &nrep, O1HALL_MAX_EVENTS_PER_TICK, 0x00u, 0x00u);
                    }
                    o1hall_emit_kbd(out_reps, &nrep, O1HALL_MAX_EVENTS_PER_TICK,
                                    O1HALL_HID_KBD_MOD_LGUI, O1HALL_HID_KBD_KEY_L);
                    st->kbd_hold_ms_left       = O1HALL_LOCK_HOLD_MS;
                    st->close_cooldown_ms_left = st->cooldown_ms;
                } else if (st->close_action == O1HALL_CLOSE_ACTION_SYS_SLEEP) {
                    o1hall_emit_sys(out_reps, &nrep, O1HALL_MAX_EVENTS_PER_TICK, O1HALL_HID_SYS_SLEEP);
                    o1hall_emit_sys(out_reps, &nrep, O1HALL_MAX_EVENTS_PER_TICK, 0x00u);
                    st->close_cooldown_ms_left = st->cooldown_ms;
                }
            } else if (prev_lid && !lid_raw) {
                /* --- Debounced Lid Open edge (1 -> 0) --- */
                uint8_t was_boot_sup = st->boot_suppressed;
                st->boot_suppressed = 0u;
                st->open_count++;
                if (st->wake_on_open && !was_boot_sup && !(st->ignore_when_table && st->table_stable)) {
                    if (st->kbd_hold_ms_left > 0u) {
                        o1hall_emit_kbd(out_reps, &nrep, O1HALL_MAX_EVENTS_PER_TICK, 0x00u, 0x00u);
                    }
                    o1hall_emit_kbd(out_reps, &nrep, O1HALL_MAX_EVENTS_PER_TICK,
                                    O1HALL_HID_KBD_MOD_LSHIFT, 0x00u);
                    st->kbd_hold_ms_left = O1HALL_WAKE_HOLD_MS;
                }
            }
        }
    }

    return nrep;
}

#ifndef O1HALL_HOST_TEST

/* =========================================================================
 * Windows ARM64 Kernel Driver Implementation (WDM + HIDCLASS + CDO Sideband)
 * ========================================================================= */

#define O1HALL_REPORT_Q_SIZE    32u
#define O1HALL_PENDING_IRP_MAX  8u

typedef struct _O1HALL_EXT {
    ULONG_PTR        Lock;
    DEVICE_OBJECT   *Fdo;
    DEVICE_OBJECT   *LowerDevice;

    volatile LONG    StopFlag;
    PVOID            WorkerThreadObj;

    volatile uint8_t *GpioVa;
    uint32_t         GpioReady;
    int32_t          PinctrlRc;
    uint32_t         IocLidVal;
    uint32_t         IocTableVal;
    uint32_t         IomLidVal;
    uint32_t         IomTableVal;
    uint32_t         LastExtPortA;

    O1HALL_LOGIC     Logic;

    IRP              *PendingIrps[O1HALL_PENDING_IRP_MAX];
    uint32_t          PendingCount;
    O1HALL_HID_REPORT ReportRing[O1HALL_REPORT_Q_SIZE];
    uint32_t          RingHead;
    uint32_t          RingTail;
    uint32_t          RingCount;

    volatile uint32_t HidDescCnt;
    volatile uint32_t HidRdescCnt;
    volatile uint32_t HidReadIrpCnt;
    volatile uint32_t HidDeliverCnt;
    volatile uint32_t HidQueueCnt;
    volatile uint32_t SimCnt;

    char              LogBuf[4096];
    uint32_t          LogLen;
} O1HALL_EXT;

static DEVICE_OBJECT    *g_ControlDevObj  = NULL;
static O1HALL_EXT       *g_ActiveExt      = NULL;
static int               g_SymLinkCreated = 0;
static PDRIVER_DISPATCH  g_HidCreate      = NULL;
static PDRIVER_DISPATCH  g_HidClose       = NULL;
static PDRIVER_DISPATCH  g_HidCleanup     = NULL;
static PDRIVER_DISPATCH  g_HidDeviceCtrl  = NULL;
static PDRIVER_UNLOAD    g_HidUnload      = NULL;

/* Ensure non-empty .reloc section on ARM64 */
static void (* const volatile g_o1hall_reloc_anchor)(DRIVER_OBJECT *) = NULL;

/* ---------- Write-Through Diagnostic Log ---------- */

static void o1hall_log_str(O1HALL_EXT *ext, const char *s)
{
    if (!ext || !s) return;
    while (*s && ext->LogLen + 1u < sizeof(ext->LogBuf)) {
        ext->LogBuf[ext->LogLen++] = *s++;
    }
}

static void o1hall_log_hex(O1HALL_EXT *ext, uint64_t v, unsigned digits)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) {
        tmp[digits - 1u - i] = hx[(v >> (i * 4u)) & 0xFu];
    }
    tmp[digits] = '\0';
    o1hall_log_str(ext, "0x");
    o1hall_log_str(ext, tmp);
}

static void o1hall_log_dec(O1HALL_EXT *ext, int64_t v)
{
    char tmp[24];
    unsigned p = 0;
    uint64_t u;
    if (v < 0) { o1hall_log_str(ext, "-"); u = (uint64_t)(-v); }
    else u = (uint64_t)v;
    if (u == 0) { o1hall_log_str(ext, "0"); return; }
    while (u > 0 && p < 22u) { tmp[p++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (p > 0 && ext->LogLen + 1u < sizeof(ext->LogBuf)) ext->LogBuf[ext->LogLen++] = tmp[--p];
}

static void o1hall_log_flush(O1HALL_EXT *ext)
{
    if (!ext || ext->LogLen == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1hall.log");
    OBJECT_ATTRIBUTES oa;
    o1hall_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    IO_STATUS_BLOCK iosb;
    o1hall_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    if (NT_SUCCESS(ZwCreateFile(&hf, 0x40100000u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x20u, NULL, 0u))) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, ext->LogBuf, ext->LogLen, NULL, NULL);
        ZwClose(hf);
    }
}

static void o1hall_sleep_ms(uint32_t ms)
{
    LONGLONG interval = -((LONGLONG)ms * 10000LL);
    (void)KeDelayExecutionThread(0, 0, &interval);
}

/* ---------- Hardware Access (PRJ-060 Guarded) ---------- */

static uint32_t o1hall_gpio_rd32(O1HALL_EXT *ext, uint32_t off)
{
    if (!ext || !ext->GpioVa || !o1hall_gpio_mmio_off_is_safe(off)) return 0xFFFFFFFFu;
    uint32_t v = *(const volatile uint32_t *)(ext->GpioVa + off);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static void o1hall_gpio_wr32(O1HALL_EXT *ext, uint32_t off, uint32_t val)
{
    if (!ext || !ext->GpioVa || !o1hall_gpio_mmio_off_is_safe(off)) return;
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(ext->GpioVa + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int32_t o1hall_configure_ns_pinctrl(O1HALL_EXT *ext)
{
    if (!o1hall_ns_mmio_off_is_safe(O1HALL_LPIS_OFF_GPIO_004) ||
        !o1hall_ns_mmio_off_is_safe(O1HALL_LPIS_OFF_GPIO_010)) {
        return -1;
    }

    /* Map strictly the PRJ-060 non-secure 0x800-byte window of LPIS_IOC and LPIS_IOM */
    volatile uint8_t *ioc = (volatile uint8_t *)MmMapIoSpace((LONGLONG)O1HALL_LPIS_IOC_PHYS, O1HALL_PRJ060_NS_LIMIT, 0);
    volatile uint8_t *iom = (volatile uint8_t *)MmMapIoSpace((LONGLONG)O1HALL_LPIS_IOM_PHYS, O1HALL_PRJ060_NS_LIMIT, 0);
    if (!ioc || !iom) {
        if (ioc) MmUnmapIoSpace((PVOID)ioc, O1HALL_PRJ060_NS_LIMIT);
        if (iom) MmUnmapIoSpace((PVOID)iom, O1HALL_PRJ060_NS_LIMIT);
        return -2;
    }

    /* Ensure GPIO function (func 0) in LPIS_IOM for PAD_GPIO_004 (+0x2C) and PAD_GPIO_010 (+0x40) */
    uint32_t iom4  = *(const volatile uint32_t *)(iom + O1HALL_LPIS_OFF_GPIO_004);
    uint32_t iom10 = *(const volatile uint32_t *)(iom + O1HALL_LPIS_OFF_GPIO_010);
    __asm__ volatile("dsb ld" ::: "memory");

    uint32_t new_iom4  = (iom4  & ~O1HALL_IOM_FUNC_MASK) | O1HALL_IOM_FUNC_GPIO;
    uint32_t new_iom10 = (iom10 & ~O1HALL_IOM_FUNC_MASK) | O1HALL_IOM_FUNC_GPIO;
    *(volatile uint32_t *)(iom + O1HALL_LPIS_OFF_GPIO_004) = new_iom4;
    *(volatile uint32_t *)(iom + O1HALL_LPIS_OFF_GPIO_010) = new_iom10;

    /* Enable internal pull-up (bits [3:2] = 0b10) in LPIS_IOC for open-drain Hall IC safety */
    uint32_t ioc4  = *(const volatile uint32_t *)(ioc + O1HALL_LPIS_OFF_GPIO_004);
    uint32_t ioc10 = *(const volatile uint32_t *)(ioc + O1HALL_LPIS_OFF_GPIO_010);
    __asm__ volatile("dsb ld" ::: "memory");

    uint32_t new_ioc4  = (ioc4  & ~O1HALL_IOC_PULL_MASK) | O1HALL_IOC_PULL_UP;
    uint32_t new_ioc10 = (ioc10 & ~O1HALL_IOC_PULL_MASK) | O1HALL_IOC_PULL_UP;
    *(volatile uint32_t *)(ioc + O1HALL_LPIS_OFF_GPIO_004) = new_ioc4;
    *(volatile uint32_t *)(ioc + O1HALL_LPIS_OFF_GPIO_010) = new_ioc10;
    __asm__ volatile("dsb sy" ::: "memory");

    ext->IomLidVal   = *(const volatile uint32_t *)(iom + O1HALL_LPIS_OFF_GPIO_004);
    ext->IomTableVal = *(const volatile uint32_t *)(iom + O1HALL_LPIS_OFF_GPIO_010);
    ext->IocLidVal   = *(const volatile uint32_t *)(ioc + O1HALL_LPIS_OFF_GPIO_004);
    ext->IocTableVal = *(const volatile uint32_t *)(ioc + O1HALL_LPIS_OFF_GPIO_010);
    __asm__ volatile("dsb ld" ::: "memory");

    MmUnmapIoSpace((PVOID)ioc, O1HALL_PRJ060_NS_LIMIT);
    MmUnmapIoSpace((PVOID)iom, O1HALL_PRJ060_NS_LIMIT);

    /* Ensure GPIO_004 and GPIO_010 are inputs in LPIS GPIO0 SWPORTA_DDR (+0x04) */
    if (ext->GpioVa) {
        uint32_t ddr = o1hall_gpio_rd32(ext, O1HALL_DW_GPIO_DDR_OFF);
        uint32_t mask = (1u << O1HALL_LID_GPIO_BIT) | (1u << O1HALL_TABLE_GPIO_BIT);
        if ((ddr & mask) != 0u) {
            o1hall_gpio_wr32(ext, O1HALL_DW_GPIO_DDR_OFF, ddr & ~mask);
        }
    }

    return 0;
}

static void o1hall_load_reg_params(O1HALL_EXT *ext)
{
    UNICODE_STRING key_path;
    RtlInitUnicodeString(&key_path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\o1hall\\Parameters");
    OBJECT_ATTRIBUTES oa;
    o1hall_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &key_path;
    oa.Attributes = 0x00000240u;
    HANDLE hkey = NULL;
    if (!NT_SUCCESS(ZwOpenKey(&hkey, 0x00020019u, &oa))) return;

    struct { const WCHAR *name; uint32_t *dst; uint32_t lo; uint32_t hi; } items[6] = {
        { L"CloseAction",     &ext->Logic.close_action,      0u,   2u     },
        { L"WakeOnOpen",      &ext->Logic.wake_on_open,      0u,   1u     },
        { L"IgnoreWhenTable", &ext->Logic.ignore_when_table, 0u,   1u     },
        { L"DebounceMs",      &ext->Logic.debounce_ms,      20u, 1000u    },
        { L"CooldownMs",      &ext->Logic.cooldown_ms,     100u, 10000u   },
        { L"PollIntervalMs",  &ext->Logic.poll_interval_ms, 10u,  100u    },
    };
    UCHAR buf[64];
    for (unsigned i = 0; i < 6u; ++i) {
        UNICODE_STRING vn;
        RtlInitUnicodeString(&vn, items[i].name);
        ULONG rlen = 0;
        if (NT_SUCCESS(ZwQueryValueKey(hkey, &vn, 2u, buf, sizeof(buf), &rlen))) {
            KEY_VALUE_PARTIAL_INFORMATION *kv = (KEY_VALUE_PARTIAL_INFORMATION *)buf;
            if (kv->Type == 4u && kv->DataLength >= 4u) {
                uint32_t v = 0;
                o1hall_memcpy(&v, kv->Data, 4u);
                if (v < items[i].lo) v = items[i].lo;
                if (v > items[i].hi) v = items[i].hi;
                *(items[i].dst) = v;
            }
        }
    }
    ZwClose(hkey);
}

/* ---------- Cancel-Safe HID Read-Report Queue & Delivery ---------- */

static void o1hall_cancel_read_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1HALL_EXT *ext = (O1HALL_EXT *)hde->MiniDeviceExtension;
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

static void o1hall_deliver_report(O1HALL_EXT *ext, const O1HALL_HID_REPORT *rep)
{
    if (!ext || !rep || rep->len == 0u || rep->len > O1HALL_HID_MAX_REPORT_BYTES) return;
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
        if (ext->RingCount == O1HALL_REPORT_Q_SIZE) {
            ext->RingHead = (ext->RingHead + 1u) % O1HALL_REPORT_Q_SIZE;
            ext->RingCount--;
        }
        ext->ReportRing[ext->RingTail] = *rep;
        ext->RingTail = (ext->RingTail + 1u) % O1HALL_REPORT_Q_SIZE;
        ext->RingCount++;
        __atomic_fetch_add(&ext->HidQueueCnt, 1u, __ATOMIC_RELAXED);
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    if (complete_irp) {
        IO_STACK_LOCATION *sp = complete_irp->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (complete_irp->UserBuffer && out_len >= rep->len) {
            o1hall_memcpy(complete_irp->UserBuffer, rep->bytes, rep->len);
            complete_irp->IoStatus.Status = STATUS_SUCCESS;
            complete_irp->IoStatus.Information = rep->len;
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
        } else {
            complete_irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            complete_irp->IoStatus.Information = 0;
        }
        IofCompleteRequest(complete_irp, IO_KEYBOARD_INCREMENT);
    }
}

/* ---------- Polling Worker Thread (LPIS GPIO0 -> Debouncer -> HID Reports) ---------- */

static void o1hall_worker(PVOID ctx)
{
    O1HALL_EXT *ext = (O1HALL_EXT *)ctx;
    o1hall_load_reg_params(ext);

    ext->GpioVa = (volatile uint8_t *)MmMapIoSpace((LONGLONG)O1HALL_LPIS_GPIO0_PHYS, O1HALL_LPIS_GPIO0_MAP_SIZE, 0);
    ext->PinctrlRc = o1hall_configure_ns_pinctrl(ext);

    o1hall_log_str(ext, "o1hall (violin v1.0.0.1) start gpio_va=");
    o1hall_log_hex(ext, (uint64_t)(ULONG_PTR)ext->GpioVa, 16);
    o1hall_log_str(ext, " pinctrl_rc=");
    o1hall_log_dec(ext, ext->PinctrlRc);
    o1hall_log_str(ext, " ioc4=");  o1hall_log_hex(ext, ext->IocLidVal, 4);
    o1hall_log_str(ext, " ioc10="); o1hall_log_hex(ext, ext->IocTableVal, 4);
    o1hall_log_str(ext, " iom4=");  o1hall_log_hex(ext, ext->IomLidVal, 4);
    o1hall_log_str(ext, " iom10="); o1hall_log_hex(ext, ext->IomTableVal, 4);
    o1hall_log_str(ext, " cfg(act="); o1hall_log_dec(ext, ext->Logic.close_action);
    o1hall_log_str(ext, ",wake=");    o1hall_log_dec(ext, ext->Logic.wake_on_open);
    o1hall_log_str(ext, ",ignTbl=");  o1hall_log_dec(ext, ext->Logic.ignore_when_table);
    o1hall_log_str(ext, ",deb=");     o1hall_log_dec(ext, ext->Logic.debounce_ms);
    o1hall_log_str(ext, ")\r\n");

    if (ext->GpioVa) {
        /* Allow 2ms for internal pull-up charge to settle before first sample */
        o1hall_sleep_ms(2u);
        uint32_t ext_pa = o1hall_gpio_rd32(ext, O1HALL_DW_GPIO_EXT_OFF);
        ext->GpioReady = 1u;
        ext->LastExtPortA = ext_pa;

        O1HALL_HID_REPORT dummy[O1HALL_MAX_EVENTS_PER_TICK];
        (void)o1hall_logic_step(&ext->Logic, ext_pa, ext->Logic.poll_interval_ms, dummy);

        o1hall_log_str(ext, "INIT ext_porta="); o1hall_log_hex(ext, ext_pa, 8);
        o1hall_log_str(ext, " lid=");          o1hall_log_dec(ext, ext->Logic.lid_stable);
        o1hall_log_str(ext, " table=");        o1hall_log_dec(ext, ext->Logic.table_stable);
        o1hall_log_str(ext, " boot_sup=");     o1hall_log_dec(ext, ext->Logic.boot_suppressed);
        o1hall_log_str(ext, "\r\n");
    }
    o1hall_log_flush(ext);

    uint32_t logged_ev = 0u;
    uint8_t prev_lid_logged = ext->Logic.lid_stable;
    uint8_t prev_tbl_logged = ext->Logic.table_stable;

    while (!__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) {
        uint32_t poll_ms = ext->Logic.poll_interval_ms;
        if (poll_ms < 10u || poll_ms > 100u) poll_ms = O1HALL_DEFAULT_POLL_MS;

        if (ext->GpioVa) {
            uint32_t ext_pa = o1hall_gpio_rd32(ext, O1HALL_DW_GPIO_EXT_OFF);
            ext->LastExtPortA = ext_pa;

            O1HALL_HID_REPORT reps[O1HALL_MAX_EVENTS_PER_TICK];
            uint32_t nrep = o1hall_logic_step(&ext->Logic, ext_pa, poll_ms, reps);
            for (uint32_t i = 0u; i < nrep; ++i) {
                o1hall_deliver_report(ext, &reps[i]);
            }

            if (ext->Logic.lid_stable != prev_lid_logged || ext->Logic.table_stable != prev_tbl_logged) {
                prev_lid_logged = ext->Logic.lid_stable;
                prev_tbl_logged = ext->Logic.table_stable;
                if (logged_ev < 80u) {
                    o1hall_log_str(ext, "EDGE#");      o1hall_log_dec(ext, (int64_t)logged_ev);
                    o1hall_log_str(ext, " lid=");      o1hall_log_dec(ext, prev_lid_logged);
                    o1hall_log_str(ext, " table=");    o1hall_log_dec(ext, prev_tbl_logged);
                    o1hall_log_str(ext, " ext=");      o1hall_log_hex(ext, ext_pa, 8);
                    o1hall_log_str(ext, " nrep=");     o1hall_log_dec(ext, (int64_t)nrep);
                    o1hall_log_str(ext, "\r\n");
                    logged_ev++;
                    o1hall_log_flush(ext);
                }
            }
        }
        o1hall_sleep_ms(poll_ms);
    }

    /* Cleanly release any held keyboard report before worker exit */
    if (ext->Logic.kbd_hold_ms_left > 0u) {
        O1HALL_HID_REPORT rel;
        o1hall_memzero(&rel, sizeof(rel));
        rel.len = O1HALL_HID_KBD_REPORT_BYTES;
        rel.bytes[0] = O1HALL_HID_REPORT_ID_KEYBOARD;
        o1hall_deliver_report(ext, &rel);
        ext->Logic.kbd_hold_ms_left = 0u;
    }

    if (ext->GpioVa) {
        MmUnmapIoSpace((PVOID)ext->GpioVa, O1HALL_LPIS_GPIO0_MAP_SIZE);
        ext->GpioVa = NULL;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------- WDM / HIDClass Dispatch Routines ---------- */

static void o1hall_skip_and_pass(IRP *irp)
{
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS o1hall_pass_through(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    o1hall_skip_and_pass(irp);
    return IofCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS o1hall_dispatch_power(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    o1hall_skip_and_pass(irp);
    return PoCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS o1hall_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx)
{
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return (NTSTATUS)0xC0000016; /* STATUS_MORE_PROCESSING_REQUIRED */
}

static NTSTATUS o1hall_forward_sync(DEVICE_OBJECT *lower, IRP *irp)
{
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1hall_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0u;
    nxt->CompletionRoutine = o1hall_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void o1hall_stop_worker(O1HALL_EXT *ext)
{
    __atomic_store_n(&ext->StopFlag, 1, __ATOMIC_RELEASE);
    if (ext->WorkerThreadObj) {
        KeWaitForSingleObject(ext->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(ext->WorkerThreadObj);
        ext->WorkerThreadObj = NULL;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    IRP *to_cancel[O1HALL_PENDING_IRP_MAX];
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

static NTSTATUS o1hall_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1HALL_EXT *ext = (O1HALL_EXT *)hde->MiniDeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1hall_forward_sync(hde->NextDeviceObject, irp);
        if (NT_SUCCESS(st) && !ext->WorkerThreadObj) {
            __atomic_store_n(&ext->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            st = PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, o1hall_worker, ext);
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
        o1hall_stop_worker(ext);
        if (minor == IRP_MN_REMOVE_DEVICE) {
            if (g_ActiveExt == ext) g_ActiveExt = NULL;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1hall_pass_through(dev, irp);
    }
    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1hall_pass_through(dev, irp);
    }
    return o1hall_pass_through(dev, irp);
}

static NTSTATUS o1hall_dispatch_internal_ioctl(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1HALL_EXT *ext = (O1HALL_EXT *)hde->MiniDeviceExtension;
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
            o1hall_memzero(&hd, sizeof(hd));
            hd.bLength = sizeof(HID_DESCRIPTOR);
            hd.bDescriptorType = 0x21u;
            hd.bcdHID = 0x0111u;
            hd.bCountry = 0u;
            hd.bNumDescriptors = 1u;
            hd.DescriptorList[0].bReportType = 0x22u;
            hd.DescriptorList[0].wReportLength = (USHORT)sizeof(g_o1hall_report_desc);
            o1hall_memcpy(irp->UserBuffer, &hd, sizeof(hd));
            info = sizeof(hd);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        __atomic_fetch_add(&ext->HidRdescCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < sizeof(g_o1hall_report_desc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1hall_memcpy(irp->UserBuffer, g_o1hall_report_desc, sizeof(g_o1hall_report_desc));
            info = sizeof(g_o1hall_report_desc);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (!irp->UserBuffer || out_len < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DEVICE_ATTRIBUTES attr;
            o1hall_memzero(&attr, sizeof(attr));
            attr.Size = sizeof(attr);
            attr.VendorID = O1HALL_HID_VID;
            attr.ProductID = O1HALL_HID_PID;
            attr.VersionNumber = O1HALL_HID_VER;
            o1hall_memcpy(irp->UserBuffer, &attr, sizeof(attr));
            info = sizeof(attr);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_STRING: {
        ULONG sid = (ULONG)((ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFu);
        const WCHAR *ws = O1HALL_PROD_WSTR;
        if (sid == HID_STRING_ID_IMANUFACTURER) ws = L"Xiaomi / XRING O1 WoA";
        else if (sid == HID_STRING_ID_IPRODUCT) ws = O1HALL_PROD_WSTR;
        else if (sid == HID_STRING_ID_ISERIALNUMBER) ws = O1HALL_SERIAL_WSTR;
        size_t wlen = 0;
        while (ws[wlen]) ++wlen;
        size_t bytes = (wlen + 1u) * sizeof(WCHAR);
        if (!irp->UserBuffer || out_len < bytes) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1hall_memcpy(irp->UserBuffer, ws, bytes);
            info = bytes;
            st = STATUS_SUCCESS;
        }
        break;
    }

    case IOCTL_HID_GET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (pkt && pkt->reportBuffer && pkt->reportBufferLen >= O1HALL_HID_FEATURE_REPORT_BYTES &&
            pkt->reportId == O1HALL_HID_REPORT_ID_FEATURE) {
            pkt->reportBuffer[0] = O1HALL_HID_REPORT_ID_FEATURE;
            pkt->reportBuffer[1] = ext->Logic.lid_stable;
            pkt->reportBuffer[2] = ext->Logic.table_stable;
            pkt->reportBuffer[3] = (UCHAR)ext->Logic.close_action;
            pkt->reportBuffer[4] = (UCHAR)ext->Logic.wake_on_open;
            pkt->reportBuffer[5] = (UCHAR)ext->Logic.ignore_when_table;
            pkt->reportBuffer[6] = ext->Logic.boot_suppressed;
            pkt->reportBuffer[7] = (UCHAR)ext->GpioReady;
            info = O1HALL_HID_FEATURE_REPORT_BYTES;
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }

    case IOCTL_HID_SET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (pkt && pkt->reportBuffer && pkt->reportBufferLen >= 4u &&
            pkt->reportId == O1HALL_HID_REPORT_ID_FEATURE) {
            uint8_t act = pkt->reportBuffer[3];
            if (act <= O1HALL_CLOSE_ACTION_SYS_SLEEP) {
                ext->Logic.close_action = act;
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_INVALID_PARAMETER;
            }
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }

    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    case IOCTL_HID_READ_REPORT: {
        __atomic_fetch_add(&ext->HidReadIrpCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < O1HALL_HID_SYS_REPORT_BYTES) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        if (ext->RingCount > 0) {
            O1HALL_HID_REPORT r = ext->ReportRing[ext->RingHead];
            if (out_len < r.len) {
                KeReleaseSpinLock(&ext->Lock, irql);
                st = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            o1hall_memcpy(irp->UserBuffer, r.bytes, r.len);
            ext->RingHead = (ext->RingHead + 1u) % O1HALL_REPORT_Q_SIZE;
            ext->RingCount--;
            KeReleaseSpinLock(&ext->Lock, irql);
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
            info = r.len;
            st = STATUS_SUCCESS;
            break;
        }
        if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE) || ext->PendingCount >= O1HALL_PENDING_IRP_MAX) {
            KeReleaseSpinLock(&ext->Lock, irql);
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        sp->Control |= 0x01u;
        __atomic_store_n(&irp->CancelRoutine, o1hall_cancel_read_irp, __ATOMIC_RELEASE);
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

/* ---------- Sideband Control Device Object (\Device\O1Hall) Dispatch ---------- */

static NTSTATUS o1hall_cdo_create_close(DEVICE_OBJECT *dev, IRP *irp)
{
    if (dev != g_ControlDevObj) {
        IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
        PDRIVER_DISPATCH fn = (sp->MajorFunction == IRP_MJ_CREATE) ? g_HidCreate :
                              (sp->MajorFunction == IRP_MJ_CLOSE)  ? g_HidClose  : g_HidCleanup;
        return fn ? fn(dev, irp) : STATUS_INVALID_DEVICE_REQUEST;
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1hall_cdo_device_control(DEVICE_OBJECT *dev, IRP *irp)
{
    if (dev != g_ControlDevObj) {
        return g_HidDeviceCtrl ? g_HidDeviceCtrl(dev, irp) : STATUS_INVALID_DEVICE_REQUEST;
    }

    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = irp->AssociatedIrp.SystemBuffer;
    O1HALL_EXT *ext = g_ActiveExt;

    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    if (!ext) {
        st = STATUS_INSUFFICIENT_RESOURCES;
    } else if (code == IOCTL_O1HALL_GET_STATUS) {
        if (!buf || out_len < sizeof(O1HALL_STATUS_INFO)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1HALL_STATUS_INFO *s = (O1HALL_STATUS_INFO *)buf;
            o1hall_memzero(s, sizeof(*s));
            s->abi_version                   = O1HALL_ABI_VERSION;
            s->ext_porta                     = ext->LastExtPortA;
            s->lid_closed                    = ext->Logic.lid_stable;
            s->table_active                  = ext->Logic.table_stable;
            s->lid_raw                       = ext->Logic.lid_raw;
            s->table_raw                     = ext->Logic.table_raw;
            s->close_count                   = ext->Logic.close_count;
            s->open_count                    = ext->Logic.open_count;
            s->table_count                   = ext->Logic.table_count;
            s->close_action                  = ext->Logic.close_action;
            s->wake_on_open                  = ext->Logic.wake_on_open;
            s->ignore_when_table             = ext->Logic.ignore_when_table;
            s->debounce_ms                   = ext->Logic.debounce_ms;
            s->cooldown_ms                   = ext->Logic.cooldown_ms;
            s->poll_interval_ms              = ext->Logic.poll_interval_ms;
            s->boot_suppressed               = ext->Logic.boot_suppressed;
            s->gpio_phys                     = O1HALL_LPIS_GPIO0_PHYS;
            s->pinctrl_rc                    = ext->PinctrlRc;
            s->gpio_ready                    = ext->GpioReady;
            s->ioc_lid_val                   = ext->IocLidVal;
            s->ioc_table_val                 = ext->IocTableVal;
            s->iom_lid_val                   = ext->IomLidVal;
            s->iom_table_val                 = ext->IomTableVal;
            s->close_suppressed_table_cnt    = ext->Logic.close_suppressed_table_cnt;
            s->close_suppressed_cooldown_cnt = ext->Logic.close_suppressed_cooldown_cnt;
            s->hid_desc_cnt                  = __atomic_load_n(&ext->HidDescCnt, __ATOMIC_RELAXED);
            s->hid_rdesc_cnt                 = __atomic_load_n(&ext->HidRdescCnt, __ATOMIC_RELAXED);
            s->hid_read_irp_cnt              = __atomic_load_n(&ext->HidReadIrpCnt, __ATOMIC_RELAXED);
            s->hid_deliver_cnt               = __atomic_load_n(&ext->HidDeliverCnt, __ATOMIC_RELAXED);
            s->hid_queue_cnt                 = __atomic_load_n(&ext->HidQueueCnt, __ATOMIC_RELAXED);
            s->sim_cnt                       = __atomic_load_n(&ext->SimCnt, __ATOMIC_RELAXED);
            info = sizeof(*s);
            st = STATUS_SUCCESS;
        }
    } else if (code == IOCTL_O1HALL_SET_CONFIG) {
        if (!buf || in_len < sizeof(O1HALL_CONFIG_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            const O1HALL_CONFIG_REQ *cfg = (const O1HALL_CONFIG_REQ *)buf;
            if (cfg->flags & O1HALL_CFG_FLAG_CLOSE_ACTION) {
                if (cfg->close_action <= O1HALL_CLOSE_ACTION_SYS_SLEEP)
                    ext->Logic.close_action = cfg->close_action;
            }
            if (cfg->flags & O1HALL_CFG_FLAG_WAKE_ON_OPEN) {
                ext->Logic.wake_on_open = cfg->wake_on_open ? 1u : 0u;
            }
            if (cfg->flags & O1HALL_CFG_FLAG_IGNORE_WHEN_TABLE) {
                ext->Logic.ignore_when_table = cfg->ignore_when_table ? 1u : 0u;
            }
            if (cfg->flags & O1HALL_CFG_FLAG_DEBOUNCE_MS) {
                uint32_t d = cfg->debounce_ms;
                if (d < 20u) d = 20u;
                if (d > 1000u) d = 1000u;
                ext->Logic.debounce_ms = d;
            }
            if (cfg->flags & O1HALL_CFG_FLAG_COOLDOWN_MS) {
                uint32_t c = cfg->cooldown_ms;
                if (c < 100u) c = 100u;
                if (c > 10000u) c = 10000u;
                ext->Logic.cooldown_ms = c;
            }
            if (cfg->flags & O1HALL_CFG_FLAG_POLL_MS) {
                uint32_t p = cfg->poll_interval_ms;
                if (p < 10u) p = 10u;
                if (p > 100u) p = 100u;
                ext->Logic.poll_interval_ms = p;
            }
            st = STATUS_SUCCESS;
        }
    } else if (code == IOCTL_O1HALL_SIMULATE) {
        if (!buf || in_len < sizeof(O1HALL_SIM_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            O1HALL_SIM_REQ req;
            o1hall_memcpy(&req, buf, sizeof(req));
            O1HALL_SIM_RESP resp;
            o1hall_memzero(&resp, sizeof(resp));

            if (req.action == O1HALL_SIM_ACTION_RESET_COUNTS) {
                ext->Logic.close_count = 0u;
                ext->Logic.open_count = 0u;
                ext->Logic.table_count = 0u;
                ext->Logic.close_suppressed_table_cnt = 0u;
                ext->Logic.close_suppressed_cooldown_cnt = 0u;
                resp.executed = 1u;
                st = STATUS_SUCCESS;
            } else if (req.action == O1HALL_SIM_ACTION_QUERY || req.action == O1HALL_SIM_ACTION_LID_CLOSE) {
                if (ext->Logic.close_action == O1HALL_CLOSE_ACTION_LOCK_WIN_L) {
                    resp.report_id = O1HALL_HID_REPORT_ID_KEYBOARD;
                    resp.code = ((uint32_t)O1HALL_HID_KBD_MOD_LGUI << 8) | O1HALL_HID_KBD_KEY_L;
                    if (req.action == O1HALL_SIM_ACTION_LID_CLOSE && !req.dry_run) {
                        O1HALL_HID_REPORT pr, rl;
                        o1hall_memzero(&pr, sizeof(pr)); o1hall_memzero(&rl, sizeof(rl));
                        pr.len = O1HALL_HID_KBD_REPORT_BYTES; pr.bytes[0] = O1HALL_HID_REPORT_ID_KEYBOARD;
                        pr.bytes[1] = O1HALL_HID_KBD_MOD_LGUI; pr.bytes[3] = O1HALL_HID_KBD_KEY_L;
                        rl.len = O1HALL_HID_KBD_REPORT_BYTES; rl.bytes[0] = O1HALL_HID_REPORT_ID_KEYBOARD;
                        o1hall_deliver_report(ext, &pr);
                        o1hall_sleep_ms(O1HALL_LOCK_HOLD_MS);
                        o1hall_deliver_report(ext, &rl);
                        resp.executed = 1u;
                        __atomic_fetch_add(&ext->SimCnt, 1u, __ATOMIC_RELAXED);
                    }
                } else if (ext->Logic.close_action == O1HALL_CLOSE_ACTION_SYS_SLEEP) {
                    resp.report_id = O1HALL_HID_REPORT_ID_SYSTEM;
                    resp.code = O1HALL_HID_SYS_SLEEP;
                    if (req.action == O1HALL_SIM_ACTION_LID_CLOSE && !req.dry_run) {
                        O1HALL_HID_REPORT pr, rl;
                        o1hall_memzero(&pr, sizeof(pr)); o1hall_memzero(&rl, sizeof(rl));
                        pr.len = O1HALL_HID_SYS_REPORT_BYTES; pr.bytes[0] = O1HALL_HID_REPORT_ID_SYSTEM;
                        pr.bytes[1] = O1HALL_HID_SYS_SLEEP;
                        rl.len = O1HALL_HID_SYS_REPORT_BYTES; rl.bytes[0] = O1HALL_HID_REPORT_ID_SYSTEM;
                        o1hall_deliver_report(ext, &pr);
                        o1hall_sleep_ms(20u);
                        o1hall_deliver_report(ext, &rl);
                        resp.executed = 1u;
                        __atomic_fetch_add(&ext->SimCnt, 1u, __ATOMIC_RELAXED);
                    }
                }
                st = STATUS_SUCCESS;
            } else if (req.action == O1HALL_SIM_ACTION_LID_OPEN) {
                if (ext->Logic.wake_on_open) {
                    resp.report_id = O1HALL_HID_REPORT_ID_KEYBOARD;
                    resp.code = ((uint32_t)O1HALL_HID_KBD_MOD_LSHIFT << 8);
                    if (!req.dry_run) {
                        O1HALL_HID_REPORT pr, rl;
                        o1hall_memzero(&pr, sizeof(pr)); o1hall_memzero(&rl, sizeof(rl));
                        pr.len = O1HALL_HID_KBD_REPORT_BYTES; pr.bytes[0] = O1HALL_HID_REPORT_ID_KEYBOARD;
                        pr.bytes[1] = O1HALL_HID_KBD_MOD_LSHIFT;
                        rl.len = O1HALL_HID_KBD_REPORT_BYTES; rl.bytes[0] = O1HALL_HID_REPORT_ID_KEYBOARD;
                        o1hall_deliver_report(ext, &pr);
                        o1hall_sleep_ms(O1HALL_WAKE_HOLD_MS);
                        o1hall_deliver_report(ext, &rl);
                        resp.executed = 1u;
                        __atomic_fetch_add(&ext->SimCnt, 1u, __ATOMIC_RELAXED);
                    }
                }
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_INVALID_PARAMETER;
            }

            if (NT_SUCCESS(st) && out_len >= sizeof(O1HALL_SIM_RESP)) {
                o1hall_memcpy(buf, &resp, sizeof(resp));
                info = sizeof(resp);
            }
        }
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS o1hall_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *fdo)
{
    (void)drv;
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)fdo->DeviceExtension;
    O1HALL_EXT *ext = (O1HALL_EXT *)hde->MiniDeviceExtension;
    o1hall_memzero(ext, sizeof(*ext));
    KeInitializeSpinLock(&ext->Lock);
    ext->Fdo = fdo;
    ext->LowerDevice = hde->NextDeviceObject;
    o1hall_logic_init(&ext->Logic);

    g_ActiveExt = ext;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    fdo->Flags |= DO_POWER_PAGABLE;
    return STATUS_SUCCESS;
}

static void o1hall_driver_unload(DRIVER_OBJECT *drv)
{
    if (g_SymLinkCreated) {
        UNICODE_STRING sym;
        RtlInitUnicodeString(&sym, L"\\DosDevices\\O1Hall");
        (void)IoDeleteSymbolicLink(&sym);
        g_SymLinkCreated = 0;
    }
    if (g_ControlDevObj) {
        IoDeleteDevice(g_ControlDevObj);
        g_ControlDevObj = NULL;
    }
    if (g_HidUnload) {
        g_HidUnload(drv);
    }
}

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    (void)g_o1hall_reloc_anchor;
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = o1hall_pass_through;
    }
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = o1hall_dispatch_internal_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = o1hall_dispatch_pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = o1hall_dispatch_power;
    DriverObject->DriverExtension->AddDevice                    = o1hall_add_device;

    HID_MINIDRIVER_REGISTRATION reg;
    o1hall_memzero(&reg, sizeof(reg));
    reg.Revision = 1u;
    reg.DriverObject = DriverObject;
    reg.RegistryPath = RegistryPath;
    reg.DeviceExtensionSize = (ULONG)sizeof(O1HALL_EXT);
    reg.DevicesArePolled = 0;

    NTSTATUS st = HidRegisterMinidriver(&reg);
    if (!NT_SUCCESS(st)) return st;

    /* Coexist cleanly with standalone \Device\O1Hall CDO */
    g_HidCreate     = DriverObject->MajorFunction[IRP_MJ_CREATE];
    g_HidClose      = DriverObject->MajorFunction[IRP_MJ_CLOSE];
    g_HidCleanup    = DriverObject->MajorFunction[IRP_MJ_CLEANUP];
    g_HidDeviceCtrl = DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL];
    g_HidUnload     = DriverObject->DriverUnload;

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = o1hall_cdo_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = o1hall_cdo_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = o1hall_cdo_create_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = o1hall_cdo_device_control;
    DriverObject->DriverUnload                         = o1hall_driver_unload;

    UNICODE_STRING dev_name, sym_name;
    RtlInitUnicodeString(&dev_name, L"\\Device\\O1Hall");
    RtlInitUnicodeString(&sym_name, L"\\DosDevices\\O1Hall");
    if (NT_SUCCESS(IoCreateDevice(DriverObject, 0u, &dev_name, FILE_DEVICE_UNKNOWN, 0u, 0, &g_ControlDevObj))) {
        g_ControlDevObj->Flags |= DO_BUFFERED_IO;
        if (NT_SUCCESS(IoCreateSymbolicLink(&sym_name, &dev_name))) {
            g_SymLinkCreated = 1;
        }
        g_ControlDevObj->Flags &= ~DO_DEVICE_INITIALIZING;
    }

    return STATUS_SUCCESS;
}

#endif /* !O1HALL_HOST_TEST */
