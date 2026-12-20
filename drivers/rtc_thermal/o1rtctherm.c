/*
 * o1rtctherm.c - XRING O1 Windows 11 ARM64 PMIC Hardware RTC Sync,
 *                SoC tsensor (22-ch) Thermal Monitor & 4-Cluster CPU OPP /
 *                VoteMng 7-Domain Read-Only Telemetry WDM Driver (\Device\O1RtcTherm).
 *
 * Targets:
 *   - O1RT_TARGET_JINGHU : Xiaomi Pad 7 Ultra (O80, freq-level=1, X925 max 3.70 GHz)
 *   - O1RT_TARGET_DIJUN  : Xiaomi 15S Pro     (O2S, freq-level=2, X925 max 3.90 GHz)
 *
 * Safety & Engineering Invariants:
 *   - Freestanding ARM64 (-mgeneral-regs-only, 0 SIMD/FP instructions)
 *   - Linked with /dll /driver (valid PE .reloc & CheckSum)
 *   - 100% Build 26200 ARM64 verified ntoskrnl.exe imports ONLY
 *   - Shared SPMI sync via IoCreateSynchronizationEvent on \BaseNamedObjects\O1SpmiFfaSync
 *   - Every BL31 EL3 SMC (0xC3002400) strictly pinned to CPU0 (Mask=1)
 *   - tsensor@0xEB008000 & VoteMng@0xEB010000 strictly READ-ONLY (zero voltage/boost writes)
 *   - SPMI <0x2000 NS fence + strict PMIC RTC-only write allowlist (0x0230, 0x0239..0x023C, 0x0244)
 */

#include <stddef.h>
#include <stdint.h>

#include "o1rtctherm_ioctl.h"
#include "o1rtctherm_core.h"

#if defined(O1RT_TARGET_DIJUN)
#define O1RT_DEFAULT_BOARD_ID   O1RT_BOARD_DIJUN
#else
#define O1RT_DEFAULT_BOARD_ID   O1RT_BOARD_JINGHU
#endif

/* =========================================================================
 * Minimal Windows 11 ARM64 WDM ABI (Verified Build 26200)
 * ========================================================================= */

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN;
typedef uint8_t  UCHAR;
typedef uint16_t USHORT;
typedef uint16_t WCHAR;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef int64_t  LONGLONG;
typedef uint64_t ULONGLONG;
typedef uint64_t ULONG_PTR;
typedef uint64_t SIZE_T;
typedef void    *PVOID;
typedef void    *HANDLE;

#define STATUS_SUCCESS                  ((NTSTATUS)0x00000000L)
#define STATUS_TIMEOUT                  ((NTSTATUS)0x00000102L)
#define STATUS_PENDING                  ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001L)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000DL)
#define STATUS_NO_SUCH_DEVICE           ((NTSTATUS)0xC000000EL)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_NO_MEMORY                ((NTSTATUS)0xC0000017L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_DEVICE_NOT_READY         ((NTSTATUS)0xC00000A3L)
#define STATUS_IO_DEVICE_ERROR          ((NTSTATUS)0xC0000185L)
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                   0x00
#define IRP_MJ_CLOSE                    0x02
#define IRP_MJ_DEVICE_CONTROL           0x0E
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

#define DO_BUFFERED_IO                  0x00000004U
#define DO_DEVICE_INITIALIZING          0x00000080U
#define DO_POWER_PAGABLE                0x00002000U
#define FILE_DEVICE_UNKNOWN             0x00000022U
#define IO_NO_INCREMENT                 0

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
    ULONG_PTR Information;
} IO_STATUS_BLOCK;

typedef union _LARGE_INTEGER {
    struct {
        ULONG LowPart;
        LONG  HighPart;
    };
    LONGLONG QuadPart;
} LARGE_INTEGER;

typedef struct _DISPATCHER_HEADER {
    UCHAR      Type;
    UCHAR      Signalling;
    UCHAR      Size;
    UCHAR      Reserved;
    LONG       SignalState;
    LIST_ENTRY WaitListHead;
} DISPATCHER_HEADER;

typedef struct _KEVENT {
    DISPATCHER_HEADER Header;
} KEVENT;

typedef struct _O1RT_MUTEX {
    __attribute__((aligned(16))) uint8_t opaque[96];
} O1RT_MUTEX;

typedef struct _GROUP_AFFINITY {
    ULONG_PTR Mask;
    USHORT    Group;
    USHORT    Reserved[3];
} GROUP_AFFINITY;

struct _DEVICE_OBJECT;
struct _DRIVER_OBJECT;
struct _IRP;

typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *, struct _DEVICE_OBJECT *);
typedef void     (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *, struct _IRP *, PVOID);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject;
    PDRIVER_ADD_DEVICE     AddDevice;
    ULONG                  Count;
    UNICODE_STRING         ServiceKeyName;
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
} DRIVER_OBJECT;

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
    DEVICE_OBJECT         *DeviceObject;
    PVOID                  FileObject;
    PIO_COMPLETION_ROUTINE CompletionRoutine;
    PVOID                  Context;
} IO_STACK_LOCATION;
#pragma pack(pop)

typedef struct _IRP {
    int16_t         Type;
    uint16_t        Size;
    PVOID           MdlAddress;
    ULONG           Flags;
    union {
        struct _IRP *MasterIrp;
        LONG         IrpCount;
        PVOID        SystemBuffer;
    } AssociatedIrp;
    LIST_ENTRY      ThreadListEntry;
    IO_STATUS_BLOCK IoStatus;
    char            RequestorMode;
    BOOLEAN         PendingReturned;
    char            StackCount;
    char            CurrentLocation;
    BOOLEAN         Cancel;
    UCHAR           CancelIrql;
    char            ApcEnvironment;
    UCHAR           AllocationFlags;
    IO_STATUS_BLOCK *UserIosb;
    KEVENT          *UserEvent;
    union {
        struct {
            PVOID UserApcRoutine;
            PVOID UserApcContext;
        } AsynchronousParameters;
        LONGLONG AllocationSize;
    } Overlay;
    PVOID           CancelRoutine;
    PVOID           UserBuffer;
    union {
        struct {
            PVOID             DriverContext[4];
            PVOID             Thread;
            char             *AuxiliaryBuffer;
            LIST_ENTRY        ListEntry;
            IO_STACK_LOCATION *CurrentStackLocation;
            PVOID             OriginalFileObject;
        } Overlay;
    } Tail;
} IRP;

/* 100% Verified Build 26200 ARM64 ntoskrnl.exe exports ONLY */
__declspec(dllimport) PVOID          MmMapIoSpace(ULONGLONG PhysicalAddress, SIZE_T NumberOfBytes, int CacheType);
__declspec(dllimport) void           MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) void           RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS       IoCreateDevice(DRIVER_OBJECT *DriverObject, ULONG DeviceExtensionSize, PUNICODE_STRING DeviceName, ULONG DeviceType, ULONG DeviceCharacteristics, BOOLEAN Exclusive, DEVICE_OBJECT **DeviceObject);
__declspec(dllimport) void           IoDeleteDevice(DEVICE_OBJECT *DeviceObject);
__declspec(dllimport) DEVICE_OBJECT *IoAttachDeviceToDeviceStack(DEVICE_OBJECT *SourceDevice, DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) void           IoDetachDevice(DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) NTSTATUS       IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
__declspec(dllimport) NTSTATUS       IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);
__declspec(dllimport) KEVENT        *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) NTSTATUS       IoCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void           IoCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) NTSTATUS       PoCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void           PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) void           KeInitializeEvent(KEVENT *Event, int Type, BOOLEAN State);
__declspec(dllimport) LONG           KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) void           KeInitializeMutex(PVOID Mutex, ULONG Level);
__declspec(dllimport) LONG           KeReleaseMutex(PVOID Mutex, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS       KeWaitForSingleObject(PVOID Object, int WaitReason, char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Timeout);
__declspec(dllimport) void           KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) void           KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) void           KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) NTSTATUS       PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS       PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS       ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInformation);
__declspec(dllimport) void           ObfDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS       ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LARGE_INTEGER *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS       ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LARGE_INTEGER *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS       ZwClose(HANDLE Handle);

/* =========================================================================
 * Freestanding Memory & IRP Stack Helpers (Zero CRT / Zero SIMD)
 * ========================================================================= */

static void o1rt_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i;
    for (i = 0U; i < n; i++) p[i] = 0U;
}

static void o1rt_memcpy(void *dst, const void *src, size_t n) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const volatile uint8_t *s = (const volatile uint8_t *)src;
    size_t i;
    for (i = 0U; i < n; i++) d[i] = s[i];
}

void *memset(void *dst, int c, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i;
    for (i = 0U; i < n; i++) p[i] = (uint8_t)c;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    o1rt_memcpy(dst, src, n);
    return dst;
}

static inline IO_STACK_LOCATION *o1rt_cur_stack(IRP *irp)  { return irp->Tail.Overlay.CurrentStackLocation; }
static inline IO_STACK_LOCATION *o1rt_next_stack(IRP *irp) { return irp->Tail.Overlay.CurrentStackLocation - 1; }

static inline void o1rt_skip_stack(IRP *irp) {
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static inline void o1rt_copy_stack(IRP *irp) {
    IO_STACK_LOCATION *cur  = o1rt_cur_stack(irp);
    IO_STACK_LOCATION *next = o1rt_next_stack(irp);
    next->MajorFunction = cur->MajorFunction;
    next->MinorFunction = cur->MinorFunction;
    next->Flags         = cur->Flags;
    next->Control       = 0U;
    next->Parameters    = cur->Parameters;
    next->FileObject    = cur->FileObject;
}

static inline void o1rt_set_completion(IRP *irp, PIO_COMPLETION_ROUTINE fn, PVOID ctx) {
    IO_STACK_LOCATION *next = o1rt_next_stack(irp);
    next->CompletionRoutine = fn;
    next->Context           = ctx;
    next->Control           = 0xE0U;
}

/* =========================================================================
 * ARM64 MMIO & CPU0-Pinned BL31 SMC (Gate 5 [SMC-CPU0] Strictly Enforced)
 * ========================================================================= */

static uint32_t o1rt_mmio_rd32(void *ctx, uint32_t offset) {
    volatile uint32_t *reg = (volatile uint32_t *)((uintptr_t)ctx + (uintptr_t)offset);
    uint32_t val = *reg;
    __asm__ volatile("dsb ld" ::: "memory");
    return val;
}

static void o1rt_mmio_wr32(void *ctx, uint32_t offset, uint32_t val) {
    volatile uint32_t *reg = (volatile uint32_t *)((uintptr_t)ctx + (uintptr_t)offset);
    __asm__ volatile("dsb st" ::: "memory");
    *reg = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void o1rt_delay_us(void *ctx, uint32_t us) {
    (void)ctx;
    if (us > 0U) KeStallExecutionProcessor(us);
}

static const O1RT_MMIO_OPS g_mmio_ops = {
    o1rt_mmio_rd32,
    o1rt_mmio_wr32,
    o1rt_delay_us
};

static void o1rt_smc_cpu0(void *ctx, uint64_t fid, uint64_t arg1, O1RT_SMC_RES *out) {
    GROUP_AFFINITY aff, prev;
    (void)ctx;

    o1rt_memzero(&aff, sizeof(aff));
    o1rt_memzero(&prev, sizeof(prev));
    aff.Mask  = 1ULL; /* CPU0 affinity pin mandatory for BL31 EL3 SMC */
    aff.Group = 0U;

    KeSetSystemGroupAffinityThread(&aff, &prev);
    {
        register uint64_t x0 __asm__("x0") = fid;
        register uint64_t x1 __asm__("x1") = arg1;
        register uint64_t x2 __asm__("x2") = 0ULL;
        register uint64_t x3 __asm__("x3") = 0ULL;
        register uint64_t x4 __asm__("x4") = 0ULL;
        register uint64_t x5 __asm__("x5") = 0ULL;
        register uint64_t x6 __asm__("x6") = 0ULL;
        register uint64_t x7 __asm__("x7") = 0ULL;
        __asm__ volatile(
            "smc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
              "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :
            : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
        );
        out->a0 = x0;
        out->a1 = x1;
        out->a2 = x2;
        out->a3 = x3;
    }
    KeRevertToUserGroupAffinityThread(&prev);
}

/* =========================================================================
 * Device Extension, Shared O1SpmiFfaSync Lock & Logging
 * ========================================================================= */

typedef struct _O1RT_DEV_EXT {
    DEVICE_OBJECT   *fdo;
    DEVICE_OBJECT   *pdo;
    DEVICE_OBJECT   *lower_device;
    UNICODE_STRING   dev_name;
    UNICODE_STRING   dos_link;
    uint32_t         dos_link_created;
    uint32_t         started;

    /* Mapped MMIO bases */
    PVOID            va_tsensor;     /* 0xEB008000, size 0x4000 (READ-ONLY) */
    PVOID            va_votemng;     /* 0xEB010000, size 0x1000 (READ-ONLY) */
    PVOID            va_spmi;        /* 0xE0001000, size 0x1000 (Ch1 RTC under O1SpmiFfaSync) */

    /* Shared \BaseNamedObjects\O1SpmiFfaSync SynchronizationEvent */
    HANDLE           h_spmi_sync;
    KEVENT          *ev_spmi_sync;

    /* State lock & background telemetry thread */
    O1RT_MUTEX       state_lock;
    KEVENT           stop_event;
    HANDLE           worker_handle;
    PVOID            worker_obj;

    uint32_t         board_id;
    O1RT_STATUS_INFO status;
} O1RT_DEV_EXT;

static void o1rt_open_spmi_sync(O1RT_DEV_EXT *ext) {
    UNICODE_STRING u_sync;
    RtlInitUnicodeString(&u_sync, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->ev_spmi_sync = IoCreateSynchronizationEvent(&u_sync, &ext->h_spmi_sync);
}

static void o1rt_close_spmi_sync(O1RT_DEV_EXT *ext) {
    if (ext->h_spmi_sync) {
        ZwClose(ext->h_spmi_sync);
        ext->h_spmi_sync  = NULL;
        ext->ev_spmi_sync = NULL;
    }
}

static int o1rt_lock_spmi(O1RT_DEV_EXT *ext, uint32_t timeout_ms) {
    LARGE_INTEGER to;
    NTSTATUS st;
    if (!ext->ev_spmi_sync) return 1;
    to.QuadPart = -((LONGLONG)timeout_ms * 10000LL);
    st = KeWaitForSingleObject(ext->ev_spmi_sync, 0, 0, 0, &to);
    if (st == STATUS_SUCCESS) return 1;
    ext->status.spmi_lock_timeouts++;
    return 0;
}

static void o1rt_unlock_spmi(O1RT_DEV_EXT *ext) {
    if (ext->ev_spmi_sync) (void)KeSetEvent(ext->ev_spmi_sync, 0, 0);
}

static size_t o1rt_fmt_u32(char *dst, uint32_t v) {
    char tmp[16];
    size_t n = 0U, i;
    if (v == 0U) { dst[0] = '0'; return 1U; }
    while (v > 0U && n < 15U) { tmp[n++] = (char)('0' + (v % 10U)); v /= 10U; }
    for (i = 0U; i < n; i++) dst[i] = tmp[n - 1U - i];
    return n;
}

static size_t o1rt_fmt_i32(char *dst, int32_t v) {
    if (v < 0) {
        dst[0] = '-';
        return 1U + o1rt_fmt_u32(dst + 1, (uint32_t)(-(int64_t)v));
    }
    return o1rt_fmt_u32(dst, (uint32_t)v);
}

static size_t o1rt_fmt_str(char *dst, const char *s) {
    size_t n = 0U;
    while (s[n] != '\0') { dst[n] = s[n]; n++; }
    return n;
}

static void o1rt_log_line(const char *msg, size_t len) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hf = NULL;
    NTSTATUS st;

    RtlInitUnicodeString(&path, L"\\SystemRoot\\O1Drivers\\o1rtctherm.log");
    o1rt_memzero(&oa, sizeof(oa));
    oa.Length     = (ULONG)sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240U;

    st = ZwCreateFile(&hf, 0x00100004U, &oa, &iosb, NULL, 0x80U, 0x03U, 3U, 0x20U, NULL, 0U);
    if (NT_SUCCESS(st) && hf) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, (PVOID)msg, (ULONG)len, NULL, NULL);
        ZwClose(hf);
    }
}

static void o1rt_log_summary(const char *tag, const O1RT_STATUS_INFO *s) {
    char buf[256];
    size_t p = 0U;
    p += o1rt_fmt_str(buf + p, "[o1rtctherm] ");
    p += o1rt_fmt_str(buf + p, tag);
    p += o1rt_fmt_str(buf + p, " rtc=");   p += o1rt_fmt_u32(buf + p, s->rtc.epoch_sec);
    p += o1rt_fmt_str(buf + p, " maxC=");  p += o1rt_fmt_i32(buf + p, s->soc_max_temp_mc / 1000);
    p += o1rt_fmt_str(buf + p, " cpubC="); p += o1rt_fmt_i32(buf + p, s->cpub_max_mc / 1000);
    p += o1rt_fmt_str(buf + p, " lvl=");   p += o1rt_fmt_u32(buf + p, s->thermal_level);
    p += o1rt_fmt_str(buf + p, " x925=");  p += o1rt_fmt_u32(buf + p, s->cpu_domains[3].freq_mhz);
    p += o1rt_fmt_str(buf + p, "MHz\r\n");
    o1rt_log_line(buf, p);
}

/* =========================================================================
 * Telemetry Poll Cycle (tsensor RO + BL31 CPU0 SMC + VoteMng RO + PMIC RTC)
 * ========================================================================= */

static void o1rt_poll_all(O1RT_DEV_EXT *ext, int include_rtc) {
    O1RT_STATUS_INFO snap;
    O1RT_RTC_DATA rtc_now;
    uint32_t fence_blk = 0U, spmi_err = 0U;
    int got_rtc = 0;

    (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
    snap = ext->status;
    (void)KeReleaseMutex(&ext->state_lock, 0);

    snap.abi_version = O1RT_ABI_VERSION;
    snap.board_id    = ext->board_id;

    /* 1. Read-only 22-channel tsensor@0xEB008000 */
    if (ext->va_tsensor) {
        o1rt_tsens_sample_all(&g_mmio_ops, ext->va_tsensor, &snap);
    }

    /* 2. Read-only BL31 0xC3002400 5-domain CPU/L3 frequency & voltage (CPU0-pinned) */
    (void)o1rt_sample_cpu_profiles(ext->board_id, o1rt_smc_cpu0, NULL, &snap);

    /* 3. Read-only VoteMng 0xEB010000 7-domain frequency vote result */
    if (ext->va_votemng) {
        o1rt_sample_votemng_domains(&g_mmio_ops, ext->va_votemng, &snap);
    }

    /* 4. PMIC Hardware RTC via SPMI Ch1 under \BaseNamedObjects\O1SpmiFfaSync */
    if (include_rtc && ext->va_spmi) {
        if (o1rt_lock_spmi(ext, 1500U)) {
            int rc = o1rt_pmic_rtc_read(&g_mmio_ops, ext->va_spmi, &rtc_now, &fence_blk);
            o1rt_unlock_spmi(ext);
            if (rc == O1RT_OK) {
                got_rtc = 1;
            } else {
                spmi_err++;
            }
        }
    }

    (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
    snap.poll_count          = ext->status.poll_count + 1U;
    snap.spmi_lock_timeouts  = ext->status.spmi_lock_timeouts;
    snap.spmi_errors         = ext->status.spmi_errors + spmi_err;
    snap.spmi_fence_blocked  = ext->status.spmi_fence_blocked + fence_blk;
    if (got_rtc) snap.rtc    = rtc_now;
    ext->status = snap;
    (void)KeReleaseMutex(&ext->state_lock, 0);

    if (snap.poll_count == 1U || snap.thermal_level >= O1RT_THERM_LEVEL_HOT || (snap.poll_count % 30U) == 0U) {
        o1rt_log_summary("poll", &snap);
    }
}

static void o1rt_worker_thread(PVOID ctx) {
    O1RT_DEV_EXT *ext = (O1RT_DEV_EXT *)ctx;
    LARGE_INTEGER period;
    uint32_t tick = 0U;
    period.QuadPart = -20000000LL; /* 2.0 seconds */

    o1rt_poll_all(ext, 1);

    for (;;) {
        NTSTATUS st = KeWaitForSingleObject(&ext->stop_event, 0, 0, 0, &period);
        if (st == STATUS_SUCCESS) break;
        tick++;
        /* Refresh RTC every 5 ticks (~10s) to minimize SPMI Ch1 traffic; tsensor/OPP every 2s */
        o1rt_poll_all(ext, ((tick % 5U) == 0U) ? 1 : 0);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* =========================================================================
 * WDM IRP Dispatchers
 * ========================================================================= */

static NTSTATUS o1rt_dispatch_trivial(DEVICE_OBJECT *dev, IRP *irp) {
    (void)dev;
    irp->IoStatus.Status      = STATUS_SUCCESS;
    irp->IoStatus.Information = 0U;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1rt_dispatch_ioctl(DEVICE_OBJECT *dev, IRP *irp) {
    O1RT_DEV_EXT *ext = (O1RT_DEV_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sl = o1rt_cur_stack(irp);
    ULONG code    = sl->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len  = sl->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID sys_buf = irp->AssociatedIrp.SystemBuffer;
    NTSTATUS st   = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0U;

    switch (code) {
    case IOCTL_O1RTCTHERM_FORCE_POLL:
        if (ext->started) o1rt_poll_all(ext, 1);
        /* fall through */
    case IOCTL_O1RTCTHERM_GET_STATUS:
        if (out_len < sizeof(O1RT_STATUS_INFO) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            o1rt_memcpy(sys_buf, &ext->status, sizeof(O1RT_STATUS_INFO));
            (void)KeReleaseMutex(&ext->state_lock, 0);
            info = sizeof(O1RT_STATUS_INFO);
            st   = STATUS_SUCCESS;
        }
        break;

    case IOCTL_O1RTCTHERM_RTC_READ:
        if (out_len < sizeof(O1RT_RTC_DATA) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else if (!ext->started || !ext->va_spmi) {
            st = STATUS_DEVICE_NOT_READY;
        } else {
            O1RT_RTC_DATA rtc;
            uint32_t fblk = 0U;
            o1rt_memzero(&rtc, sizeof(rtc));
            if (!o1rt_lock_spmi(ext, 2000U)) {
                st = STATUS_TIMEOUT;
            } else {
                int rc = o1rt_pmic_rtc_read(&g_mmio_ops, ext->va_spmi, &rtc, &fblk);
                o1rt_unlock_spmi(ext);
                (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
                ext->status.spmi_fence_blocked += fblk;
                if (rc == O1RT_OK) ext->status.rtc = rtc;
                else ext->status.spmi_errors++;
                (void)KeReleaseMutex(&ext->state_lock, 0);
                o1rt_memcpy(sys_buf, &rtc, sizeof(rtc));
                info = sizeof(rtc);
                st   = (rc == O1RT_OK) ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
            }
        }
        break;

    case IOCTL_O1RTCTHERM_RTC_WRITE:
        if (in_len < sizeof(O1RT_RTC_WRITE_REQ) || out_len < sizeof(O1RT_RTC_DATA) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else if (!ext->started || !ext->va_spmi) {
            st = STATUS_DEVICE_NOT_READY;
        } else {
            O1RT_RTC_WRITE_REQ req;
            O1RT_RTC_DATA ver;
            uint32_t fblk = 0U;
            o1rt_memcpy(&req, sys_buf, sizeof(req));
            o1rt_memzero(&ver, sizeof(ver));
            if (req.target_epoch_sec < O1RT_RTC_MIN_EPOCH || req.target_epoch_sec > O1RT_RTC_MAX_EPOCH) {
                st = STATUS_INVALID_PARAMETER;
            } else if (!o1rt_lock_spmi(ext, 2000U)) {
                st = STATUS_TIMEOUT;
            } else {
                int rc = o1rt_pmic_rtc_write(
                    &g_mmio_ops, ext->va_spmi,
                    req.target_epoch_sec, req.ensure_cnt_en ? 1 : 0,
                    &ver, &fblk
                );
                o1rt_unlock_spmi(ext);
                (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
                ext->status.spmi_fence_blocked += fblk;
                if (rc == O1RT_OK) ext->status.rtc = ver;
                else ext->status.spmi_errors++;
                (void)KeReleaseMutex(&ext->state_lock, 0);
                o1rt_memcpy(sys_buf, &ver, sizeof(ver));
                info = sizeof(ver);
                st   = (rc == O1RT_OK) ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
            }
        }
        break;

    case IOCTL_O1RTCTHERM_SET_THRESHOLDS:
        if (in_len < sizeof(O1RT_THRESHOLDS_REQ) || out_len < sizeof(O1RT_THRESHOLDS_REQ) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1RT_THRESHOLDS_REQ req;
            int32_t w, h, c;
            o1rt_memcpy(&req, sys_buf, sizeof(req));
            o1rt_clamp_thresholds(req.warm_mc, req.hot_mc, req.critical_mc, &w, &h, &c);
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            ext->status.thresh_warm_mc     = w;
            ext->status.thresh_hot_mc      = h;
            ext->status.thresh_critical_mc = c;
            ext->status.thermal_level = o1rt_classify_thermal_level(
                ext->status.soc_max_temp_mc, w, h, c
            );
            (void)KeReleaseMutex(&ext->state_lock, 0);
            req.abi_version = O1RT_ABI_VERSION;
            req.warm_mc     = w;
            req.hot_mc      = h;
            req.critical_mc = c;
            o1rt_memcpy(sys_buf, &req, sizeof(req));
            info = sizeof(req);
            st   = STATUS_SUCCESS;
        }
        break;

    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    irp->IoStatus.Status      = st;
    irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS o1rt_dispatch_power(DEVICE_OBJECT *dev, IRP *irp) {
    O1RT_DEV_EXT *ext = (O1RT_DEV_EXT *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    if (ext->lower_device) {
        o1rt_skip_stack(irp);
        return PoCallDriver(ext->lower_device, irp);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* =========================================================================
 * PnP Start / Stop / Remove & DriverEntry
 * ========================================================================= */

static NTSTATUS o1rt_pnp_complete(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx) {
    (void)dev;
    (void)irp;
    (void)KeSetEvent((KEVENT *)ctx, 0, 0);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS o1rt_forward_sync(O1RT_DEV_EXT *ext, IRP *irp) {
    KEVENT ev;
    NTSTATUS st;
    if (!ext->lower_device) return STATUS_SUCCESS;
    KeInitializeEvent(&ev, 0, 0);
    o1rt_copy_stack(irp);
    o1rt_set_completion(irp, o1rt_pnp_complete, &ev);
    st = IoCallDriver(ext->lower_device, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void o1rt_stop_resources(O1RT_DEV_EXT *ext) {
    if (ext->worker_obj) {
        (void)KeSetEvent(&ext->stop_event, 0, 0);
        (void)KeWaitForSingleObject(ext->worker_obj, 0, 0, 0, NULL);
        ObfDereferenceObject(ext->worker_obj);
        ext->worker_obj = NULL;
    }
    if (ext->worker_handle) {
        ZwClose(ext->worker_handle);
        ext->worker_handle = NULL;
    }
    if (ext->va_spmi)    { MmUnmapIoSpace(ext->va_spmi,    O1RT_SPMI_SIZE);    ext->va_spmi    = NULL; }
    if (ext->va_votemng) { MmUnmapIoSpace(ext->va_votemng, O1RT_VOTEMNG_SIZE); ext->va_votemng = NULL; }
    if (ext->va_tsensor) { MmUnmapIoSpace(ext->va_tsensor, O1RT_TSENSOR_SIZE); ext->va_tsensor = NULL; }
    o1rt_close_spmi_sync(ext);
    ext->started = 0U;
}

static NTSTATUS o1rt_start_device(O1RT_DEV_EXT *ext) {
    NTSTATUS st;
    if (ext->started) return STATUS_SUCCESS;

    o1rt_open_spmi_sync(ext);

    ext->va_tsensor = MmMapIoSpace(O1RT_TSENSOR_PA,          O1RT_TSENSOR_SIZE, 0);
    ext->va_votemng = MmMapIoSpace(O1RT_VOTEMNG_XCTRLCPU_PA, O1RT_VOTEMNG_SIZE, 0);
    ext->va_spmi    = MmMapIoSpace(O1RT_SPMI_PA,             O1RT_SPMI_SIZE,    0);

    if (!ext->va_tsensor || !ext->va_spmi) {
        o1rt_stop_resources(ext);
        return STATUS_NO_MEMORY;
    }

    KeInitializeEvent(&ext->stop_event, 0, 0);
    st = PsCreateSystemThread(
        &ext->worker_handle, 0x001F03FFU, NULL, NULL, NULL, o1rt_worker_thread, ext
    );
    if (NT_SUCCESS(st) && ext->worker_handle) {
        (void)ObReferenceObjectByHandle(
            ext->worker_handle, 0x001F03FFU, NULL, 0, &ext->worker_obj, NULL
        );
    }

    ext->started = 1U;
    return STATUS_SUCCESS;
}

static NTSTATUS o1rt_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp) {
    O1RT_DEV_EXT *ext = (O1RT_DEV_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sl = o1rt_cur_stack(irp);
    NTSTATUS st;

    switch (sl->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = o1rt_forward_sync(ext, irp);
        if (NT_SUCCESS(st)) st = o1rt_start_device(ext);
        irp->IoStatus.Status = st;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return st;

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1rt_skip_stack(irp);
        return IoCallDriver(ext->lower_device, irp);

    case IRP_MN_STOP_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
        o1rt_stop_resources(ext);
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1rt_skip_stack(irp);
        return IoCallDriver(ext->lower_device, irp);

    case IRP_MN_REMOVE_DEVICE: {
        DEVICE_OBJECT *lower = ext->lower_device;
        o1rt_stop_resources(ext);
        if (ext->dos_link_created) {
            (void)IoDeleteSymbolicLink(&ext->dos_link);
            ext->dos_link_created = 0U;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1rt_skip_stack(irp);
        st = lower ? IoCallDriver(lower, irp) : STATUS_SUCCESS;
        if (lower) IoDetachDevice(lower);
        IoDeleteDevice(dev);
        return st;
    }

    default:
        if (ext->lower_device) {
            o1rt_skip_stack(irp);
            return IoCallDriver(ext->lower_device, irp);
        }
        st = irp->IoStatus.Status;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
}

static NTSTATUS o1rt_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *pdo) {
    DEVICE_OBJECT *fdo = NULL;
    O1RT_DEV_EXT *ext;
    UNICODE_STRING dev_name;
    NTSTATUS st;
    uint32_t i;

    RtlInitUnicodeString(&dev_name, O1RT_NT_DEVICE_NAME);
    st = IoCreateDevice(
        drv, (ULONG)sizeof(O1RT_DEV_EXT), &dev_name,
        FILE_DEVICE_UNKNOWN, 0U, 0, &fdo
    );
    if (!NT_SUCCESS(st)) return st;

    ext = (O1RT_DEV_EXT *)fdo->DeviceExtension;
    o1rt_memzero(ext, sizeof(*ext));

    ext->fdo      = fdo;
    ext->pdo      = pdo;
    ext->board_id = O1RT_DEFAULT_BOARD_ID;

    ext->status.abi_version        = O1RT_ABI_VERSION;
    ext->status.board_id           = O1RT_DEFAULT_BOARD_ID;
    ext->status.thresh_warm_mc     = O1RT_THRESH_WARM_DEFAULT_MC;
    ext->status.thresh_hot_mc      = O1RT_THRESH_HOT_DEFAULT_MC;
    ext->status.thresh_critical_mc = O1RT_THRESH_CRIT_DEFAULT_MC;
    ext->status.soc_max_temp_mc    = O1RT_TEMP_INVALID_MC;
    ext->status.soc_min_temp_mc    = O1RT_TEMP_INVALID_MC;
    ext->status.cpub_max_mc        = O1RT_TEMP_INVALID_MC;
    ext->status.cpum_max_mc        = O1RT_TEMP_INVALID_MC;
    ext->status.cpul_max_mc        = O1RT_TEMP_INVALID_MC;
    ext->status.gpu_max_mc         = O1RT_TEMP_INVALID_MC;
    ext->status.npu_max_mc         = O1RT_TEMP_INVALID_MC;
    for (i = 0U; i < O1RT_TSENS_COUNT; i++) ext->status.tsens_temp_mc[i] = O1RT_TEMP_INVALID_MC;
    o1rt_fill_board_opp_bounds(ext->board_id, ext->status.cpu_domains);

    RtlInitUnicodeString(&ext->dev_name, O1RT_NT_DEVICE_NAME);
    RtlInitUnicodeString(&ext->dos_link, O1RT_DOS_LINK_NAME);
    if (NT_SUCCESS(IoCreateSymbolicLink(&ext->dos_link, &ext->dev_name))) {
        ext->dos_link_created = 1U;
    }

    KeInitializeMutex(&ext->state_lock, 0U);

    ext->lower_device = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!ext->lower_device) {
        if (ext->dos_link_created) (void)IoDeleteSymbolicLink(&ext->dos_link);
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }

    fdo->Flags |= (DO_BUFFERED_IO | DO_POWER_PAGABLE);
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void o1rt_unload(DRIVER_OBJECT *drv) { (void)drv; }

NTSTATUS DriverEntry(DRIVER_OBJECT *drv, PUNICODE_STRING reg_path) {
    ULONG i;
    (void)reg_path;
    drv->DriverExtension->AddDevice = o1rt_add_device;
    drv->DriverUnload               = o1rt_unload;
    for (i = 0U; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        drv->MajorFunction[i] = o1rt_dispatch_trivial;
    }
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = o1rt_dispatch_ioctl;
    drv->MajorFunction[IRP_MJ_POWER]          = o1rt_dispatch_power;
    drv->MajorFunction[IRP_MJ_PNP]            = o1rt_dispatch_pnp;
    return STATUS_SUCCESS;
}
