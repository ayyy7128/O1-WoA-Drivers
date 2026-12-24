/*
 * o1btn.sys - Xiaomi Pad 7S Pro (violin / O81A, XRING O1) Physical Buttons HID Minidriver
 *
 * Hardware verified against live FDT (/soc/spmi@E0001000/pmic@f) & Stage-2A O1PmicKeyDxe:
 *   - ACPI: Device (BTN0) _HID = "XRNG0B01", _CRS = Memory32Fixed(0xE0001000, 0x1000)
 *   - Hardware: Non-secure SPMI Channel 1 @ 0xE0001000 (DATA0=+0x1A0, ENTRY=+0x1B0)
 *   - PMIC Slave ID 0x0F, Register TOP_REG_PCTRL_STATUS3 = 0x0E04 (< 0x2000, NS-safe, 0 traps)
 *   - Idle reading: 0x39; active-LOW bits [5:3]:
 *       Bit 3 (0x08): Volume Down -> Consumer Control Usage 0xEA (Volume Decrement)
 *       Bit 4 (0x10): Volume Up   -> Consumer Control Usage 0xE9 (Volume Increment)
 *       Bit 5 (0x20): Power Key   -> System Control Usage 0x81 (System Power Down)
 *   - Concurrency: Synchronized via shared \BaseNamedObjects\O1SpmiFfaSync event
 *                  (matches o1touch.sys and o1pogo.sys).
 *   - Diagnostics: Write-through log -> C:\Windows\O1Drivers\o1btn.log
 */

#include <stddef.h>
#include <stdint.h>

/* ---------- Hardware Constants (PMIC SID 0xF, TOP_REG_PCTRL_STATUS3 = 0x0E04) ---------- */

#define O1_SPMI_PHYS            0xE0001000ULL
#define SPMI_VERSION_OFF        0x000u
#define SPMI_CH1_DATA           0x1A0u
#define SPMI_CH1_ENTRY          0x1B0u
#define SPMI_SID                0x0Fu
#define SPMI_EXT_READL          0x38u
#define SPMI_END                (1u << 29)
#define SPMI_ERR                (1u << 30)

#define PMIC_REG_PCTRL_STATUS3  0x0E04u
#define PMIC_BIT_VOL_DOWN       (1u << 3) /* 0x08, active-LOW */
#define PMIC_BIT_VOL_UP         (1u << 4) /* 0x10, active-LOW */
#define PMIC_BIT_POWER          (1u << 5) /* 0x20, active-LOW */
#define PMIC_KEY_BITS_ALL       (PMIC_BIT_VOL_DOWN | PMIC_BIT_VOL_UP | PMIC_BIT_POWER)

/* ---------- HID Report IDs & Sizes ---------- */

#define BTN_RID_CONSUMER        0x01u
#define BTN_RID_SYSCTRL         0x02u
#define BTN_REPORT_LEN          2u

#define BTN_CONSUMER_VOL_UP     (1u << 0) /* Usage 0xE9: Volume Increment */
#define BTN_CONSUMER_VOL_DOWN   (1u << 1) /* Usage 0xEA: Volume Decrement */

#define BTN_SYSCTRL_POWER_DOWN  (1u << 0) /* Usage 0x81: System Power Down */
#define BTN_SYSCTRL_SLEEP       (1u << 1) /* Usage 0x82: System Sleep */
#define BTN_SYSCTRL_WAKE        (1u << 2) /* Usage 0x83: System Wake Up */

#define BTN_IDX_VOL_UP          0u
#define BTN_IDX_VOL_DOWN        1u
#define BTN_IDX_POWER           2u
#define BTN_COUNT               3u

#define BTN_POLL_MS             20u
#define BTN_DEBOUNCE_TICKS      2u /* 40 ms stable press/release debounce */

static void btn_memzero(void *dst, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

#ifndef O1BTN_HOST_TEST
static void btn_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}
#endif

/* ---------- Standard 2-TLC HID Report Descriptor (Windows Inbox Consumer + System Control) ---------- */
/*
 * TLC 1: Consumer Control (Usage Page 0x0C, Usage 0x01, Report ID 1, 2B input):
 *   Byte 0: Report ID = 0x01
 *   Byte 1: bit0 = Volume Increment (0xE9), bit1 = Volume Decrement (0xEA), bits[7:2] = const pad
 *
 * TLC 2: System Control (Usage Page 0x01, Usage 0x80, Report ID 2, 2B input):
 *   Byte 0: Report ID = 0x02
 *   Byte 1: bit0 = System Power Down (0x81), bit1 = System Sleep (0x82), bit2 = System Wake Up (0x83),
 *           bits[7:3] = const pad
 */
static const uint8_t g_o1btn_report_desc[] = {
    /* --- TLC 1: Consumer Control (Report ID 1) --- */
    0x05, 0x0C,               /* Usage Page (Consumer) */
    0x09, 0x01,               /* Usage (Consumer Control) */
    0xA1, 0x01,               /* Collection (Application) */
    0x85, BTN_RID_CONSUMER,   /*   Report ID (1) */
    0x15, 0x00,               /*   Logical Minimum (0) */
    0x25, 0x01,               /*   Logical Maximum (1) */
    0x75, 0x01,               /*   Report Size (1) */
    0x95, 0x02,               /*   Report Count (2) */
    0x09, 0xE9,               /*   Usage (Volume Increment) */
    0x09, 0xEA,               /*   Usage (Volume Decrement) */
    0x81, 0x02,               /*   Input (Data,Var,Abs) */
    0x75, 0x06,               /*   Report Size (6) */
    0x95, 0x01,               /*   Report Count (1) */
    0x81, 0x03,               /*   Input (Const,Var,Abs) */
    0xC0,                     /* End Collection */

    /* --- TLC 2: System Control (Report ID 2) --- */
    0x05, 0x01,               /* Usage Page (Generic Desktop) */
    0x09, 0x80,               /* Usage (System Control) */
    0xA1, 0x01,               /* Collection (Application) */
    0x85, BTN_RID_SYSCTRL,    /*   Report ID (2) */
    0x15, 0x00,               /*   Logical Minimum (0) */
    0x25, 0x01,               /*   Logical Maximum (1) */
    0x75, 0x01,               /*   Report Size (1) */
    0x95, 0x03,               /*   Report Count (3) */
    0x09, 0x81,               /*   Usage (System Power Down) */
    0x09, 0x82,               /*   Usage (System Sleep) */
    0x09, 0x83,               /*   Usage (System Wake Up) */
    0x81, 0x02,               /*   Input (Data,Var,Abs) */
    0x75, 0x05,               /*   Report Size (5) */
    0x95, 0x01,               /*   Report Count (1) */
    0x81, 0x03,               /*   Input (Const,Var,Abs) */
    0xC0,                     /* End Collection */
};

/* ---------- Pure Host-Testable Button Debounce & HID Report Builder ---------- */

typedef struct _BTN_REPORT {
    uint8_t len;
    uint8_t data[BTN_REPORT_LEN];
} BTN_REPORT;

typedef struct _BTN_STATE {
    uint8_t initialized;
    uint8_t stable[BTN_COUNT];
    uint8_t cand[BTN_COUNT];
    uint8_t cand_ticks[BTN_COUNT];
    uint8_t ignore_until_rel[BTN_COUNT];
    uint8_t last_consumer_mask;
    uint8_t last_sysctrl_mask;
} BTN_STATE;

typedef struct _BTN_STEP_OUT {
    uint32_t   report_count;
    BTN_REPORT reports[2];
    uint8_t    changed_mask; /* bit0=VolUp, bit1=VolDown, bit2=Power */
} BTN_STEP_OUT;

static uint8_t btn_decode_pmic_active_low(uint8_t raw_status3)
{
    /* Active-LOW: bit=0 means physically pressed */
    uint8_t pressed = (uint8_t)((~raw_status3) & PMIC_KEY_BITS_ALL);
    uint8_t mask = 0u;
    if (pressed & PMIC_BIT_VOL_UP)   mask |= (1u << BTN_IDX_VOL_UP);
    if (pressed & PMIC_BIT_VOL_DOWN) mask |= (1u << BTN_IDX_VOL_DOWN);
    if (pressed & PMIC_BIT_POWER)    mask |= (1u << BTN_IDX_POWER);
    return mask;
}

static void btn_state_init(BTN_STATE *st, uint8_t initial_raw_status3)
{
    btn_memzero(st, sizeof(*st));
    st->initialized = 1u;
    uint8_t held = btn_decode_pmic_active_low(initial_raw_status3);
    for (uint32_t i = 0; i < BTN_COUNT; ++i) {
        if (held & (1u << i)) {
            /* Ignore any button already held at driver startup until released once */
            st->ignore_until_rel[i] = 1u;
        }
    }
}

static void btn_state_step(BTN_STATE *st, uint8_t raw_status3, BTN_STEP_OUT *out)
{
    btn_memzero(out, sizeof(*out));
    if (!st->initialized) {
        btn_state_init(st, raw_status3);
        return;
    }

    uint8_t raw_mask = btn_decode_pmic_active_low(raw_status3);
    for (uint32_t i = 0; i < BTN_COUNT; ++i) {
        uint8_t down = (raw_mask & (1u << i)) ? 1u : 0u;
        if (st->ignore_until_rel[i]) {
            if (!down) {
                st->ignore_until_rel[i] = 0u;
                st->cand[i] = 0u;
                st->cand_ticks[i] = 0u;
            }
            continue;
        }
        if (down == st->stable[i]) {
            st->cand[i] = down;
            st->cand_ticks[i] = 0u;
            continue;
        }
        if (down == st->cand[i]) {
            if (st->cand_ticks[i] < 255u) st->cand_ticks[i]++;
        } else {
            st->cand[i] = down;
            st->cand_ticks[i] = 1u;
        }
        if (st->cand_ticks[i] >= BTN_DEBOUNCE_TICKS) {
            st->stable[i] = down;
            st->cand_ticks[i] = 0u;
            out->changed_mask |= (uint8_t)(1u << i);
        }
    }

    uint8_t cons_mask = 0u;
    if (st->stable[BTN_IDX_VOL_UP])   cons_mask |= BTN_CONSUMER_VOL_UP;
    if (st->stable[BTN_IDX_VOL_DOWN]) cons_mask |= BTN_CONSUMER_VOL_DOWN;

    uint8_t sys_mask = 0u;
    if (st->stable[BTN_IDX_POWER])    sys_mask |= BTN_SYSCTRL_POWER_DOWN;

    if (cons_mask != st->last_consumer_mask) {
        st->last_consumer_mask = cons_mask;
        BTN_REPORT *r = &out->reports[out->report_count++];
        r->len = BTN_REPORT_LEN;
        r->data[0] = BTN_RID_CONSUMER;
        r->data[1] = cons_mask;
    }
    if (sys_mask != st->last_sysctrl_mask) {
        st->last_sysctrl_mask = sys_mask;
        BTN_REPORT *r = &out->reports[out->report_count++];
        r->len = BTN_REPORT_LEN;
        r->data[0] = BTN_RID_SYSCTRL;
        r->data[1] = sys_mask;
    }
}

static void btn_state_release_all(BTN_STATE *st, BTN_STEP_OUT *out)
{
    btn_memzero(out, sizeof(*out));
    for (uint32_t i = 0; i < BTN_COUNT; ++i) {
        st->stable[i] = 0u;
        st->cand[i] = 0u;
        st->cand_ticks[i] = 0u;
    }
    if (st->last_consumer_mask != 0u) {
        st->last_consumer_mask = 0u;
        BTN_REPORT *r = &out->reports[out->report_count++];
        r->len = BTN_REPORT_LEN;
        r->data[0] = BTN_RID_CONSUMER;
        r->data[1] = 0u;
    }
    if (st->last_sysctrl_mask != 0u) {
        st->last_sysctrl_mask = 0u;
        BTN_REPORT *r = &out->reports[out->report_count++];
        r->len = BTN_REPORT_LEN;
        r->data[0] = BTN_RID_SYSCTRL;
        r->data[1] = 0u;
    }
}

static uint32_t btn_build_spmi_read_cmd(uint8_t sid, uint16_t reg)
{
    return 0x80000000u | ((uint32_t)(sid & 0x0Fu) << 24) | ((uint32_t)reg << 8) | SPMI_EXT_READL;
}

#ifndef O1BTN_HOST_TEST

/* ---------- Minimal ARM64 WDM & HIDClass ABI (verified on Build 26100/26300) ---------- */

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
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000D)
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_NOT_SUPPORTED          ((NTSTATUS)0xC00000BB)
#define STATUS_CANCELLED              ((NTSTATUS)0xC0000120)
#define NT_SUCCESS(s)                 ((NTSTATUS)(s) >= 0)

#define IRP_MJ_INTERNAL_DEVICE_CONTROL 0x0F
#define IRP_MJ_POWER                   0x16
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

typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY;
typedef struct _UNICODE_STRING { USHORT Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length; HANDLE RootDirectory; PUNICODE_STRING ObjectName;
    ULONG Attributes; PVOID SecurityDescriptor; PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;
typedef struct _IO_STATUS_BLOCK { union { NTSTATUS Status; PVOID Pointer; }; ULONG_PTR Information; } IO_STATUS_BLOCK;
typedef struct _DISPATCHER_HEADER { UCHAR Type, Signalling, Size, Reserved; LONG SignalState; LIST_ENTRY WaitListHead; } DISPATCHER_HEADER;
typedef struct _KEVENT { DISPATCHER_HEADER Header; } KEVENT;

struct _DEVICE_OBJECT; struct _DRIVER_OBJECT; struct _IRP;
typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *, struct _DEVICE_OBJECT *);
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
typedef void (*PDRIVER_CANCEL)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *, struct _IRP *, PVOID);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject; PDRIVER_ADD_DEVICE AddDevice;
    ULONG Count; UNICODE_STRING ServiceKeyName;
} DRIVER_EXTENSION;

typedef struct _DRIVER_OBJECT {
    int16_t Type, Size; struct _DEVICE_OBJECT *DeviceObject; ULONG Flags;
    PVOID DriverStart; ULONG DriverSize; PVOID DriverSection;
    DRIVER_EXTENSION *DriverExtension; UNICODE_STRING DriverName;
    PUNICODE_STRING HardwareDatabase; PVOID FastIoDispatch; PVOID DriverInit;
    PVOID DriverStartIo; PDRIVER_UNLOAD DriverUnload;
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
} DRIVER_OBJECT;

typedef struct _DEVICE_OBJECT {
    int16_t Type; uint16_t Size; LONG ReferenceCount;
    DRIVER_OBJECT *DriverObject; struct _DEVICE_OBJECT *NextDevice, *AttachedDevice;
    struct _IRP *CurrentIrp; PVOID Timer; ULONG Flags, Characteristics;
    PVOID Vpb, DeviceExtension; ULONG DeviceType; char StackSize; UCHAR _pad[256];
} DEVICE_OBJECT;

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction, MinorFunction, Flags, Control;
    ULONG _pad0;
    union {
        struct { ULONG OutputBufferLength; ULONG _p1; ULONG InputBufferLength; ULONG _p2; ULONG IoControlCode; ULONG _p3; PVOID Type3InputBuffer; } DeviceIoControl;
        struct { PVOID Arg1, Arg2, Arg3, Arg4; } Others;
    } Parameters;
    DEVICE_OBJECT *DeviceObject; PVOID FileObject;
    PIO_COMPLETION_ROUTINE CompletionRoutine; PVOID Context;
} IO_STACK_LOCATION;

typedef struct _IRP {
    int16_t Type; uint16_t Size; ULONG _pad0; PVOID MdlAddress; ULONG Flags; ULONG _pad1;
    union { struct _IRP *MasterIrp; PVOID SystemBuffer; } AssociatedIrp;
    LIST_ENTRY ThreadListEntry; IO_STATUS_BLOCK IoStatus;
    char RequestorMode; BOOLEAN PendingReturned; char StackCount, CurrentLocation;
    BOOLEAN Cancel; KIRQL CancelIrql; char ApcEnvironment; UCHAR AllocationFlags;
    IO_STATUS_BLOCK *UserIosb; PVOID UserEvent; ULONGLONG Overlay[2];
    PDRIVER_CANCEL CancelRoutine; PVOID UserBuffer;
    union {
        struct { PVOID DriverContext[4]; PVOID Thread; char *AuxiliaryBuffer; LIST_ENTRY ListEntry; IO_STACK_LOCATION *CurrentStackLocation; PVOID OriginalFileObject; } Overlay;
    } Tail;
} IRP;

typedef struct _HID_MINIDRIVER_REGISTRATION {
    ULONG Revision; DRIVER_OBJECT *DriverObject; PUNICODE_STRING RegistryPath;
    ULONG DeviceExtensionSize; BOOLEAN DevicesArePolled; UCHAR Reserved[3];
} HID_MINIDRIVER_REGISTRATION;

typedef struct _HID_DEVICE_EXTENSION {
    DEVICE_OBJECT *PhysicalDeviceObject, *NextDeviceObject; PVOID MiniDeviceExtension;
} HID_DEVICE_EXTENSION;

#pragma pack(push, 1)
typedef struct _HID_DESCRIPTOR_ENTRY { UCHAR bReportType; USHORT wReportLength; } HID_DESCRIPTOR_ENTRY;
typedef struct _HID_DESCRIPTOR {
    UCHAR bLength, bDescriptorType; USHORT bcdHID; UCHAR bCountry, bNumDescriptors;
    HID_DESCRIPTOR_ENTRY DescriptorList[1];
} HID_DESCRIPTOR;
#pragma pack(pop)

typedef struct _HID_DEVICE_ATTRIBUTES { ULONG Size; USHORT VendorID, ProductID, VersionNumber; USHORT Reserved[11]; } HID_DEVICE_ATTRIBUTES;

__declspec(dllimport) NTSTATUS HidRegisterMinidriver(HID_MINIDRIVER_REGISTRATION *Reg);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING Dst, const WCHAR *Src);
__declspec(dllimport) PVOID    MmMapIoSpace(LONGLONG PhysAddr, size_t NumBytes, ULONG CacheType);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddr, size_t NumBytes);
__declspec(dllimport) void     KeInitializeSpinLock(ULONG_PTR *Lock);
__declspec(dllimport) KIRQL    KeAcquireSpinLockRaiseToDpc(ULONG_PTR *Lock);
__declspec(dllimport) void     KeReleaseSpinLock(ULONG_PTR *Lock, KIRQL OldIrql);
__declspec(dllimport) void     KeInitializeEvent(KEVENT *Ev, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG     KeSetEvent(KEVENT *Ev, LONG Inc, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Obj, ULONG Reason, char Mode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char Mode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) LONGLONG KeQueryPerformanceCounter(LONGLONG *Freq);
__declspec(dllimport) KEVENT  *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) void     IoReleaseCancelSpinLock(KIRQL Irql);
__declspec(dllimport) NTSTATUS IofCallDriver(DEVICE_OBJECT *Dev, IRP *Irp);
__declspec(dllimport) void     IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) void     PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) NTSTATUS PoCallDriver(DEVICE_OBJECT *Dev, IRP *Irp);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG Access, PVOID ObjAttr, HANDLE Proc, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartCtx);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG Access, PVOID ObjType, char Mode, PVOID *Obj, PVOID HandleInfo);
__declspec(dllimport) void     ObDereferenceObject(PVOID Obj);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG Access, OBJECT_ATTRIBUTES *ObjAttr, IO_STATUS_BLOCK *Iosb, LONGLONG *AllocSize, ULONG FileAttr, ULONG Share, ULONG Disp, ULONG Opts, PVOID EaBuf, ULONG EaLen);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID Apc, PVOID ApcCtx, IO_STATUS_BLOCK *Iosb, PVOID Buf, ULONG Len, LONGLONG *ByteOff, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);

#define BTN_REPORT_Q_SIZE     32u
#define BTN_PENDING_IRP_MAX   8u

typedef struct _O1_BTN_EXT {
    ULONG_PTR      Lock;
    DEVICE_OBJECT *Fdo;
    DEVICE_OBJECT *LowerDevice;
    volatile LONG  StopFlag;
    PVOID          WorkerThreadObj;

    HANDLE         SpmiFfaEventHandle;
    KEVENT        *SpmiFfaEvent;
    volatile uint32_t *SpmiRegs;

    LONGLONG       QpcFreq;
    LONGLONG       QpcStart;
    BTN_STATE      State;

    IRP           *PendingIrps[BTN_PENDING_IRP_MAX];
    uint32_t       PendingCount;
    BTN_REPORT     Ring[BTN_REPORT_Q_SIZE];
    uint32_t       RingHead;
    uint32_t       RingTail;
    uint32_t       RingCount;

    volatile uint32_t HidReadIrpCnt;
    volatile uint32_t HidDeliverCnt;
    volatile uint32_t HidQueueCnt;

    char           LogBuf[2048];
    uint32_t       LogLen;
    uint32_t       LogTotalBytes;
    uint32_t       LogTruncDone;
} O1_BTN_EXT;

/* ---------- Write-Through Diagnostic Logger -> C:\Windows\O1Drivers\o1btn.log ---------- */

static void btn_log_str(O1_BTN_EXT *ext, const char *s)
{
    if (!ext || !s) return;
    while (*s && ext->LogLen + 1u < sizeof(ext->LogBuf)) ext->LogBuf[ext->LogLen++] = *s++;
}

static void btn_log_hex(O1_BTN_EXT *ext, uint64_t v, unsigned digits)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) tmp[digits - 1u - i] = hx[(v >> (i * 4u)) & 0xFu];
    tmp[digits] = '\0';
    btn_log_str(ext, "0x");
    btn_log_str(ext, tmp);
}

static void btn_log_dec(O1_BTN_EXT *ext, int64_t v)
{
    char tmp[24];
    int p = 0;
    uint64_t u;
    if (v < 0) { btn_log_str(ext, "-"); u = (uint64_t)(-v); } else { u = (uint64_t)v; }
    if (u == 0u) tmp[p++] = '0';
    while (u > 0u && p < 22) { tmp[p++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (p > 0 && ext->LogLen + 1u < sizeof(ext->LogBuf)) ext->LogBuf[ext->LogLen++] = tmp[--p];
}

static void btn_log_flush(O1_BTN_EXT *ext)
{
    if (!ext || ext->LogLen == 0u) return;
    if (ext->LogTotalBytes >= 32768u) { ext->LogLen = 0u; return; }
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1btn.log");
    OBJECT_ATTRIBUTES oa;
    btn_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    IO_STATUS_BLOCK iosb;
    btn_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    ULONG access = ext->LogTruncDone ? 0x00100004u : 0x40100000u;
    ULONG disp   = ext->LogTruncDone ? 3u : 5u;
    if (NT_SUCCESS(ZwCreateFile(&hf, access, &oa, &iosb, NULL, 0x80u, 1u, disp, 0x22u, NULL, 0u))) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, ext->LogBuf, ext->LogLen, NULL, NULL);
        ZwClose(hf);
        ext->LogTruncDone = 1u;
        ext->LogTotalBytes += ext->LogLen;
    }
    ext->LogLen = 0u;
}

static void btn_sleep_ms(uint32_t ms)
{
    LONGLONG iv = -((LONGLONG)ms * 10000LL);
    (void)KeDelayExecutionThread(0, 0, &iv);
}

static uint64_t btn_now_ms(O1_BTN_EXT *ext)
{
    LONGLONG now = KeQueryPerformanceCounter(NULL);
    if (ext->QpcFreq <= 0) return 0;
    return (uint64_t)(((now - ext->QpcStart) * 1000LL) / ext->QpcFreq);
}

/* ---------- Shared SPMI Ch1 Non-Secure Reader (Synchronized with O1SpmiFfaSync) ---------- */

static int btn_spmi_read_reg1(O1_BTN_EXT *ext, uint16_t reg, uint8_t *val)
{
    if (!ext || !ext->SpmiRegs || !val) return -1;
    /* Hardware security red line: NEVER access PMIC regs >= 0x2000 via NS SPMI */
    if (reg >= 0x2000u) return -4;

    if (ext->SpmiFfaEvent) {
        LONGLONG to = -50000000LL; /* 5 s timeout */
        NTSTATUS wst = KeWaitForSingleObject(ext->SpmiFfaEvent, 0, 0, 0, &to);
        if (!NT_SUCCESS(wst) || wst == 0x102 /* STATUS_TIMEOUT */) return -5;
    }

    volatile uint32_t *ch_data  = ext->SpmiRegs + (SPMI_CH1_DATA / 4u);
    volatile uint32_t *ch_entry = ext->SpmiRegs + (SPMI_CH1_ENTRY / 4u);
    uint32_t cmd = btn_build_spmi_read_cmd(SPMI_SID, reg);

    __asm__ volatile("dsb st" ::: "memory");
    *ch_entry = cmd;
    __asm__ volatile("dsb sy" ::: "memory");

    int rc = -3;
    for (unsigned t = 0; t < 2000u; ++t) {
        uint32_t st = *ch_entry;
        __asm__ volatile("dsb ld" ::: "memory");
        if (st & SPMI_ERR) {
            rc = -2;
            break;
        }
        if (st & SPMI_END) {
            uint32_t v = *ch_data;
            __asm__ volatile("dsb ld" ::: "memory");
            *val = (uint8_t)(v & 0xFFu);
            rc = 0;
            break;
        }
        KeStallExecutionProcessor(5);
    }

    if (ext->SpmiFfaEvent) (void)KeSetEvent(ext->SpmiFfaEvent, 0, 0);
    return rc;
}

/* ---------- Pending HID Read-Report Queue & Delivery ---------- */

static void btn_cancel_read_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_BTN_EXT *ext = (O1_BTN_EXT *)hde->MiniDeviceExtension;
    IoReleaseCancelSpinLock(irp->CancelIrql);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    for (uint32_t i = 0; i < ext->PendingCount; ++i) {
        if (ext->PendingIrps[i] == irp) {
            for (uint32_t j = i + 1u; j < ext->PendingCount; ++j) ext->PendingIrps[j - 1u] = ext->PendingIrps[j];
            ext->PendingCount--;
            break;
        }
    }
    KeReleaseSpinLock(&ext->Lock, irql);
    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
}

static void btn_deliver_report(O1_BTN_EXT *ext, const BTN_REPORT *rep)
{
    IRP *complete_irp = NULL;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    while (ext->PendingCount > 0u) {
        IRP *cand = ext->PendingIrps[0];
        for (uint32_t j = 1u; j < ext->PendingCount; ++j) ext->PendingIrps[j - 1u] = ext->PendingIrps[j];
        ext->PendingCount--;
        if (__atomic_exchange_n(&cand->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            complete_irp = cand;
            break;
        }
    }
    if (!complete_irp) {
        if (ext->RingCount == BTN_REPORT_Q_SIZE) {
            ext->RingHead = (ext->RingHead + 1u) % BTN_REPORT_Q_SIZE;
            ext->RingCount--;
        }
        ext->Ring[ext->RingTail] = *rep;
        ext->RingTail = (ext->RingTail + 1u) % BTN_REPORT_Q_SIZE;
        ext->RingCount++;
        __atomic_fetch_add(&ext->HidQueueCnt, 1u, __ATOMIC_RELAXED);
    }
    KeReleaseSpinLock(&ext->Lock, irql);

    if (complete_irp) {
        IO_STACK_LOCATION *sp = complete_irp->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (complete_irp->UserBuffer && out_len >= rep->len) {
            btn_memcpy(complete_irp->UserBuffer, rep->data, rep->len);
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

/* ---------- Polling Worker Thread (20 ms period, 40 ms debounce) ---------- */

static void o1_btn_worker(PVOID ctx)
{
    O1_BTN_EXT *ext = (O1_BTN_EXT *)ctx;
    btn_log_str(ext, "=== o1btn v1.0.0.1 violin PMIC Physical Buttons (ACPI\\XRNG0B01) ===\r\n");
    btn_log_flush(ext);

    ext->SpmiRegs = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_SPMI_PHYS, 0x1000u, 0);
    if (!ext->SpmiRegs) {
        btn_log_str(ext, "ERR: MmMapIoSpace(0xE0001000) failed\r\n");
        btn_log_flush(ext);
        PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }

    uint32_t spmi_ver = ext->SpmiRegs[SPMI_VERSION_OFF / 4u];
    __asm__ volatile("dsb ld" ::: "memory");

    uint8_t init_raw = 0x39u;
    int init_rc = btn_spmi_read_reg1(ext, PMIC_REG_PCTRL_STATUS3, &init_raw);
    if (init_rc == 0) {
        btn_state_init(&ext->State, init_raw);
    } else {
        btn_state_init(&ext->State, 0x39u);
    }

    btn_log_str(ext, "SPMI ver="); btn_log_hex(ext, spmi_ver, 8);
    btn_log_str(ext, " init_rc="); btn_log_dec(ext, init_rc);
    btn_log_str(ext, " PCTRL_STATUS3(0x0E04)="); btn_log_hex(ext, init_raw, 2);
    btn_log_str(ext, " held_ign=(");
    btn_log_dec(ext, ext->State.ignore_until_rel[BTN_IDX_VOL_UP]); btn_log_str(ext, ",");
    btn_log_dec(ext, ext->State.ignore_until_rel[BTN_IDX_VOL_DOWN]); btn_log_str(ext, ",");
    btn_log_dec(ext, ext->State.ignore_until_rel[BTN_IDX_POWER]); btn_log_str(ext, ")\r\n");
    btn_log_flush(ext);

    uint64_t last_stat_ms = btn_now_ms(ext);
    uint32_t polls_ok = 0u, polls_err = 0u, events_cnt = 0u, logged_ev = 0u;
    uint8_t last_raw = init_raw;

    while (!__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE)) {
        uint8_t raw = 0u;
        int rc = btn_spmi_read_reg1(ext, PMIC_REG_PCTRL_STATUS3, &raw);
        if (rc == 0) {
            polls_ok++;
            last_raw = raw;
            BTN_STEP_OUT so;
            btn_state_step(&ext->State, raw, &so);
            for (uint32_t i = 0; i < so.report_count; ++i) {
                btn_deliver_report(ext, &so.reports[i]);
                events_cnt++;
            }
            if (so.changed_mask != 0u && logged_ev < 64u) {
                logged_ev++;
                btn_log_str(ext, "EVT t="); btn_log_dec(ext, (int64_t)btn_now_ms(ext));
                btn_log_str(ext, "ms raw="); btn_log_hex(ext, raw, 2);
                btn_log_str(ext, " vol+= "); btn_log_dec(ext, ext->State.stable[BTN_IDX_VOL_UP]);
                btn_log_str(ext, " vol-="); btn_log_dec(ext, ext->State.stable[BTN_IDX_VOL_DOWN]);
                btn_log_str(ext, " pwr="); btn_log_dec(ext, ext->State.stable[BTN_IDX_POWER]);
                btn_log_str(ext, "\r\n");
                btn_log_flush(ext);
            }
        } else {
            polls_err++;
        }

        uint64_t now = btn_now_ms(ext);
        if (now >= last_stat_ms + 30000ULL) {
            last_stat_ms = now;
            btn_log_str(ext, "STAT ok="); btn_log_dec(ext, (int64_t)polls_ok);
            btn_log_str(ext, " err="); btn_log_dec(ext, (int64_t)polls_err);
            btn_log_str(ext, " ev="); btn_log_dec(ext, (int64_t)events_cnt);
            btn_log_str(ext, " last="); btn_log_hex(ext, last_raw, 2);
            btn_log_str(ext, " hid=(rd="); btn_log_dec(ext, (int64_t)ext->HidReadIrpCnt);
            btn_log_str(ext, ",dlv="); btn_log_dec(ext, (int64_t)ext->HidDeliverCnt);
            btn_log_str(ext, ",q="); btn_log_dec(ext, (int64_t)ext->HidQueueCnt);
            btn_log_str(ext, ")\r\n");
            btn_log_flush(ext);
        }

        btn_sleep_ms(BTN_POLL_MS);
    }

    /* Release any latched keys on stop/removal */
    BTN_STEP_OUT rel;
    btn_state_release_all(&ext->State, &rel);
    for (uint32_t i = 0; i < rel.report_count; ++i) {
        btn_deliver_report(ext, &rel.reports[i]);
    }

    if (ext->SpmiRegs) {
        MmUnmapIoSpace((PVOID)ext->SpmiRegs, 0x1000u);
        ext->SpmiRegs = NULL;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------- WDM / HIDClass Dispatch ---------- */

static void btn_skip_and_pass(IRP *irp)
{
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS btn_pass_through(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    btn_skip_and_pass(irp);
    return IofCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS btn_dispatch_power(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    btn_skip_and_pass(irp);
    return PoCallDriver(hde->NextDeviceObject, irp);
}

static NTSTATUS btn_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx)
{
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return (NTSTATUS)0xC0000016; /* STATUS_MORE_PROCESSING_REQUIRED */
}

static NTSTATUS btn_forward_sync(DEVICE_OBJECT *lower, IRP *irp)
{
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    btn_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0u;
    nxt->CompletionRoutine = btn_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void btn_stop_worker(O1_BTN_EXT *ext)
{
    __atomic_store_n(&ext->StopFlag, 1, __ATOMIC_RELEASE);
    if (ext->WorkerThreadObj) {
        KeWaitForSingleObject(ext->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(ext->WorkerThreadObj);
        ext->WorkerThreadObj = NULL;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
    IRP *to_cancel[BTN_PENDING_IRP_MAX];
    uint32_t n = 0u;
    for (uint32_t i = 0; i < ext->PendingCount; ++i) {
        IRP *irp = ext->PendingIrps[i];
        if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) to_cancel[n++] = irp;
    }
    ext->PendingCount = 0u;
    KeReleaseSpinLock(&ext->Lock, irql);
    for (uint32_t i = 0; i < n; ++i) {
        to_cancel[i]->IoStatus.Status = STATUS_CANCELLED;
        to_cancel[i]->IoStatus.Information = 0;
        IofCompleteRequest(to_cancel[i], IO_NO_INCREMENT);
    }
}

static NTSTATUS btn_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_BTN_EXT *ext = (O1_BTN_EXT *)hde->MiniDeviceExtension;
    UCHAR minor = irp->Tail.Overlay.CurrentStackLocation->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = btn_forward_sync(hde->NextDeviceObject, irp);
        if (NT_SUCCESS(st) && !ext->WorkerThreadObj) {
            __atomic_store_n(&ext->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            st = PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, o1_btn_worker, ext);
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
        btn_stop_worker(ext);
        if (minor == IRP_MN_REMOVE_DEVICE && ext->SpmiFfaEventHandle) {
            ZwClose(ext->SpmiFfaEventHandle);
            ext->SpmiFfaEventHandle = NULL;
            ext->SpmiFfaEvent = NULL;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        return btn_pass_through(dev, irp);
    }
    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        return btn_pass_through(dev, irp);
    }
    return btn_pass_through(dev, irp);
}

static NTSTATUS btn_dispatch_internal_ioctl(DEVICE_OBJECT *dev, IRP *irp)
{
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)dev->DeviceExtension;
    O1_BTN_EXT *ext = (O1_BTN_EXT *)hde->MiniDeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (!irp->UserBuffer || out_len < sizeof(HID_DESCRIPTOR)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DESCRIPTOR hd;
            btn_memzero(&hd, sizeof(hd));
            hd.bLength = sizeof(HID_DESCRIPTOR);
            hd.bDescriptorType = 0x21u;
            hd.bcdHID = 0x0111u;
            hd.bNumDescriptors = 1u;
            hd.DescriptorList[0].bReportType = 0x22u;
            hd.DescriptorList[0].wReportLength = (USHORT)sizeof(g_o1btn_report_desc);
            btn_memcpy(irp->UserBuffer, &hd, sizeof(hd));
            info = sizeof(hd);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (!irp->UserBuffer || out_len < sizeof(g_o1btn_report_desc)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            btn_memcpy(irp->UserBuffer, g_o1btn_report_desc, sizeof(g_o1btn_report_desc));
            info = sizeof(g_o1btn_report_desc);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (!irp->UserBuffer || out_len < sizeof(HID_DEVICE_ATTRIBUTES)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            HID_DEVICE_ATTRIBUTES attr;
            btn_memzero(&attr, sizeof(attr));
            attr.Size = sizeof(attr);
            attr.VendorID = 0x2717u;  /* Xiaomi */
            attr.ProductID = 0x0B01u; /* XRNG0B01 Physical Buttons */
            attr.VersionNumber = 0x0100u;
            btn_memcpy(irp->UserBuffer, &attr, sizeof(attr));
            info = sizeof(attr);
            st = STATUS_SUCCESS;
        }
        break;

    case IOCTL_HID_GET_STRING: {
        ULONG sid = (ULONG)((ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFu);
        const WCHAR *ws = L"Xiaomi Pad 7S Pro Physical Buttons";
        if (sid == HID_STRING_ID_IMANUFACTURER) ws = L"Xiaomi / XRING";
        else if (sid == HID_STRING_ID_IPRODUCT) ws = L"Xiaomi Pad 7S Pro PMIC Physical Buttons";
        else if (sid == HID_STRING_ID_ISERIALNUMBER) ws = L"XRNG0B01-0001";
        size_t wlen = 0; while (ws[wlen]) ++wlen;
        size_t bytes = (wlen + 1u) * sizeof(WCHAR);
        if (!irp->UserBuffer || out_len < bytes) st = STATUS_BUFFER_TOO_SMALL;
        else { btn_memcpy(irp->UserBuffer, ws, bytes); info = bytes; st = STATUS_SUCCESS; }
        break;
    }

    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    case IOCTL_HID_READ_REPORT: {
        __atomic_fetch_add(&ext->HidReadIrpCnt, 1u, __ATOMIC_RELAXED);
        if (!irp->UserBuffer || out_len < BTN_REPORT_LEN) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->Lock);
        if (ext->RingCount > 0u) {
            BTN_REPORT rep = ext->Ring[ext->RingHead];
            ext->RingHead = (ext->RingHead + 1u) % BTN_REPORT_Q_SIZE;
            ext->RingCount--;
            KeReleaseSpinLock(&ext->Lock, irql);
            btn_memcpy(irp->UserBuffer, rep.data, rep.len);
            __atomic_fetch_add(&ext->HidDeliverCnt, 1u, __ATOMIC_RELAXED);
            info = rep.len;
            st = STATUS_SUCCESS;
            break;
        }
        if (__atomic_load_n(&ext->StopFlag, __ATOMIC_ACQUIRE) || ext->PendingCount >= BTN_PENDING_IRP_MAX) {
            KeReleaseSpinLock(&ext->Lock, irql);
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        sp->Control |= 0x01u; /* SL_PENDING_RETURNED */
        __atomic_store_n(&irp->CancelRoutine, btn_cancel_read_irp, __ATOMIC_RELEASE);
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

static NTSTATUS btn_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *fdo)
{
    (void)drv;
    HID_DEVICE_EXTENSION *hde = (HID_DEVICE_EXTENSION *)fdo->DeviceExtension;
    O1_BTN_EXT *ext = (O1_BTN_EXT *)hde->MiniDeviceExtension;
    btn_memzero(ext, sizeof(*ext));
    KeInitializeSpinLock(&ext->Lock);
    ext->Fdo = fdo;
    ext->LowerDevice = hde->NextDeviceObject;
    ext->QpcStart = KeQueryPerformanceCounter(&ext->QpcFreq);

    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->SpmiFfaEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SpmiFfaEventHandle);

    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void btn_unload(DRIVER_OBJECT *drv) { (void)drv; }

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) DriverObject->MajorFunction[i] = btn_pass_through;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = btn_dispatch_internal_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = btn_dispatch_pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = btn_dispatch_power;
    DriverObject->DriverExtension->AddDevice                    = btn_add_device;
    DriverObject->DriverUnload                                  = btn_unload;

    HID_MINIDRIVER_REGISTRATION reg;
    btn_memzero(&reg, sizeof(reg));
    reg.Revision            = 1u;
    reg.DriverObject        = DriverObject;
    reg.RegistryPath        = RegistryPath;
    reg.DeviceExtensionSize = sizeof(O1_BTN_EXT);
    reg.DevicesArePolled    = 0u;
    return HidRegisterMinidriver(&reg);
}

#endif /* O1BTN_HOST_TEST */
