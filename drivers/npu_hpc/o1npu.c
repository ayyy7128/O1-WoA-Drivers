/*
 * o1npu.c - XRING O1 NPU / HPC / VDSP / SMMUv3 / VoteMng Windows 11 ARM64 WDM Driver (v1.0.1.1)
 *           Dual-device target:
 *             -DO1NPU_BOARD_ID=1 : Xiaomi Pad 7 Ultra (jinghu)
 *             -DO1NPU_BOARD_ID=2 : Xiaomi 15S Pro     (dijun)
 *
 * Silicon-verified hardware architecture (identical on jinghu & dijun):
 *   - VoteMng XCTRL_CPU (0xEB010000): Mode 3 power domains (arb1=npu_subsys, arb2=npu_vdsp, arb6=npu_ocm)
 *     + Mode 2 npu_freq (arb5, 5 OPPs: 177/355/538/855/1200 MHz)
 *     (Verified against stock xr_vote_mng.ko: ack_reg bit [ch]==1 is IDLE/ACK, 0 is BUSY)
 *   - LPIS HWSpinlock   (0xE1500000): Global lock #83 (local #11, ACPU MID=3)
 *   - LPIS_ACTRL        (0xE1508000): +0x7A8..0x7B0 profile, +0x7B8 usage status (IDLE/ACPU/OTHER)
 *   - ARM SMMUv3 NPU    (0xE9400000): Read-only IDR0/1/3/5 + CR0/GERROR probe (GATED behind --power-probe!)
 *   - HPC Mailbox IPCM  (0xE9626000): Channels TX 0x0A/0x0B/0x11, RX 0x00/0x01/0x07 (GATED behind --power-probe!)
 *   - BL31 EL3 SMCs (ALL CPU0-pinned):
 *       0xC3002501 (NPU profile/clock/volt), 0xC3002300 (XCTRL_CPU status per xr_regulator.ko),
 *       0xC3000C00 (flowctrl cfg), 0xC3001B00 (flowctrl vote), 0xC3000402..0xC3000409 (VDSP/HPC)
 *
 * Hard SEA-Safety & Architecture Invariants (v1.0.1.0):
 *   - ZERO-SEA BOOT: IRP_MN_START_DEVICE & boot worker execute strictly read-only Stage 1..3 telemetry
 *     and NEVER map or access 0xE9400000 (npu_smmu) or 0xE9626000 (hpc_mbox) at boot!
 *   - EXPLICIT POWER-PROBE: Access to 0xE9400000 / 0xE9626000 is unlocked ONLY via explicit
 *     IOCTL_O1NPU_POWER_PROBE (o1npuctl.exe --power-probe) / POWER_CTRL after Mode 3 1->0->1 handshake
 *     AND CPU0 SMC 0xC3002300 (rc==0, powered!=0) AND 0xC3002501 (rc==0, freq>0, volt>0, active==0x2EE).
 *   - STAGED WRITE-THROUGH LOGGING: Every stage flushes \??\C:\Windows\O1Drivers\o1npu.log with
 *     FILE_WRITE_THROUGH so zero diagnostics are ever lost on unexpected halt.
 *   - Compiled with -mgeneral-regs-only (0 SIMD/NEON/FP instructions)
 *   - Linked with /dll (valid ARM64 .reloc table, prevents Error 487)
 *   - PRJ-060 TrustZone Firewall: NEVER accesses NPU Secure CRG, GPU CRG, PERI_CRG>=+0x800, LPCTRL_GPU>=+0x800
 *   - Every BL31 SMC pinned to CPU0 via KeSetSystemGroupAffinityThread(Mask=1) + KeRevertToUserGroupAffinityThread
 *   - Clean power-down of npu_subsys/npu_vdsp/npu_ocm & LPIS_ACTRL IDLE restore on STOP/REMOVE/SURPRISE_REMOVAL
 */

#include <stddef.h>
#include <stdint.h>

#include "o1npu_regs.h"
#include "o1npu_ioctl.h"
#include "o1npu_core.h"

#ifndef O1NPU_BOARD_ID
#define O1NPU_BOARD_ID O1NPU_BOARD_JINGHU
#endif

#ifndef O1NPU_HOST_TEST

/* =========================================================================
 * Minimal Windows 11 ARM64 WDM ABI (Verified Build 26100/26200 ntoskrnl.exe)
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
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_NO_MEMORY                ((NTSTATUS)0xC0000017L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_DEVICE_BUSY              ((NTSTATUS)0x80000011L)
#define STATUS_DEVICE_NOT_READY         ((NTSTATUS)0xC00000A3L)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_IO_DEVICE_ERROR          ((NTSTATUS)0xC0000185L)
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                   0x00
#define IRP_MJ_CLOSE                    0x02
#define IRP_MJ_DEVICE_CONTROL           0x0E
#define IRP_MJ_CLEANUP                  0x12
#define IRP_MJ_POWER                    0x16
#define IRP_MJ_SYSTEM_CONTROL           0x17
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

typedef struct _O1N_MUTEX {
    __attribute__((aligned(16))) uint8_t opaque[96];
} O1N_MUTEX;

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
    UCHAR CancelIrql;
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
    PVOID CancelRoutine;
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

__declspec(dllimport) PVOID          MmMapIoSpace(ULONGLONG PhysicalAddress, SIZE_T NumberOfBytes, int CacheType);
__declspec(dllimport) void           MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) void           RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS       IoCreateDevice(DRIVER_OBJECT *DriverObject, ULONG DeviceExtensionSize, PUNICODE_STRING DeviceName, ULONG DeviceType, ULONG DeviceCharacteristics, BOOLEAN Exclusive, DEVICE_OBJECT **DeviceObject);
__declspec(dllimport) void           IoDeleteDevice(DEVICE_OBJECT *DeviceObject);
__declspec(dllimport) DEVICE_OBJECT *IoAttachDeviceToDeviceStack(DEVICE_OBJECT *SourceDevice, DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) void           IoDetachDevice(DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) NTSTATUS       IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
__declspec(dllimport) NTSTATUS       IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);
__declspec(dllimport) NTSTATUS       IofCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void           IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) NTSTATUS       PoCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void           PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) void           KeInitializeEvent(KEVENT *Event, int Type, BOOLEAN State);
__declspec(dllimport) LONG           KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) void           KeInitializeMutex(PVOID Mutex, ULONG Level);
__declspec(dllimport) LONG           KeReleaseMutex(PVOID Mutex, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS       KeWaitForSingleObject(PVOID Object, int WaitReason, char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Timeout);
__declspec(dllimport) NTSTATUS       KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Interval);
__declspec(dllimport) void           KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) void           KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) void           KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) NTSTATUS       PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS       PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS       ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInformation);
__declspec(dllimport) void           ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS       ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LARGE_INTEGER *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS       ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LARGE_INTEGER *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS       ZwClose(HANDLE Handle);

static inline void o1n_mutex_init(O1N_MUTEX *m)   { KeInitializeMutex(m, 0u); }
static inline void o1n_mutex_lock(O1N_MUTEX *m)   { (void)KeWaitForSingleObject(m, 0, 0, 0, NULL); }
static inline void o1n_mutex_unlock(O1N_MUTEX *m) { (void)KeReleaseMutex(m, 0); }

/* =========================================================================
 * Freestanding Memory Helpers, ARM64 Timers & CPU0-Pinned BL31 SMC
 * ========================================================================= */

static void o1n_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void o1n_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
}

static inline uint64_t o1n_read_cntpct(void) {
    uint64_t v = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}

static inline uint64_t o1n_read_cntfrq(void) {
    uint64_t f = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return (f >= 1000000ULL && f <= 1000000000ULL) ? f : 38400000ULL;
}

static inline uint64_t o1n_now_us(void) {
    uint64_t c = o1n_read_cntpct();
    uint64_t f = o1n_read_cntfrq();
    return (c * 1000000ULL) / f;
}

static void o1n_sleep_ms(uint32_t ms) {
    LARGE_INTEGER interval;
    interval.QuadPart = -(LONGLONG)ms * 10000LL;
    (void)KeDelayExecutionThread(0, 0, &interval);
}

/* ALL BL31 SMC calls strictly pinned to CPU0 (XRING O1 EL3 requirement) */
static void o1n_smc_call5_cpu0(
    uint64_t fid, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
    uint64_t out[5])
{
    GROUP_AFFINITY aff, prev;
    o1n_memzero(&aff, sizeof(aff));
    o1n_memzero(&prev, sizeof(prev));
    aff.Mask  = 1ULL;
    aff.Group = 0U;
    KeSetSystemGroupAffinityThread(&aff, &prev);

    register uint64_t x0 __asm__("x0") = fid;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    register uint64_t x4 __asm__("x4") = a4;
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4)
                     :
                     : "x5", "x6", "x7", "memory");

    KeRevertToUserGroupAffinityThread(&prev);
    out[0] = x0; out[1] = x1; out[2] = x2; out[3] = x3; out[4] = x4;
}

/* =========================================================================
 * Bounded MMIO Window with PRJ-060 TrustZone Firewall Enforcement
 * ========================================================================= */

typedef struct _O1N_MMIO {
    volatile uint8_t *base;
    uint64_t          phys_base;
    uint32_t          map_size;
    uint32_t          safe_limit;
} O1N_MMIO;

static int o1n_mmio_map(O1N_MMIO *w, uint64_t phys, uint32_t map_size, uint32_t safe_limit) {
    o1n_memzero(w, sizeof(*w));
    if (safe_limit == 0U || safe_limit > map_size) return 0;
    if (!o1npu_is_phys_addr_allowed(phys, 0U, 4U)) return 0;
    if (!o1npu_is_phys_addr_allowed(phys, safe_limit - 4U, 4U)) return 0;
    w->base = (volatile uint8_t *)MmMapIoSpace(phys, map_size, 0);
    if (!w->base) return 0;
    w->phys_base  = phys;
    w->map_size   = map_size;
    w->safe_limit = safe_limit;
    return 1;
}

static void o1n_mmio_unmap(O1N_MMIO *w) {
    if (w->base) {
        MmUnmapIoSpace((PVOID)w->base, w->map_size);
        w->base = NULL;
    }
    w->phys_base  = 0ULL;
    w->map_size   = 0U;
    w->safe_limit = 0U;
}

static inline uint32_t o1n_mmio_rd32(const O1N_MMIO *w, uint32_t off) {
    if (!w->base || off + 4U > w->safe_limit) return 0U;
    if (!o1npu_is_phys_addr_allowed(w->phys_base, off, 4U)) return 0U;
    uint32_t v = *(const volatile uint32_t *)(w->base + off);
    __asm__ volatile("dmb ld" ::: "memory");
    return v;
}

static inline void o1n_mmio_wr32(const O1N_MMIO *w, uint32_t off, uint32_t val) {
    if (!w->base || off + 4U > w->safe_limit) return;
    if (!o1npu_is_phys_addr_allowed(w->phys_base, off, 4U)) return;
    __asm__ volatile("dmb st" ::: "memory");
    *(volatile uint32_t *)(w->base + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

/* =========================================================================
 * Lightweight Diagnostic Log Buffer -> \??\C:\Windows\O1Drivers\o1npu.log
 * Flushed after every stage with FILE_WRITE_THROUGH (0x00000002)
 * ========================================================================= */

#define O1N_LOG_CAP                     8192U
#define FILE_WRITE_THROUGH              0x00000002U
#define FILE_SYNCHRONOUS_IO_NONALERT    0x00000020U
#define FILE_NON_DIRECTORY_FILE         0x00000040U

typedef struct _O1N_LOG {
    char     buf[O1N_LOG_CAP];
    uint32_t len;
} O1N_LOG;

static void o1n_log_str(O1N_LOG *l, const char *s) {
    if (!l || !s) return;
    while (*s && l->len + 1U < O1N_LOG_CAP) {
        l->buf[l->len++] = *s++;
    }
    l->buf[l->len] = '\0';
}

static void o1n_log_hex32(O1N_LOG *l, uint32_t v) {
    static const char hx[] = "0123456789ABCDEF";
    char tmp[11];
    tmp[0] = '0'; tmp[1] = 'x';
    for (int i = 0; i < 8; ++i) tmp[2 + i] = hx[(v >> (28 - i * 4)) & 0xFU];
    tmp[10] = '\0';
    o1n_log_str(l, tmp);
}

static void o1n_log_u64(O1N_LOG *l, uint64_t v) {
    char rev[24], out[24];
    int n = 0;
    if (v == 0ULL) { o1n_log_str(l, "0"); return; }
    while (v && n < 22) { rev[n++] = (char)('0' + (v % 10ULL)); v /= 10ULL; }
    for (int i = 0; i < n; ++i) out[i] = rev[n - 1 - i];
    out[n] = '\0';
    o1n_log_str(l, out);
}

static void o1n_log_i32(O1N_LOG *l, int32_t v) {
    if (v < 0) {
        o1n_log_str(l, "-");
        o1n_log_u64(l, (uint64_t)(-(int64_t)v));
    } else {
        o1n_log_u64(l, (uint64_t)v);
    }
}

static void o1n_flush_log_file(const O1N_LOG *l) {
    if (!l || l->len == 0U) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1npu.log");
    OBJECT_ATTRIBUTES oa;
    o1n_memzero(&oa, sizeof(oa));
    oa.Length     = (ULONG)sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240U; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */

    HANDLE hf = NULL;
    IO_STATUS_BLOCK iosb;
    o1n_memzero(&iosb, sizeof(iosb));
    /* FILE_GENERIC_WRITE=0x40100080, FILE_OVERWRITE_IF=5, FILE_WRITE_THROUGH | SYNCHRONOUS_IO_NONALERT | NON_DIRECTORY_FILE */
    const ULONG opts = FILE_WRITE_THROUGH | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE;
    NTSTATUS st = ZwCreateFile(&hf, 0x40100080U, &oa, &iosb, NULL, 0x80U, 1U, 5U, opts, NULL, 0U);
    if (NT_SUCCESS(st) && hf) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, (PVOID)l->buf, l->len, NULL, NULL);
        (void)ZwClose(hf);
    }
}

/* =========================================================================
 * Device Extension
 * ========================================================================= */

#define O1NPU_NUM_PRIORITIES 4U /* xrp_queue priority levels 0..3 */

typedef struct _O1NPU_EXT {
    DEVICE_OBJECT    *Fdo;
    DEVICE_OBJECT    *LowerDevice;
    PVOID             WorkerThreadObj;
    volatile int32_t  StopFlag;
    int32_t           SymLinkCreated;
    O1N_MUTEX         DevLock;

    /* Mapped hardware apertures */
    O1N_MMIO          VoteMng;      /* 0xEB010000 (always-on safe) */
    O1N_MMIO          LpisHwLock;   /* 0xE1500000 (always-on safe) */
    O1N_MMIO          LpisActrl;    /* 0xE1508000 (always-on safe) */
    O1N_MMIO          NpuSmmu;      /* 0xE9400000 (ONLY while npu_subsys ON) */
    O1N_MMIO          HpcMbox;      /* 0xE9626000 (ONLY while npu_subsys ON) */

    /* Hardware state */
    uint32_t          Stage;
    uint32_t          HwReady;
    uint32_t          Capabilities;
    uint32_t          PowerMask;
    uint32_t          UsageClaimedByUs;
    uint32_t          BootRc;
    uint64_t          BringupUs;

    /* Cached silicon identity */
    uint32_t          SmmuIdr0;
    uint32_t          SmmuIdr1;
    uint32_t          SmmuIdr3;
    uint32_t          SmmuIdr5;
    uint32_t          SmmuIdrMatch;
    uint32_t          MboxRis[3];

    /* Counters & 4-priority VirtIO split vring queues */
    uint64_t          TasksSubmitted;
    uint64_t          TasksCompleted;
    uint64_t          MboxTxCount;
    O1NPU_VRING_QUEUE Vring[O1NPU_NUM_PRIORITIES];
    O1N_LOG           BringupLog;
} O1NPU_EXT;

/* =========================================================================
 * Low-Level Hardware Primitives & Core HW Ops Adapter (Caller holds e->DevLock)
 * ========================================================================= */

static uint32_t o1n_ops_rd32(void *ctx, uint64_t phys_base, uint32_t off) {
    const O1NPU_EXT *e = (const O1NPU_EXT *)ctx;
    if (!e) return 0U;
    if (phys_base == XRING_NPU_VOTE_MNG_BASE)    return o1n_mmio_rd32(&e->VoteMng, off);
    if (phys_base == XRING_LPIS_HWSPINLOCK_BASE) return o1n_mmio_rd32(&e->LpisHwLock, off);
    if (phys_base == XRING_LPIS_ACTRL_BASE)      return o1n_mmio_rd32(&e->LpisActrl, off);
    /* Double-gated subsys MMIO: NEVER touch 0xE9400000 or 0xE9626000 unless SMC confirmed power */
    if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) && (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED)) {
        if (phys_base == XRING_NPU_SMMU_BASE) return o1n_mmio_rd32(&e->NpuSmmu, off);
        if (phys_base == XRING_HPC_MBOX_BASE) return o1n_mmio_rd32(&e->HpcMbox, off);
    }
    return 0U;
}

static void o1n_ops_wr32(void *ctx, uint64_t phys_base, uint32_t off, uint32_t val) {
    const O1NPU_EXT *e = (const O1NPU_EXT *)ctx;
    if (!e) return;
    if (phys_base == XRING_NPU_VOTE_MNG_BASE)    { o1n_mmio_wr32(&e->VoteMng, off, val); return; }
    if (phys_base == XRING_LPIS_HWSPINLOCK_BASE) { o1n_mmio_wr32(&e->LpisHwLock, off, val); return; }
    if (phys_base == XRING_LPIS_ACTRL_BASE)      { o1n_mmio_wr32(&e->LpisActrl, off, val); return; }
    if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) && (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED)) {
        if (phys_base == XRING_HPC_MBOX_BASE)    { o1n_mmio_wr32(&e->HpcMbox, off, val); return; }
    }
}

static void o1n_ops_stall_us(void *ctx, uint32_t us) {
    (void)ctx;
    KeStallExecutionProcessor(us);
}

static void o1n_ops_smc5(void *ctx, uint64_t fid, uint64_t a1, uint64_t a2,
                         uint64_t a3, uint64_t a4, uint64_t out[5]) {
    (void)ctx;
    o1n_smc_call5_cpu0(fid, a1, a2, a3, a4, out);
}

static void o1n_build_hw_ops(O1NPU_EXT *e, O1NPU_HW_OPS *ops) {
    ops->ctx      = e;
    ops->rd32     = o1n_ops_rd32;
    ops->wr32     = o1n_ops_wr32;
    ops->stall_us = o1n_ops_stall_us;
    ops->smc5     = o1n_ops_smc5;
}

static int o1n_hwlock_acquire(const O1NPU_EXT *e, O1NPU_HWLOCK_SPEC *spec_out) {
    if (!e->LpisHwLock.base) return -1;
    if (o1npu_hwlock_compute(XRING_HPC_HWLOCK_GLOBAL_ID, XRING_HWLOCK_ACPU_MID, spec_out) != 0) {
        return -2;
    }
    uint32_t mid_off = spec_out->use_mid_h ? spec_out->mid_h_off : spec_out->mid_l_off;
    for (uint32_t tries = 0U; tries < 2000U; ++tries) {
        o1n_mmio_wr32(&e->LpisHwLock, spec_out->req_off, spec_out->req_val);
        uint32_t cur = o1n_mmio_rd32(&e->LpisHwLock, mid_off);
        if (((cur >> spec_out->mid_shift) & 0xFFU) == XRING_HWLOCK_ACPU_MID) {
            return 0;
        }
        KeStallExecutionProcessor(5U);
    }
    return -3; /* Timed out waiting for LPIS hwspinlock #83 */
}

static void o1n_hwlock_release(const O1NPU_EXT *e, const O1NPU_HWLOCK_SPEC *spec) {
    if (!e->LpisHwLock.base || !spec) return;
    o1n_mmio_wr32(&e->LpisHwLock, spec->req_off, spec->clr_val);
}

static int o1n_claim_npu_usage_locked(O1NPU_EXT *e, uint32_t *status_out) {
    if (!e->LpisActrl.base) return -1;
    O1NPU_HWLOCK_SPEC spec;
    int rc = o1n_hwlock_acquire(e, &spec);
    if (rc != 0) return rc;

    uint32_t raw = o1n_mmio_rd32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE);
    uint32_t st  = o1npu_decode_usage_status(raw);
    if (st == XRING_NPU_USAGE_IDLE) {
        o1n_mmio_wr32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE,
                      o1npu_encode_usage_write(XRING_NPU_USAGE_ACPU));
        e->UsageClaimedByUs = 1U;
        st = XRING_NPU_USAGE_ACPU;
        rc = 0;
    } else if (st == XRING_NPU_USAGE_ACPU) {
        rc = 0;
    } else {
        /* NPU actively owned by another subsystem (e.g. ISP/XCTRL) -> do not stomp */
        rc = -4;
    }
    o1n_hwlock_release(e, &spec);
    if (status_out) *status_out = st;
    return rc;
}

static void o1n_release_npu_usage_locked(O1NPU_EXT *e) {
    if (!e->UsageClaimedByUs || !e->LpisActrl.base) return;
    O1NPU_HWLOCK_SPEC spec;
    if (o1n_hwlock_acquire(e, &spec) == 0) {
        uint32_t raw = o1n_mmio_rd32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE);
        if (o1npu_decode_usage_status(raw) == XRING_NPU_USAGE_ACPU) {
            o1n_mmio_wr32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE,
                          o1npu_encode_usage_write(XRING_NPU_USAGE_IDLE));
        }
        o1n_hwlock_release(e, &spec);
    }
    e->UsageClaimedByUs = 0U;
}

/* Hardened VoteMng Mode 3 power domain vote (xr_vote_mng.ko + 0xC3002300 + 0xC3002501 verified).
 * NEVER ignores SMC failure or treats idle ack=1 (spin=0) as power-on! */
static int o1n_vote_m3_single_locked(
    O1NPU_EXT *e, uint32_t single_domain_bit, int enable,
    O1NPU_M3_HANDSHAKE *hs_out, O1NPU_SMC_POWER_STATUS *smc_out)
{
    if (!e->VoteMng.base) return O1NPU_GATE_ERR_NO_VOTE_IDLE;
    uint32_t arb = 0U;
    if (o1npu_m3_domain_to_arb(single_domain_bit, &arb) != 0) return -2;

    O1NPU_HW_OPS ops;
    o1n_build_hw_ops(e, &ops);
    O1NPU_M3_HANDSHAKE hs;
    O1NPU_SMC_POWER_STATUS smc;
    o1n_memzero(&hs, sizeof(hs));
    o1n_memzero(&smc, sizeof(smc));

    int gate_rc = o1npu_m3_vote_guarded(&ops, arb, XRING_NPU_M3_DEFAULT_CH, enable, &hs, &smc);
    if (hs_out)  *hs_out  = hs;
    if (smc_out) *smc_out = smc;

    if (enable) {
        const int xctrl_is_powered = o1npu_is_xctrl_powered(&smc);
        const int prof_is_active   = o1npu_is_npu_profile_active(&smc);
        const int smc_ok           = (gate_rc == O1NPU_GATE_ALLOW && xctrl_is_powered && prof_is_active) ? 1 : 0;
        if (!smc_ok) {
            /* HARD INTERCEPT: Do NOT set PowerMask on Mode 3 idle ack=1 false positive or SMC failure! */
            if (hs.ack_before && !hs.was_already_on) {
                /* Best-effort retract vote so arbiter stays clean */
                o1n_mmio_wr32(&e->VoteMng, XRING_VM_M3_VOTE_REG(arb),
                              o1npu_m3_vote_word(XRING_NPU_M3_DEFAULT_CH, 0));
            }
            return (gate_rc != 0) ? gate_rc : O1NPU_GATE_ERR_XCTRL_NOT_POWERED;
        }
        e->PowerMask |= single_domain_bit;
        if (single_domain_bit == O1NPU_PWR_DOMAIN_SUBSYS) {
            e->Capabilities |= O1NPU_CAP_SMC_POWER_CONFIRMED;
        }
    } else {
        e->PowerMask &= ~single_domain_bit;
        if (single_domain_bit == O1NPU_PWR_DOMAIN_SUBSYS) {
            e->Capabilities &= ~O1NPU_CAP_SMC_POWER_CONFIRMED;
        }
        if (gate_rc != O1NPU_GATE_ALLOW) return gate_rc;
    }
    return O1NPU_GATE_ALLOW;
}

static void o1n_unmap_subsys_mmio_locked(O1NPU_EXT *e) {
    o1n_mmio_unmap(&e->HpcMbox);
    o1n_mmio_unmap(&e->NpuSmmu);
    e->Capabilities &= ~(O1NPU_CAP_MBOX_MAPPED | O1NPU_CAP_SMMU_IDR_VERIFIED);
}

static int o1n_map_and_probe_subsys_locked(O1NPU_EXT *e) {
    /* Double-gated: MUST have both PowerMask AND SMC-confirmed power & clock ready! */
    if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) == 0U ||
        (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED) == 0U) {
        return O1NPU_GATE_ERR_BOOT_POLICY_BLOCK;
    }

    if (!e->NpuSmmu.base) {
        if (o1n_mmio_map(&e->NpuSmmu, XRING_NPU_SMMU_BASE,
                         XRING_NPU_SMMU_MAP_SIZE, XRING_NPU_SMMU_MAP_SIZE)) {
            e->SmmuIdr0 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR0);
            e->SmmuIdr1 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR1);
            e->SmmuIdr3 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR3);
            e->SmmuIdr5 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR5);
            e->SmmuIdrMatch = (uint32_t)o1npu_smmu_verify_idrs(
                e->SmmuIdr0, e->SmmuIdr1, e->SmmuIdr3, e->SmmuIdr5);
            if (e->SmmuIdrMatch) {
                e->Capabilities |= O1NPU_CAP_SMMU_IDR_VERIFIED;
            }
        }
    }
    if (!e->HpcMbox.base) {
        if (o1n_mmio_map(&e->HpcMbox, XRING_HPC_MBOX_BASE,
                         XRING_HPC_MBOX_SIZE, XRING_HPC_MBOX_SIZE)) {
            e->MboxRis[0] = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_RIS(2U));
            e->MboxRis[1] = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_RIS(3U));
            e->MboxRis[2] = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_RIS(4U));
            e->Capabilities |= O1NPU_CAP_MBOX_MAPPED;
        }
    }
    return (e->NpuSmmu.base && e->HpcMbox.base) ? 0 : -2;
}

/* Explicit gated power-on & SMMU/MBOX probe (invoked ONLY via --power-probe / IOCTL) */
static void o1n_power_probe_locked(O1NPU_EXT *e, O1NPU_POWER_PROBE_REPLY *rep) {
    O1N_LOG *log = &e->BringupLog;
    o1n_memzero(rep, sizeof(*rep));

    o1n_log_str(log, "--- Explicit --power-probe requested ---\r\n");
    o1n_flush_log_file(log);

    if (!e->VoteMng.base || !e->LpisHwLock.base || !e->LpisActrl.base) {
        rep->gate_rc = O1NPU_GATE_ERR_NO_VOTE_IDLE;
        o1n_log_str(log, "Power-Probe ABORT: always-on apertures not mapped\r\n");
        o1n_flush_log_file(log);
        return;
    }

    uint32_t usage = 0U;
    int usage_rc = o1n_claim_npu_usage_locked(e, &usage);
    if (usage_rc != 0) {
        rep->gate_rc = O1NPU_GATE_ERR_USAGE_CONFLICT;
        o1n_log_str(log, "Power-Probe HARD-BLOCKED: LPIS usage conflict status=");
        o1n_log_u64(log, usage); o1n_log_str(log, "\r\n");
        o1n_flush_log_file(log);
        return;
    }

    O1NPU_M3_HANDSHAKE hs;
    O1NPU_SMC_POWER_STATUS smc;
    o1n_memzero(&hs, sizeof(hs));
    o1n_memzero(&smc, sizeof(smc));

    int gate_rc = o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_SUBSYS, 1, &hs, &smc);
    rep->gate_rc           = (int32_t)gate_rc;
    rep->ack_before        = hs.ack_before;
    rep->ack_saw_busy      = hs.saw_busy_low;
    rep->ack_after         = hs.ack_after;
    rep->ack_spin_count    = hs.spin_count;
    rep->xctrl_smc_rc      = (uint32_t)smc.xctrl_rc;
    rep->xctrl_powered     = (uint32_t)o1npu_is_xctrl_powered(&smc);
    rep->profile_smc_rc    = (uint32_t)smc.prof_rc;
    rep->profile_freq0_khz = (uint32_t)smc.prof_freq0_khz;
    rep->profile_volt_raw  = (uint32_t)smc.prof_volt_raw;
    rep->profile_active    = (uint32_t)smc.prof_active_flag;
    rep->power_mask        = e->PowerMask;

    o1n_log_str(log, "Power-Probe Gate rc="); o1n_log_i32(log, (int32_t)gate_rc);
    o1n_log_str(log, " ack_pre=");  o1n_log_u64(log, hs.ack_before);
    o1n_log_str(log, " saw_busy="); o1n_log_u64(log, hs.saw_busy_low);
    o1n_log_str(log, " ack_post="); o1n_log_u64(log, hs.ack_after);
    o1n_log_str(log, " spin=");     o1n_log_u64(log, hs.spin_count);
    o1n_log_str(log, " xctrl_rc="); o1n_log_hex32(log, (uint32_t)smc.xctrl_rc);
    o1n_log_str(log, " xctrl_pwr=");o1n_log_u64(log, rep->xctrl_powered);
    o1n_log_str(log, " prof_rc=");  o1n_log_hex32(log, (uint32_t)smc.prof_rc);
    o1n_log_str(log, " freq0=");    o1n_log_u64(log, smc.prof_freq0_khz);
    o1n_log_str(log, " volt=");     o1n_log_u64(log, smc.prof_volt_raw);
    o1n_log_str(log, " active=");   o1n_log_hex32(log, (uint32_t)smc.prof_active_flag);
    o1n_log_str(log, "\r\n");

    if (gate_rc != O1NPU_GATE_ALLOW) {
        /* HARD-BLOCKED: ZERO access to 0xE9400000 (npu_smmu) or 0xE9626000 (hpc_mbox)! */
        o1n_release_npu_usage_locked(e);
        o1n_log_str(log, "HARD-BLOCKED: 0xE9400000/0xE9626000 NOT ACCESSED\r\n");
        o1n_flush_log_file(log);
        return;
    }

    rep->probe_allowed = 1U;
    e->Stage = 4U;
    o1n_log_str(log, "Stage 4 CONFIRMED -> probing npu_smmu & hpc_mbox\r\n");
    o1n_flush_log_file(log);

    int sub_rc = o1n_map_and_probe_subsys_locked(e);
    rep->smmu_probed    = (e->NpuSmmu.base != NULL) ? 1U : 0U;
    rep->smmu_idr_match = e->SmmuIdrMatch;
    rep->mbox_probed    = (e->HpcMbox.base != NULL) ? 1U : 0U;
    rep->power_mask     = e->PowerMask;
    if (sub_rc == 0) {
        e->Stage = 6U;
    } else {
        e->Stage = 5U;
    }

    o1n_log_str(log, "Stage 5 SMMU IDR0="); o1n_log_hex32(log, e->SmmuIdr0);
    o1n_log_str(log, " IDR1="); o1n_log_hex32(log, e->SmmuIdr1);
    o1n_log_str(log, " IDR3="); o1n_log_hex32(log, e->SmmuIdr3);
    o1n_log_str(log, " IDR5="); o1n_log_hex32(log, e->SmmuIdr5);
    o1n_log_str(log, " match="); o1n_log_u64(log, e->SmmuIdrMatch);
    o1n_log_str(log, " MBOX RIS2="); o1n_log_hex32(log, e->MboxRis[0]);
    o1n_log_str(log, "\r\n");
    o1n_flush_log_file(log);
}

/* PRJ-060 runtime self-test (all >= +0x800 forbidden windows MUST be rejected) */
static int o1n_selftest_prj060_guard(void) {
    const uint64_t npu_crg_base  = 0xE9C64000ULL;
    const uint64_t gpu_crg_base  = 0xE9E01000ULL;
    const uint64_t peri_crg_base = 0xEC001000ULL;
    const uint64_t lpctrl_base   = 0xE9E03000ULL;
    if (o1npu_is_phys_addr_allowed(npu_crg_base,  0x800U, 4U)) return 0;
    if (o1npu_is_phys_addr_allowed(gpu_crg_base,  0x800U, 4U)) return 0;
    if (o1npu_is_phys_addr_allowed(peri_crg_base, 0x800U, 4U)) return 0;
    if (o1npu_is_phys_addr_allowed(lpctrl_base,   0x800U, 4U)) return 0;
    if (!o1npu_is_phys_addr_allowed(XRING_NPU_VOTE_MNG_BASE, XRING_VM_M3_VOTE_REG(1U), 4U)) return 0;
    if (!o1npu_is_phys_addr_allowed(XRING_HPC_MBOX_BASE, HPC_IPCM_RIS(2U), 4U)) return 0;
    return 1;
}

/* =========================================================================
 * 0-SEA Telemetry-Only Boot Bringup Worker (Stage 1..3) & Clean Teardown
 * NEVER maps or touches 0xE9400000 (npu_smmu) or 0xE9626000 (hpc_mbox) at boot!
 * ========================================================================= */

static void o1n_bringup_worker(PVOID ctx) {
    O1NPU_EXT *e = (O1NPU_EXT *)ctx;
    O1N_LOG *log = &e->BringupLog;

    o1n_sleep_ms(500U);
    if (__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) {
        (void)PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }

    uint64_t t0 = o1n_now_us();
    o1n_mutex_lock(&e->DevLock);
    o1n_memzero(log, sizeof(*log));

    o1n_log_str(log, "=== o1npu.sys v1.0.1.1 Safe Telemetry-Only Boot Bringup ===\r\n");
    o1n_log_str(log, (O1NPU_BOARD_ID == O1NPU_BOARD_DIJUN) ? "Board: dijun (Xiaomi 15S Pro)\r\n"
                                                            : "Board: jinghu (Xiaomi Pad 7 Ultra)\r\n");
    o1n_log_str(log, "Policy: Stage 1..3 RO telemetry only; subsys MMIO gated behind --power-probe\r\n");
    o1n_flush_log_file(log);

    /* Stage 1: Map ONLY always-on safe control apertures + initialize VirtIO vrings */
    int ok_vm   = o1n_mmio_map(&e->VoteMng,    XRING_NPU_VOTE_MNG_BASE,    XRING_NPU_VOTE_MNG_SIZE,    XRING_NPU_VOTE_MNG_SIZE);
    int ok_lock = o1n_mmio_map(&e->LpisHwLock, XRING_LPIS_HWSPINLOCK_BASE, XRING_LPIS_HWSPINLOCK_SIZE, XRING_LPIS_HWSPINLOCK_SIZE);
    int ok_act  = o1n_mmio_map(&e->LpisActrl,  XRING_LPIS_ACTRL_BASE,      XRING_LPIS_ACTRL_SIZE,      XRING_LPIS_ACTRL_SIZE);
    if (ok_vm)               e->Capabilities |= O1NPU_CAP_VOTEMNG_READY;
    if (ok_lock && ok_act)   e->Capabilities |= O1NPU_CAP_LPIS_HWLOCK_READY;
    for (uint32_t q = 0U; q < O1NPU_NUM_PRIORITIES; ++q) {
        o1npu_vring_init(&e->Vring[q]);
    }
    e->Capabilities |= O1NPU_CAP_VRING_QUEUE_READY | O1NPU_CAP_MITEE_FW_PENDING;
    e->Stage = 1U;

    o1n_log_str(log, "Stage 1 Map always-on apertures: vm="); o1n_log_u64(log, (uint64_t)ok_vm);
    o1n_log_str(log, " hwlock="); o1n_log_u64(log, (uint64_t)ok_lock);
    o1n_log_str(log, " actrl=");  o1n_log_u64(log, (uint64_t)ok_act);
    o1n_log_str(log, "\r\n");
    o1n_flush_log_file(log);

    if (!ok_vm || !ok_lock || !ok_act) {
        e->BootRc = 1U;
        o1n_log_str(log, "FAIL Stage 1: failed to map VoteMng/LPIS apertures\r\n");
        goto done;
    }

    /* Stage 2 & Stage 3: Strictly Read-Only CPU0 SMC (0xC3002501 + 0xC3002300) &
     * LPIS / VoteMng M2/M3 telemetry (ZERO VoteMng writes, ZERO subsys MMIO access) */
    O1NPU_HW_OPS ops;
    O1NPU_BOOT_TELEM telem;
    o1n_build_hw_ops(e, &ops);
    o1n_memzero(&telem, sizeof(telem));
    (void)o1npu_boot_telemetry_readonly(&ops, &telem);

    if (telem.smc.prof_rc == 0ULL) {
        e->Capabilities |= O1NPU_CAP_BL31_SMC_PROFILE | O1NPU_CAP_VDSP_SMC_READY;
    }
    if (telem.smc.xctrl_rc == 0ULL) {
        e->Capabilities |= O1NPU_CAP_XCTRL_SMC_READY;
    }
    e->Stage = 2U;
    o1n_log_str(log, "Stage 2 BL31 0xC3002501 rc="); o1n_log_hex32(log, (uint32_t)telem.smc.prof_rc);
    o1n_log_str(log, " freq0_khz="); o1n_log_u64(log, telem.smc.prof_freq0_khz);
    o1n_log_str(log, " volt=");      o1n_log_u64(log, telem.smc.prof_volt_raw);
    o1n_log_str(log, " active=");    o1n_log_hex32(log, (uint32_t)telem.smc.prof_active_flag);
    o1n_log_str(log, " | 0xC3002300 rc="); o1n_log_hex32(log, (uint32_t)telem.smc.xctrl_rc);
    o1n_log_str(log, " x1="); o1n_log_u64(log, telem.smc.xctrl_x1);
    o1n_log_str(log, " x2="); o1n_log_u64(log, telem.smc.xctrl_x2);
    o1n_log_str(log, " x3="); o1n_log_u64(log, telem.smc.xctrl_x3);
    o1n_log_str(log, "\r\n");
    o1n_flush_log_file(log);

    e->Capabilities |= O1NPU_CAP_BOOT_TELEMETRY_ONLY;
    e->Stage   = 3U;
    e->HwReady = 1U;
    e->BootRc  = 0U;
    o1n_log_str(log, "Stage 3 RO Telemetry: LPIS usage="); o1n_log_u64(log, telem.lpis_usage_status);
    o1n_log_str(log, " hwlock83_mid="); o1n_log_u64(log, telem.lpis_hwlock83_mid);
    o1n_log_str(log, " M2 min/max/dmd="); o1n_log_u64(log, telem.vm_m2_min_mhz);
    o1n_log_str(log, "/"); o1n_log_u64(log, telem.vm_m2_max_mhz);
    o1n_log_str(log, "/"); o1n_log_u64(log, telem.vm_m2_dmd_mhz);
    o1n_log_str(log, " M3 ack(sub/vdsp/ocm)=");
    o1n_log_hex32(log, telem.vm_m3_ack_subsys); o1n_log_str(log, "/");
    o1n_log_hex32(log, telem.vm_m3_ack_vdsp);   o1n_log_str(log, "/");
    o1n_log_hex32(log, telem.vm_m3_ack_ocm);
    o1n_log_str(log, "\r\nStage 3 READY (0-SEA boot complete; run o1npuctl.exe --power-probe for gated subsys probe)\r\n");
    o1n_flush_log_file(log);

done:
    e->BringupUs = o1n_now_us() - t0;
    o1n_log_str(log, "Bringup elapsed us="); o1n_log_u64(log, e->BringupUs); o1n_log_str(log, "\r\n");
    o1n_flush_log_file(log);
    o1n_mutex_unlock(&e->DevLock);
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

static void o1n_teardown_hw(O1NPU_EXT *e) {
    o1n_mutex_lock(&e->DevLock);

    /* Unmap subsys-dependent MMIO BEFORE voting power domains OFF */
    o1n_unmap_subsys_mmio_locked(e);

    if (e->PowerMask & O1NPU_PWR_DOMAIN_VDSP) {
        (void)o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_VDSP, 0, NULL, NULL);
    }
    if (e->PowerMask & O1NPU_PWR_DOMAIN_OCM) {
        (void)o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_OCM, 0, NULL, NULL);
    }
    if (e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) {
        (void)o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_SUBSYS, 0, NULL, NULL);
    }

    o1n_release_npu_usage_locked(e);

    o1n_mmio_unmap(&e->LpisActrl);
    o1n_mmio_unmap(&e->LpisHwLock);
    o1n_mmio_unmap(&e->VoteMng);
    e->HwReady      = 0U;
    e->Capabilities = 0U;
    e->Stage        = 0U;

    o1n_mutex_unlock(&e->DevLock);
}

/* =========================================================================
 * IOCTL Dispatch (\Device\O1Npu / \DosDevices\O1Npu)
 * ========================================================================= */

static NTSTATUS o1n_dispatch_create_close(DEVICE_OBJECT *dev, IRP *irp) {
    (void)dev;
    irp->IoStatus.Status      = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1n_dispatch_ioctl(DEVICE_OBJECT *dev, IRP *irp) {
    O1NPU_EXT *e = (O1NPU_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code   = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen  = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf    = irp->AssociatedIrp.SystemBuffer;

    NTSTATUS  st   = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    if (!buf && (inLen > 0U || outLen > 0U)) {
        st = STATUS_INVALID_PARAMETER;
        goto done;
    }

    o1n_mutex_lock(&e->DevLock);

    switch (code) {
        case IOCTL_O1NPU_GET_INFO: {
            if (outLen < sizeof(O1NPU_INFO)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            O1NPU_INFO rep;
            o1n_memzero(&rep, sizeof(rep));
            rep.abi_version      = O1NPU_ABI_VERSION;
            rep.board_id         = (uint32_t)O1NPU_BOARD_ID;
            rep.stage            = e->Stage;
            rep.hw_ready         = e->HwReady;
            rep.capabilities     = e->Capabilities;
            rep.power_mask       = e->PowerMask;
            if (e->LpisActrl.base) {
                rep.npu_usage_status = o1npu_decode_usage_status(
                    o1n_mmio_rd32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE));
            }
            rep.opp_count = XRING_NPU_OPP_COUNT;
            for (uint32_t i = 0U; i < XRING_NPU_OPP_COUNT; ++i) {
                rep.opp_mhz[i] = g_o1npu_opp_mhz[i];
            }
            rep.smmu_idr0        = e->SmmuIdr0;
            rep.smmu_idr1        = e->SmmuIdr1;
            rep.smmu_idr3        = e->SmmuIdr3;
            rep.smmu_idr5        = e->SmmuIdr5;
            rep.smmu_idr_match   = e->SmmuIdrMatch;
            rep.mbox_ris_rpmsg   = e->MboxRis[0];
            rep.mbox_ris_resv0   = e->MboxRis[1];
            rep.mbox_ris_resv1   = e->MboxRis[2];
            rep.boot_rc          = e->BootRc;
            rep.bringup_us       = e->BringupUs;
            rep.mbox_phys_base   = XRING_HPC_MBOX_BASE;
            rep.smmu_phys_base   = XRING_NPU_SMMU_BASE;
            rep.ocm_phys_base    = XRING_NPU_OCM_PHYS_BASE;
            rep.ocm_size_bytes   = XRING_NPU_OCM_SIZE;
            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }

        case IOCTL_O1NPU_GET_TELEMETRY: {
            if (outLen < sizeof(O1NPU_TELEMETRY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            O1NPU_TELEMETRY tel;
            o1n_memzero(&tel, sizeof(tel));
            uint64_t prof[5] = { 0 };
            o1n_smc_call5_cpu0(XRING_FID_BL31_NPU_PROFILE_GET, 0ULL, 0ULL, 0ULL, 0ULL, prof);
            tel.bl31_profile_rc  = (uint32_t)prof[0];
            tel.bl31_freq0_khz   = (uint32_t)prof[1];
            tel.bl31_freq1_khz   = (uint32_t)prof[2];
            tel.bl31_volt_raw    = (uint32_t)prof[3];
            tel.bl31_active_flag = (uint32_t)prof[4];
            if (e->LpisActrl.base) {
                tel.lpis_usage_raw = o1n_mmio_rd32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE);
            }
            if (e->VoteMng.base) {
                tel.vm_min_mhz = o1npu_m2_decode_mhz(
                    o1n_mmio_rd32(&e->VoteMng, XRING_VM_M2_MIN_RES_REG(XRING_NPU_M2_ARB_FREQ)));
                tel.vm_max_mhz = o1npu_m2_decode_mhz(
                    o1n_mmio_rd32(&e->VoteMng, XRING_VM_M2_MAX_RES_REG(XRING_NPU_M2_ARB_FREQ)));
                tel.vm_dmd_mhz = o1npu_m2_decode_mhz(
                    o1n_mmio_rd32(&e->VoteMng, XRING_VM_M2_DMD_RES_REG(XRING_NPU_M2_ARB_FREQ)));
            }
            tel.power_mask = e->PowerMask;
            if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) &&
                (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED) && e->NpuSmmu.base) {
                tel.smmu_cr0    = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_CR0);
                tel.smmu_gerror = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_GERROR);
            }
            if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) &&
                (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED) && e->HpcMbox.base) {
                tel.mbox_ris[0] = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_RIS(2U));
                tel.mbox_ris[1] = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_RIS(3U));
                tel.mbox_ris[2] = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_RIS(4U));
            }
            tel.tasks_submitted = e->TasksSubmitted;
            tel.tasks_completed = e->TasksCompleted;
            tel.mbox_tx_count   = e->MboxTxCount;
            o1n_memcpy(buf, &tel, sizeof(tel));
            info = sizeof(tel);
            break;
        }

        case IOCTL_O1NPU_POWER_CTRL: {
            if (inLen < sizeof(O1NPU_POWER_REQ) || outLen < sizeof(O1NPU_POWER_REPLY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            O1NPU_POWER_REQ req;
            o1n_memcpy(&req, buf, sizeof(req));
            if (req.domain_mask == 0U || (req.domain_mask & ~O1NPU_PWR_DOMAIN_MASK) != 0U) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            if (!e->VoteMng.base) { st = STATUS_DEVICE_NOT_READY; break; }

            int hw_rc = 0;
            if (req.enable) {
                /* Safe order ON: SUBSYS first, then OCM, then VDSP */
                if ((req.domain_mask & (O1NPU_PWR_DOMAIN_VDSP | O1NPU_PWR_DOMAIN_OCM)) &&
                    !(e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) &&
                    !(req.domain_mask & O1NPU_PWR_DOMAIN_SUBSYS)) {
                    st = STATUS_INVALID_PARAMETER; break;
                }
                if (req.domain_mask & O1NPU_PWR_DOMAIN_SUBSYS) {
                    uint32_t u = 0U;
                    hw_rc = o1n_claim_npu_usage_locked(e, &u);
                    if (hw_rc == 0) {
                        hw_rc = o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_SUBSYS, 1, NULL, NULL);
                        if (hw_rc != 0) o1n_release_npu_usage_locked(e);
                    }
                    if (hw_rc == 0) (void)o1n_map_and_probe_subsys_locked(e);
                }
                if (hw_rc == 0 && (req.domain_mask & O1NPU_PWR_DOMAIN_OCM)) {
                    hw_rc = o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_OCM, 1, NULL, NULL);
                }
                if (hw_rc == 0 && (req.domain_mask & O1NPU_PWR_DOMAIN_VDSP)) {
                    hw_rc = o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_VDSP, 1, NULL, NULL);
                }
            } else {
                /* Safe order OFF: unmap subsys MMIO if turning SUBSYS off; VDSP & OCM before SUBSYS */
                if (req.domain_mask & O1NPU_PWR_DOMAIN_SUBSYS) {
                    o1n_unmap_subsys_mmio_locked(e);
                    if (e->PowerMask & O1NPU_PWR_DOMAIN_VDSP) {
                        (void)o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_VDSP, 0, NULL, NULL);
                    }
                    if (e->PowerMask & O1NPU_PWR_DOMAIN_OCM) {
                        (void)o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_OCM, 0, NULL, NULL);
                    }
                }
                if (hw_rc == 0 && (req.domain_mask & O1NPU_PWR_DOMAIN_VDSP)) {
                    hw_rc = o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_VDSP, 0, NULL, NULL);
                }
                if (hw_rc == 0 && (req.domain_mask & O1NPU_PWR_DOMAIN_OCM)) {
                    hw_rc = o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_OCM, 0, NULL, NULL);
                }
                if (hw_rc == 0 && (req.domain_mask & O1NPU_PWR_DOMAIN_SUBSYS)) {
                    hw_rc = o1n_vote_m3_single_locked(e, O1NPU_PWR_DOMAIN_SUBSYS, 0, NULL, NULL);
                    o1n_release_npu_usage_locked(e);
                }
            }

            O1NPU_POWER_REPLY rep;
            o1n_memzero(&rep, sizeof(rep));
            rep.power_mask = e->PowerMask;
            if (e->LpisActrl.base) {
                rep.npu_usage_status = o1npu_decode_usage_status(
                    o1n_mmio_rd32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE));
            }
            rep.hw_rc = hw_rc;
            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            st   = (hw_rc == 0) ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
            break;
        }

        case IOCTL_O1NPU_SET_FREQ: {
            if (inLen < sizeof(O1NPU_FREQ_REQ) || outLen < sizeof(O1NPU_FREQ_REPLY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            O1NPU_FREQ_REQ req;
            o1n_memcpy(&req, buf, sizeof(req));
            if (!o1npu_freq_is_valid_opp(req.min_mhz) ||
                !o1npu_freq_is_valid_opp(req.max_mhz) ||
                req.min_mhz > req.max_mhz) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            if (!e->VoteMng.base) { st = STATUS_DEVICE_NOT_READY; break; }

            /* Write Mode 2 arb=5 max (ch2) and min (ch0) per npu_freq_drv.c */
            o1n_mmio_wr32(&e->VoteMng,
                          XRING_VM_M2_MAX_VOTE_REG(XRING_NPU_M2_ARB_FREQ, XRING_NPU_M2_MAX_CH),
                          o1npu_m2_encode_vote(req.max_mhz));
            o1n_mmio_wr32(&e->VoteMng,
                          XRING_VM_M2_MIN_VOTE_REG(XRING_NPU_M2_ARB_FREQ, XRING_NPU_M2_MIN_CH),
                          o1npu_m2_encode_vote(req.min_mhz));
            KeStallExecutionProcessor(20U);

            O1NPU_FREQ_REPLY rep;
            o1n_memzero(&rep, sizeof(rep));
            rep.applied_min_mhz  = req.min_mhz;
            rep.applied_max_mhz  = req.max_mhz;
            rep.readback_min_mhz = o1npu_m2_decode_mhz(
                o1n_mmio_rd32(&e->VoteMng, XRING_VM_M2_MIN_RES_REG(XRING_NPU_M2_ARB_FREQ)));
            rep.readback_max_mhz = o1npu_m2_decode_mhz(
                o1n_mmio_rd32(&e->VoteMng, XRING_VM_M2_MAX_RES_REG(XRING_NPU_M2_ARB_FREQ)));
            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }

        case IOCTL_O1NPU_MBOX_XFER: {
            if (inLen < sizeof(O1NPU_MBOX_REQ) || outLen < sizeof(O1NPU_MBOX_REPLY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) == 0U ||
                (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED) == 0U ||
                !e->HpcMbox.base) {
                st = STATUS_DEVICE_NOT_READY; break;
            }
            O1NPU_MBOX_REQ req;
            O1NPU_MBOX_REPLY rep;
            o1n_memcpy(&req, buf, sizeof(req));
            o1n_memzero(&rep, sizeof(rep));

            if (req.op == O1NPU_MBOX_OP_STATUS) {
                if (req.channel >= HPC_MBOX_CHAN_MAX) { st = STATUS_INVALID_PARAMETER; break; }
                rep.sr       = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SR(req.channel));
                rep.send_reg = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SEND(req.channel));
                rep.dstatus  = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_DSTATUS(req.channel));
                rep.mstatus  = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_MSTATUS(req.channel));
            } else if (req.op == O1NPU_MBOX_OP_SEND) {
                if (o1npu_mbox_validate_tx(req.channel, req.dst_irq, req.ack_irq, req.word_count) != 0) {
                    st = STATUS_INVALID_PARAMETER; break;
                }
                /* Wait briefly for channel SEND register to be inactive */
                int idle = 0;
                for (uint32_t spin = 0U; spin < 200U; ++spin) {
                    if (o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SEND(req.channel)) == HPC_MBOX_SEND_INACTIVE) {
                        idle = 1; break;
                    }
                    KeStallExecutionProcessor(5U);
                }
                if (!idle) { st = STATUS_DEVICE_BUSY; break; }

                o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_SR(req.channel),   1U << req.ack_irq);
                o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_DEST(req.channel), 1U << req.dst_irq);
                o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_MODE(req.channel), HPC_MBOX_MODE_AUTO_ACK);
                o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_MCLR(req.channel), 0xFFFFFFFFU);
                for (uint32_t i = 0U; i < req.word_count; ++i) {
                    if (i < HPC_MBOX_DATA_REG_WORDS) {
                        o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_DAT(req.channel, i), req.words[i]);
                    } else {
                        o1n_mmio_wr32(&e->HpcMbox,
                                      HPC_IPCM_NDAT(req.channel, i - HPC_MBOX_DATA_REG_WORDS),
                                      req.words[i]);
                    }
                }
                o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_SEND(req.channel), HPC_MBOX_SEND_TRIGGER);
                e->MboxTxCount++;

                rep.sr         = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SR(req.channel));
                rep.send_reg   = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SEND(req.channel));
                rep.dstatus    = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_DSTATUS(req.channel));
                rep.mstatus    = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_MSTATUS(req.channel));
                rep.word_count = req.word_count;
            } else if (req.op == O1NPU_MBOX_OP_POLL_RX) {
                if (o1npu_mbox_validate_rx(req.channel) != 0) {
                    st = STATUS_INVALID_PARAMETER; break;
                }
                rep.sr       = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SR(req.channel));
                rep.send_reg = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SEND(req.channel));
                rep.dstatus  = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_DSTATUS(req.channel));
                rep.mstatus  = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_MSTATUS(req.channel));
                uint32_t max_w = (req.channel < HPC_MBOX_NDAT_CHAN_MAX)
                                     ? HPC_MBOX_MSG_MAX_WORDS : HPC_MBOX_DATA_REG_WORDS;
                for (uint32_t i = 0U; i < max_w; ++i) {
                    if (i < HPC_MBOX_DATA_REG_WORDS) {
                        rep.words[i] = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_DAT(req.channel, i));
                    } else {
                        rep.words[i] = o1n_mmio_rd32(&e->HpcMbox,
                                                     HPC_IPCM_NDAT(req.channel, i - HPC_MBOX_DATA_REG_WORDS));
                    }
                }
                rep.word_count = max_w;
                if (rep.send_reg == HPC_MBOX_SEND_TRIGGER) {
                    o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_SEND(req.channel), HPC_MBOX_SEND_ACK);
                    if (rep.dstatus != 0U) {
                        o1n_mmio_wr32(&e->HpcMbox, HPC_IPCM_DCLR(req.channel), rep.dstatus);
                    }
                }
            } else {
                st = STATUS_INVALID_PARAMETER; break;
            }

            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }

        case IOCTL_O1NPU_VDSP_CTRL: {
            if (inLen < sizeof(O1NPU_VDSP_REQ) || outLen < sizeof(O1NPU_VDSP_REPLY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) == 0U ||
                (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED) == 0U) {
                st = STATUS_DEVICE_NOT_READY; break;
            }
            O1NPU_VDSP_REQ req;
            o1n_memcpy(&req, buf, sizeof(req));

            uint64_t fid = 0ULL;
            uint64_t a1  = 0ULL;
            switch (req.op) {
                case O1NPU_VDSP_OP_READ_STAT:
                    fid = XRING_FID_BL31_HPC_XRP_READREG;
                    a1  = (uint64_t)(req.arg1 & 0x3U);
                    break;
                case O1NPU_VDSP_OP_DISRESET:
                    if (!(e->PowerMask & O1NPU_PWR_DOMAIN_VDSP)) { st = STATUS_DEVICE_NOT_READY; break; }
                    fid = XRING_FID_BL31_HPC_XRP_DISRESET;
                    break;
                case O1NPU_VDSP_OP_HALT:
                    if (!(e->PowerMask & O1NPU_PWR_DOMAIN_VDSP)) { st = STATUS_DEVICE_NOT_READY; break; }
                    fid = XRING_FID_BL31_HPC_XRP_HALT;
                    break;
                case O1NPU_VDSP_OP_RELEASE:
                    if (!(e->PowerMask & O1NPU_PWR_DOMAIN_VDSP)) { st = STATUS_DEVICE_NOT_READY; break; }
                    fid = XRING_FID_BL31_HPC_XRP_RELEASE;
                    break;
                case O1NPU_VDSP_OP_RESET:
                    if (!(e->PowerMask & O1NPU_PWR_DOMAIN_VDSP)) { st = STATUS_DEVICE_NOT_READY; break; }
                    fid = XRING_FID_BL31_HPC_XRP_RESET;
                    break;
                case O1NPU_VDSP_OP_NPU_SHUTDOWN:
                    fid = XRING_FID_BL31_HPC_SHUTDOWN;
                    break;
                default:
                    st = STATUS_INVALID_PARAMETER;
                    break;
            }
            if (!NT_SUCCESS(st)) break;

            uint64_t smc_out[5] = { 0 };
            o1n_smc_call5_cpu0(fid, a1, 0ULL, 0ULL, 0ULL, smc_out);

            O1NPU_VDSP_REPLY rep;
            o1n_memzero(&rep, sizeof(rep));
            rep.smc_a0     = smc_out[0];
            rep.smc_a1     = smc_out[1];
            rep.power_mask = e->PowerMask;
            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }

        case IOCTL_O1NPU_SUBMIT_TASK: {
            if (inLen < sizeof(O1NPU_TASK_SUBMIT) || outLen < sizeof(O1NPU_TASK_REPLY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            O1NPU_TASK_SUBMIT req;
            O1NPU_TASK_REPLY  rep;
            o1n_memcpy(&req, buf, sizeof(req));
            o1n_memzero(&rep, sizeof(rep));
            rep.client_tag = req.client_tag;

            if (req.priority >= O1NPU_NUM_PRIORITIES || req.payload_bytes > 48U) {
                rep.status = O1NPU_TASK_STATUS_INVAL;
                o1n_memcpy(buf, &rep, sizeof(rep));
                info = sizeof(rep);
                st   = STATUS_INVALID_PARAMETER;
                break;
            }

            O1NPU_VRING_QUEUE *q = &e->Vring[req.priority];
            uint32_t desc_idx = 0U, csum = 0U;
            uint64_t task_id  = 0ULL;

            if (req.op == O1NPU_TASK_OP_PING_TELEMETRY || req.op == O1NPU_TASK_OP_VRING_LOOPBACK) {
                int eq = o1npu_vring_enqueue(q, req.payload, req.payload_bytes,
                                             &desc_idx, &task_id, &csum);
                if (eq != 0) {
                    rep.status = O1NPU_TASK_STATUS_QUEUE_FULL;
                } else {
                    e->TasksSubmitted++;
                    uint32_t check = o1npu_crc32_simple(q->payload_pool[desc_idx], req.payload_bytes);
                    (void)o1npu_vring_complete_one(q, desc_idx, req.payload_bytes);
                    e->TasksCompleted++;
                    rep.task_id   = task_id;
                    rep.vring_idx = desc_idx;
                    rep.checksum  = check;
                    rep.status    = (check == csum) ? O1NPU_TASK_STATUS_OK : O1NPU_TASK_STATUS_INVAL;
                }
            } else if (req.op == O1NPU_TASK_OP_MBOX_KICK) {
                if ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) == 0U) {
                    rep.status = O1NPU_TASK_STATUS_POWER_OFF;
                } else {
                    int eq = o1npu_vring_enqueue(q, req.payload, req.payload_bytes,
                                                 &desc_idx, &task_id, &csum);
                    if (eq != 0) {
                        rep.status = O1NPU_TASK_STATUS_QUEUE_FULL;
                    } else {
                        e->TasksSubmitted++;
                        (void)o1npu_vring_complete_one(q, desc_idx, 0U);
                        rep.task_id   = task_id;
                        rep.vring_idx = desc_idx;
                        rep.checksum  = csum;
                        /* MCU FW requires MiTEE TA authentication before live RPMsg execution */
                        rep.status    = O1NPU_TASK_STATUS_NO_FIRMWARE;
                    }
                }
            } else {
                rep.status = O1NPU_TASK_STATUS_INVAL;
                st = STATUS_INVALID_PARAMETER;
            }

            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }

        case IOCTL_O1NPU_SELFTEST: {
            if (outLen < sizeof(O1NPU_SELFTEST_REPLY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            O1NPU_SELFTEST_REPLY rep;
            o1n_memzero(&rep, sizeof(rep));

            /* Test 0: PRJ-060 TrustZone Firewall Guard */
            rep.run_mask |= O1NPU_ST_PRJ060_GUARD;
            if (o1n_selftest_prj060_guard()) rep.pass_mask |= O1NPU_ST_PRJ060_GUARD;

            /* Test 1: BL31 NPU Profile SMC (CPU0-pinned 0xC3002501) */
            rep.run_mask |= O1NPU_ST_BL31_PROFILE_SMC;
            uint64_t prof[5] = { 0 };
            o1n_smc_call5_cpu0(XRING_FID_BL31_NPU_PROFILE_GET, 0ULL, 0ULL, 0ULL, 0ULL, prof);
            rep.bl31_freq0_khz = (uint32_t)prof[1];
            if (prof[0] == 0ULL) rep.pass_mask |= O1NPU_ST_BL31_PROFILE_SMC;

            /* Test 2: LPIS_ACTRL +0x7B8 usage status read */
            rep.run_mask |= O1NPU_ST_LPIS_ACTRL_READ;
            if (e->LpisActrl.base) {
                rep.npu_usage_status = o1npu_decode_usage_status(
                    o1n_mmio_rd32(&e->LpisActrl, XRING_LPIS_ACTRL_NPU_USAGE));
                if (rep.npu_usage_status <= 3U) rep.pass_mask |= O1NPU_ST_LPIS_ACTRL_READ;
            }

            /* Test 3: VoteMng M2 arb5 npu_freq readback */
            rep.run_mask |= O1NPU_ST_VOTEMNG_FREQ_READ;
            if (e->VoteMng.base) {
                rep.vm_min_mhz = o1npu_m2_decode_mhz(
                    o1n_mmio_rd32(&e->VoteMng, XRING_VM_M2_MIN_RES_REG(XRING_NPU_M2_ARB_FREQ)));
                rep.vm_max_mhz = o1npu_m2_decode_mhz(
                    o1n_mmio_rd32(&e->VoteMng, XRING_VM_M2_MAX_RES_REG(XRING_NPU_M2_ARB_FREQ)));
                rep.pass_mask |= O1NPU_ST_VOTEMNG_FREQ_READ;
            }

            /* Tests 4..6: ONLY executed after explicit --power-probe confirms power & clock! */
            const int subsys_live = ((e->PowerMask & O1NPU_PWR_DOMAIN_SUBSYS) != 0U &&
                                     (e->Capabilities & O1NPU_CAP_SMC_POWER_CONFIRMED) != 0U) ? 1 : 0;

            if (subsys_live) {
                /* Test 4: npu_subsys power domain active & SMC-confirmed */
                rep.run_mask |= O1NPU_ST_SUBSYS_POWER;
                rep.pass_mask |= O1NPU_ST_SUBSYS_POWER;

                /* Test 5: ARM SMMUv3 IDR0/1/3/5 live silicon match */
                rep.run_mask |= O1NPU_ST_SMMU_IDR_MATCH;
                if (e->NpuSmmu.base) {
                    rep.smmu_idr0 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR0);
                    rep.smmu_idr1 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR1);
                    rep.smmu_idr3 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR3);
                    rep.smmu_idr5 = o1n_mmio_rd32(&e->NpuSmmu, ARM_SMMU_REG_IDR5);
                    if (o1npu_smmu_verify_idrs(rep.smmu_idr0, rep.smmu_idr1, rep.smmu_idr3, rep.smmu_idr5)) {
                        rep.pass_mask |= O1NPU_ST_SMMU_IDR_MATCH;
                    }
                }

                /* Test 6: HPC Mailbox non-destructive probe */
                rep.run_mask |= O1NPU_ST_MBOX_PROBE;
                if (e->HpcMbox.base) {
                    uint32_t mcu_send = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_SEND(HPC_MBOX_CH_MCU_TX));
                    uint32_t ris2     = o1n_mmio_rd32(&e->HpcMbox, HPC_IPCM_RIS(2U));
                    (void)ris2;
                    if (mcu_send != 0xFFFFFFFFU) rep.pass_mask |= O1NPU_ST_MBOX_PROBE;
                }
            }

            /* Test 7: VirtIO split vring loopback on queue 0 */
            rep.run_mask |= O1NPU_ST_VRING_LOOPBACK;
            {
                static const uint8_t pat[16] = {
                    'O','1','N','P','U','_','V','R','I','N','G','_','T','E','S','T'
                };
                uint32_t d = 0U, cs = 0U;
                uint64_t tid = 0ULL;
                if (o1npu_vring_enqueue(&e->Vring[0], pat, 16U, &d, &tid, &cs) == 0) {
                    uint32_t cs2 = o1npu_crc32_simple(e->Vring[0].payload_pool[d], 16U);
                    int cmp = o1npu_vring_complete_one(&e->Vring[0], d, 16U);
                    rep.vring_checksum = cs2;
                    if (cmp == 0 && cs2 == cs) rep.pass_mask |= O1NPU_ST_VRING_LOOPBACK;
                }
            }

            const uint32_t base_mandatory = O1NPU_ST_PRJ060_GUARD | O1NPU_ST_LPIS_ACTRL_READ |
                                            O1NPU_ST_VOTEMNG_FREQ_READ | O1NPU_ST_VRING_LOOPBACK;
            const uint32_t mandatory = subsys_live
                ? (base_mandatory | O1NPU_ST_SUBSYS_POWER | O1NPU_ST_SMMU_IDR_MATCH | O1NPU_ST_MBOX_PROBE)
                : base_mandatory;
            rep.overall_pass = ((rep.pass_mask & mandatory) == mandatory) ? 1U : 0U;

            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }

        case IOCTL_O1NPU_POWER_PROBE: {
            if (outLen < sizeof(O1NPU_POWER_PROBE_REPLY)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            O1NPU_POWER_PROBE_REPLY rep;
            o1n_power_probe_locked(e, &rep);
            o1n_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }

        default:
            st = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    o1n_mutex_unlock(&e->DevLock);

done:
    irp->IoStatus.Status      = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

/* =========================================================================
 * WDM PnP / Power Dispatch & DriverEntry
 * ========================================================================= */

static void o1n_skip_and_pass(IRP *irp) {
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS o1n_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx) {
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS o1n_forward_sync(DEVICE_OBJECT *lower, IRP *irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1n_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control           = 0xE0U;
    nxt->CompletionRoutine = o1n_sync_completion;
    nxt->Context           = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void o1n_stop_worker(O1NPU_EXT *e) {
    __atomic_store_n(&e->StopFlag, 1, __ATOMIC_RELEASE);
    if (e->WorkerThreadObj) {
        (void)KeWaitForSingleObject(e->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(e->WorkerThreadObj);
        e->WorkerThreadObj = NULL;
    }
}

static NTSTATUS o1n_dispatch_power(DEVICE_OBJECT *dev, IRP *irp) {
    O1NPU_EXT *e = (O1NPU_EXT *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    o1n_skip_and_pass(irp);
    return PoCallDriver(e->LowerDevice, irp);
}

static NTSTATUS o1n_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp) {
    O1NPU_EXT *e = (O1NPU_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1n_forward_sync(e->LowerDevice, irp);
        if (NT_SUCCESS(st) && !e->WorkerThreadObj) {
            __atomic_store_n(&e->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFU, NULL, NULL, NULL, o1n_bringup_worker, e))) {
                (void)ObReferenceObjectByHandle(th, 0x001F03FFU, NULL, 0, &e->WorkerThreadObj, NULL);
                (void)ZwClose(th);
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }

    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_REMOVE_DEVICE) {
        o1n_stop_worker(e);
        o1n_teardown_hw(e);
        if (minor == IRP_MN_REMOVE_DEVICE) {
            if (e->SymLinkCreated) {
                UNICODE_STRING sym;
                RtlInitUnicodeString(&sym, L"\\DosDevices\\O1Npu");
                (void)IoDeleteSymbolicLink(&sym);
                e->SymLinkCreated = 0;
            }
            DEVICE_OBJECT *lower = e->LowerDevice;
            irp->IoStatus.Status = STATUS_SUCCESS;
            o1n_skip_and_pass(irp);
            NTSTATUS st = IofCallDriver(lower, irp);
            IoDetachDevice(lower);
            IoDeleteDevice(dev);
            return st;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1n_skip_and_pass(irp);
        return IofCallDriver(e->LowerDevice, irp);
    }

    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
    }
    o1n_skip_and_pass(irp);
    return IofCallDriver(e->LowerDevice, irp);
}

static NTSTATUS o1n_dispatch_pass(DEVICE_OBJECT *dev, IRP *irp) {
    O1NPU_EXT *e = (O1NPU_EXT *)dev->DeviceExtension;
    o1n_skip_and_pass(irp);
    return IofCallDriver(e->LowerDevice, irp);
}

static NTSTATUS o1n_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *pdo) {
    UNICODE_STRING devName, symName;
    RtlInitUnicodeString(&devName, L"\\Device\\O1Npu");
    RtlInitUnicodeString(&symName, L"\\DosDevices\\O1Npu");

    DEVICE_OBJECT *fdo = NULL;
    NTSTATUS st = IoCreateDevice(drv, (ULONG)sizeof(O1NPU_EXT), &devName,
                                 FILE_DEVICE_UNKNOWN, 0U, 0, &fdo);
    if (!NT_SUCCESS(st) || !fdo) return st;

    O1NPU_EXT *e = (O1NPU_EXT *)fdo->DeviceExtension;
    o1n_memzero(e, sizeof(*e));
    e->Fdo = fdo;
    o1n_mutex_init(&e->DevLock);
    for (uint32_t q = 0U; q < O1NPU_NUM_PRIORITIES; ++q) {
        o1npu_vring_init(&e->Vring[q]);
    }

    e->LowerDevice = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!e->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_UNSUCCESSFUL;
    }
    if (NT_SUCCESS(IoCreateSymbolicLink(&symName, &devName))) {
        e->SymLinkCreated = 1;
    }
    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void o1n_unload(DRIVER_OBJECT *drv) { (void)drv; }

/* Dispatch table in .rdata ensures real DIR64 base relocations (.reloc) on ARM64 */
typedef struct _O1N_DISPATCH_ENTRY {
    uint32_t         major;
    PDRIVER_DISPATCH handler;
} O1N_DISPATCH_ENTRY;

static const O1N_DISPATCH_ENTRY g_o1n_dispatch_table[] = {
    { IRP_MJ_CREATE,         o1n_dispatch_create_close },
    { IRP_MJ_CLEANUP,        o1n_dispatch_create_close },
    { IRP_MJ_CLOSE,          o1n_dispatch_create_close },
    { IRP_MJ_DEVICE_CONTROL, o1n_dispatch_ioctl        },
    { IRP_MJ_POWER,          o1n_dispatch_power        },
    { IRP_MJ_PNP,            o1n_dispatch_pnp          },
};

static const O1N_DISPATCH_ENTRY *const volatile g_o1n_dispatch_ptr = g_o1n_dispatch_table;

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath) {
    (void)RegistryPath;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = o1n_dispatch_pass;
    }
    const O1N_DISPATCH_ENTRY *tbl = g_o1n_dispatch_ptr;
    for (size_t i = 0; i < sizeof(g_o1n_dispatch_table) / sizeof(g_o1n_dispatch_table[0]); ++i) {
        DriverObject->MajorFunction[tbl[i].major] = tbl[i].handler;
    }
    DriverObject->DriverExtension->AddDevice           = o1n_add_device;
    DriverObject->DriverUnload                         = o1n_unload;
    return STATUS_SUCCESS;
}

#endif /* !O1NPU_HOST_TEST */
