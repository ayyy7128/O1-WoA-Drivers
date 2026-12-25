/*
 * o1btn.c — XRING O1 Dual-Device Physical Buttons HID Minidriver (Pure WDM + HIDCLASS)
 *
 * Targets:
 *   - Xiaomi Pad 7 Ultra (jinghu / XRING O1): -DO1BTN_TARGET_JINGHU=1
 *   - Xiaomi 15S Pro     (dijun  / XRING O1): -DO1BTN_TARGET_DIJUN=1
 *
 * Hardware Verified Against live_fdt.dts (both jinghu & dijun) + UniXNU XringPmicKeyCore.h
 * + ViolinPmicKeyDxe.c:
 *   - ACPI HID   : ACPI\XRNG0B01
 *   - Controller : spmi@E0001000 (size 0x1000), Non-Secure Channel 1 ONLY
 *                    CH1_DATA0 = +0x01A0, CH1_CMD = +0x01B0
 *                    (NEVER accesses Channel 0 at +0x0180..+0x0190!)
 *   - PMIC Slave : USID 0x0F (pmic@f), read-only Extended Register Read Long (0x38),
 *                  strictly enforces non-secure fence (addr + bc <= 0x2000).
 *   - Key Reg    : TOP_REG_PCTRL_STATUS3 (0x0E04), idle ~0x39, active-LOW:
 *                    bit 3 (0x08) = VOL_MINU (Volume Down -> HID Consumer 0xEA)
 *                    bit 4 (0x10) = VOL_PLUS (Volume Up   -> HID Consumer 0xE9)
 *                    bit 5 (0x20) = POW_KEY  (Power Key   -> Safe Sleep 0x82 / guarded Power Down 0x81)
 *                    bit 6 (0x40) = CHG_DET  (VBUS present, active-HIGH)
 *   - Concurrency: ALL SPMI CH1 reads acquire \BaseNamedObjects\O1SpmiFfaSync
 *                  (shared synchronization event with o1wifi.sys / o1touch.sys / o1bt.sys / o1batt.sys)
 *
 * Safety & UX Design:
 *   1. Native Windows 11 Volume OSD popup: exposes standard HID Consumer Control (0x0C/0x01)
 *      with Volume Increment (0xE9), Volume Decrement (0xEA), Mute (0xE2), Play/Pause (0xCD).
 *   2. Zero Accidental Shutdown:
 *        - Boot-held keys are ignored until cleanly released once.
 *        - 2-sample (40ms) software debounce + SPMI 0x00/0xFF bus glitch rejection.
 *        - Power Key defaults to SAFE_SLEEP mode: short press (60ms..1200ms) emits momentary
 *          System Sleep (0x82); long press logs telemetry without forcing shutdown unless
 *          explicitly enabled via registry/IOCTL; stuck keys (>=4000ms) suppress repeats.
 *   3. Sideband Control Device Object (\Device\O1Btn <-> \\.\O1Btn) coexists cleanly with
 *      hidclass.sys via post-HidRegisterMinidriver dispatch wrapping.
 *   4. Freestanding ARM64 (-mgeneral-regs-only, 0 SIMD/FP instructions).
 */

#include <stddef.h>
#include <stdint.h>

#include "o1btn_ioctl.h"

#if !defined(O1BTN_TARGET_JINGHU) && !defined(O1BTN_TARGET_DIJUN)
#define O1BTN_TARGET_JINGHU 1
#endif

#if defined(O1BTN_TARGET_DIJUN) && O1BTN_TARGET_DIJUN
#define O1BTN_TARGET_ID        O1BTN_TARGET_ID_DIJUN
#define O1BTN_HID_PID          0x0B02u
#define O1BTN_PROD_WSTR        L"Xiaomi 15S Pro Physical Buttons (XRING O1)"
#define O1BTN_SERIAL_WSTR      L"XRNG0B01-DIJUN"
#define O1BTN_TAG_STR          "dijun"
#else
#define O1BTN_TARGET_ID        O1BTN_TARGET_ID_JINGHU
#define O1BTN_HID_PID          0x0B01u
#define O1BTN_PROD_WSTR        L"Xiaomi Pad 7 Ultra Physical Buttons (XRING O1)"
#define O1BTN_SERIAL_WSTR      L"XRNG0B01-JINGHU"
#define O1BTN_TAG_STR          "jinghu"
#endif

#define O1BTN_HID_VID          0x2717u /* Xiaomi */
#define O1BTN_HID_VER          0x0100u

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

#define STATUS_SUCCESS                ((NTSTATUS)0x00000000)
#define STATUS_PENDING                ((NTSTATUS)0x00000103)
#define STATUS_UNSUCCESSFUL           ((NTSTATUS)0xC0000001)
#define STATUS_NOT_IMPLEMENTED        ((NTSTATUS)0xC0000002)
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000D)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)
#define STATUS_ACCESS_DENIED          ((NTSTATUS)0xC0000022)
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
#define IRP_MJ_CLEANUP                 0x12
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

#define DO_BUFFERED_IO                 0x00000004u
#define DO_DEVICE_INITIALIZING         0x00000080u
#define DO_POWER_PAGABLE               0x00002000u
#define FILE_DEVICE_UNKNOWN            0x00000022u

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

#ifndef O1BTN_HOST_TEST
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
__declspec(dllimport) void KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) KEVENT *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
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

/* ---------- Freestanding memory helpers ---------- */

static inline void o1btn_memzero(void *dst, size_t n)
{
    volatile UCHAR *p = (volatile UCHAR *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

static inline void o1btn_memcpy(void *dst, const void *src, size_t n)
{
    UCHAR *d = (UCHAR *)dst;
    const UCHAR *s = (const UCHAR *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

#ifndef O1BTN_HOST_TEST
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
 * HID Report Descriptor: Consumer Control (ID 1) + System Control (ID 2)
 *                        + Vendor Feature Config (ID 3)
 *
 * Report ID 1 (2 bytes total: [0x01, consumer_bits]):
 *   bit 0: Volume Increment (Usage Page 0x0C, Usage 0xE9) -> Win11 Volume+ OSD
 *   bit 1: Volume Decrement (Usage Page 0x0C, Usage 0xEA) -> Win11 Volume- OSD
 *   bit 2: Mute             (Usage Page 0x0C, Usage 0xE2) -> Win11 Mute OSD
 *   bit 3: Play/Pause       (Usage Page 0x0C, Usage 0xCD)
 *   bits 4..7: padding (0)
 *
 * Report ID 2 (2 bytes total: [0x02, system_bits]):
 *   bit 0: System Power Down (Usage Page 0x01, Usage 0x81) -> Guarded by policy
 *   bit 1: System Sleep      (Usage Page 0x01, Usage 0x82) -> Safe default short press
 *   bits 2..7: padding (0)
 *
 * Feature Report ID 3 (8 bytes total: [0x03, target_id, pwr_mode, status3, stable_mask, chg_det, 0, 0])
 * ========================================================================= */

#define O1BTN_HID_REPORT_ID_CONSUMER    1u
#define O1BTN_HID_REPORT_ID_SYSTEM      2u
#define O1BTN_HID_REPORT_ID_FEATURE     3u
#define O1BTN_HID_REPORT_ID_KEYBOARD    4u
#define O1BTN_HID_INPUT_REPORT_BYTES    2u
#define O1BTN_HID_KBD_REPORT_BYTES      9u
#define O1BTN_HID_MAX_REPORT_BYTES      9u
#define O1BTN_HID_FEATURE_REPORT_BYTES  8u

#define O1BTN_HID_CONS_VOL_UP           (1u << 0) /* 0xE9 */
#define O1BTN_HID_CONS_VOL_DOWN         (1u << 1) /* 0xEA */
#define O1BTN_HID_CONS_MUTE             (1u << 2) /* 0xE2 */
#define O1BTN_HID_CONS_PLAY_PAUSE       (1u << 3) /* 0xCD */

#define O1BTN_HID_SYS_POWER_DOWN        (1u << 0) /* 0x81 */
#define O1BTN_HID_SYS_SLEEP             (1u << 1) /* 0x82 */
#define O1BTN_HID_SYS_WAKE              (1u << 2) /* 0x83 */

#define O1BTN_HID_KBD_MOD_LGUI          (1u << 3) /* 0x08 = Left Win */
#define O1BTN_HID_KBD_KEY_L             0x0Fu     /* HID Usage 0x0F = 'L' */

static const UCHAR g_o1btn_report_desc[] = {
    /* --- Top-Level Collection 1: Consumer Control (Report ID 1) --- */
    0x05, 0x0C,                         /* Usage Page (Consumer Devices) */
    0x09, 0x01,                         /* Usage (Consumer Control) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, O1BTN_HID_REPORT_ID_CONSUMER, /*   Report ID (1) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, 0x01,                         /*   Logical Maximum (1) */
    0x75, 0x01,                         /*   Report Size (1) */
    0x95, 0x04,                         /*   Report Count (4) */
    0x09, 0xE9,                         /*   Usage (Volume Increment) */
    0x09, 0xEA,                         /*   Usage (Volume Decrement) */
    0x09, 0xE2,                         /*   Usage (Mute) */
    0x09, 0xCD,                         /*   Usage (Play/Pause) */
    0x81, 0x02,                         /*   Input (Data,Var,Abs) */
    0x75, 0x04,                         /*   Report Size (4) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x03,                         /*   Input (Const,Var,Abs) */
    /*   Feature Report ID 3: Vendor Telemetry/Policy (7 payload bytes) */
    0x85, O1BTN_HID_REPORT_ID_FEATURE,  /*   Report ID (3) */
    0x06, 0x00, 0xFF,                   /*   Usage Page (Vendor Defined 0xFF00) */
    0x09, 0x01,                         /*   Usage (0x01) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,                   /*   Logical Maximum (255) */
    0x75, 0x08,                         /*   Report Size (8) */
    0x95, 0x07,                         /*   Report Count (7) */
    0xB1, 0x02,                         /*   Feature (Data,Var,Abs) */
    0xC0,                               /* End Collection */

    /* --- Top-Level Collection 2: System Control (Report ID 2, matches buttons_violin) --- */
    0x05, 0x01,                         /* Usage Page (Generic Desktop) */
    0x09, 0x80,                         /* Usage (System Control) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, O1BTN_HID_REPORT_ID_SYSTEM,   /*   Report ID (2) */
    0x15, 0x00,                         /*   Logical Minimum (0) */
    0x25, 0x01,                         /*   Logical Maximum (1) */
    0x75, 0x01,                         /*   Report Size (1) */
    0x95, 0x03,                         /*   Report Count (3) */
    0x09, 0x81,                         /*   Usage (System Power Down) */
    0x09, 0x82,                         /*   Usage (System Sleep) */
    0x09, 0x83,                         /*   Usage (System Wake Up) */
    0x81, 0x02,                         /*   Input (Data,Var,Abs) */
    0x75, 0x05,                         /*   Report Size (5) */
    0x95, 0x01,                         /*   Report Count (1) */
    0x81, 0x03,                         /*   Input (Const,Var,Abs) */
    0xC0,                               /* End Collection */

    /* --- Top-Level Collection 3: Standard HID Keyboard (Report ID 4, 9B input for Win+L Lock!) --- */
    0x05, 0x01,                         /* Usage Page (Generic Desktop) */
    0x09, 0x06,                         /* Usage (Keyboard) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, O1BTN_HID_REPORT_ID_KEYBOARD, /*   Report ID (4) */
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
    0xC0                                /* End Collection */
};

/* =========================================================================
 * XRING O1 SPMI Ch1 (Non-Secure) & PMIC Key State Machine (100% Host-Testable)
 * ========================================================================= */

#define O1BTN_SPMI_PHYS                 0xE0001000ULL
#define O1BTN_SPMI_SIZE                 0x1000u
#define O1BTN_SPMI_CH1_DATA0            0x01A0u /* Non-secure AP channel 1 ONLY! */
#define O1BTN_SPMI_CH1_CMD              0x01B0u
#define O1BTN_SPMI_CMD_EN               (1u << 31)
#define O1BTN_SPMI_TRANS_FAIL           (1u << 30)
#define O1BTN_SPMI_TRANS_DONE           (1u << 29)
#define O1BTN_SPMI_OPC_EXT_READL        0x38u
#define O1BTN_SPMI_USID_MPMIC           0x0Fu
#define O1BTN_SPMI_NS_ADDR_LIMIT        0x2000u /* Hard TrustZone / PMIC security fence */
#define O1BTN_SPMI_MAX_BYTES            16u

#define O1BTN_PMIC_REG_RTC_TIME_0       0x0228u /* 4 bytes LE UNIX epoch */
#define O1BTN_PMIC_REG_PCTRL_STATUS3    0x0E04u /* [3]=VolDn, [4]=VolUp, [5]=Power (active-LOW), [6]=ChgDet */
#define O1BTN_STAT3_VOL_DN_BIT          (1u << 3)
#define O1BTN_STAT3_VOL_UP_BIT          (1u << 4)
#define O1BTN_STAT3_POWER_BIT           (1u << 5)
#define O1BTN_STAT3_CHG_DET_BIT         (1u << 6)

#define O1BTN_DEFAULT_POLL_MS           20u
#define O1BTN_DEFAULT_LONG_PRESS_MS     1200u
#define O1BTN_STUCK_GUARD_MS            8000u
#define O1BTN_DEBOUNCE_SAMPLES          2u
#define O1BTN_MAX_EVENTS_PER_TICK       4u

typedef enum {
    O1BTN_SPMI_OK            =  0,
    O1BTN_SPMI_ERR_ARG       = -1,
    O1BTN_SPMI_ERR_SEC_FENCE = -2,
    O1BTN_SPMI_ERR_IO        = -3,
    O1BTN_SPMI_ERR_TIMEOUT   = -4
} O1BtnSpmiStatus;

typedef uint32_t (*o1btn_mmio_rd32_fn)(void *ctx, uint32_t off);
typedef void     (*o1btn_mmio_wr32_fn)(void *ctx, uint32_t off, uint32_t val);
typedef void     (*o1btn_delay_us_fn)(void *ctx, uint32_t us);

/* PRJ-060 / SPMI non-secure access guardrails */
static int o1btn_spmi_mmio_off_is_safe(uint32_t off)
{
    /* Strictly permit ONLY version (+0x00) and Non-Secure Channel 1 (+0x01A0..+0x01B0).
     * NEVER permit Channel 0 (+0x0180..+0x0190) or any offset >= 0x0800! */
    if (off == 0x0000u) return 1;
    if (off >= O1BTN_SPMI_CH1_DATA0 && off <= O1BTN_SPMI_CH1_CMD && ((off & 3u) == 0u)) return 1;
    return 0;
}

static int o1btn_spmi_pmic_addr_is_ns_safe(uint16_t addr, size_t bc)
{
    if (bc == 0u || bc > O1BTN_SPMI_MAX_BYTES) return 0;
    return (((uint32_t)addr + (uint32_t)bc) <= O1BTN_SPMI_NS_ADDR_LIMIT) ? 1 : 0;
}

static O1BtnSpmiStatus o1btn_spmi_encode_readl(uint8_t usid, uint16_t addr, size_t bc, uint32_t *out_cmd)
{
    if (!out_cmd || usid > 0x0Fu || bc == 0u || bc > O1BTN_SPMI_MAX_BYTES) {
        return O1BTN_SPMI_ERR_ARG;
    }
    if (!o1btn_spmi_pmic_addr_is_ns_safe(addr, bc)) {
        return O1BTN_SPMI_ERR_SEC_FENCE;
    }
    uint8_t opcode = (uint8_t)(O1BTN_SPMI_OPC_EXT_READL | ((uint8_t)(bc - 1u) & 0x0Fu));
    *out_cmd = O1BTN_SPMI_CMD_EN
             | (((uint32_t)usid & 0x0Fu) << 24)
             | (((uint32_t)addr & 0xFFFFu) << 8)
             | (uint32_t)opcode;
    return O1BTN_SPMI_OK;
}

/* Verified double-read TRANS_DONE handshake matching XringSpmiCore.h & ViolinPmicKeyDxe.c */
static O1BtnSpmiStatus o1btn_spmi_ch1_read(
    o1btn_mmio_rd32_fn rd32, o1btn_mmio_wr32_fn wr32, o1btn_delay_us_fn delay_us,
    void *ctx, uint8_t usid, uint16_t addr, uint8_t *out_buf, size_t bc)
{
    if (!rd32 || !wr32 || !out_buf) return O1BTN_SPMI_ERR_ARG;
    uint32_t cmd = 0u;
    O1BtnSpmiStatus st = o1btn_spmi_encode_readl(usid, addr, bc, &cmd);
    if (st != O1BTN_SPMI_OK) return st;

    if (!o1btn_spmi_mmio_off_is_safe(O1BTN_SPMI_CH1_CMD)) return O1BTN_SPMI_ERR_SEC_FENCE;
    wr32(ctx, O1BTN_SPMI_CH1_CMD, cmd);

    int done_ok = 0;
    for (uint32_t iter = 0u; iter < 200u; ++iter) {
        uint32_t s = rd32(ctx, O1BTN_SPMI_CH1_CMD);
        int fail = (s & O1BTN_SPMI_TRANS_FAIL) != 0u;
        int done = (s & O1BTN_SPMI_TRANS_DONE) != 0u;
        if (!fail && !done) {
            if (delay_us) delay_us(ctx, 5u);
            continue;
        }
        if (!fail && done) {
            uint32_t s2 = rd32(ctx, O1BTN_SPMI_CH1_CMD);
            int fail2 = (s2 & O1BTN_SPMI_TRANS_FAIL) != 0u;
            int done2 = (s2 & O1BTN_SPMI_TRANS_DONE) != 0u;
            if (!fail2 && !done2) {
                done_ok = 1;
                break;
            }
            if (fail2 && !done2) return O1BTN_SPMI_ERR_IO;
            continue;
        }
        if (fail && !done) (void)rd32(ctx, O1BTN_SPMI_CH1_CMD);
        return O1BTN_SPMI_ERR_IO;
    }
    if (!done_ok) return O1BTN_SPMI_ERR_TIMEOUT;

    uint32_t words[4] = { 0u, 0u, 0u, 0u };
    size_t nwords = (bc + 3u) >> 2;
    for (size_t w = 0u; w < nwords && w < 4u; ++w) {
        uint32_t doff = O1BTN_SPMI_CH1_DATA0 + (uint32_t)(w * 4u);
        if (!o1btn_spmi_mmio_off_is_safe(doff)) return O1BTN_SPMI_ERR_SEC_FENCE;
        words[w] = rd32(ctx, doff);
    }
    for (size_t i = 0u; i < bc && i < O1BTN_SPMI_MAX_BYTES; ++i) {
        out_buf[i] = (uint8_t)((words[i >> 2] >> ((i & 3u) * 8u)) & 0xFFu);
    }
    return O1BTN_SPMI_OK;
}

/* Decode raw PCTRL_STATUS3 (0x0E04). Rejects 0x00 and 0xFF SPMI bus glitches. */
static int o1btn_decode_status3(uint8_t status3, uint8_t *out_mask, uint8_t *out_chg_det)
{
    if (status3 == 0x00u || status3 == 0xFFu) return 0;
    uint8_t mask = 0u;
    if ((status3 & O1BTN_STAT3_VOL_UP_BIT) == 0u) mask |= O1BTN_MASK_VOL_UP;
    if ((status3 & O1BTN_STAT3_VOL_DN_BIT) == 0u) mask |= O1BTN_MASK_VOL_DOWN;
    if ((status3 & O1BTN_STAT3_POWER_BIT)  == 0u) mask |= O1BTN_MASK_POWER;
    if (out_mask) *out_mask = mask;
    if (out_chg_det) *out_chg_det = (uint8_t)((status3 & O1BTN_STAT3_CHG_DET_BIT) ? 1u : 0u);
    return 1;
}

typedef struct _O1BTN_HID_REPORT {
    uint8_t len;
    uint8_t bytes[O1BTN_HID_MAX_REPORT_BYTES];
} O1BTN_HID_REPORT;

typedef struct _O1BTN_LOGIC {
    uint8_t  initialized;
    uint8_t  boot_ignore_mask;      /* Keys held at boot: ignored until released once */
    uint8_t  pending_mask;
    uint8_t  pending_count;
    uint8_t  stable_mask;
    uint8_t  prev_consumer_bits;
    uint8_t  prev_sys_bits;
    uint8_t  kbd_release_ticks;     /* >0 while Win+L lock chord is held (auto-releases cleanly!) */
    uint8_t  chord_mute_latched;
    uint8_t  pwr_long_fired;
    uint8_t  pwr_stuck_logged;
    uint32_t pwr_hold_ms;

    /* Policy settings */
    uint32_t pwr_mode;              /* O1BTN_PWR_MODE_* */
    uint32_t poll_interval_ms;      /* default 20 */
    uint32_t long_press_ms;         /* default 1200 */
    uint32_t chord_mute_enable;     /* default 1 */

    /* Telemetry counters */
    uint32_t glitch_reject_cnt;
    uint32_t vol_up_press_cnt;
    uint32_t vol_dn_press_cnt;
    uint32_t mute_chord_cnt;
    uint32_t pwr_short_cnt;
    uint32_t pwr_long_cnt;
    uint32_t pwr_stuck_suppressed_cnt;
    uint32_t slide_event_seq;       /* Incremented once per long-press -> wakes SlideToShutDown helper */
} O1BTN_LOGIC;

static void o1btn_logic_init(O1BTN_LOGIC *st)
{
    o1btn_memzero(st, sizeof(*st));
    st->pwr_mode          = O1BTN_PWR_MODE_SMART_LOCK_SHUTDOWN;
    st->poll_interval_ms  = O1BTN_DEFAULT_POLL_MS;
    st->long_press_ms     = O1BTN_DEFAULT_LONG_PRESS_MS;
    st->chord_mute_enable = 1u;
}

static void o1btn_emit_rep(O1BTN_HID_REPORT *out, uint32_t *cnt, uint32_t cap, uint8_t rep_id, uint8_t bits)
{
    if (*cnt >= cap) return;
    o1btn_memzero(&out[*cnt], sizeof(out[*cnt]));
    out[*cnt].len      = O1BTN_HID_INPUT_REPORT_BYTES;
    out[*cnt].bytes[0] = rep_id;
    out[*cnt].bytes[1] = bits;
    (*cnt)++;
}

static void o1btn_emit_kbd_rep(O1BTN_HID_REPORT *out, uint32_t *cnt, uint32_t cap, uint8_t mods, uint8_t key0)
{
    if (*cnt >= cap) return;
    o1btn_memzero(&out[*cnt], sizeof(out[*cnt]));
    out[*cnt].len      = O1BTN_HID_KBD_REPORT_BYTES;
    out[*cnt].bytes[0] = O1BTN_HID_REPORT_ID_KEYBOARD;
    out[*cnt].bytes[1] = mods;
    out[*cnt].bytes[3] = key0;
    (*cnt)++;
}

/*
 * Feed one raw PCTRL_STATUS3 sample at tick delta_ms.
 * Produces 0..O1BTN_MAX_EVENTS_PER_TICK HID input reports in out_reps[].
 * Returns number of HID reports generated.
 */
static uint32_t o1btn_logic_step(
    O1BTN_LOGIC *st, uint8_t raw_status3, uint32_t delta_ms,
    O1BTN_HID_REPORT out_reps[O1BTN_MAX_EVENTS_PER_TICK],
    uint8_t *out_raw_mask, uint8_t *out_chg_det)
{
    uint32_t nrep = 0u;
    uint8_t raw_mask = 0u, chg = 0u;
    if (!o1btn_decode_status3(raw_status3, &raw_mask, &chg)) {
        st->glitch_reject_cnt++;
        return 0u;
    }
    if (out_raw_mask) *out_raw_mask = raw_mask;
    if (out_chg_det) *out_chg_det = chg;

    /* First valid sample: latch any boot-held keys to ignore until released once */
    if (!st->initialized) {
        st->initialized = 1u;
        st->boot_ignore_mask = raw_mask;
        st->stable_mask = 0u;
        st->pending_mask = 0u;
        st->pending_count = 0u;
        return 0u;
    }

    /* Clear boot_ignore bits once the corresponding physical key is released */
    st->boot_ignore_mask &= raw_mask;
    uint8_t eff_mask = (uint8_t)(raw_mask & (uint8_t)(~st->boot_ignore_mask));

    /* 2-sample software debouncer */
    uint8_t prev_stable = st->stable_mask;
    if (eff_mask == st->stable_mask) {
        st->pending_mask = eff_mask;
        st->pending_count = 0u;
    } else if (eff_mask == st->pending_mask) {
        if (st->pending_count < O1BTN_DEBOUNCE_SAMPLES) st->pending_count++;
        if (st->pending_count >= O1BTN_DEBOUNCE_SAMPLES) {
            st->stable_mask = eff_mask;
            st->pending_count = 0u;
        }
    } else {
        st->pending_mask = eff_mask;
        st->pending_count = 1u;
    }

    uint8_t cur = st->stable_mask;
    uint8_t rising  = (uint8_t)(cur & (uint8_t)(~prev_stable));
    uint8_t falling = (uint8_t)(prev_stable & (uint8_t)(~cur));

    /* --- 1. Volume Up / Volume Down / VolUp+VolDn Mute Chord (Consumer Report ID 1) --- */
    uint8_t vol_bits = (uint8_t)(cur & (O1BTN_MASK_VOL_UP | O1BTN_MASK_VOL_DOWN));
    if (st->chord_mute_enable && vol_bits == (O1BTN_MASK_VOL_UP | O1BTN_MASK_VOL_DOWN)) {
        if (!st->chord_mute_latched) {
            st->chord_mute_latched = 1u;
            st->mute_chord_cnt++;
            /* Release any held VolUp/VolDn, pulse Mute (0xE2) cleanly */
            o1btn_emit_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                           O1BTN_HID_REPORT_ID_CONSUMER, O1BTN_HID_CONS_MUTE);
            o1btn_emit_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                           O1BTN_HID_REPORT_ID_CONSUMER, 0x00u);
            st->prev_consumer_bits = 0u;
        }
    } else {
        if (vol_bits == 0u) {
            st->chord_mute_latched = 0u;
        }
        uint8_t cons = 0u;
        if (!st->chord_mute_latched) {
            if (cur & O1BTN_MASK_VOL_UP)   cons |= O1BTN_HID_CONS_VOL_UP;
            if (cur & O1BTN_MASK_VOL_DOWN) cons |= O1BTN_HID_CONS_VOL_DOWN;
        }
        if (cons != st->prev_consumer_bits) {
            if ((cons & O1BTN_HID_CONS_VOL_UP) && !(st->prev_consumer_bits & O1BTN_HID_CONS_VOL_UP))
                st->vol_up_press_cnt++;
            if ((cons & O1BTN_HID_CONS_VOL_DOWN) && !(st->prev_consumer_bits & O1BTN_HID_CONS_VOL_DOWN))
                st->vol_dn_press_cnt++;
            o1btn_emit_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                           O1BTN_HID_REPORT_ID_CONSUMER, cons);
            st->prev_consumer_bits = cons;
        }
    }

    /* Auto-release timed Win+L Lock Screen keyboard pulse cleanly after 40ms (2 ticks) */
    if (st->kbd_release_ticks > 0u) {
        st->kbd_release_ticks--;
        if (st->kbd_release_ticks == 0u) {
            o1btn_emit_kbd_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK, 0x00u, 0x00u);
        }
    }

    /* --- 2. Power Key Handling (Smart Lock on short press + Clean Shutdown on long press) --- */
    if (rising & O1BTN_MASK_POWER) {
        st->pwr_hold_ms = 0u;
        st->pwr_long_fired = 0u;
        st->pwr_stuck_logged = 0u;
    }

    if (cur & O1BTN_MASK_POWER) {
        if (st->pwr_hold_ms < 60000u) st->pwr_hold_ms += delta_ms;

        /* Stuck-key guard (>= 8000ms): auto-release latched 0x81 so a jammed switch never sticks */
        if (st->pwr_hold_ms >= O1BTN_STUCK_GUARD_MS) {
            if (!st->pwr_stuck_logged) {
                st->pwr_stuck_logged = 1u;
                st->pwr_stuck_suppressed_cnt++;
                if (st->prev_sys_bits != 0u) {
                    o1btn_emit_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                                   O1BTN_HID_REPORT_ID_SYSTEM, 0x00u);
                    st->prev_sys_bits = 0u;
                }
            }
        } else if (!st->pwr_long_fired && st->pwr_hold_ms >= st->long_press_ms) {
            st->pwr_long_fired = 1u;
            st->pwr_long_cnt++;
            if (st->pwr_mode == O1BTN_PWR_MODE_SMART_LOCK_SLIDE) {
                /* Long press (>= 1.2s): NEVER force direct 0x81 shutdown; signal SlideToShutDown UI! */
                st->slide_event_seq++;
            }
        }
    }

    if (falling & O1BTN_MASK_POWER) {
        if (!st->pwr_long_fired && st->pwr_hold_ms >= 20u && st->pwr_hold_ms < st->long_press_ms) {
            st->pwr_short_cnt++;
            if (st->pwr_mode == O1BTN_PWR_MODE_SMART_LOCK_SHUTDOWN) {
                /* Short press (< 1.2s): emit Win+L (Left GUI + 'L') -> instant Lock Screen / Wake Display! */
                o1btn_emit_kbd_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                                   O1BTN_HID_KBD_MOD_LGUI, O1BTN_HID_KBD_KEY_L);
                st->kbd_release_ticks = 2u; /* Hold 40ms then auto-release cleanly (0 Start Menu popups!) */
            } else if (st->pwr_mode == O1BTN_PWR_MODE_SAFE_SLEEP) {
                /* Optional legacy mode: short press emits System Sleep (0x82) momentary pulse */
                o1btn_emit_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                               O1BTN_HID_REPORT_ID_SYSTEM, O1BTN_HID_SYS_SLEEP);
                o1btn_emit_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                               O1BTN_HID_REPORT_ID_SYSTEM, 0x00u);
            }
        }
        if (st->prev_sys_bits != 0u) {
            o1btn_emit_rep(out_reps, &nrep, O1BTN_MAX_EVENTS_PER_TICK,
                           O1BTN_HID_REPORT_ID_SYSTEM, 0x00u);
            st->prev_sys_bits = 0u;
        }
        st->pwr_hold_ms = 0u;
        st->pwr_long_fired = 0u;
        st->pwr_stuck_logged = 0u;
    }

    return nrep;
}

/* Validate synthetic key injection request (enforces power-down safety gate) */
static int o1btn_build_inject_reports(
    uint32_t pwr_mode, const O1BTN_INJECT_REQ *req,
    O1BTN_HID_REPORT *press_rep, O1BTN_HID_REPORT *rel_rep)
{
    if (!req || !press_rep || !rel_rep) return -1;
    uint8_t rep_id = 0u, bits = 0u;
    switch (req->key_id) {
    case O1BTN_INJECT_VOL_UP:
        rep_id = O1BTN_HID_REPORT_ID_CONSUMER;
        bits   = O1BTN_HID_CONS_VOL_UP;
        break;
    case O1BTN_INJECT_VOL_DOWN:
        rep_id = O1BTN_HID_REPORT_ID_CONSUMER;
        bits   = O1BTN_HID_CONS_VOL_DOWN;
        break;
    case O1BTN_INJECT_MUTE:
        rep_id = O1BTN_HID_REPORT_ID_CONSUMER;
        bits   = O1BTN_HID_CONS_MUTE;
        break;
    case O1BTN_INJECT_PLAY_PAUSE:
        rep_id = O1BTN_HID_REPORT_ID_CONSUMER;
        bits   = O1BTN_HID_CONS_PLAY_PAUSE;
        break;
    case O1BTN_INJECT_SYS_SLEEP:
        if (pwr_mode == O1BTN_PWR_MODE_DISABLED) return -2;
        rep_id = O1BTN_HID_REPORT_ID_SYSTEM;
        bits   = O1BTN_HID_SYS_SLEEP;
        break;
    case O1BTN_INJECT_SYS_POWER_DOWN:
        if (pwr_mode != O1BTN_PWR_MODE_NATIVE_POWER_BTN || req->safety_magic != O1BTN_POWER_DOWN_MAGIC) {
            return -2; /* Blocked to prevent accidental shutdown! */
        }
        rep_id = O1BTN_HID_REPORT_ID_SYSTEM;
        bits   = O1BTN_HID_SYS_POWER_DOWN;
        break;
    default:
        return -1;
    }
    o1btn_memzero(press_rep, sizeof(*press_rep));
    o1btn_memzero(rel_rep, sizeof(*rel_rep));
    press_rep->len      = O1BTN_HID_INPUT_REPORT_BYTES;
    press_rep->bytes[0] = rep_id;
    press_rep->bytes[1] = bits;
    rel_rep->len        = O1BTN_HID_INPUT_REPORT_BYTES;
    rel_rep->bytes[0]   = rep_id;
    rel_rep->bytes[1]   = 0x00u;
    return 0;
}

#ifndef O1BTN_HOST_TEST

/* =========================================================================
 * Windows ARM64 Kernel Driver Implementation (WDM + HIDCLASS + CDO Sideband)
 * ========================================================================= */

#define O1BTN_REPORT_Q_SIZE   32u
#define O1BTN_PENDING_IRP_MAX 8u
#define O1BTN_WAIT_IRP_MAX    4u

typedef struct _O1BTN_EXT {
    ULONG_PTR      Lock;
    DEVICE_OBJECT *Fdo;
    DEVICE_OBJECT *LowerDevice;

    volatile LONG  StopFlag;
    PVOID          WorkerThreadObj;

    HANDLE         SpmiFfaEventHandle;
    KEVENT        *SpmiFfaEvent;

    volatile uint8_t *SpmiVa;
    uint32_t       SpmiReady;

    O1BTN_LOGIC    Logic;
    uint8_t        LastStatus3;
    uint8_t        LastRawMask;
    uint8_t        LastChgDet;
    uint32_t       PmicRtcEpoch;
    uint32_t       SpmiReadOkCnt;
    uint32_t       SpmiReadErrCnt;

    IRP             *PendingIrps[O1BTN_PENDING_IRP_MAX];
    uint32_t         PendingCount;
    IRP             *WaitIrps[O1BTN_WAIT_IRP_MAX];
    uint32_t         WaitCount;
    O1BTN_HID_REPORT ReportRing[O1BTN_REPORT_Q_SIZE];
    uint32_t         RingHead;
    uint32_t         RingTail;
    uint32_t         RingCount;

    volatile uint32_t HidDescCnt;
    volatile uint32_t HidRdescCnt;
    volatile uint32_t HidReadIrpCnt;
    volatile uint32_t HidDeliverCnt;
    volatile uint32_t HidQueueCnt;
    volatile uint32_t InjectCnt;

    char           LogBuf[4096];
    uint32_t       LogLen;
} O1BTN_EXT;

/* Global pointers for CDO sideband dispatch wrapper around hidclass.sys */
static DEVICE_OBJECT    *g_ControlDevObj  = NULL;
static O1BTN_EXT        *g_ActiveExt      = NULL;
static int               g_SymLinkCreated = 0;
static PDRIVER_DISPATCH  g_HidCreate      = NULL;
static PDRIVER_DISPATCH  g_HidClose       = NULL;
static PDRIVER_DISPATCH  g_HidCleanup     = NULL;
static PDRIVER_DISPATCH  g_HidDeviceCtrl  = NULL;
static PDRIVER_UNLOAD    g_HidUnload      = NULL;

static void o1btn_log_str(O1BTN_EXT *ext, const char *s)
{
    if (!ext || !s) return;
    while (*s && ext->LogLen + 1u < sizeof(ext->LogBuf)) {
        ext->LogBuf[ext->LogLen++] = *s++;
    }
}

static void o1btn_log_hex(O1BTN_EXT *ext, uint64_t v, unsigned digits)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) {
        tmp[digits - 1u - i] = hx[(v >> (i * 4u)) & 0xFu];
    }
    tmp[digits] = '\0';
    o1btn_log_str(ext, "0x");
    o1btn_log_str(ext, tmp);
}

static void o1btn_log_dec(O1BTN_EXT *ext, int64_t v)
{
    char tmp[24];
    unsigned p = 0;
    uint64_t u;
    if (v < 0) { o1btn_log_str(ext, "-"); u = (uint64_t)(-v); }
    else u = (uint64_t)v;
    if (u == 0) { o1btn_log_str(ext, "0"); return; }
    while (u > 0 && p < 22u) { tmp[p++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (p > 0 && ext->LogLen + 1u < sizeof(ext->LogBuf)) ext->LogBuf[ext->LogLen++] = tmp[--p];
}

static void o1btn_log_flush(O1BTN_EXT *ext)
{
    if (!ext || ext->LogLen == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1btn.log");
    OBJECT_ATTRIBUTES oa;
    o1btn_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240u;
    IO_STATUS_BLOCK iosb;
    o1btn_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    if (NT_SUCCESS(ZwCreateFile(&hf, 0x40100000u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x20u, NULL, 0u))) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, ext->LogBuf, ext->LogLen, NULL, NULL);
        ZwClose(hf);
    }
}

static void o1btn_sleep_ms(uint32_t ms)
{
    LONGLONG interval = -((LONGLONG)ms * 10000LL);
    (void)KeDelayExecutionThread(0, 0, &interval);
}

static uint32_t o1btn_hw_rd32(void *ctx, uint32_t off)
{
    O1BTN_EXT *ext = (O1BTN_EXT *)ctx;
    if (!ext || !ext->SpmiVa || !o1btn_spmi_mmio_off_is_safe(off)) return 0xDEAD0600u;
    uint32_t v = *(const volatile uint32_t *)(ext->SpmiVa + off);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static void o1btn_hw_wr32(void *ctx, uint32_t off, uint32_t val)
{
    O1BTN_EXT *ext = (O1BTN_EXT *)ctx;
    if (!ext || !ext->SpmiVa || !o1btn_spmi_mmio_off_is_safe(off)) return;
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(ext->SpmiVa + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void o1btn_hw_delay_us(void *ctx, uint32_t us)
{
    (void)ctx;
    if (us > 0u) KeStallExecutionProcessor(us);
}

static void o1btn_lock_spmi_ffa(O1BTN_EXT *ext)
{
    if (ext && ext->SpmiFfaEvent) {
        LONGLONG timeout = -20000000LL; /* 2s max wait */
        (void)KeWaitForSingleObject(ext->SpmiFfaEvent, 0, 0, 0, &timeout);
    }
}

static void o1btn_unlock_spmi_ffa(O1BTN_EXT *ext)
{
    if (ext && ext->SpmiFfaEvent) {
        (void)KeSetEvent(ext->SpmiFfaEvent, 0, 0);
    }
}

static O1BtnSpmiStatus o1btn_spmi_read_synced(O1BTN_EXT *ext, uint16_t addr, uint8_t *buf, size_t bc)
{
    if (!ext || !ext->SpmiVa) return O1BTN_SPMI_ERR_IO;
    o1btn_lock_spmi_ffa(ext);
    O1BtnSpmiStatus rc = o1btn_spmi_ch1_read(
        o1btn_hw_rd32, o1btn_hw_wr32, o1btn_hw_delay_us, ext,
        O1BTN_SPMI_USID_MPMIC, addr, buf, bc);
    o1btn_unlock_spmi_ffa(ext);
    return rc;
}

static void o1btn_load_reg_params(O1BTN_EXT *ext)
{
    UNICODE_STRING key_path;
    RtlInitUnicodeString(&key_path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\o1btn\\Parameters");
    OBJECT_ATTRIBUTES oa;
    o1btn_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &key_path;
    oa.Attributes = 0x00000240u;
    HANDLE hkey = NULL;
    if (!NT_SUCCESS(ZwOpenKey(&hkey, 0x00020019u, &oa))) return;

    struct { const WCHAR *name; uint32_t *dst; uint32_t lo; uint32_t hi; } items[4] = {
        { L"PowerKeyMode",    &ext->Logic.pwr_mode,          0u, 2u    },
        { L"PollIntervalMs",  &ext->Logic.poll_interval_ms, 10u, 100u  },
        { L"LongPressMs",     &ext->Logic.long_press_ms,   600u, 3500u },
        { L"ChordMuteEnable", &ext->Logic.chord_mute_enable, 0u, 1u    },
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
                o1btn_memcpy(&v, kv->Data, 4u);
                if (v < items[i].lo) v = items[i].lo;
                if (v > items[i].hi) v = items[i].hi;
                *(items[i].dst) = v;
            }
        }
    }
    ZwClose(hkey);
}

/* ---------- Cancel-Safe HID Read-Report Queue & Delivery ---------- */

static void o1btn_cancel_read_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1BTN_EXT *ext = (O1BTN_EXT *)hde->MiniDeviceExtension;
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

static void o1btn_deliver_report(O1BTN_EXT *ext, const O1BTN_HID_REPORT *rep)
{
    if (!ext || !rep || rep->len == 0u || rep->len > O1BTN_HID_MAX_REPORT_BYTES) return;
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
        if (ext->RingCount == O1BTN_REPORT_Q_SIZE) {
            ext->RingHead = (ext->RingHead + 1u) % O1BTN_REPORT_Q_SIZE;
            ext->RingCount--;
        }
        ext->ReportRing[ext->RingTail] = *rep;
        ext->RingTail = (ext->RingTail + 1u) % O1BTN_REPORT_Q_SIZE;
        ext->RingCount++;
        __atomic_fetch_add(&ext->HidQueueCnt, 1u, __ATOMIC_RELAXED);
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    if (complete_irp) {
        IO_STACK_LOCATION *sp = complete_irp->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (complete_irp->UserBuffer && out_len >= rep->len) {
            o1btn_memcpy(complete_irp->UserBuffer, rep->bytes, rep->len);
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

/* ---------- Cancel-Safe SlideToShutDown Waiter Queue ---------- */

static void o1btn_cancel_wait_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    (void)dev;
    IoReleaseCancelSpinLock(irp->CancelIrql);

    O1BTN_EXT *ext = g_ActiveExt;
    if (ext) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        for (uint32_t i = 0; i < ext->WaitCount; ++i) {
            if (ext->WaitIrps[i] == irp) {
                for (uint32_t j = i + 1u; j < ext->WaitCount; ++j)
                    ext->WaitIrps[j - 1u] = ext->WaitIrps[j];
                ext->WaitCount--;
                break;
            }
        }
        KeReleaseSpinLock(&ext->Lock, irql);
    }

    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
}

static uint32_t o1btn_notify_waiters(O1BTN_EXT *ext, uint32_t event_id, uint32_t seq, uint32_t hold_ms)
{
    if (!ext) return 0u;
    IRP *ready[O1BTN_WAIT_IRP_MAX];
    uint32_t n = 0u;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    for (uint32_t i = 0u; i < ext->WaitCount; ++i) {
        IRP *cand = ext->WaitIrps[i];
        if (__atomic_exchange_n(&cand->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            ready[n++] = cand;
        }
    }
    ext->WaitCount = 0u;
    KeReleaseSpinLock(&ext->Lock, irql);

    O1BTN_EVENT_OUT out_ev;
    out_ev.event_id = event_id;
    out_ev.seq      = seq;
    out_ev.hold_ms  = hold_ms;
    out_ev.reserved = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        IO_STACK_LOCATION *sp = ready[i]->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (ready[i]->AssociatedIrp.SystemBuffer && out_len >= sizeof(O1BTN_EVENT_OUT)) {
            o1btn_memcpy(ready[i]->AssociatedIrp.SystemBuffer, &out_ev, sizeof(out_ev));
            ready[i]->IoStatus.Status = STATUS_SUCCESS;
            ready[i]->IoStatus.Information = sizeof(out_ev);
        } else {
            ready[i]->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            ready[i]->IoStatus.Information = 0;
        }
        IofCompleteRequest(ready[i], IO_KEYBOARD_INCREMENT);
    }
    return n;
}

/* ---------- Polling Worker Thread (SPMI CH1 -> Debouncer -> HID Reports) ---------- */

static void o1btn_worker(PVOID ctx)
{
    O1BTN_EXT *ext = (O1BTN_EXT *)ctx;
    o1btn_load_reg_params(ext);

    ext->SpmiVa = (volatile uint8_t *)MmMapIoSpace((LONGLONG)O1BTN_SPMI_PHYS, O1BTN_SPMI_SIZE, 0);
    o1btn_log_str(ext, "o1btn (" O1BTN_TAG_STR " v1.0.0.4) start spmi_va=");
    o1btn_log_hex(ext, (uint64_t)(ULONG_PTR)ext->SpmiVa, 16);
    o1btn_log_str(ext, " pwr_mode=");
    o1btn_log_dec(ext, (int64_t)ext->Logic.pwr_mode);
    o1btn_log_str(ext, " mutex=");
    o1btn_log_dec(ext, ext->SpmiFfaEvent ? 1 : 0);
    o1btn_log_str(ext, "\r\n");

    if (ext->SpmiVa) {
        uint8_t stat3 = 0u;
        O1BtnSpmiStatus rc = o1btn_spmi_read_synced(ext, O1BTN_PMIC_REG_PCTRL_STATUS3, &stat3, 1u);
        if (rc == O1BTN_SPMI_OK) {
            ext->SpmiReady = 1u;
            ext->LastStatus3 = stat3;
            ext->SpmiReadOkCnt++;

            /* Optional read-only RTC epoch snapshot (< 0x2000) */
            uint8_t rtc4[4] = { 0, 0, 0, 0 };
            if (o1btn_spmi_read_synced(ext, O1BTN_PMIC_REG_RTC_TIME_0, rtc4, 4u) == O1BTN_SPMI_OK) {
                ext->PmicRtcEpoch = (uint32_t)rtc4[0] | ((uint32_t)rtc4[1] << 8) |
                                    ((uint32_t)rtc4[2] << 16) | ((uint32_t)rtc4[3] << 24);
            }

            /* Seed initial state so boot-held keys are safely suppressed until released */
            O1BTN_HID_REPORT dummy[O1BTN_MAX_EVENTS_PER_TICK];
            (void)o1btn_logic_step(&ext->Logic, stat3, ext->Logic.poll_interval_ms,
                                   dummy, &ext->LastRawMask, &ext->LastChgDet);

            o1btn_log_str(ext, "SPMI_CH1 OK stat3=");
            o1btn_log_hex(ext, stat3, 2);
            o1btn_log_str(ext, " chg=");
            o1btn_log_dec(ext, ext->LastChgDet);
            o1btn_log_str(ext, " rtc=");
            o1btn_log_dec(ext, (int64_t)ext->PmicRtcEpoch);
            o1btn_log_str(ext, "\r\n");
        } else {
            ext->SpmiReadErrCnt++;
            o1btn_log_str(ext, "SPMI_CH1 probe err=");
            o1btn_log_dec(ext, (int64_t)rc);
            o1btn_log_str(ext, "\r\n");
        }
    }
    o1btn_log_flush(ext);

    uint32_t logged_ev = 0u;
    uint32_t mutex_retry_ticks = 0u;
    uint32_t last_slide_seq = ext->Logic.slide_event_seq;
    while (!__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) {
        uint32_t poll_ms = ext->Logic.poll_interval_ms;
        if (poll_ms < 10u || poll_ms > 100u) poll_ms = O1BTN_DEFAULT_POLL_MS;

        /* Lazy O1SpmiFfaSync acquisition once \BaseNamedObjects exists after early boot */
        if (!ext->SpmiFfaEvent && (++mutex_retry_ticks >= 100u)) {
            mutex_retry_ticks = 0u;
            UNICODE_STRING ev_name;
            RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
            ext->SpmiFfaEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SpmiFfaEventHandle);
            if (ext->SpmiFfaEvent) {
                o1btn_log_str(ext, "SPMI_MUTEX_OK O1SpmiFfaSync acquired\r\n");
                o1btn_log_flush(ext);
            }
        }

        if (ext->SpmiVa) {
            uint8_t stat3 = 0u;
            O1BtnSpmiStatus rc = o1btn_spmi_read_synced(ext, O1BTN_PMIC_REG_PCTRL_STATUS3, &stat3, 1u);
            if (rc == O1BTN_SPMI_OK) {
                ext->SpmiReady = 1u;
                ext->LastStatus3 = stat3;
                ext->SpmiReadOkCnt++;

                O1BTN_HID_REPORT reps[O1BTN_MAX_EVENTS_PER_TICK];
                uint32_t nrep = o1btn_logic_step(&ext->Logic, stat3, poll_ms, reps,
                                                 &ext->LastRawMask, &ext->LastChgDet);
                for (uint32_t i = 0u; i < nrep; ++i) {
                    o1btn_deliver_report(ext, &reps[i]);
                    if (logged_ev < 64u) {
                        o1btn_log_str(ext, "HID_EV#"); o1btn_log_dec(ext, (int64_t)logged_ev);
                        o1btn_log_str(ext, " id="); o1btn_log_dec(ext, reps[i].bytes[0]);
                        o1btn_log_str(ext, " b1="); o1btn_log_hex(ext, reps[i].bytes[1], 2);
                        if (reps[i].len >= 4u) {
                            o1btn_log_str(ext, " k0="); o1btn_log_hex(ext, reps[i].bytes[3], 2);
                        }
                        o1btn_log_str(ext, " s3="); o1btn_log_hex(ext, stat3, 2);
                        o1btn_log_str(ext, "\r\n");
                        logged_ev++;
                        o1btn_log_flush(ext);
                    }
                }
                if (ext->Logic.slide_event_seq != last_slide_seq) {
                    last_slide_seq = ext->Logic.slide_event_seq;
                    uint32_t woken = o1btn_notify_waiters(ext, O1BTN_EVENT_SLIDE_SHUTDOWN,
                                                          last_slide_seq, ext->Logic.pwr_hold_ms);
                    if (logged_ev < 64u) {
                        o1btn_log_str(ext, "PWR_LONG_SLIDE seq="); o1btn_log_dec(ext, (int64_t)last_slide_seq);
                        o1btn_log_str(ext, " woken="); o1btn_log_dec(ext, (int64_t)woken);
                        o1btn_log_str(ext, " s3="); o1btn_log_hex(ext, stat3, 2);
                        o1btn_log_str(ext, "\r\n");
                        logged_ev++;
                        o1btn_log_flush(ext);
                    }
                }
            } else {
                ext->SpmiReadErrCnt++;
            }
        }
        o1btn_sleep_ms(poll_ms);
    }

    /* Cleanly release any latched keys before worker exits */
    if (ext->Logic.prev_consumer_bits != 0u) {
        O1BTN_HID_REPORT rel; o1btn_memzero(&rel, sizeof(rel));
        rel.len = O1BTN_HID_INPUT_REPORT_BYTES; rel.bytes[0] = O1BTN_HID_REPORT_ID_CONSUMER;
        o1btn_deliver_report(ext, &rel);
        ext->Logic.prev_consumer_bits = 0u;
    }
    if (ext->Logic.prev_sys_bits != 0u) {
        O1BTN_HID_REPORT rel; o1btn_memzero(&rel, sizeof(rel));
        rel.len = O1BTN_HID_INPUT_REPORT_BYTES; rel.bytes[0] = O1BTN_HID_REPORT_ID_SYSTEM;
        o1btn_deliver_report(ext, &rel);
        ext->Logic.prev_sys_bits = 0u;
    }
    if (ext->Logic.kbd_release_ticks > 0u) {
        O1BTN_HID_REPORT rel; o1btn_memzero(&rel, sizeof(rel));
        rel.len = O1BTN_HID_KBD_REPORT_BYTES; rel.bytes[0] = O1BTN_HID_REPORT_ID_KEYBOARD;
        o1btn_deliver_report(ext, &rel);
        ext->Logic.kbd_release_ticks = 0u;
    }

    if (ext->SpmiVa) {
        MmUnmapIoSpace((PVOID)ext->SpmiVa, O1BTN_SPMI_SIZE);
        ext->SpmiVa = NULL;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------- WDM / HIDClass Dispatch Routines ---------- */

static void o1btn_skip_and_pass(IRP *irp)
{
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS o1btn_pass_through(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    o1btn_skip_and_pass(irp);
    return IofCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS o1btn_dispatch_power(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    o1btn_skip_and_pass(irp);
    return PoCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS o1btn_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx)
{
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return (NTSTATUS)0xC0000016; /* STATUS_MORE_PROCESSING_REQUIRED */
}

static NTSTATUS o1btn_forward_sync(DEVICE_OBJECT *lower, IRP *irp)
{
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1btn_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0u;
    nxt->CompletionRoutine = o1btn_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void o1btn_stop_worker(O1BTN_EXT *ext)
{
    __atomic_store_n(&ext->StopFlag, 1, __ATOMIC_RELEASE);
    if (ext->WorkerThreadObj) {
        KeWaitForSingleObject(ext->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(ext->WorkerThreadObj);
        ext->WorkerThreadObj = NULL;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    IRP *to_cancel[O1BTN_PENDING_IRP_MAX + O1BTN_WAIT_IRP_MAX];
    uint32_t n = 0;
    for (uint32_t i = 0; i < ext->PendingCount; ++i) {
        IRP *irp = ext->PendingIrps[i];
        if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            to_cancel[n++] = irp;
        }
    }
    ext->PendingCount = 0;
    for (uint32_t i = 0; i < ext->WaitCount; ++i) {
        IRP *irp = ext->WaitIrps[i];
        if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            to_cancel[n++] = irp;
        }
    }
    ext->WaitCount = 0;
    KeReleaseSpinLock(&ext->Lock, irql);
    for (uint32_t i = 0; i < n; ++i) {
        to_cancel[i]->IoStatus.Status = STATUS_CANCELLED;
        to_cancel[i]->IoStatus.Information = 0;
        IofCompleteRequest(to_cancel[i], IO_NO_INCREMENT);
    }
}

static NTSTATUS o1btn_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1BTN_EXT *ext = (O1BTN_EXT *)hde->MiniDeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1btn_forward_sync(hde->NextDeviceObject, irp);
        if (NT_SUCCESS(st) && !ext->WorkerThreadObj) {
            __atomic_store_n(&ext->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            st = PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, o1btn_worker, ext);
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
        o1btn_stop_worker(ext);
        if (minor == IRP_MN_REMOVE_DEVICE) {
            if (g_ActiveExt == ext) g_ActiveExt = NULL;
            if (ext->SpmiFfaEventHandle) {
                ZwClose(ext->SpmiFfaEventHandle);
                ext->SpmiFfaEventHandle = NULL;
                ext->SpmiFfaEvent = NULL;
            }
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1btn_pass_through(dev, irp);
    }
    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        return o1btn_pass_through(dev, irp);
    }
    return o1btn_pass_through(dev, irp);
}

static NTSTATUS o1btn_dispatch_internal_ioctl(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1BTN_EXT *ext = (O1BTN_EXT *)hde->MiniDeviceExtension;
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
            o1btn_memzero(&hd, sizeof(hd));
            hd.bLength = sizeof(HID_DESCRIPTOR);
            hd.bDescriptorType = 0x21u;
            hd.bcdHID = 0x0111u;
            hd.bCountry = 0u;
            hd.bNumDescriptors = 1u;
            hd.DescriptorList[0].bReportType = 0x22u;
            hd.DescriptorList[0].wReportLength = (USHORT)sizeof(g_o1btn_report_desc);
            o1btn_memcpy(irp->UserBuffer, &hd, sizeof(hd));
            info = sizeof(hd);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        __atomic_fetch_add(&ext->HidRdescCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < sizeof(g_o1btn_report_desc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1btn_memcpy(irp->UserBuffer, g_o1btn_report_desc, sizeof(g_o1btn_report_desc));
            info = sizeof(g_o1btn_report_desc);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (!irp->UserBuffer || out_len < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DEVICE_ATTRIBUTES attr;
            o1btn_memzero(&attr, sizeof(attr));
            attr.Size = sizeof(attr);
            attr.VendorID = O1BTN_HID_VID;
            attr.ProductID = O1BTN_HID_PID;
            attr.VersionNumber = O1BTN_HID_VER;
            o1btn_memcpy(irp->UserBuffer, &attr, sizeof(attr));
            info = sizeof(attr);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_STRING: {
        ULONG sid = (ULONG)((ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFu);
        const WCHAR *ws = O1BTN_PROD_WSTR;
        if (sid == HID_STRING_ID_IMANUFACTURER) ws = L"Xiaomi / XRING O1 WoA";
        else if (sid == HID_STRING_ID_IPRODUCT) ws = O1BTN_PROD_WSTR;
        else if (sid == HID_STRING_ID_ISERIALNUMBER) ws = O1BTN_SERIAL_WSTR;
        size_t wlen = 0;
        while (ws[wlen]) ++wlen;
        size_t bytes = (wlen + 1u) * sizeof(WCHAR);
        if (!irp->UserBuffer || out_len < bytes) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1btn_memcpy(irp->UserBuffer, ws, bytes);
            info = bytes;
            st = STATUS_SUCCESS;
        }
        break;
    }

    case IOCTL_HID_GET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (pkt && pkt->reportBuffer && pkt->reportBufferLen >= O1BTN_HID_FEATURE_REPORT_BYTES &&
            pkt->reportId == O1BTN_HID_REPORT_ID_FEATURE) {
            pkt->reportBuffer[0] = O1BTN_HID_REPORT_ID_FEATURE;
            pkt->reportBuffer[1] = (UCHAR)O1BTN_TARGET_ID;
            pkt->reportBuffer[2] = (UCHAR)ext->Logic.pwr_mode;
            pkt->reportBuffer[3] = ext->LastStatus3;
            pkt->reportBuffer[4] = ext->Logic.stable_mask;
            pkt->reportBuffer[5] = ext->LastChgDet;
            pkt->reportBuffer[6] = (UCHAR)ext->SpmiReady;
            pkt->reportBuffer[7] = 0u;
            info = O1BTN_HID_FEATURE_REPORT_BYTES;
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }

    case IOCTL_HID_SET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)irp->UserBuffer;
        if (pkt && pkt->reportBuffer && pkt->reportBufferLen >= 3u &&
            pkt->reportId == O1BTN_HID_REPORT_ID_FEATURE) {
            uint8_t mode = pkt->reportBuffer[2];
            if (mode <= O1BTN_PWR_MODE_DISABLED) {
                ext->Logic.pwr_mode = mode;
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
        if (!irp->UserBuffer || out_len < O1BTN_HID_INPUT_REPORT_BYTES) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        if (ext->RingCount > 0) {
            O1BTN_HID_REPORT r = ext->ReportRing[ext->RingHead];
            if (out_len < r.len) {
                KeReleaseSpinLock(&ext->Lock, irql);
                st = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            o1btn_memcpy(irp->UserBuffer, r.bytes, r.len);
            ext->RingHead = (ext->RingHead + 1u) % O1BTN_REPORT_Q_SIZE;
            ext->RingCount--;
            KeReleaseSpinLock(&ext->Lock, irql);
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
            info = r.len;
            st = STATUS_SUCCESS;
            break;
        }
        if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE) || ext->PendingCount >= O1BTN_PENDING_IRP_MAX) {
            KeReleaseSpinLock(&ext->Lock, irql);
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        sp->Control |= 0x01u;
        __atomic_store_n(&irp->CancelRoutine, o1btn_cancel_read_irp, __ATOMIC_RELEASE);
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

/* ---------- Sideband Control Device Object (\Device\O1Btn) Dispatch ---------- */

static NTSTATUS o1btn_cdo_create_close(DEVICE_OBJECT *dev, IRP *irp)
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

static NTSTATUS o1btn_cdo_device_control(DEVICE_OBJECT *dev, IRP *irp)
{
    if (dev != g_ControlDevObj) {
        return g_HidDeviceCtrl ? g_HidDeviceCtrl(dev, irp) : STATUS_INVALID_DEVICE_REQUEST;
    }

    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = irp->AssociatedIrp.SystemBuffer;
    O1BTN_EXT *ext = g_ActiveExt;

    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    if (!ext) {
        st = STATUS_INSUFFICIENT_RESOURCES;
    } else if (code == IOCTL_O1BTN_GET_STATUS) {
        if (!buf || out_len < sizeof(O1BTN_STATUS_INFO)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1BTN_STATUS_INFO *s = (O1BTN_STATUS_INFO *)buf;
            o1btn_memzero(s, sizeof(*s));
            s->abi_version            = O1BTN_ABI_VERSION;
            s->target_id              = O1BTN_TARGET_ID;
            s->spmi_ready             = ext->SpmiReady;
            s->spmi_mutex_ready       = ext->SpmiFfaEvent ? 1u : 0u;
            s->pwr_mode               = ext->Logic.pwr_mode;
            s->poll_interval_ms       = ext->Logic.poll_interval_ms;
            s->long_press_ms          = ext->Logic.long_press_ms;
            s->chord_mute_enable      = ext->Logic.chord_mute_enable;
            s->last_status3           = ext->LastStatus3;
            s->raw_key_mask           = ext->LastRawMask;
            s->stable_key_mask        = ext->Logic.stable_mask;
            s->chg_det                = ext->LastChgDet;
            s->pmic_rtc_epoch         = ext->PmicRtcEpoch;
            s->spmi_read_ok_cnt       = ext->SpmiReadOkCnt;
            s->spmi_read_err_cnt      = ext->SpmiReadErrCnt;
            s->glitch_reject_cnt      = ext->Logic.glitch_reject_cnt;
            s->vol_up_press_cnt       = ext->Logic.vol_up_press_cnt;
            s->vol_dn_press_cnt       = ext->Logic.vol_dn_press_cnt;
            s->mute_chord_cnt         = ext->Logic.mute_chord_cnt;
            s->pwr_short_cnt          = ext->Logic.pwr_short_cnt;
            s->pwr_long_cnt           = ext->Logic.pwr_long_cnt;
            s->pwr_stuck_suppressed_cnt = ext->Logic.pwr_stuck_suppressed_cnt;
            s->hid_desc_cnt           = __atomic_load_n(&ext->HidDescCnt, __ATOMIC_RELAXED);
            s->hid_rdesc_cnt          = __atomic_load_n(&ext->HidRdescCnt, __ATOMIC_RELAXED);
            s->hid_read_irp_cnt       = __atomic_load_n(&ext->HidReadIrpCnt, __ATOMIC_RELAXED);
            s->hid_deliver_cnt        = __atomic_load_n(&ext->HidDeliverCnt, __ATOMIC_RELAXED);
            s->hid_queue_cnt          = __atomic_load_n(&ext->HidQueueCnt, __ATOMIC_RELAXED);
            s->inject_cnt             = __atomic_load_n(&ext->InjectCnt, __ATOMIC_RELAXED);
            info = sizeof(*s);
            st = STATUS_SUCCESS;
        }
    } else if (code == IOCTL_O1BTN_SET_CONFIG) {
        if (!buf || in_len < sizeof(O1BTN_CONFIG_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            const O1BTN_CONFIG_REQ *cfg = (const O1BTN_CONFIG_REQ *)buf;
            if (cfg->flags & O1BTN_CFG_FLAG_PWR_MODE) {
                if (cfg->pwr_mode <= O1BTN_PWR_MODE_DISABLED) ext->Logic.pwr_mode = cfg->pwr_mode;
            }
            if (cfg->flags & O1BTN_CFG_FLAG_POLL_MS) {
                uint32_t p = cfg->poll_interval_ms;
                if (p < 10u) p = 10u;
                if (p > 100u) p = 100u;
                ext->Logic.poll_interval_ms = p;
            }
            if (cfg->flags & O1BTN_CFG_FLAG_LONG_MS) {
                uint32_t lp = cfg->long_press_ms;
                if (lp < 600u) lp = 600u;
                if (lp > 3500u) lp = 3500u;
                ext->Logic.long_press_ms = lp;
            }
            if (cfg->flags & O1BTN_CFG_FLAG_CHORD_MUTE) {
                ext->Logic.chord_mute_enable = cfg->chord_mute_enable ? 1u : 0u;
            }
            st = STATUS_SUCCESS;
        }
    } else if (code == IOCTL_O1BTN_INJECT_KEY) {
        if (!buf || in_len < sizeof(O1BTN_INJECT_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            const O1BTN_INJECT_REQ *req = (const O1BTN_INJECT_REQ *)buf;
            O1BTN_HID_REPORT p_rep, r_rep;
            int rc = o1btn_build_inject_reports(ext->Logic.pwr_mode, req, &p_rep, &r_rep);
            if (rc == 0) {
                uint32_t hold = req->hold_ms;
                if (hold < 20u) hold = 20u;
                if (hold > 300u) hold = 300u;
                o1btn_deliver_report(ext, &p_rep);
                o1btn_sleep_ms(hold);
                o1btn_deliver_report(ext, &r_rep);
                __atomic_fetch_add(&ext->InjectCnt, 1u, __ATOMIC_RELAXED);
                st = STATUS_SUCCESS;
            } else if (rc == -2) {
                st = STATUS_ACCESS_DENIED;
            } else {
                st = STATUS_INVALID_PARAMETER;
            }
        }
    } else if (code == IOCTL_O1BTN_RESET_COUNTERS) {
        ext->Logic.glitch_reject_cnt = 0u;
        ext->Logic.vol_up_press_cnt  = 0u;
        ext->Logic.vol_dn_press_cnt  = 0u;
        ext->Logic.mute_chord_cnt    = 0u;
        ext->Logic.pwr_short_cnt     = 0u;
        ext->Logic.pwr_long_cnt      = 0u;
        ext->Logic.pwr_stuck_suppressed_cnt = 0u;
        st = STATUS_SUCCESS;
    } else if (code == IOCTL_O1BTN_WAIT_EVENT) {
        if (!buf || out_len < sizeof(O1BTN_EVENT_OUT)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
            if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE) || ext->WaitCount >= O1BTN_WAIT_IRP_MAX) {
                KeReleaseSpinLock(&ext->Lock, irql);
                st = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                sp->Control |= 0x01u;
                __atomic_store_n(&irp->CancelRoutine, o1btn_cancel_wait_irp, __ATOMIC_RELEASE);
                if (irp->Cancel) {
                    if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
                        KeReleaseSpinLock(&ext->Lock, irql);
                        st = STATUS_CANCELLED;
                    } else {
                        ext->WaitIrps[ext->WaitCount++] = irp;
                        KeReleaseSpinLock(&ext->Lock, irql);
                        return STATUS_PENDING;
                    }
                } else {
                    ext->WaitIrps[ext->WaitCount++] = irp;
                    KeReleaseSpinLock(&ext->Lock, irql);
                    return STATUS_PENDING;
                }
            }
        }
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS o1btn_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *fdo)
{
    (void)drv;
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)fdo->DeviceExtension;
    O1BTN_EXT *ext = (O1BTN_EXT *)hde->MiniDeviceExtension;
    o1btn_memzero(ext, sizeof(*ext));
    KeInitializeSpinLock(&ext->Lock);
    ext->Fdo = fdo;
    ext->LowerDevice = hde->NextDeviceObject;
    o1btn_logic_init(&ext->Logic);

    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->SpmiFfaEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SpmiFfaEventHandle);

    g_ActiveExt = ext;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    fdo->Flags |= DO_POWER_PAGABLE;
    return STATUS_SUCCESS;
}

static void o1btn_driver_unload(DRIVER_OBJECT *drv)
{
    if (g_SymLinkCreated) {
        UNICODE_STRING sym;
        RtlInitUnicodeString(&sym, L"\\DosDevices\\O1Btn");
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
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = o1btn_pass_through;
    }
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = o1btn_dispatch_internal_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = o1btn_dispatch_pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = o1btn_dispatch_power;
    DriverObject->DriverExtension->AddDevice                    = o1btn_add_device;

    HID_MINIDRIVER_REGISTRATION reg;
    o1btn_memzero(&reg, sizeof(reg));
    reg.Revision = 1u;
    reg.DriverObject = DriverObject;
    reg.RegistryPath = RegistryPath;
    reg.DeviceExtensionSize = (ULONG)sizeof(O1BTN_EXT);
    reg.DevicesArePolled = 0;

    NTSTATUS st = HidRegisterMinidriver(&reg);
    if (!NT_SUCCESS(st)) return st;

    /* Wrap hidclass dispatch entries to coexist cleanly with standalone \Device\O1Btn CDO */
    g_HidCreate     = DriverObject->MajorFunction[IRP_MJ_CREATE];
    g_HidClose      = DriverObject->MajorFunction[IRP_MJ_CLOSE];
    g_HidCleanup    = DriverObject->MajorFunction[IRP_MJ_CLEANUP];
    g_HidDeviceCtrl = DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL];
    g_HidUnload     = DriverObject->DriverUnload;

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = o1btn_cdo_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = o1btn_cdo_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = o1btn_cdo_create_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = o1btn_cdo_device_control;
    DriverObject->DriverUnload                         = o1btn_driver_unload;

    UNICODE_STRING dev_name, sym_name;
    RtlInitUnicodeString(&dev_name, L"\\Device\\O1Btn");
    RtlInitUnicodeString(&sym_name, L"\\DosDevices\\O1Btn");
    if (NT_SUCCESS(IoCreateDevice(DriverObject, 0u, &dev_name, FILE_DEVICE_UNKNOWN, 0u, 0, &g_ControlDevObj))) {
        g_ControlDevObj->Flags |= DO_BUFFERED_IO;
        if (NT_SUCCESS(IoCreateSymbolicLink(&sym_name, &dev_name))) {
            g_SymLinkCreated = 1;
        }
        g_ControlDevObj->Flags &= ~DO_DEVICE_INITIALIZING;
    }

    return STATUS_SUCCESS;
}

#endif /* !O1BTN_HOST_TEST */
