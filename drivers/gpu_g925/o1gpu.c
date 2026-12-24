/*
 * o1gpu.c - Xiaomi Pad 7 Ultra (jinghu / XRING O1) ARM Immortalis-G925 MC16 (Mali CSF v13)
 *           Windows 11 ARM64 Kernel-Mode Driver (Stage G1 Silicon Bringup + Stage G2 Multi-Context KMD)
 *
 * Stage G1 (Boot Bringup & HW Verification):
 *   - BL31 GPU power check -> VoteMng VDD_GPU -> HWSpinlock + LPCTRL/ADB subsys power-on
 *   - Soft reset, Arch v13 COHERENCY_NONE (0x1F), timestamp sync, L2 power-on, 16-core MEMREPAIR
 *   - AS0 48-bit LPAE page tables -> MCU CSF v3.10 firmware boot -> GLB_INIT + GLB_PING
 *   - 2-phase hardware CSG0 command-stream self-test (direct ring + 16-qword PanVK CALL + SYNC64)
 *
 * Stage G2 (Persistent Multi-Context PanVK/ABI v2 KMD on \Device\O1Gpu / \\.\O1Gpu):
 *   - Per-FileObject isolated GPU client contexts (48-bit dynamic LPAE MMU, up to 2048 BOs / 4096 VMAs)
 *   - Zero-copy UserMode Write-Combined BO & Group Fence mappings (IoAllocateMdl + MmMapLockedPagesSpecifyCache)
 *   - Hardware LRU slot multiplexing across AS1..AS7, CSG0..CSG7, and Doorbells 1..23 (AS0/DB0 reserved for MCU)
 *   - Multi-subqueue PanVK 16-qword submit packets, out-of-lock 64-bit hardware fence wait, and Tiler Heaps
 *
 * Safety Invariants:
 *   - Freestanding ARM64 (-mgeneral-regs-only, 0 SIMD/FP instructions)
 *   - PRJ-060 TrustZone Firewall: NEVER accesses >= +0x800 in PERI_CRG or LPCTRL_GPU, NEVER touches GPU_CRG
 *   - COHERENCY_NONE: <40-bit PA DMA, dmb osh / dsb oshst, explicit dc civac on LPAE tables & fresh BOs
 */

#include <stddef.h>
#include <stdint.h>

#include "XringMaliCsfRegs.h"
#include "XringMaliCsfCore.h"
#include "XringMaliCsfKmdCore.h"
#include "o1gpu_ioctl.h"

/* Pure C helpers (host-testable!) */
static int o1g_verify_selftest_words(
    uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3,
    uint32_t call_w, uint32_t sync32, uint64_t fence64, uint32_t any_fault)
{
    return (w0 == 0x56494F4CU &&
            w1 == 0x494E3942U &&
            w2 == 0x1337C0DEU &&
            w3 == 0x44444444U &&
            call_w == 0xCA119B03U &&
            sync32 == 0xCAFEBABFU &&
            fence64 == 0x0000000100000001ULL &&
            any_fault == 0U) ? 1 : 0;
}

/* Spread CSG0..7 x subqueue 0..3 across hardware doorbells DB1..DB23 (DB0 reserved for MCU) */
static uint32_t o1g_csg_subq_db(uint32_t csg_slot, uint32_t subq_idx) {
    return 1u + (((csg_slot * 3u) + subq_idx) % 23u);
}

/* Dedicated MCU AS0 VA window for CSG slot s (0..7), 256 KiB stride inside [0x04020000..0x04220000) */
static uint64_t o1g_as0_slot_base_va(uint32_t csg_slot) {
    return 0x04020000ULL + (uint64_t)csg_slot * 0x00040000ULL;
}

#ifndef O1GPU_HOST_TEST

/* =========================================================================
 * Minimal Windows ARM64 WDM ABI (Verified Build 26200)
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
#define STATUS_DEVICE_NOT_READY         ((NTSTATUS)0xC00000A3L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_NO_MEMORY                ((NTSTATUS)0xC0000017L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_DEVICE_BUSY              ((NTSTATUS)0x80000011L)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009AL)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_NOT_FOUND                ((NTSTATUS)0xC0000225L)
#define STATUS_IO_DEVICE_ERROR          ((NTSTATUS)0xC0000185L)
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                   0x00
#define IRP_MJ_CLOSE                    0x02
#define IRP_MJ_DEVICE_CONTROL           0x0E
#define IRP_MJ_SHUTDOWN                 0x10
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
#define POOL_FLAG_NON_PAGED             0x0000000000000040ULL
#define IO_NO_INCREMENT                 0
#define O1GPU_POOL_TAG                  0x55504731U /* '1GPU' */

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

typedef struct _O1G_MUTEX {
    __attribute__((aligned(16))) uint8_t opaque[96];
} O1G_MUTEX;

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
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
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

__declspec(dllimport) PVOID         ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) void          ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) PVOID         MmMapIoSpace(ULONGLONG PhysicalAddress, SIZE_T NumberOfBytes, int CacheType);
__declspec(dllimport) void          MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) PVOID         MmAllocateContiguousMemorySpecifyCache(SIZE_T NumberOfBytes, ULONGLONG LowestAcceptableAddress, ULONGLONG HighestAcceptableAddress, ULONGLONG BoundaryAddressMultiple, int CacheType);
__declspec(dllimport) void          MmFreeContiguousMemorySpecifyCache(PVOID BaseAddress, SIZE_T NumberOfBytes, int CacheType);
__declspec(dllimport) LARGE_INTEGER MmGetPhysicalAddress(PVOID BaseAddress);
__declspec(dllimport) PVOID         IoAllocateMdl(PVOID VirtualAddress, ULONG Length, BOOLEAN SecondaryBuffer, BOOLEAN ChargeQuota, PVOID Irp);
__declspec(dllimport) void          IoFreeMdl(PVOID Mdl);
__declspec(dllimport) void          MmBuildMdlForNonPagedPool(PVOID MemoryDescriptorList);
__declspec(dllimport) PVOID         MmMapLockedPagesSpecifyCache(PVOID MemoryDescriptorList, char AccessMode, int CacheType, PVOID RequestedAddress, ULONG BugCheckOnFailure, ULONG Priority);
__declspec(dllimport) void          MmUnmapLockedPages(PVOID BaseAddress, PVOID MemoryDescriptorList);
__declspec(dllimport) void          RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS      IoCreateDevice(DRIVER_OBJECT *DriverObject, ULONG DeviceExtensionSize, PUNICODE_STRING DeviceName, ULONG DeviceType, ULONG DeviceCharacteristics, BOOLEAN Exclusive, DEVICE_OBJECT **DeviceObject);
__declspec(dllimport) void          IoDeleteDevice(DEVICE_OBJECT *DeviceObject);
__declspec(dllimport) DEVICE_OBJECT *IoAttachDeviceToDeviceStack(DEVICE_OBJECT *SourceDevice, DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) void          IoDetachDevice(DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) NTSTATUS      IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
__declspec(dllimport) NTSTATUS      IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);
__declspec(dllimport) NTSTATUS      IofCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void          IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) NTSTATUS      PoCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void          PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) void          KeInitializeEvent(KEVENT *Event, int Type, BOOLEAN State);
__declspec(dllimport) LONG          KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) void          KeInitializeMutex(PVOID Mutex, ULONG Level);
__declspec(dllimport) LONG          KeReleaseMutex(PVOID Mutex, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS      KeWaitForSingleObject(PVOID Object, int WaitReason, char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Timeout);
__declspec(dllimport) NTSTATUS      KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Interval);
__declspec(dllimport) void          KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) LONGLONG      KeQueryPerformanceCounter(LONGLONG *PerformanceFrequency);
__declspec(dllimport) void          KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) void          KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) NTSTATUS      PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS      PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS      ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInformation);
__declspec(dllimport) void          ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS      ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LARGE_INTEGER *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS      ZwReadFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LARGE_INTEGER *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS      ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LARGE_INTEGER *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS      ZwClose(HANDLE Handle);

static inline void o1g_mutex_init(O1G_MUTEX *m)   { KeInitializeMutex(m, 0u); }
static inline void o1g_mutex_lock(O1G_MUTEX *m)   { (void)KeWaitForSingleObject(m, 0, 0, 0, NULL); }
static inline void o1g_mutex_unlock(O1G_MUTEX *m) { (void)KeReleaseMutex(m, 0); }

/* =========================================================================
 * ARM64 Barriers, Cache Maintenance, Timer & BL31 SMC (CPU0-pinned)
 * ========================================================================= */

static void o1g_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void o1g_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
}

static inline void dmb_osh(void)  { __asm__ volatile("dmb osh" ::: "memory"); }
static inline void dsb_oshst(void){ __asm__ volatile("dsb oshst" ::: "memory"); }

static inline uint64_t read_cntpct(void) {
    uint64_t v = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}

static inline uint64_t read_cntfrq(void) {
    uint64_t f = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return (f >= 1000000ULL && f <= 1000000000ULL) ? f : 38400000ULL;
}

static inline uint64_t now_us(void) {
    uint64_t c = read_cntpct();
    uint64_t f = read_cntfrq();
    return (c * 1000000ULL) / f;
}

static void dcache_civac_range(const void *va, size_t len) {
    if (!va || len == 0u) return;
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint32_t line = 4u << ((uint32_t)((ctr >> 16) & 0xFu));
    if (line < 16u || line > 256u) line = 64u;
    uintptr_t start = ((uintptr_t)va) & ~((uintptr_t)line - 1u);
    uintptr_t end = (uintptr_t)va + len;
    __asm__ volatile("dsb ish" ::: "memory");
    for (uintptr_t p = start; p < end; p += line) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void smc_call4_cpu0(uint64_t fid, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t out[4]) {
    GROUP_AFFINITY aff, prev;
    o1g_memzero(&aff, sizeof(aff));
    o1g_memzero(&prev, sizeof(prev));
    aff.Mask = 1ULL;
    aff.Group = 0;
    KeSetSystemGroupAffinityThread(&aff, &prev);

    register uint64_t x0 __asm__("x0") = fid;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                     :
                     : "x4", "x5", "x6", "x7", "memory");

    KeRevertToUserGroupAffinityThread(&prev);
    out[0] = x0; out[1] = x1; out[2] = x2; out[3] = x3;
}

/* =========================================================================
 * Bounded MMIO Window (Enforces PRJ-060 TrustZone Limit!) & Contiguous DMA
 * ========================================================================= */

typedef struct _O1G_MMIO {
    volatile uint8_t *base;
    uint32_t          map_size;
    uint32_t          safe_limit;
} O1G_MMIO;

static int mmio_map(O1G_MMIO *w, uint64_t phys, uint32_t map_size, uint32_t safe_limit) {
    w->base = (volatile uint8_t *)MmMapIoSpace(phys, map_size, 0);
    if (!w->base) return 0;
    w->map_size = map_size;
    w->safe_limit = safe_limit;
    return 1;
}

static void mmio_unmap(O1G_MMIO *w) {
    if (w->base) {
        MmUnmapIoSpace((PVOID)w->base, w->map_size);
        w->base = NULL;
    }
    w->map_size = 0;
    w->safe_limit = 0;
}

static inline uint32_t mmio_rd32(const O1G_MMIO *w, uint32_t off) {
    if (!w->base || off + 4u > w->safe_limit) return 0u;
    uint32_t v = *(const volatile uint32_t *)(w->base + off);
    __asm__ volatile("dmb ld" ::: "memory");
    return v;
}

static inline void mmio_wr32(const O1G_MMIO *w, uint32_t off, uint32_t val) {
    if (!w->base || off + 4u > w->safe_limit) return;
    __asm__ volatile("dmb st" ::: "memory");
    *(volatile uint32_t *)(w->base + off) = val;
}

static inline uint64_t mmio_rd64(const O1G_MMIO *w, uint32_t off_lo) {
    uint64_t lo = mmio_rd32(w, off_lo);
    uint64_t hi = mmio_rd32(w, off_lo + 4u);
    return lo | (hi << 32);
}

static inline void mmio_wr64(const O1G_MMIO *w, uint32_t off_lo, uint64_t val) {
    mmio_wr32(w, off_lo, (uint32_t)(val & 0xFFFFFFFFULL));
    mmio_wr32(w, off_lo + 4u, (uint32_t)(val >> 32));
}

static inline uint64_t mmio_rd64_coherent(const O1G_MMIO *w, uint32_t off_lo) {
    for (int i = 0; i < 8; ++i) {
        uint32_t hi1 = mmio_rd32(w, off_lo + 4u);
        uint32_t lo  = mmio_rd32(w, off_lo);
        uint32_t hi2 = mmio_rd32(w, off_lo + 4u);
        if (hi1 == hi2) return ((uint64_t)hi1 << 32) | lo;
    }
    return mmio_rd64(w, off_lo);
}

#define MALI_PA_LIMIT_40BIT 0x000000FFFFFFFFFFULL

typedef struct _O1G_DMABUF {
    uint8_t *cpu;
    uint64_t pa;
    SIZE_T   bytes;
    int      cache_type;
} O1G_DMABUF;

static int dmabuf_alloc(O1G_DMABUF *b, SIZE_T bytes, int wc) {
    o1g_memzero(b, sizeof(*b));
    if (bytes == 0) return 0;
    SIZE_T aligned = (bytes + 4095u) & ~((SIZE_T)4095u);
    int ct = wc ? 2 /* MmWriteCombined */ : 1 /* MmCached */;
    PVOID p = MmAllocateContiguousMemorySpecifyCache(aligned, 0ULL, MALI_PA_LIMIT_40BIT, 0ULL, ct);
    if (!p && wc) {
        ct = 0; /* Fallback MmNonCached */
        p = MmAllocateContiguousMemorySpecifyCache(aligned, 0ULL, MALI_PA_LIMIT_40BIT, 0ULL, ct);
    }
    if (!p) return 0;
    LARGE_INTEGER phys = MmGetPhysicalAddress(p);
    if (phys.QuadPart == 0 || ((uint64_t)phys.QuadPart & 4095ULL) != 0ULL ||
        (uint64_t)phys.QuadPart + aligned > MALI_PA_LIMIT_40BIT + 1ULL) {
        MmFreeContiguousMemorySpecifyCache(p, aligned, ct);
        return 0;
    }
    b->cpu = (uint8_t *)p;
    b->pa = (uint64_t)phys.QuadPart;
    b->bytes = aligned;
    b->cache_type = ct;
    o1g_memzero(b->cpu, aligned);
    /* Clean+inv WB cache lines even on WC buffers so no stale OS zeroing line evicts later */
    dcache_civac_range(b->cpu, aligned);
    dsb_oshst();
    return 1;
}

static void dmabuf_free(O1G_DMABUF *b) {
    if (b->cpu) {
        MmFreeContiguousMemorySpecifyCache(b->cpu, b->bytes, b->cache_type);
        b->cpu = NULL;
    }
    b->pa = 0;
    b->bytes = 0;
}

static inline uint64_t dmabuf_page_pa(const O1G_DMABUF *b, uint32_t page_idx) {
    return b->pa + (uint64_t)page_idx * 4096ULL;
}

/* Zero-copy UserMode WC mapping helper (MUST be called in owning user process context!) */
static int dmabuf_map_user_wc(const O1G_DMABUF *b, PVOID *mdl_out, PVOID *uva_out) {
    *mdl_out = NULL;
    *uva_out = NULL;
    if (!b->cpu || b->bytes == 0 || b->bytes > 0x7FFFFFFFU) return 0;
    PVOID mdl = IoAllocateMdl(b->cpu, (ULONG)b->bytes, 0, 0, NULL);
    if (!mdl) return 0;
    MmBuildMdlForNonPagedPool(mdl);
    PVOID uva = MmMapLockedPagesSpecifyCache(mdl, 1 /* UserMode */, b->cache_type, NULL, 0,
                                             16U | 0x40000000U /* NormalPagePriority | MdlMappingNoExecute */);
    if (!uva) {
        IoFreeMdl(mdl);
        return 0;
    }
    *mdl_out = mdl;
    *uva_out = uva;
    return 1;
}

static void dmabuf_unmap_user(PVOID *mdl_io, PVOID *uva_io) {
    if (*uva_io && *mdl_io) {
        MmUnmapLockedPages(*uva_io, *mdl_io);
    }
    if (*mdl_io) {
        IoFreeMdl(*mdl_io);
    }
    *uva_io = NULL;
    *mdl_io = NULL;
}

/* =========================================================================
 * Stage G2 Multi-Context KMD Data Structures (Per-Client BO/VM/Group/Heap)
 * ========================================================================= */

#define O1G_AS0_PT_TABLES          64U
#define O1G_AS0_SUSPEND_OFF_VA     0x00008000ULL
#define O1G_AS0_SUSPEND_PAGES      16U

#define O1G_ST_RING_VA             0x10000000ULL
#define O1G_ST_DATA_VA             0x10010000ULL
#define O1G_ST_SYNC_VA             (O1G_ST_DATA_VA + 0x40ULL)
#define O1G_ST_FENCE64_VA          (O1G_ST_DATA_VA + 0x80ULL)
#define O1G_ST_SUBSTREAM_VA        0x10020000ULL

#define O1G_FW_MAX_BYTES           (512U * 1024U)
#define O1G_LOG_CAP                16384U

#define O1G_MAX_CLIENTS            16U
#define O1G_MAX_CLIENT_GROUPS      8U
#define O1G_MAX_CLIENT_HEAPS       8U
#define O1G_MAX_HEAP_CHUNKS        16U
#define O1G_MAX_SINGLE_BO_BYTES    (32ULL * 1024ULL * 1024ULL)
#define O1G_CLIENT_GROUP_VA_STRIDE 0x00100000ULL
#define O1G_CLIENT_TILER_VA_STRIDE 0x04000000ULL
#define O1G_PT_MAX_SLABS           64U
#define O1G_PT_TABLES_PER_SLAB     16U

typedef struct _O1G_PT_POOL {
    O1G_DMABUF slabs[O1G_PT_MAX_SLABS];
    uint32_t   slabCount;
    uint32_t   usedInCurSlab;
} O1G_PT_POOL;

static xring_mali_err_t o1g_pt_alloc_page(void *cookie, uint64_t *pa_out, uint8_t **cpu_out) {
    O1G_PT_POOL *pool = (O1G_PT_POOL *)cookie;
    if (!pool || !pa_out || !cpu_out) return XRING_MALI_ERR_INVAL;
    if (pool->slabCount == 0u || pool->usedInCurSlab >= O1G_PT_TABLES_PER_SLAB) {
        if (pool->slabCount >= O1G_PT_MAX_SLABS) return XRING_MALI_ERR_OOM;
        if (!dmabuf_alloc(&pool->slabs[pool->slabCount], (SIZE_T)O1G_PT_TABLES_PER_SLAB * 4096U, 0)) {
            return XRING_MALI_ERR_OOM;
        }
        pool->slabCount++;
        pool->usedInCurSlab = 0u;
    }
    O1G_DMABUF *slab = &pool->slabs[pool->slabCount - 1u];
    uint32_t idx = pool->usedInCurSlab++;
    *pa_out  = slab->pa + (uint64_t)idx * 4096ULL;
    *cpu_out = slab->cpu + (size_t)idx * 4096U;
    return XRING_MALI_OK;
}

static uint8_t *o1g_pt_pa_to_cpu(void *cookie, uint64_t pa) {
    O1G_PT_POOL *pool = (O1G_PT_POOL *)cookie;
    if (!pool) return NULL;
    for (uint32_t i = 0; i < pool->slabCount; ++i) {
        uint64_t base = pool->slabs[i].pa;
        uint64_t end  = base + (uint64_t)pool->slabs[i].bytes;
        if (pa >= base && pa < end) {
            return pool->slabs[i].cpu + (size_t)(pa - base);
        }
    }
    return NULL;
}

static void o1g_pt_flush_page(void *cookie, uint8_t *cpu) {
    (void)cookie;
    if (cpu) dcache_civac_range(cpu, 4096U);
}

static const xring_mali_lpae_ops_t g_o1g_dyn_pt_ops = {
    o1g_pt_alloc_page,
    o1g_pt_pa_to_cpu,
    o1g_pt_flush_page,
};

static void o1g_pt_pool_release(O1G_PT_POOL *pool) {
    for (uint32_t i = 0; i < pool->slabCount; ++i) {
        dmabuf_free(&pool->slabs[i]);
    }
    pool->slabCount = 0u;
    pool->usedInCurSlab = 0u;
}

typedef struct _O1G_BO_OBJ {
    O1G_DMABUF buf;
    PVOID      userMdl;
    PVOID      userVa;
    uint32_t   userMapRef;
} O1G_BO_OBJ;

typedef struct _O1G_SUBQ {
    O1G_DMABUF          ringBuf;
    O1G_DMABUF          userIn;
    O1G_DMABUF          userOut;
    uint64_t            ringGpuVa;
    uint64_t            insertOff;
    uint64_t            lastSubmittedFence;
    uint64_t            lastCompletedFence;
    xring_mali_cs_info_t csInfo;
} O1G_SUBQ;

typedef struct _O1G_GROUP {
    uint8_t               active;
    uint8_t               resident;
    uint8_t               maxCompute;
    uint8_t               maxFragment;
    uint8_t               maxTiler;
    uint8_t               _pad[3];
    uint32_t              slotIdx;
    uint32_t              subqueueCount;
    uint32_t              priority;
    uint32_t              ringBytes;
    uint32_t              hwCsgSlot;
    uint32_t              hwAsNr;
    uint32_t              groupState;
    uint32_t              fatalQueues;
    uint64_t              groupId;
    uint64_t              clientId;
    uint64_t              computeMask;
    uint64_t              fragmentMask;
    uint64_t              tilerMask;
    uint64_t              fenceGpuVa;
    O1G_DMABUF            fenceBuf;
    PVOID                 fenceUserMdl;
    PVOID                 fenceUserVa;
    O1G_DMABUF            suspendBuf;
    xring_mali_csg_info_t csgInfo;
    O1G_SUBQ              subq[XRING_MALI_GROUP_MAX_SUBQUEUES];
} O1G_GROUP;

typedef struct _O1G_TILER_HEAP {
    uint8_t    active;
    uint32_t   slotIdx;
    uint32_t   chunkSize;
    uint32_t   chunkCount;
    uint64_t   handle;
    uint64_t   ctxGpuVa;
    uint64_t   firstChunkGpuVa;
    O1G_DMABUF ctxBuf;
    O1G_DMABUF chunks[O1G_MAX_HEAP_CHUNKS];
} O1G_TILER_HEAP;

typedef struct _O1GPU_CLIENT {
    PVOID                   fileObject;
    uint64_t                clientId;
    uint64_t                nextTilerHandle;
    BOOLEAN                 cleanedUp;
    O1G_MUTEX               cliLock;
    O1G_PT_POOL             ptPool;
    xring_mali_lpae_ctx_t   asLpae;
    xring_mali_kmd_client_t kmd;
    O1G_GROUP               groups[O1G_MAX_CLIENT_GROUPS];
    O1G_TILER_HEAP          heaps[O1G_MAX_CLIENT_HEAPS];
} O1GPU_CLIENT;

typedef struct _O1G_CSG_BIND {
    uint64_t   groupId;
    uint64_t   clientId;
    uint32_t   asNr;
    O1G_GROUP *group;
} O1G_CSG_BIND;

#define O1G_DEV_MAGIC_FDO 0x4F314644U /* 'O1FD' */
#define O1G_DEV_MAGIC_CDO 0x4F314344U /* 'O1CD' */

struct _O1GPU_EXT;
typedef struct _O1G_CDO_EXT {
    uint32_t           devMagic;
    uint32_t           pad0;
    struct _O1GPU_EXT *ext;
} O1G_CDO_EXT;

typedef struct _O1GPU_EXT {
    uint32_t       devMagic;
    uint32_t       devMagicPad;
    DEVICE_OBJECT *Fdo;
    DEVICE_OBJECT *Cdo;
    DEVICE_OBJECT *LowerDevice;
    volatile LONG  StopFlag;
    PVOID          WorkerThreadObj;
    BOOLEAN        SymLinkCreated;
    BOOLEAN        hwReady;

    O1G_MUTEX      devLock;

    O1G_MMIO periCrg;
    O1G_MMIO voteMng;
    O1G_MMIO hwSpinlock;
    O1G_MMIO gpuCtrl;
    O1G_MMIO lpctrlGpu;
    O1G_MMIO maliGpu;

    BOOLEAN vddOn;
    BOOLEAN subsysOn;
    BOOLEAN l2On;
    BOOLEAN as0On;
    BOOLEAN mcuOn;

    uint8_t *fwBlob;
    uint32_t fwSize;
    xring_mali_fw_info_t   fwInfo;
    xring_mali_glb_info_t  glbInfo;
    O1G_DMABUF             as0Pt;
    xring_mali_lpae_ctx_t  as0Lpae;
    O1G_DMABUF             fwSecBufs[XRING_MALI_FW_MAX_SECTIONS];
    uint8_t               *sharedCpu;
    uint32_t               sharedVa;
    uint32_t               sharedSize;
    O1GPU_DIAG             lastFaultDiag;

    /* Stage G2 global hardware slot multiplexers & telemetry */
    xring_mali_lru_pool_t  asLru;   /* AS1..AS7 */
    xring_mali_lru_pool_t  csgLru;  /* CSG0..CSG7 */
    uint64_t               asOwnerClient[8];
    O1G_CSG_BIND           csgBind[8];
    uint64_t               nextClientId;
    uint64_t               nextGroupId;
    uint64_t               totalSubmissions;
    uint64_t               totalCompletions;
    uint64_t               totalFaults;
    uint64_t               shaderReadyPeak;

    O1GPU_CLIENT          *clients[O1G_MAX_CLIENTS];

    O1GPU_INFO             info;
    XringMaliAbiDeviceInfo devInfo;

    uint32_t logLen;
    char     logBuf[O1G_LOG_CAP];
} O1GPU_EXT;

/* =========================================================================
 * Buffered Logger (\??\C:\Windows\O1Drivers\o1gpu.log)
 * ========================================================================= */

static void o1g_log_ch(O1GPU_EXT *e, char c) {
    if (!e || e->logLen + 1u >= O1G_LOG_CAP) return;
    e->logBuf[e->logLen++] = c;
}

static void o1g_log_str(O1GPU_EXT *e, const char *s) {
    if (!e || !s) return;
    while (*s) o1g_log_ch(e, *s++);
}

static void o1g_log_hex(O1GPU_EXT *e, uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789abcdef";
    for (int i = (int)digits - 1; i >= 0; --i) o1g_log_ch(e, hx[(v >> (i * 4)) & 0xFu]);
}

static void o1g_log_dec(O1GPU_EXT *e, int64_t v) {
    char tmp[24];
    int n = 0;
    uint64_t u;
    if (v < 0) { o1g_log_ch(e, '-'); u = (uint64_t)(-v); } else { u = (uint64_t)v; }
    if (u == 0) { o1g_log_ch(e, '0'); return; }
    while (u && n < 22) { tmp[n++] = (char)('0' + (u % 10ULL)); u /= 10ULL; }
    while (n > 0) o1g_log_ch(e, tmp[--n]);
}

static void o1g_log_flush(O1GPU_EXT *e) {
    if (!e || e->logLen == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1gpu.log");
    OBJECT_ATTRIBUTES oa;
    o1g_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240U;
    IO_STATUS_BLOCK iosb;
    o1g_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    if (NT_SUCCESS(ZwCreateFile(&hf, 0x40100080U, &oa, &iosb, NULL, 0x80U, 0x3U, 5U, 0x22U /* FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH */, NULL, 0U)) && hf) {
        LARGE_INTEGER off;
        off.QuadPart = 0;
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, e->logBuf, e->logLen, &off, NULL);
        ZwClose(hf);
    }
}

/* =========================================================================
 * XRING O1 GPU Power, Reset, L2, MEMREPAIR, AS, MCU & GLB Hardware Ops
 * ========================================================================= */

static int o1g_vdd_gpu_vote(O1GPU_EXT *e, uint32_t cmd, int sync) {
    int ok = 0;
    for (uint32_t i = 0; i < 2000u; ++i) {
        if (mmio_rd32(&e->voteMng, 0x004u) & XRING_VM_M1_CH2_BIT) { ok = 1; break; }
        KeStallExecutionProcessor(100u);
    }
    if (!ok) return -2;
    mmio_wr32(&e->voteMng, 0x038u, XRING_VDD_GPU_ID);
    mmio_wr32(&e->voteMng, 0x03Cu, cmd);
    mmio_wr32(&e->voteMng, 0x040u, 0xFFu);
    mmio_wr32(&e->voteMng, 0x044u, 0xFFu);
    mmio_wr32(&e->voteMng, 0x000u, XRING_VM_M1_CH2_BIT);
    if (!sync) return 0;
    ok = 0;
    for (uint32_t i = 0; i < 2000u; ++i) {
        if (mmio_rd32(&e->voteMng, 0x004u) & XRING_VM_M1_CH2_BIT) { ok = 1; break; }
        KeStallExecutionProcessor(100u);
    }
    if (!ok) return -5;
    return (mmio_rd32(&e->voteMng, 0x040u) == 0u) ? 0 : -6;
}

static int o1g_hwlock_acquire(O1GPU_EXT *e) {
    for (uint32_t i = 0; i < 5000u; ++i) {
        mmio_wr32(&e->hwSpinlock, 0x00Cu, XRING_HWLOCK_GPU_REQ_VAL);
        (void)mmio_rd32(&e->hwSpinlock, 0x010u);
        uint32_t midl = mmio_rd32(&e->hwSpinlock, 0x014u);
        if (((midl >> XRING_HWLOCK_GPU_MIDL_SHIFT) & 0xFFu) == XRING_HWLOCK_XR_MID) return 0;
        KeStallExecutionProcessor(1u);
    }
    return -3;
}

static void o1g_hwlock_release(O1GPU_EXT *e) {
    mmio_wr32(&e->hwSpinlock, 0x00Cu, XRING_HWLOCK_GPU_CLR_VAL);
}

static int o1g_subsys_power_on(O1GPU_EXT *e) {
    if (o1g_hwlock_acquire(e) != 0) return -1;
    int rc = 0;
    uint32_t intr = mmio_rd32(&e->lpctrlGpu, 0x00Cu);
    if (intr & XRING_GPC_POWER_ON_DONE) goto unlock;

    mmio_wr32(&e->periCrg, 0x614u, XRING_AUTOFS_ON);
    mmio_wr32(&e->lpctrlGpu, 0x000u, XRING_GPC_ENABLE);
    {
        int ok = 0;
        for (uint32_t i = 0; i < 5000u; ++i) {
            if ((mmio_rd32(&e->lpctrlGpu, 0x00Cu) & XRING_GPC_POWER_ON_DONE) == XRING_GPC_POWER_ON_DONE) {
                ok = 1; break;
            }
            KeStallExecutionProcessor(1u);
        }
        if (!ok) { rc = -6; goto autofs; }
    }
    {
        uint32_t adb = mmio_rd32(&e->gpuCtrl, 0x040u);
        mmio_wr32(&e->gpuCtrl, 0x040u, adb | XRING_GPU_ADB_SLV_ALL_BITS);
        int ok = 0;
        for (uint32_t i = 0; i < 5000u; ++i) {
            if ((mmio_rd32(&e->gpuCtrl, 0x048u) & XRING_GPU_ADB_STATE_ON) == XRING_GPU_ADB_STATE_ON) {
                ok = 1; break;
            }
            KeStallExecutionProcessor(1u);
        }
        if (!ok) { rc = -9; goto autofs; }
    }
    mmio_wr32(&e->periCrg, 0x614u, XRING_AUTOFS_OFF);
    {
        uint32_t snd = mmio_rd32(&e->gpuCtrl, 0x08Cu);
        mmio_wr32(&e->gpuCtrl, 0x08Cu, snd | XRING_GPU_SND_SYS_BIT16);
    }
    goto unlock;
autofs:
    mmio_wr32(&e->periCrg, 0x614u, XRING_AUTOFS_OFF);
unlock:
    o1g_hwlock_release(e);
    return rc;
}

static int o1g_subsys_power_off(O1GPU_EXT *e) {
    if (o1g_hwlock_acquire(e) != 0) return -1;
    int rc = 0;
    uint32_t intr = mmio_rd32(&e->lpctrlGpu, 0x00Cu);
    if (intr & XRING_GPC_POWER_OFF_DONE) goto unlock;

    mmio_wr32(&e->periCrg, 0x614u, XRING_AUTOFS_ON);
    {
        uint32_t adb = mmio_rd32(&e->gpuCtrl, 0x040u);
        mmio_wr32(&e->gpuCtrl, 0x040u, adb & ~XRING_GPU_ADB_SLV_ALL_BITS);
        int ok = 0;
        for (uint32_t i = 0; i < 5000u; ++i) {
            if ((mmio_rd32(&e->gpuCtrl, 0x048u) & XRING_GPU_ADB_STATE_OFF_MASK) == 0u) { ok = 1; break; }
            KeStallExecutionProcessor(1u);
        }
        if (!ok) { rc = -6; goto autofs; }
    }
    mmio_wr32(&e->lpctrlGpu, 0x000u, XRING_GPC_DISABLE);
    {
        int ok = 0;
        for (uint32_t i = 0; i < 5000u; ++i) {
            if ((mmio_rd32(&e->lpctrlGpu, 0x00Cu) & XRING_GPC_POWER_OFF_DONE) == XRING_GPC_POWER_OFF_DONE) {
                ok = 1; break;
            }
            KeStallExecutionProcessor(1u);
        }
        if (!ok) { rc = -9; goto autofs; }
    }
autofs:
    mmio_wr32(&e->periCrg, 0x614u, XRING_AUTOFS_OFF);
unlock:
    o1g_hwlock_release(e);
    return rc;
}

static int o1g_wait_as_idle(O1GPU_EXT *e, uint32_t asNr, int checkActiveInt) {
    uint32_t mask = MALI_AS_STATUS_ACTIVE | (checkActiveInt ? MALI_AS_STATUS_ACTIVE_INT : 0u);
    for (uint32_t i = 0; i < 50000u; ++i) {
        if ((mmio_rd32(&e->maliGpu, MALI_AS_STATUS(asNr)) & mask) == 0u) return 0;
        KeStallExecutionProcessor(1u);
    }
    return -2;
}

static int o1g_load_as(O1GPU_EXT *e, uint32_t asNr, uint64_t pgdPa) {
    mmio_wr64(&e->maliGpu, MALI_AS_TRANSCFG_LO(asNr), MALI_AS_TRANSCFG_AARCH64_4K_NC_SYS);
    mmio_wr64(&e->maliGpu, MALI_AS_TRANSTAB_LO(asNr), pgdPa);
    mmio_wr64(&e->maliGpu, MALI_AS_MEMATTR_LO(asNr), MALI_AS_MEMATTR_AARCH64_DEFAULT);
    mmio_wr32(&e->maliGpu, MALI_AS_COMMAND(asNr), MALI_AS_CMD_UPDATE);
    return o1g_wait_as_idle(e, asNr, 0);
}

static int o1g_flush_as(O1GPU_EXT *e, uint32_t asNr, int flushMem) {
    mmio_wr64(&e->maliGpu, MALI_AS_LOCKADDR_LO(asNr), 0x2FULL);
    mmio_wr32(&e->maliGpu, MALI_AS_COMMAND(asNr), MALI_AS_CMD_LOCK);
    int rcLock = o1g_wait_as_idle(e, asNr, 0);
    if (rcLock != 0) return rcLock;

    mmio_wr32(&e->maliGpu, MALI_REG_GPU_IRQ_CLEAR, MALI_GPU_IRQ_CLEAN_CACHES_COMPLETED);
    mmio_wr32(&e->maliGpu, MALI_REG_GPU_COMMAND,
              flushMem ? MALI_GPU_CMD_CACHE_CLN_INV_L2_LSC : MALI_GPU_CMD_CACHE_CLN_INV_L2);
    int rcFlush = -3;
    for (uint32_t i = 0; i < 50000u; ++i) {
        if (mmio_rd32(&e->maliGpu, MALI_REG_GPU_IRQ_RAWSTAT) & MALI_GPU_IRQ_CLEAN_CACHES_COMPLETED) {
            mmio_wr32(&e->maliGpu, MALI_REG_GPU_IRQ_CLEAR, MALI_GPU_IRQ_CLEAN_CACHES_COMPLETED);
            rcFlush = 0; break;
        }
        KeStallExecutionProcessor(1u);
    }
    mmio_wr32(&e->maliGpu, MALI_AS_COMMAND(asNr), MALI_AS_CMD_UNLOCK);
    int rcUnlock = o1g_wait_as_idle(e, asNr, 0);
    return (rcFlush != 0) ? rcFlush : rcUnlock;
}

static int o1g_disable_as(O1GPU_EXT *e, uint32_t asNr) {
    mmio_wr64(&e->maliGpu, MALI_AS_TRANSTAB_LO(asNr), 0ULL);
    mmio_wr64(&e->maliGpu, MALI_AS_TRANSCFG_LO(asNr), MALI_AS_TRANSCFG_UNMAPPED);
    mmio_wr32(&e->maliGpu, MALI_AS_COMMAND(asNr), MALI_AS_CMD_UPDATE);
    return o1g_wait_as_idle(e, asNr, 0);
}

static int o1g_soft_reset(O1GPU_EXT *e) {
    uint32_t clr = MALI_GPU_IRQ_REG_COMMON |
                   MALI_GPU_IRQ_CLEAN_CACHES_COMPLETED |
                   MALI_GPU_IRQ_FLUSH_PA_RANGE_COMPLETED;
    mmio_wr32(&e->maliGpu, MALI_REG_GPU_IRQ_CLEAR, clr);
    mmio_wr32(&e->maliGpu, MALI_REG_GPU_COMMAND, MALI_GPU_CMD_SOFT_RESET);
    for (uint32_t i = 0; i < 50000u; ++i) {
        if (mmio_rd32(&e->maliGpu, MALI_REG_GPU_IRQ_RAWSTAT) & MALI_GPU_IRQ_RESET_COMPLETED) {
            mmio_wr32(&e->maliGpu, MALI_REG_GPU_IRQ_CLEAR, clr);
            return 0;
        }
        KeStallExecutionProcessor(1u);
    }
    return -3;
}

static void o1g_apply_pwr_override(O1GPU_EXT *e, int activeStage) {
    if (!activeStage) {
        mmio_wr32(&e->maliGpu, MALI_REG_PWR_KEY, MALI_PWR_KEY_UNLOCK);
        mmio_wr32(&e->maliGpu, MALI_REG_PWR_OVERRIDE0, MALI_PWR_OVERRIDE0_INIT);
    } else if (mmio_rd64(&e->maliGpu, MALI_REG_SHADER_READY_LO) != 0ULL) {
        mmio_wr32(&e->maliGpu, MALI_REG_PWR_KEY, MALI_PWR_KEY_UNLOCK);
        mmio_wr32(&e->maliGpu, MALI_REG_PWR_OVERRIDE0, MALI_PWR_OVERRIDE0_ACTIVE);
    }
}

static int o1g_l2_power(O1GPU_EXT *e, int on, uint32_t mask) {
    if (on) {
        mmio_wr32(&e->maliGpu, MALI_REG_L2_PWRON_LO, mask);
        for (uint32_t i = 0; i < 50000u; ++i) {
            if ((mmio_rd32(&e->maliGpu, MALI_REG_L2_READY_LO) & mask) == mask) return 0;
            KeStallExecutionProcessor(1u);
        }
    } else {
        mmio_wr32(&e->maliGpu, MALI_REG_L2_PWROFF_LO, mask);
        for (uint32_t i = 0; i < 50000u; ++i) {
            uint32_t rdy = mmio_rd32(&e->maliGpu, MALI_REG_L2_READY_LO);
            uint32_t trn = mmio_rd32(&e->maliGpu, MALI_REG_L2_PWRTRANS_LO);
            if ((rdy & mask) == 0u && (trn & mask) == 0u) return 0;
            KeStallExecutionProcessor(1u);
        }
    }
    return -3;
}

static int o1g_shader_memrepair(O1GPU_EXT *e) {
    uint64_t mask = e->info.shader_present;
    if (mask == 0ULL) return -1;
    uint64_t t0 = now_us();
    mmio_wr64(&e->maliGpu, MALI_REG_SHADER_PWRON_LO, mask);
    uint64_t rdy = 0ULL;
    int ok = 0;
    for (uint32_t i = 0; i < 200000u; ++i) {
        rdy = mmio_rd64(&e->maliGpu, MALI_REG_SHADER_READY_LO);
        if ((rdy & mask) == mask) { ok = 1; break; }
        KeStallExecutionProcessor(1u);
    }
    if (!ok) return -2;

    o1g_apply_pwr_override(e, 1);

    uint32_t repairMask = xring_mali_calc_memrepair_mask(rdy);
    uint32_t ctrlVal = mmio_rd32(&e->gpuCtrl, XRING_GPU_CTRL_MEMREPAIR_OFFSET);
    mmio_wr32(&e->gpuCtrl, XRING_GPU_CTRL_MEMREPAIR_OFFSET, ctrlVal | repairMask);

    mmio_wr64(&e->maliGpu, MALI_REG_SHADER_PWROFF_LO, mask);
    ok = 0;
    for (uint32_t i = 0; i < 200000u; ++i) {
        if ((mmio_rd64(&e->maliGpu, MALI_REG_SHADER_READY_LO) & mask) == 0ULL) { ok = 1; break; }
        KeStallExecutionProcessor(1u);
    }
    if (!ok) return -3;

    ok = 0;
    for (uint32_t i = 0; i < 200000u; ++i) {
        if ((mmio_rd64(&e->maliGpu, MALI_REG_SHADER_PWRTRANS_LO) & mask) == 0ULL) { ok = 1; break; }
        KeStallExecutionProcessor(1u);
    }
    if (!ok) return -4;

    e->info.memrepair_ok = 1u;
    o1g_log_str(e, "MEMREPAIR PASS mask=0x"); o1g_log_hex(e, repairMask, 8);
    o1g_log_str(e, " ctrl8c=0x"); o1g_log_hex(e, mmio_rd32(&e->gpuCtrl, XRING_GPU_CTRL_MEMREPAIR_OFFSET), 8);
    o1g_log_str(e, " us="); o1g_log_dec(e, (int64_t)(now_us() - t0));
    o1g_log_str(e, "\r\n");
    return 0;
}

static void o1g_ring_glb_csg_db(O1GPU_EXT *e, uint32_t csgSlot) {
    volatile uint32_t *glbIn  = (volatile uint32_t *)(e->sharedCpu + e->glbInfo.input_offset);
    volatile uint32_t *glbOut = (volatile uint32_t *)(e->sharedCpu + e->glbInfo.output_offset);
    uint32_t bit = 1u << csgSlot;
    dmb_osh();
    uint32_t dbAck = glbOut[MALI_GLB_OUT_DB_ACK / 4u];
    uint32_t dbReq = glbIn[MALI_GLB_IN_DB_REQ / 4u];
    glbIn[MALI_GLB_IN_DB_REQ / 4u] = (dbReq & ~bit) | ((~dbAck) & bit);
    dmb_osh();
    mmio_wr32(&e->maliGpu, MALI_REG_DOORBELL(0), 1u);
}

static void o1g_ring_csg_cs_db(O1GPU_EXT *e, const xring_mali_csg_info_t *csg, uint32_t csSlot) {
    volatile uint32_t *csgIn  = (volatile uint32_t *)(e->sharedCpu + csg->input_offset);
    volatile uint32_t *csgOut = (volatile uint32_t *)(e->sharedCpu + csg->output_offset);
    uint32_t bit = 1u << csSlot;
    dmb_osh();
    uint32_t dbAck = csgOut[MALI_CSG_OUT_DB_ACK / 4u];
    uint32_t dbReq = csgIn[MALI_CSG_IN_DB_REQ / 4u];
    csgIn[MALI_CSG_IN_DB_REQ / 4u] = (dbReq & ~bit) | ((~dbAck) & bit);
    dmb_osh();
}

static int o1g_load_fw_file(O1GPU_EXT *e) {
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\System32\\drivers\\mali_csffw.bin");
    OBJECT_ATTRIBUTES oa;
    o1g_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240U;
    IO_STATUS_BLOCK iosb;
    o1g_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    NTSTATUS st = ZwCreateFile(&hf, 0x80100080U, &oa, &iosb, NULL, 0x80U, 0x1U, 1U, 0x20U, NULL, 0U);
    if (!NT_SUCCESS(st) || !hf) {
        o1g_log_str(e, "FAIL: open mali_csffw.bin st=0x"); o1g_log_hex(e, (uint32_t)st, 8);
        o1g_log_str(e, "\r\n");
        return -1;
    }
    e->fwBlob = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, O1G_FW_MAX_BYTES, O1GPU_POOL_TAG);
    if (!e->fwBlob) {
        ZwClose(hf);
        return -2;
    }
    uint32_t total = 0;
    while (total < O1G_FW_MAX_BYTES) {
        LARGE_INTEGER off;
        off.QuadPart = (LONGLONG)total;
        o1g_memzero(&iosb, sizeof(iosb));
        st = ZwReadFile(hf, NULL, NULL, NULL, &iosb, e->fwBlob + total, O1G_FW_MAX_BYTES - total, &off, NULL);
        if (!NT_SUCCESS(st) || iosb.Information == 0) break;
        total += (uint32_t)iosb.Information;
    }
    ZwClose(hf);
    e->fwSize = total;
    if (total < MALI_CSF_FW_HDR_MIN_SIZE) return -3;
    return 0;
}

static int o1g_build_as0_firmware(O1GPU_EXT *e) {
    xring_mali_err_t err = xring_mali_fw_parse(e->fwBlob, e->fwSize, 1, &e->fwInfo);
    if (err != XRING_MALI_OK) {
        o1g_log_str(e, "FAIL: fw_parse err="); o1g_log_dec(e, (int)err);
        o1g_log_str(e, " sz="); o1g_log_dec(e, e->fwSize);
        o1g_log_str(e, "\r\n");
        return 0;
    }
    if (!dmabuf_alloc(&e->as0Pt, (SIZE_T)O1G_AS0_PT_TABLES * 4096U, 0)) return 0;
    if (xring_mali_lpae_init(&e->as0Lpae, e->as0Pt.cpu, e->as0Pt.pa, O1G_AS0_PT_TABLES) != XRING_MALI_OK) return 0;

    for (uint32_t i = 0; i < e->fwInfo.section_count; ++i) {
        const xring_mali_fw_section_t *s = &e->fwInfo.sections[i];
        if (s->is_protected) continue;
        SIZE_T secBytes = (SIZE_T)s->num_pages * 4096U;
        if (!dmabuf_alloc(&e->fwSecBufs[i], secBytes, s->is_shared ? 1 : 0)) {
            o1g_log_str(e, "FAIL: FW sec alloc i="); o1g_log_dec(e, i);
            o1g_log_str(e, " bytes="); o1g_log_dec(e, (int64_t)secBytes);
            o1g_log_str(e, "\r\n");
            return 0;
        }
        uint32_t dlen = s->data_end - s->data_start;
        if (dlen > 0u) o1g_memcpy(e->fwSecBufs[i].cpu, e->fwBlob + s->data_start, dlen);
        if (s->is_shared) dsb_oshst();
        else dcache_civac_range(e->fwSecBufs[i].cpu, secBytes);

        if ((int32_t)i == e->fwInfo.shared_section_idx) {
            e->sharedCpu = e->fwSecBufs[i].cpu;
            e->sharedVa = s->va_start;
            e->sharedSize = (uint32_t)secBytes;
        }
        xring_mali_map_attr_t attr = { s->is_read, s->is_write, s->is_exec, s->memattr_idx, 0 };
        for (uint32_t p = 0; p < s->num_pages; ++p) {
            uint64_t va = (uint64_t)s->va_start + (uint64_t)p * 4096ULL;
            uint64_t pa = dmabuf_page_pa(&e->fwSecBufs[i], p);
            if (xring_mali_lpae_map_page(&e->as0Lpae, va, pa, attr) != XRING_MALI_OK) return 0;
        }
    }
    dcache_civac_range(e->as0Pt.cpu, (SIZE_T)e->as0Lpae.used_tables * 4096U);
    return (e->sharedCpu != NULL) ? 1 : 0;
}

static int o1g_run_glb_init_and_ping(O1GPU_EXT *e) {
    dmb_osh();
    if (xring_mali_glb_parse_header(e->sharedCpu, e->sharedVa, e->sharedSize, &e->glbInfo) != XRING_MALI_OK) {
        o1g_log_str(e, "FAIL: GLB header parse\r\n");
        return 0;
    }
    e->info.glb_version = e->glbInfo.version;
    e->info.group_num   = e->glbInfo.group_num;

    xring_mali_csg_info_t csg0;
    o1g_memzero(&csg0, sizeof(csg0));
    if (xring_mali_csg_parse_info(e->sharedCpu, e->sharedVa, e->sharedSize, &e->glbInfo, 0u, &csg0) == XRING_MALI_OK) {
        e->info.stream_num = csg0.stream_num;
        xring_mali_cs_info_t cs0;
        o1g_memzero(&cs0, sizeof(cs0));
        if (xring_mali_cs_parse_info(e->sharedCpu, e->sharedVa, e->sharedSize, &csg0, 0u, &cs0) == XRING_MALI_OK) {
            uint32_t regs = MALI_STREAM_FEATURES_WORK_REGS(cs0.features);
            uint32_t sbs  = MALI_STREAM_FEATURES_SCOREBOARDS(cs0.features);
            e->info.cs_reg_count = (regs >= 32u && (regs & 3u) == 0u) ? regs : 128u;
            e->info.scoreboard_slots = (sbs >= 8u && sbs <= 16u) ? sbs : 16u;
        }
    }

    volatile uint32_t *glbIn  = (volatile uint32_t *)(e->sharedCpu + e->glbInfo.input_offset);
    volatile uint32_t *glbOut = (volatile uint32_t *)(e->sharedCpu + e->glbInfo.output_offset);

    uint32_t cfgMask = MALI_GLB_REQ_CFG_ALLOC_EN | MALI_GLB_REQ_CFG_PWROFF_TIMER | MALI_GLB_REQ_CFG_PROGRESS_TIMER;
    dmb_osh();
    uint32_t gAck = glbOut[MALI_GLB_OUT_ACK / 4u];
    uint32_t gReq = glbIn[MALI_GLB_IN_REQ / 4u];
    glbIn[MALI_GLB_IN_ALLOC_EN_LO / 4u]    = (uint32_t)(e->info.shader_present & 0xFFFFFFFFULL);
    glbIn[MALI_GLB_IN_ALLOC_EN_HI / 4u]    = (uint32_t)(e->info.shader_present >> 32);
    glbIn[MALI_GLB_IN_PWROFF_TIMER / 4u]   = 0x00000064U;
    glbIn[MALI_GLB_IN_PROGRESS_TIMER / 4u] = 0x002540BEU;
    glbIn[MALI_GLB_IN_ACK_IRQ_MASK / 4u]   = 0xFFFFFFFFU;
    uint32_t gNext = xring_mali_glb_toggle_req(gReq, gAck, cfgMask);
    glbIn[MALI_GLB_IN_REQ / 4u] = gNext;
    dmb_osh();
    mmio_wr32(&e->maliGpu, MALI_REG_DOORBELL(0), 1u);

    int ok = 0;
    for (uint32_t i = 0; i < 200000u; ++i) {
        dmb_osh();
        gAck = glbOut[MALI_GLB_OUT_ACK / 4u];
        if (xring_mali_glb_is_acked(gNext, gAck, cfgMask)) { ok = 1; break; }
        KeStallExecutionProcessor(1u);
    }
    if (!ok) {
        o1g_log_str(e, "FAIL: GLB_INIT timeout req=0x"); o1g_log_hex(e, gNext, 8);
        o1g_log_str(e, " ack=0x"); o1g_log_hex(e, gAck, 8);
        o1g_log_str(e, "\r\n");
        return 0;
    }

    uint64_t t0 = now_us();
    uint32_t pNext = xring_mali_glb_toggle_req(gNext, gAck, MALI_GLB_REQ_PING_MASK);
    glbIn[MALI_GLB_IN_REQ / 4u] = pNext;
    dmb_osh();
    mmio_wr32(&e->maliGpu, MALI_REG_DOORBELL(0), 1u);

    ok = 0;
    for (uint32_t i = 0; i < 100000u; ++i) {
        dmb_osh();
        gAck = glbOut[MALI_GLB_OUT_ACK / 4u];
        if (xring_mali_glb_is_acked(pNext, gAck, MALI_GLB_REQ_PING_MASK)) { ok = 1; break; }
        KeStallExecutionProcessor(1u);
    }
    e->info.ping_us = now_us() - t0;
    return ok;
}

static void o1g_populate_dev_info_from_silicon(O1GPU_EXT *e) {
    XringMaliAbiDeviceInfo *d = &e->devInfo;
    o1g_memzero(d, sizeof(*d));
    d->abi_version               = XRING_MALI_ABI_VERSION;
    d->gpu_id                    = mmio_rd32(&e->maliGpu, MALI_REG_GPU_ID);
    d->l2_features               = mmio_rd32(&e->maliGpu, MALI_REG_L2_FEATURES);
    d->core_features             = mmio_rd32(&e->maliGpu, MALI_REG_CORE_FEATURES);
    d->tiler_features            = mmio_rd32(&e->maliGpu, MALI_REG_TILER_FEATURES);
    d->mem_features              = mmio_rd32(&e->maliGpu, MALI_REG_MEM_FEATURES);
    d->mmu_features              = mmio_rd32(&e->maliGpu, MALI_REG_MMU_FEATURES);
    d->as_present                = mmio_rd32(&e->maliGpu, MALI_REG_AS_PRESENT);
    d->csf_id                    = mmio_rd32(&e->maliGpu, MALI_REG_CSF_ID);
    d->glb_version               = e->glbInfo.version;
    d->group_num                 = e->glbInfo.group_num;
    d->group_stride              = e->glbInfo.group_stride;
    d->stream_num                = e->info.stream_num;
    d->coherency_mode            = MALI_COHERENCY_NONE;
    d->va_bits                   = d->mmu_features & 0xFFu;
    d->pa_bits                   = (d->mmu_features >> 8u) & 0xFFu;
    if (d->va_bits == 0u) d->va_bits = 48u;
    if (d->pa_bits == 0u) d->pa_bits = 40u;
    d->shader_present            = mmio_rd64(&e->maliGpu, MALI_REG_SHADER_PRESENT_LO);
    d->tiler_present             = mmio_rd64(&e->maliGpu, MALI_REG_TILER_PRESENT_LO);
    d->l2_present                = mmio_rd64(&e->maliGpu, MALI_REG_L2_PRESENT_LO);
    d->va_start                  = XRING_MALI_USER_VA_MIN;
    d->va_size                   = XRING_MALI_USER_VA_MAX - XRING_MALI_USER_VA_MIN;
    d->max_bo_bytes              = O1G_MAX_SINGLE_BO_BYTES;
    d->coherency_features        = mmio_rd32(&e->maliGpu, MALI_REG_COHERENCY_FEATURES);
    d->gpu_features              = mmio_rd64(&e->maliGpu, MALI_REG_GPU_FEATURES_LO);
    d->thread_max_threads        = mmio_rd32(&e->maliGpu, MALI_REG_THREAD_MAX_THREADS);
    d->thread_max_workgroup_size = mmio_rd32(&e->maliGpu, MALI_REG_THREAD_MAX_WORKGROUP_SIZE);
    d->thread_max_barrier_size   = mmio_rd32(&e->maliGpu, MALI_REG_THREAD_MAX_BARRIER_SIZE);
    d->thread_features           = mmio_rd32(&e->maliGpu, MALI_REG_THREAD_FEATURES);
    d->texture_features[0]       = mmio_rd32(&e->maliGpu, MALI_REG_TEXTURE_FEATURES_0);
    d->texture_features[1]       = mmio_rd32(&e->maliGpu, MALI_REG_TEXTURE_FEATURES_1);
    d->texture_features[2]       = mmio_rd32(&e->maliGpu, MALI_REG_TEXTURE_FEATURES_2);
    d->texture_features[3]       = mmio_rd32(&e->maliGpu, MALI_REG_TEXTURE_FEATURES_3);
    d->cs_reg_count              = e->info.cs_reg_count ? e->info.cs_reg_count : 128u;
    d->scoreboard_slot_count     = e->info.scoreboard_slots ? e->info.scoreboard_slots : 16u;
    d->unpreserved_cs_reg_count  = 4u;
    d->max_subqueues             = XRING_MALI_GROUP_MAX_SUBQUEUES;
    d->timestamp_frequency       = read_cntfrq();
    d->flags                     = XRING_MALI_DEV_FLAG_HW_LIVE |
                                   XRING_MALI_DEV_FLAG_MCU_READY |
                                   XRING_MALI_DEV_FLAG_NON_COHERENT;
}

static int o1g_run_hw_csg_selftest(O1GPU_EXT *e) {
    uint32_t asNr = 1u, csgSlot = 0u, dbNr = 1u;
    O1G_DMABUF asPt, ringBuf, dataBuf, subBuf, uIn, uOut, suspBuf;
    o1g_memzero(&asPt, sizeof(asPt));
    o1g_memzero(&ringBuf, sizeof(ringBuf));
    o1g_memzero(&dataBuf, sizeof(dataBuf));
    o1g_memzero(&subBuf, sizeof(subBuf));
    o1g_memzero(&uIn, sizeof(uIn));
    o1g_memzero(&uOut, sizeof(uOut));
    o1g_memzero(&suspBuf, sizeof(suspBuf));

    xring_mali_lpae_ctx_t asLpae;
    xring_mali_csg_info_t csg;
    xring_mali_cs_info_t cs;
    o1g_memzero(&asLpae, sizeof(asLpae));
    o1g_memzero(&csg, sizeof(csg));
    o1g_memzero(&cs, sizeof(cs));

    int asLoaded = 0, csgStarted = 0, csStarted = 0, as0Mapped = 0, pass = 0;
    uint64_t slot0Va = o1g_as0_slot_base_va(csgSlot);

    if (!dmabuf_alloc(&asPt, 16u * 4096u, 0) ||
        !dmabuf_alloc(&ringBuf, 4096u, 1) ||
        !dmabuf_alloc(&dataBuf, 4096u, 1) ||
        !dmabuf_alloc(&subBuf, 4096u, 1) ||
        !dmabuf_alloc(&uIn, 4096u, 1) ||
        !dmabuf_alloc(&uOut, 4096u, 1) ||
        !dmabuf_alloc(&suspBuf, O1G_AS0_SUSPEND_PAGES * 4096u, 0)) {
        o1g_log_str(e, "SELFTEST FAIL: DMA alloc\r\n");
        goto cleanup;
    }

    if (xring_mali_csg_parse_info(e->sharedCpu, e->sharedVa, e->sharedSize, &e->glbInfo, csgSlot, &csg) != XRING_MALI_OK ||
        xring_mali_cs_parse_info(e->sharedCpu, e->sharedVa, e->sharedSize, &csg, 0u, &cs) != XRING_MALI_OK ||
        csg.suspend_size > O1G_AS0_SUSPEND_PAGES * 4096u) {
        o1g_log_str(e, "SELFTEST FAIL: CSG/CS parse\r\n");
        goto cleanup;
    }

    if (xring_mali_lpae_init(&asLpae, asPt.cpu, asPt.pa, 16u) != XRING_MALI_OK) goto cleanup;

    {
        volatile uint32_t *ud = (volatile uint32_t *)dataBuf.cpu;
        ud[0]  = 0x11111111U;
        ud[1]  = 0x22222222U;
        ud[2]  = 0x33333333U;
        ud[3]  = 0x44444444U;
        ud[8]  = 0x00000000U;
        ud[16] = 0x00000000U;
        ((volatile uint64_t *)dataBuf.cpu)[16] = 0ULL;

        uint64_t *ring = (uint64_t *)ringBuf.cpu;
        ring[0]  = xring_mali_cs_move48(0u, O1G_ST_DATA_VA);
        ring[1]  = xring_mali_cs_move32(2u, 0x56494F4CU);
        ring[2]  = xring_mali_cs_move32(3u, 0x494E3942U);
        ring[3]  = xring_mali_cs_move32(4u, 0x1337C0DEU);
        ring[4]  = xring_mali_cs_move32(5u, 0xCAFEBABEU);
        ring[5]  = xring_mali_cs_store_multiple(2u, 0u, 0x0007u, 0);
        ring[6]  = xring_mali_cs_wait(0xFFFFu);
        ring[7]  = xring_mali_cs_move48(6u, O1G_ST_SYNC_VA);
        ring[8]  = xring_mali_cs_sync_set32(5u, 6u, MALI_CS_SYNC_SCOPE_SYSTEM, 0u, 0u);
        ring[9]  = xring_mali_cs_move32(8u, 0x00000001U);
        ring[10] = xring_mali_cs_sync_add32(8u, 6u, MALI_CS_SYNC_SCOPE_SYSTEM, 0u, 0u);
        ring[11] = xring_mali_cs_wait(0xFFFFu);
        ring[12] = xring_mali_cs_nop();
        ring[13] = xring_mali_cs_nop();
        ring[14] = xring_mali_cs_nop();
        ring[15] = xring_mali_cs_nop();

        uint64_t *sub = (uint64_t *)subBuf.cpu;
        sub[0] = xring_mali_cs_move48(0u, O1G_ST_DATA_VA + 0x20ULL);
        sub[1] = xring_mali_cs_move32(2u, 0xCA119B03U);
        sub[2] = xring_mali_cs_store_multiple(2u, 0u, 0x0001u, 0);
        sub[3] = xring_mali_cs_wait(0xFFFFu);

        uint32_t latestFlush = mmio_rd32(&e->maliGpu, MALI_REG_USER_LATEST_FLUSH);
        if (xring_mali_cs_encode_submit_packet(
                &ring[16], e->info.cs_reg_count ? e->info.cs_reg_count : 128u,
                O1G_ST_SUBSTREAM_VA, 32u, latestFlush,
                O1G_ST_FENCE64_VA, 0x0000000100000001ULL) != XRING_MALI_OK) {
            goto cleanup;
        }

        xring_mali_map_attr_t ncRo = { 1, 0, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
        xring_mali_map_attr_t ncRw = { 1, 1, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
        if (xring_mali_lpae_map_page(&asLpae, O1G_ST_RING_VA, ringBuf.pa, ncRo) != XRING_MALI_OK ||
            xring_mali_lpae_map_page(&asLpae, O1G_ST_DATA_VA, dataBuf.pa, ncRw) != XRING_MALI_OK ||
            xring_mali_lpae_map_page(&asLpae, O1G_ST_SUBSTREAM_VA, subBuf.pa, ncRo) != XRING_MALI_OK) {
            goto cleanup;
        }
        dcache_civac_range(asPt.cpu, (SIZE_T)asLpae.used_tables * 4096U);
        dsb_oshst();
    }

    {
        xring_mali_map_attr_t ncRw = { 1, 1, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
        xring_mali_map_attr_t wbRw = { 1, 1, 0, MALI_MEMATTR_IDX_IMPL_DEF, 1 };
        if (xring_mali_lpae_map_page(&e->as0Lpae, slot0Va + 0x0000ULL, uIn.pa, ncRw) != XRING_MALI_OK ||
            xring_mali_lpae_map_page(&e->as0Lpae, slot0Va + 0x1000ULL, uOut.pa, ncRw) != XRING_MALI_OK) {
            goto cleanup;
        }
        for (uint32_t p = 0; p < O1G_AS0_SUSPEND_PAGES; ++p) {
            if (xring_mali_lpae_map_page(&e->as0Lpae, slot0Va + O1G_AS0_SUSPEND_OFF_VA + (uint64_t)p * 4096ULL,
                                         dmabuf_page_pa(&suspBuf, p), wbRw) != XRING_MALI_OK) {
                goto cleanup;
            }
        }
        dcache_civac_range(e->as0Pt.cpu, (SIZE_T)e->as0Lpae.used_tables * 4096U);
        (void)o1g_flush_as(e, 0u, 0);
        as0Mapped = 1;
    }

    if (o1g_load_as(e, asNr, xring_mali_lpae_pgd_pa(&asLpae)) != 0) {
        o1g_log_str(e, "SELFTEST FAIL: AS1 load\r\n");
        goto cleanup;
    }
    asLoaded = 1;

    {
        uint64_t uInVa  = slot0Va + 0x0000ULL;
        uint64_t uOutVa = slot0Va + 0x1000ULL;
        uint64_t suspVa = slot0Va + O1G_AS0_SUSPEND_OFF_VA;

        volatile uint32_t *csIn   = (volatile uint32_t *)(e->sharedCpu + cs.input_offset);
        volatile uint32_t *csOut  = (volatile uint32_t *)(e->sharedCpu + cs.output_offset);
        volatile uint32_t *csgIn  = (volatile uint32_t *)(e->sharedCpu + csg.input_offset);
        volatile uint32_t *csgOut = (volatile uint32_t *)(e->sharedCpu + csg.output_offset);

        csIn[MALI_CS_IN_BASE_LO / 4u]        = (uint32_t)(O1G_ST_RING_VA & 0xFFFFFFFFULL);
        csIn[MALI_CS_IN_BASE_HI / 4u]        = (uint32_t)(O1G_ST_RING_VA >> 32);
        csIn[MALI_CS_IN_SIZE / 4u]           = 4096u;
        csIn[MALI_CS_IN_USER_INPUT_LO / 4u]  = (uint32_t)(uInVa & 0xFFFFFFFFULL);
        csIn[MALI_CS_IN_USER_INPUT_HI / 4u]  = (uint32_t)(uInVa >> 32);
        csIn[MALI_CS_IN_USER_OUTPUT_LO / 4u] = (uint32_t)(uOutVa & 0xFFFFFFFFULL);
        csIn[MALI_CS_IN_USER_OUTPUT_HI / 4u] = (uint32_t)(uOutVa >> 32);
        csIn[MALI_CS_IN_CONFIG / 4u]         = (dbNr << 8u) | 0u;
        csIn[MALI_CS_IN_ACK_IRQ_MASK / 4u]   = 0xFFFFFFFFU;
        csIn[MALI_CS_IN_REQ / 4u]            = MALI_CS_STATE_START | MALI_CS_REQ_IDLE_EMPTY_MASK;
        dmb_osh();
        o1g_ring_csg_cs_db(e, &csg, 0u);

        csgIn[MALI_CSG_IN_ALLOW_COMPUTE_LO / 4u]     = (uint32_t)(e->info.shader_present & 0xFFFFFFFFULL);
        csgIn[MALI_CSG_IN_ALLOW_COMPUTE_HI / 4u]     = (uint32_t)(e->info.shader_present >> 32);
        csgIn[MALI_CSG_IN_ALLOW_FRAGMENT_LO / 4u]    = (uint32_t)(e->info.shader_present & 0xFFFFFFFFULL);
        csgIn[MALI_CSG_IN_ALLOW_FRAGMENT_HI / 4u]    = (uint32_t)(e->info.shader_present >> 32);
        csgIn[MALI_CSG_IN_ALLOW_OTHER / 4u]          = (uint32_t)(e->info.tiler_present & 0xFFFFFFFFULL);
        csgIn[MALI_CSG_IN_EP_REQ_LO / 4u]            = xring_mali_csg_ep_req_lo(16u, 16u, 1u, 0u);
        csgIn[MALI_CSG_IN_EP_REQ_HI / 4u]            = 0u;
        csgIn[MALI_CSG_IN_CONFIG / 4u]               = asNr;
        csgIn[MALI_CSG_IN_SUSPEND_BUF_LO / 4u]       = (uint32_t)(suspVa & 0xFFFFFFFFULL);
        csgIn[MALI_CSG_IN_SUSPEND_BUF_HI / 4u]       = (uint32_t)(suspVa >> 32);
        csgIn[MALI_CSG_IN_PROTM_SUSPEND_BUF_LO / 4u] = 0u;
        csgIn[MALI_CSG_IN_PROTM_SUSPEND_BUF_HI / 4u] = 0u;
        csgIn[MALI_CSG_IN_ACK_IRQ_MASK / 4u]         = 0xFFFFFFFFU;

        dmb_osh();
        uint32_t csgAck = csgOut[MALI_CSG_OUT_ACK / 4u];
        uint32_t csgReq = ((~csgAck) & MALI_CSG_REQ_EP_CFG_MASK) | MALI_CSG_STATE_START;
        csgIn[MALI_CSG_IN_REQ / 4u] = csgReq;
        dmb_osh();

        uint64_t tCsg = now_us();
        o1g_ring_glb_csg_db(e, csgSlot);

        uint32_t csAck = 0;
        for (uint32_t i = 0; i < 200000u; ++i) {
            dmb_osh();
            csgAck = csgOut[MALI_CSG_OUT_ACK / 4u];
            csAck  = csOut[MALI_CS_OUT_ACK / 4u];
            if ((csgAck & MALI_CSG_STATE_MASK) == MALI_CSG_STATE_START &&
                ((csgAck ^ csgReq) & MALI_CSG_REQ_EP_CFG_MASK) == 0u) {
                csgStarted = 1;
                if ((csAck & MALI_CS_STATE_MASK) == MALI_CS_STATE_START) {
                    csStarted = 1;
                    break;
                }
            }
            KeStallExecutionProcessor(1u);
        }
        e->info.csg_us = now_us() - tCsg;
        if (!csStarted) {
            o1g_log_str(e, "SELFTEST FAIL: CSG/CS start timeout csg_ack=0x"); o1g_log_hex(e, csgAck, 8);
            o1g_log_str(e, " cs_ack=0x"); o1g_log_hex(e, csAck, 8);
            o1g_log_str(e, "\r\n");
            goto cleanup;
        }
        o1g_apply_pwr_override(e, 1);

        volatile uint32_t *userIn  = (volatile uint32_t *)uIn.cpu;
        volatile uint32_t *userOut = (volatile uint32_t *)uOut.cpu;
        userIn[MALI_CS_USER_EXTRACT_INIT_LO / 4u] = 0u;
        userIn[MALI_CS_USER_EXTRACT_INIT_HI / 4u] = 0u;
        userIn[MALI_CS_USER_INSERT_LO / 4u]       = 256u;
        userIn[MALI_CS_USER_INSERT_HI / 4u]       = 0u;
        dmb_osh();

        uint64_t tExec = now_us();
        mmio_wr32(&e->maliGpu, MALI_REG_DOORBELL(dbNr), 1u);

        uint32_t extract = 0;
        uint64_t fence64 = 0ULL;
        int done = 0;
        for (uint32_t i = 0; i < 200000u; ++i) {
            dmb_osh();
            extract = userOut[MALI_CS_USER_EXTRACT_LO / 4u];
            fence64 = ((volatile uint64_t *)dataBuf.cpu)[16];
            if (extract == 256u && fence64 == 0x0000000100000001ULL) {
                done = 1; break;
            }
            KeStallExecutionProcessor(1u);
        }
        e->info.exec_us = now_us() - tExec;
        dmb_osh();

        volatile uint32_t *ud = (volatile uint32_t *)dataBuf.cpu;
        uint32_t csFault  = csOut[MALI_CS_OUT_FAULT / 4u];
        uint32_t csFatal  = csOut[MALI_CS_OUT_FATAL / 4u];
        uint32_t asFault  = mmio_rd32(&e->maliGpu, MALI_AS_FAULTSTATUS(asNr));
        uint32_t mmuRaw   = mmio_rd32(&e->maliGpu, MALI_REG_MMU_IRQ_RAWSTAT);
        uint32_t mmuFault = xring_mali_mmu_irq_page_faults(mmuRaw);
        uint32_t anyFault = csFault | csFatal | asFault | mmuFault;

        e->info.fault_mask   = anyFault;
        e->info.st_call_word = ud[8];
        e->info.st_sync32    = ud[16];
        e->info.st_fence64   = fence64;

        pass = done && o1g_verify_selftest_words(ud[0], ud[1], ud[2], ud[3], ud[8], ud[16], fence64, anyFault);
        e->info.selftest_ok = pass ? 1u : 0u;

        o1g_log_str(e, "HW_SELFTEST "); o1g_log_str(e, pass ? "PASS" : "FAIL");
        o1g_log_str(e, " csg_us="); o1g_log_dec(e, (int64_t)e->info.csg_us);
        o1g_log_str(e, " exec_us="); o1g_log_dec(e, (int64_t)e->info.exec_us);
        o1g_log_str(e, " ext="); o1g_log_dec(e, extract);
        o1g_log_str(e, " w0=0x"); o1g_log_hex(e, ud[0], 8);
        o1g_log_str(e, " call=0x"); o1g_log_hex(e, ud[8], 8);
        o1g_log_str(e, " sync32=0x"); o1g_log_hex(e, ud[16], 8);
        o1g_log_str(e, " fence64=0x"); o1g_log_hex(e, fence64, 16);
        o1g_log_str(e, " flt=0x"); o1g_log_hex(e, anyFault, 8);
        o1g_log_str(e, "\r\n");
    }

cleanup:
    if (csStarted) {
        volatile uint32_t *csIn  = (volatile uint32_t *)(e->sharedCpu + cs.input_offset);
        volatile uint32_t *csOut = (volatile uint32_t *)(e->sharedCpu + cs.output_offset);
        csIn[MALI_CS_IN_REQ / 4u] = (csIn[MALI_CS_IN_REQ / 4u] & ~MALI_CS_STATE_MASK) | MALI_CS_STATE_STOP;
        dmb_osh();
        o1g_ring_csg_cs_db(e, &csg, 0u);
        o1g_ring_glb_csg_db(e, csgSlot);
        for (uint32_t i = 0; i < 50000u; ++i) {
            dmb_osh();
            if ((csOut[MALI_CS_OUT_ACK / 4u] & MALI_CS_STATE_MASK) == MALI_CS_STATE_STOP) break;
            KeStallExecutionProcessor(1u);
        }
    }
    if (csgStarted) {
        volatile uint32_t *csgIn  = (volatile uint32_t *)(e->sharedCpu + csg.input_offset);
        volatile uint32_t *csgOut = (volatile uint32_t *)(e->sharedCpu + csg.output_offset);
        csgIn[MALI_CSG_IN_REQ / 4u] = (csgIn[MALI_CSG_IN_REQ / 4u] & ~MALI_CSG_STATE_MASK) | MALI_CSG_STATE_TERMINATE;
        dmb_osh();
        o1g_ring_glb_csg_db(e, csgSlot);
        for (uint32_t i = 0; i < 50000u; ++i) {
            dmb_osh();
            if ((csgOut[MALI_CSG_OUT_ACK / 4u] & MALI_CSG_STATE_MASK) == MALI_CSG_STATE_TERMINATE) break;
            KeStallExecutionProcessor(1u);
        }
    }
    if (asLoaded) (void)o1g_disable_as(e, asNr);
    if (as0Mapped) {
        (void)xring_mali_lpae_unmap_page(&e->as0Lpae, slot0Va + 0x0000ULL);
        (void)xring_mali_lpae_unmap_page(&e->as0Lpae, slot0Va + 0x1000ULL);
        for (uint32_t p = 0; p < O1G_AS0_SUSPEND_PAGES; ++p) {
            (void)xring_mali_lpae_unmap_page(&e->as0Lpae, slot0Va + O1G_AS0_SUSPEND_OFF_VA + (uint64_t)p * 4096ULL);
        }
        dcache_civac_range(e->as0Pt.cpu, (SIZE_T)e->as0Lpae.used_tables * 4096U);
        (void)o1g_flush_as(e, 0u, 1);
    }
    dmabuf_free(&suspBuf);
    dmabuf_free(&uOut);
    dmabuf_free(&uIn);
    dmabuf_free(&subBuf);
    dmabuf_free(&dataBuf);
    dmabuf_free(&ringBuf);
    dmabuf_free(&asPt);
    return pass;
}

/* =========================================================================
 * Stage G2 Hardware AS1..7 & CSG0..7 LRU Residency Manager (devLock held!)
 * ========================================================================= */

static void o1g_unmap_as0_slot_locked(O1GPU_EXT *e, uint32_t csgSlot) {
    uint64_t baseVa = o1g_as0_slot_base_va(csgSlot);
    for (uint32_t q = 0; q < XRING_MALI_GROUP_MAX_SUBQUEUES; ++q) {
        uint64_t qVa = baseVa + (uint64_t)q * 0x2000ULL;
        (void)xring_mali_lpae_unmap_page(&e->as0Lpae, qVa + 0x0000ULL);
        (void)xring_mali_lpae_unmap_page(&e->as0Lpae, qVa + 0x1000ULL);
    }
    for (uint32_t p = 0; p < O1G_AS0_SUSPEND_PAGES; ++p) {
        (void)xring_mali_lpae_unmap_page(&e->as0Lpae, baseVa + O1G_AS0_SUSPEND_OFF_VA + (uint64_t)p * 4096ULL);
    }
    dcache_civac_range(e->as0Pt.cpu, (SIZE_T)e->as0Lpae.used_tables * 4096U);
    if (e->as0On) (void)o1g_flush_as(e, 0u, 1);
}

static int o1g_map_as0_group_locked(O1GPU_EXT *e, uint32_t csgSlot, const O1G_GROUP *grp) {
    uint64_t baseVa = o1g_as0_slot_base_va(csgSlot);
    xring_mali_map_attr_t ncRw = { 1, 1, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
    xring_mali_map_attr_t wbRw = { 1, 1, 0, MALI_MEMATTR_IDX_IMPL_DEF, 1 };

    for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
        uint64_t qVa = baseVa + (uint64_t)q * 0x2000ULL;
        if (xring_mali_lpae_map_page(&e->as0Lpae, qVa + 0x0000ULL, grp->subq[q].userIn.pa, ncRw) != XRING_MALI_OK ||
            xring_mali_lpae_map_page(&e->as0Lpae, qVa + 0x1000ULL, grp->subq[q].userOut.pa, ncRw) != XRING_MALI_OK) {
            o1g_unmap_as0_slot_locked(e, csgSlot);
            return 0;
        }
    }
    for (uint32_t p = 0; p < O1G_AS0_SUSPEND_PAGES; ++p) {
        if (xring_mali_lpae_map_page(&e->as0Lpae, baseVa + O1G_AS0_SUSPEND_OFF_VA + (uint64_t)p * 4096ULL,
                                     dmabuf_page_pa(&grp->suspendBuf, p), wbRw) != XRING_MALI_OK) {
            o1g_unmap_as0_slot_locked(e, csgSlot);
            return 0;
        }
    }
    dcache_civac_range(e->as0Pt.cpu, (SIZE_T)e->as0Lpae.used_tables * 4096U);
    (void)o1g_flush_as(e, 0u, 0);
    return 1;
}

static void o1g_check_group_faults_locked(O1GPU_EXT *e, O1G_GROUP *grp) {
    if (!e->hwReady || !grp || !grp->active || !grp->resident) return;
    uint32_t anyFault = 0u;
    if (grp->hwAsNr >= 1u && grp->hwAsNr <= 7u) {
        uint32_t asFlt = mmio_rd32(&e->maliGpu, MALI_AS_FAULTSTATUS(grp->hwAsNr));
        uint32_t mmuFlt = xring_mali_mmu_irq_page_faults(mmio_rd32(&e->maliGpu, MALI_REG_MMU_IRQ_RAWSTAT));
        if (asFlt != 0u || (mmuFlt & (1u << grp->hwAsNr)) != 0u) {
            uint64_t asAddr = mmio_rd64(&e->maliGpu, MALI_AS_FAULTADDRESS_LO(grp->hwAsNr));
            e->lastFaultDiag.last_as_nr           = grp->hwAsNr;
            e->lastFaultDiag.last_as_faultstatus  = asFlt;
            e->lastFaultDiag.last_as_faultaddress = asAddr;
            anyFault |= asFlt | mmuFlt;
            mmio_wr32(&e->maliGpu, MALI_REG_MMU_IRQ_CLEAR, (1u << grp->hwAsNr));
        }
    }
    for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
        volatile uint32_t *csOut = (volatile uint32_t *)(e->sharedCpu + grp->subq[q].csInfo.output_offset);
        dmb_osh();
        uint32_t flt = csOut[MALI_CS_OUT_FAULT / 4u];
        uint32_t fat = csOut[MALI_CS_OUT_FATAL / 4u];
        if (flt != 0u || fat != 0u) {
            e->lastFaultDiag.last_cs_fault      = flt;
            e->lastFaultDiag.last_cs_fatal      = fat;
            e->lastFaultDiag.last_cs_fault_info = (uint64_t)csOut[MALI_CS_OUT_FAULT_INFO_LO / 4u] |
                                                  ((uint64_t)csOut[MALI_CS_OUT_FAULT_INFO_HI / 4u] << 32);
            e->lastFaultDiag.last_cs_fatal_info = (uint64_t)csOut[MALI_CS_OUT_FATAL_INFO_LO / 4u] |
                                                  ((uint64_t)csOut[MALI_CS_OUT_FATAL_INFO_HI / 4u] << 32);
            e->lastFaultDiag.last_cs_cmd_ptr    = (uint64_t)csOut[MALI_CS_OUT_STATUS_CMD_PTR_LO / 4u] |
                                                  ((uint64_t)csOut[MALI_CS_OUT_STATUS_CMD_PTR_HI / 4u] << 32);
            anyFault |= flt | fat;
            grp->fatalQueues |= (1u << q);
        }
    }
    if (anyFault != 0u) {
        e->lastFaultDiag.gpu_faultstatus  = mmio_rd32(&e->maliGpu, MALI_REG_GPU_FAULTSTATUS);
        e->lastFaultDiag.gpu_faultaddress = mmio_rd64(&e->maliGpu, MALI_REG_GPU_FAULTADDRESS_LO);
        grp->groupState |= XRING_MALI_GROUP_STATE_FATAL_FAULT;
        e->totalFaults++;
        o1g_log_str(e, "FAULT as="); o1g_log_dec(e, e->lastFaultDiag.last_as_nr);
        o1g_log_str(e, " as_st=0x"); o1g_log_hex(e, e->lastFaultDiag.last_as_faultstatus, 8);
        o1g_log_str(e, " as_va=0x"); o1g_log_hex(e, e->lastFaultDiag.last_as_faultaddress, 12);
        o1g_log_str(e, " cs_flt=0x"); o1g_log_hex(e, e->lastFaultDiag.last_cs_fault, 8);
        o1g_log_str(e, " cs_fat=0x"); o1g_log_hex(e, e->lastFaultDiag.last_cs_fatal, 8);
        o1g_log_str(e, " ptr=0x"); o1g_log_hex(e, e->lastFaultDiag.last_cs_cmd_ptr, 12);
        o1g_log_str(e, "\r\n");
        o1g_log_flush(e);
    }
}

static void o1g_evict_csg_slot_locked(O1GPU_EXT *e, uint32_t csgSlot) {
    if (csgSlot >= 8u) return;
    O1G_GROUP *grp = e->csgBind[csgSlot].group;
    if (!grp) return;

    if (e->hwReady && grp->resident) {
        volatile uint32_t *csgIn  = (volatile uint32_t *)(e->sharedCpu + grp->csgInfo.input_offset);
        volatile uint32_t *csgOut = (volatile uint32_t *)(e->sharedCpu + grp->csgInfo.output_offset);
        for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
            volatile uint32_t *csIn  = (volatile uint32_t *)(e->sharedCpu + grp->subq[q].csInfo.input_offset);
            volatile uint32_t *csOut = (volatile uint32_t *)(e->sharedCpu + grp->subq[q].csInfo.output_offset);
            uint32_t csAck = csOut[MALI_CS_OUT_ACK / 4u];
            csIn[MALI_CS_IN_REQ / 4u] = (csAck & ~MALI_CS_STATE_MASK) | MALI_CS_STATE_STOP;
            dmb_osh();
            o1g_ring_csg_cs_db(e, &grp->csgInfo, q);
        }
        o1g_ring_glb_csg_db(e, csgSlot);
        for (uint32_t i = 0; i < 50000u; ++i) {
            dmb_osh();
            int allStopped = 1;
            for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
                volatile uint32_t *csOut = (volatile uint32_t *)(e->sharedCpu + grp->subq[q].csInfo.output_offset);
                if ((csOut[MALI_CS_OUT_ACK / 4u] & MALI_CS_STATE_MASK) != MALI_CS_STATE_STOP) {
                    allStopped = 0; break;
                }
            }
            if (allStopped) break;
            KeStallExecutionProcessor(1u);
        }
        uint32_t csgAck = csgOut[MALI_CSG_OUT_ACK / 4u];
        csgIn[MALI_CSG_IN_REQ / 4u] = (csgAck & ~MALI_CSG_STATE_MASK) | MALI_CSG_STATE_TERMINATE;
        dmb_osh();
        o1g_ring_glb_csg_db(e, csgSlot);
        for (uint32_t i = 0; i < 50000u; ++i) {
            dmb_osh();
            if ((csgOut[MALI_CSG_OUT_ACK / 4u] & MALI_CSG_STATE_MASK) == MALI_CSG_STATE_TERMINATE) break;
            KeStallExecutionProcessor(1u);
        }
        o1g_unmap_as0_slot_locked(e, csgSlot);
    }

    grp->resident = 0u;
    grp->hwCsgSlot = ~0u;
    grp->hwAsNr = 0u;
    o1g_memzero(&e->csgBind[csgSlot], sizeof(e->csgBind[csgSlot]));
}

static NTSTATUS o1g_ensure_client_as_locked(O1GPU_EXT *e, uint64_t clientId, uint64_t pgdPa, uint32_t *asOut) {
    uint32_t hwAs = 0u;
    int wasRes = 0;
    uint64_t evictedCli = 0ULL;
    if (xring_mali_lru_acquire(&e->asLru, clientId, &hwAs, &wasRes, &evictedCli) != XRING_MALI_OK) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (evictedCli != 0ULL) {
        for (uint32_t s = 0; s < 8u; ++s) {
            if (e->csgBind[s].group && e->csgBind[s].clientId == evictedCli) {
                uint64_t gid = e->csgBind[s].groupId;
                o1g_evict_csg_slot_locked(e, s);
                (void)xring_mali_lru_release(&e->csgLru, gid, 1, NULL);
            }
        }
        if (e->hwReady) (void)o1g_disable_as(e, hwAs);
    }
    if (!wasRes) {
        if (e->hwReady && o1g_load_as(e, hwAs, pgdPa) != 0) {
            (void)xring_mali_lru_release(&e->asLru, clientId, 1, NULL);
            return STATUS_IO_DEVICE_ERROR;
        }
        e->asOwnerClient[hwAs] = clientId;
    }
    *asOut = hwAs;
    return STATUS_SUCCESS;
}

static NTSTATUS o1g_ensure_group_resident_locked(O1GPU_EXT *e, uint64_t clientId, uint64_t pgdPa, O1G_GROUP *grp) {
    uint32_t asNr = 0u;
    NTSTATUS st = o1g_ensure_client_as_locked(e, clientId, pgdPa, &asNr);
    if (!NT_SUCCESS(st)) return st;

    if (grp->resident && grp->hwCsgSlot < 8u && grp->hwAsNr == asNr) {
        uint32_t dummy = 0u;
        int wr = 0;
        uint64_t ev = 0ULL;
        (void)xring_mali_lru_acquire(&e->csgLru, grp->groupId, &dummy, &wr, &ev);
        return STATUS_SUCCESS;
    }

    uint32_t csgSlot = 0u;
    int wasRes = 0;
    uint64_t evictedGrp = 0ULL;
    if (xring_mali_lru_acquire(&e->csgLru, grp->groupId, &csgSlot, &wasRes, &evictedGrp) != XRING_MALI_OK) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (evictedGrp != 0ULL) {
        o1g_evict_csg_slot_locked(e, csgSlot);
    }

    if (xring_mali_csg_parse_info(e->sharedCpu, e->sharedVa, e->sharedSize, &e->glbInfo, csgSlot, &grp->csgInfo) != XRING_MALI_OK) {
        (void)xring_mali_lru_release(&e->csgLru, grp->groupId, 1, NULL);
        return STATUS_IO_DEVICE_ERROR;
    }
    for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
        if (xring_mali_cs_parse_info(e->sharedCpu, e->sharedVa, e->sharedSize, &grp->csgInfo, q, &grp->subq[q].csInfo) != XRING_MALI_OK) {
            (void)xring_mali_lru_release(&e->csgLru, grp->groupId, 1, NULL);
            return STATUS_IO_DEVICE_ERROR;
        }
    }

    if (!o1g_map_as0_group_locked(e, csgSlot, grp)) {
        (void)xring_mali_lru_release(&e->csgLru, grp->groupId, 1, NULL);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    uint64_t slotBaseVa = o1g_as0_slot_base_va(csgSlot);
    for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
        uint64_t qVa = slotBaseVa + (uint64_t)q * 0x2000ULL;
        uint32_t dbNr = o1g_csg_subq_db(csgSlot, q);
        volatile uint32_t *uIn = (volatile uint32_t *)grp->subq[q].userIn.cpu;
        uIn[MALI_CS_USER_EXTRACT_INIT_LO / 4u] = (uint32_t)(grp->subq[q].insertOff & 0xFFFFFFFFULL);
        uIn[MALI_CS_USER_EXTRACT_INIT_HI / 4u] = (uint32_t)(grp->subq[q].insertOff >> 32);
        uIn[MALI_CS_USER_INSERT_LO / 4u]       = (uint32_t)(grp->subq[q].insertOff & 0xFFFFFFFFULL);
        uIn[MALI_CS_USER_INSERT_HI / 4u]       = (uint32_t)(grp->subq[q].insertOff >> 32);

        volatile uint32_t *csIn  = (volatile uint32_t *)(e->sharedCpu + grp->subq[q].csInfo.input_offset);
        volatile uint32_t *csOut = (volatile uint32_t *)(e->sharedCpu + grp->subq[q].csInfo.output_offset);
        dmb_osh();
        uint32_t csAckPrev = csOut[MALI_CS_OUT_ACK / 4u];
        csIn[MALI_CS_IN_BASE_LO / 4u]        = (uint32_t)(grp->subq[q].ringGpuVa & 0xFFFFFFFFULL);
        csIn[MALI_CS_IN_BASE_HI / 4u]        = (uint32_t)(grp->subq[q].ringGpuVa >> 32);
        csIn[MALI_CS_IN_SIZE / 4u]           = grp->ringBytes;
        csIn[MALI_CS_IN_USER_INPUT_LO / 4u]  = (uint32_t)((qVa + 0x0000ULL) & 0xFFFFFFFFULL);
        csIn[MALI_CS_IN_USER_INPUT_HI / 4u]  = (uint32_t)((qVa + 0x0000ULL) >> 32);
        csIn[MALI_CS_IN_USER_OUTPUT_LO / 4u] = (uint32_t)((qVa + 0x1000ULL) & 0xFFFFFFFFULL);
        csIn[MALI_CS_IN_USER_OUTPUT_HI / 4u] = (uint32_t)((qVa + 0x1000ULL) >> 32);
        csIn[MALI_CS_IN_CONFIG / 4u]         = (dbNr << 8u) | (grp->priority & 0xFu);
        csIn[MALI_CS_IN_ACK_IRQ_MASK / 4u]   = 0xFFFFFFFFU;
        csIn[MALI_CS_IN_REQ / 4u]            = (csAckPrev & ~MALI_CS_STATE_MASK) | MALI_CS_STATE_START | MALI_CS_REQ_IDLE_EMPTY_MASK;
        dmb_osh();
        o1g_ring_csg_cs_db(e, &grp->csgInfo, q);
    }

    uint64_t cMask = grp->computeMask  ? (grp->computeMask  & e->devInfo.shader_present) : e->devInfo.shader_present;
    uint64_t fMask = grp->fragmentMask ? (grp->fragmentMask & e->devInfo.shader_present) : e->devInfo.shader_present;
    uint64_t tMask = grp->tilerMask    ? (grp->tilerMask    & e->devInfo.tiler_present)  : e->devInfo.tiler_present;
    if (cMask == 0ULL) cMask = e->devInfo.shader_present;
    if (fMask == 0ULL) fMask = e->devInfo.shader_present;
    if (tMask == 0ULL) tMask = e->devInfo.tiler_present;

    volatile uint32_t *csgIn  = (volatile uint32_t *)(e->sharedCpu + grp->csgInfo.input_offset);
    volatile uint32_t *csgOut = (volatile uint32_t *)(e->sharedCpu + grp->csgInfo.output_offset);
    uint64_t suspVa = slotBaseVa + O1G_AS0_SUSPEND_OFF_VA;
    csgIn[MALI_CSG_IN_ALLOW_COMPUTE_LO / 4u]     = (uint32_t)(cMask & 0xFFFFFFFFULL);
    csgIn[MALI_CSG_IN_ALLOW_COMPUTE_HI / 4u]     = (uint32_t)(cMask >> 32);
    csgIn[MALI_CSG_IN_ALLOW_FRAGMENT_LO / 4u]    = (uint32_t)(fMask & 0xFFFFFFFFULL);
    csgIn[MALI_CSG_IN_ALLOW_FRAGMENT_HI / 4u]    = (uint32_t)(fMask >> 32);
    csgIn[MALI_CSG_IN_ALLOW_OTHER / 4u]          = (uint32_t)(tMask & 0xFFFFFFFFULL);
    csgIn[MALI_CSG_IN_EP_REQ_LO / 4u]            = xring_mali_csg_ep_req_lo(grp->maxCompute, grp->maxFragment, grp->maxTiler, (uint8_t)grp->priority);
    csgIn[MALI_CSG_IN_EP_REQ_HI / 4u]            = 0u;
    csgIn[MALI_CSG_IN_CONFIG / 4u]               = asNr;
    csgIn[MALI_CSG_IN_SUSPEND_BUF_LO / 4u]       = (uint32_t)(suspVa & 0xFFFFFFFFULL);
    csgIn[MALI_CSG_IN_SUSPEND_BUF_HI / 4u]       = (uint32_t)(suspVa >> 32);
    csgIn[MALI_CSG_IN_PROTM_SUSPEND_BUF_LO / 4u] = 0u;
    csgIn[MALI_CSG_IN_PROTM_SUSPEND_BUF_HI / 4u] = 0u;
    csgIn[MALI_CSG_IN_ACK_IRQ_MASK / 4u]         = 0xFFFFFFFFU;

    dmb_osh();
    uint32_t csgAck = csgOut[MALI_CSG_OUT_ACK / 4u];
    uint32_t csgReq = (csgAck & ~(MALI_CSG_STATE_MASK | MALI_CSG_REQ_EP_CFG_MASK)) |
                      ((~csgAck) & MALI_CSG_REQ_EP_CFG_MASK) |
                      MALI_CSG_STATE_START;
    csgIn[MALI_CSG_IN_REQ / 4u] = csgReq;
    dmb_osh();
    o1g_ring_glb_csg_db(e, csgSlot);

    int started = 0;
    for (uint32_t i = 0; i < 200000u; ++i) {
        dmb_osh();
        csgAck = csgOut[MALI_CSG_OUT_ACK / 4u];
        if ((csgAck & MALI_CSG_STATE_MASK) == MALI_CSG_STATE_START &&
            ((csgAck ^ csgReq) & MALI_CSG_REQ_EP_CFG_MASK) == 0u) {
            int allCs = 1;
            for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
                volatile uint32_t *csOut = (volatile uint32_t *)(e->sharedCpu + grp->subq[q].csInfo.output_offset);
                if ((csOut[MALI_CS_OUT_ACK / 4u] & MALI_CS_STATE_MASK) != MALI_CS_STATE_START) {
                    allCs = 0; break;
                }
            }
            if (allCs) { started = 1; break; }
        }
        KeStallExecutionProcessor(1u);
    }

    if (!started) {
        o1g_unmap_as0_slot_locked(e, csgSlot);
        (void)xring_mali_lru_release(&e->csgLru, grp->groupId, 1, NULL);
        grp->hwCsgSlot = ~0u;
        grp->hwAsNr = 0u;
        return STATUS_TIMEOUT;
    }

    o1g_apply_pwr_override(e, 1);
    grp->hwCsgSlot = csgSlot;
    grp->hwAsNr = asNr;
    grp->resident = 1u;
    e->csgBind[csgSlot].groupId  = grp->groupId;
    e->csgBind[csgSlot].clientId = clientId;
    e->csgBind[csgSlot].asNr     = asNr;
    e->csgBind[csgSlot].group    = grp;
    return STATUS_SUCCESS;
}

static void o1g_flush_client_as_if_resident(O1GPU_EXT *e, uint64_t clientId, int flushMem) {
    if (clientId == 0ULL) return;
    o1g_mutex_lock(&e->devLock);
    uint32_t hwAs = 0u;
    if (e->hwReady && xring_mali_lru_find(&e->asLru, clientId, &hwAs) == XRING_MALI_OK) {
        (void)o1g_flush_as(e, hwAs, flushMem);
    }
    o1g_mutex_unlock(&e->devLock);
}

static void o1g_detach_group(O1GPU_EXT *e, O1G_GROUP *grp) {
    if (!grp || !grp->active) return;
    o1g_mutex_lock(&e->devLock);
    if (grp->resident && grp->hwCsgSlot < 8u) {
        o1g_evict_csg_slot_locked(e, grp->hwCsgSlot);
    }
    (void)xring_mali_lru_release(&e->csgLru, grp->groupId, 1, NULL);
    o1g_mutex_unlock(&e->devLock);
}

static void o1g_detach_client_hw(O1GPU_EXT *e, uint64_t clientId) {
    if (clientId == 0ULL) return;
    o1g_mutex_lock(&e->devLock);
    for (uint32_t s = 0; s < 8u; ++s) {
        if (e->csgBind[s].group && e->csgBind[s].clientId == clientId) {
            uint64_t gid = e->csgBind[s].groupId;
            o1g_evict_csg_slot_locked(e, s);
            (void)xring_mali_lru_release(&e->csgLru, gid, 1, NULL);
        }
    }
    uint32_t hwAs = 0u;
    if (xring_mali_lru_release(&e->asLru, clientId, 1, &hwAs) == XRING_MALI_OK) {
        if (e->hwReady && hwAs >= 1u && hwAs <= 7u) {
            (void)o1g_disable_as(e, hwAs);
        }
        if (hwAs < 8u) e->asOwnerClient[hwAs] = 0ULL;
    }
    o1g_mutex_unlock(&e->devLock);
}

/* =========================================================================
 * Stage G2 Per-Client BO / VM / Group / TilerHeap Operations
 * ========================================================================= */

static int o1g_map_dmabuf_into_lpae(xring_mali_lpae_ctx_t *lpae, uint64_t gpuVa,
                                    const O1G_DMABUF *buf, uint64_t boOffset, uint64_t size,
                                    xring_mali_map_attr_t attr)
{
    uint64_t pages = size >> 12u;
    uint64_t mapped = 0ULL;
    for (; mapped < pages; ++mapped) {
        uint64_t pa = buf->pa + boOffset + (mapped << 12u);
        if (xring_mali_lpae_map_page(lpae, gpuVa + (mapped << 12u), pa, attr) != XRING_MALI_OK) break;
    }
    if (mapped != pages) {
        for (uint64_t u = 0ULL; u < mapped; ++u) {
            (void)xring_mali_lpae_unmap_page(lpae, gpuVa + (u << 12u));
        }
        return 0;
    }
    return 1;
}

static void o1g_unmap_range_from_lpae(xring_mali_lpae_ctx_t *lpae, uint64_t gpuVa, uint64_t size) {
    uint64_t pages = size >> 12u;
    for (uint64_t p = 0ULL; p < pages; ++p) {
        (void)xring_mali_lpae_unmap_page(lpae, gpuVa + (p << 12u));
    }
}

static inline uint64_t o1g_group_read_fence(const O1G_GROUP *grp, uint32_t subqIdx) {
    if (!grp->fenceBuf.cpu || subqIdx >= grp->subqueueCount) return 0ULL;
    dmb_osh();
    return ((const volatile uint64_t *)grp->fenceBuf.cpu)[subqIdx * XRING_MALI_FENCE_SLOT_QWORDS];
}

static void o1g_destroy_group_locked(O1GPU_EXT *e, O1GPU_CLIENT *c, O1G_GROUP *grp, int inUserCtx) {
    if (!grp->active) return;
    o1g_detach_group(e, grp);
    if (inUserCtx) {
        dmabuf_unmap_user(&grp->fenceUserMdl, &grp->fenceUserVa);
    } else if (grp->fenceUserMdl) {
        IoFreeMdl(grp->fenceUserMdl);
        grp->fenceUserMdl = NULL;
        grp->fenceUserVa = NULL;
    }
    for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
        if (grp->subq[q].ringGpuVa != 0ULL) {
            o1g_unmap_range_from_lpae(&c->asLpae, grp->subq[q].ringGpuVa, grp->ringBytes);
            grp->subq[q].ringGpuVa = 0ULL;
        }
        dmabuf_free(&grp->subq[q].ringBuf);
        dmabuf_free(&grp->subq[q].userIn);
        dmabuf_free(&grp->subq[q].userOut);
    }
    if (grp->fenceGpuVa != 0ULL) {
        o1g_unmap_range_from_lpae(&c->asLpae, grp->fenceGpuVa, grp->fenceBuf.bytes);
        grp->fenceGpuVa = 0ULL;
    }
    dmabuf_free(&grp->fenceBuf);
    dmabuf_free(&grp->suspendBuf);
    grp->active = 0u;
    grp->resident = 0u;
    grp->groupId = 0ULL;
    o1g_flush_client_as_if_resident(e, c->clientId, 1);
}

static void o1g_destroy_heap_locked(O1GPU_EXT *e, O1GPU_CLIENT *c, O1G_TILER_HEAP *h) {
    if (!h->active) return;
    if (h->ctxGpuVa != 0ULL && h->ctxBuf.bytes > 0u) {
        o1g_unmap_range_from_lpae(&c->asLpae, h->ctxGpuVa, h->ctxBuf.bytes);
    }
    for (uint32_t i = 0; i < h->chunkCount; ++i) {
        if (h->firstChunkGpuVa != 0ULL && h->chunks[i].bytes > 0u) {
            o1g_unmap_range_from_lpae(&c->asLpae, h->firstChunkGpuVa + (uint64_t)i * h->chunkSize, h->chunks[i].bytes);
        }
        dmabuf_free(&h->chunks[i]);
    }
    dmabuf_free(&h->ctxBuf);
    h->active = 0u;
    h->handle = 0ULL;
    h->chunkCount = 0u;
    o1g_flush_client_as_if_resident(e, c->clientId, 1);
}

static void o1g_cleanup_client(O1GPU_EXT *e, O1GPU_CLIENT *c, int inUserCtx) {
    if (!c) return;
    o1g_mutex_lock(&c->cliLock);
    if (c->cleanedUp) {
        o1g_mutex_unlock(&c->cliLock);
        return;
    }
    c->cleanedUp = 1u;
    for (uint32_t i = 0; i < O1G_MAX_CLIENT_GROUPS; ++i) {
        if (c->groups[i].active) o1g_destroy_group_locked(e, c, &c->groups[i], inUserCtx);
    }
    for (uint32_t i = 0; i < O1G_MAX_CLIENT_HEAPS; ++i) {
        if (c->heaps[i].active) o1g_destroy_heap_locked(e, c, &c->heaps[i]);
    }
    o1g_detach_client_hw(e, c->clientId);
    for (uint32_t i = 0; i < XRING_MALI_KMD_MAX_BOS; ++i) {
        if (!c->kmd.bos[i].in_use) continue;
        uint64_t h = c->kmd.bos[i].handle;
        void *cookie = NULL;
        if (xring_mali_kmd_bo_unregister(&c->kmd, h, 1, &cookie) == XRING_MALI_OK && cookie) {
            O1G_BO_OBJ *obj = (O1G_BO_OBJ *)cookie;
            if (inUserCtx) {
                dmabuf_unmap_user(&obj->userMdl, &obj->userVa);
            } else if (obj->userMdl) {
                IoFreeMdl(obj->userMdl);
                obj->userMdl = NULL;
                obj->userVa = NULL;
            }
            dmabuf_free(&obj->buf);
            ExFreePoolWithTag(obj, O1GPU_POOL_TAG);
        }
    }
    o1g_pt_pool_release(&c->ptPool);
    o1g_mutex_unlock(&c->cliLock);
}

static NTSTATUS o1g_wait_group_unlocked(O1GPU_EXT *e, O1G_GROUP *grp, uint32_t subqIdx,
                                        uint64_t fence, uint64_t timeoutNs,
                                        XringMaliAbiGroupWaitReply *rep)
{
    if (!grp || !grp->active || subqIdx >= grp->subqueueCount || !rep) return STATUS_INVALID_PARAMETER;
    uint64_t completed = o1g_group_read_fence(grp, subqIdx);
    if (completed >= fence) {
        o1g_mutex_lock(&e->devLock);
        if (completed > grp->subq[subqIdx].lastCompletedFence) {
            e->totalCompletions += (completed - grp->subq[subqIdx].lastCompletedFence);
            grp->subq[subqIdx].lastCompletedFence = completed;
        }
        o1g_check_group_faults_locked(e, grp);
        o1g_mutex_unlock(&e->devLock);
        rep->completed_fence = completed;
        rep->group_state = grp->groupState;
        rep->reserved = 0u;
        return (grp->groupState & XRING_MALI_GROUP_STATE_FATAL_FAULT) ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
    }

    uint64_t startUs = now_us();
    uint64_t timeoutUs = timeoutNs / 1000ULL;
    if (timeoutUs == 0ULL) timeoutUs = 1000ULL;
    uint32_t polls = 0u;

    while (!__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) {
        if (e->hwReady) {
            uint64_t sr = mmio_rd64(&e->maliGpu, MALI_REG_SHADER_READY_LO);
            if (sr != 0ULL) e->shaderReadyPeak |= sr;
        }
        completed = o1g_group_read_fence(grp, subqIdx);
        if (completed >= fence) {
            o1g_mutex_lock(&e->devLock);
            if (completed > grp->subq[subqIdx].lastCompletedFence) {
                e->totalCompletions += (completed - grp->subq[subqIdx].lastCompletedFence);
                grp->subq[subqIdx].lastCompletedFence = completed;
            }
            o1g_check_group_faults_locked(e, grp);
            o1g_mutex_unlock(&e->devLock);
            rep->completed_fence = completed;
            rep->group_state = grp->groupState;
            rep->reserved = 0u;
            return (grp->groupState & XRING_MALI_GROUP_STATE_FATAL_FAULT) ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
        }
        if (now_us() - startUs >= timeoutUs) break;
        if (polls < 20u) {
            KeStallExecutionProcessor(10u);
        } else {
            LARGE_INTEGER d;
            d.QuadPart = -10000LL; /* 1 ms */
            (void)KeDelayExecutionThread(0, 0, &d);
            if ((polls % 50u) == 0u) {
                o1g_mutex_lock(&e->devLock);
                o1g_check_group_faults_locked(e, grp);
                int fatal = (grp->groupState & XRING_MALI_GROUP_STATE_FATAL_FAULT) != 0u;
                o1g_mutex_unlock(&e->devLock);
                if (fatal) {
                    rep->completed_fence = o1g_group_read_fence(grp, subqIdx);
                    rep->group_state = grp->groupState;
                    rep->reserved = 0u;
                    return STATUS_IO_DEVICE_ERROR;
                }
            }
        }
        ++polls;
    }

    o1g_mutex_lock(&e->devLock);
    o1g_check_group_faults_locked(e, grp);
    if (timeoutUs >= 500000ULL) grp->groupState |= XRING_MALI_GROUP_STATE_TIMEDOUT;
    o1g_mutex_unlock(&e->devLock);
    rep->completed_fence = o1g_group_read_fence(grp, subqIdx);
    rep->group_state = grp->groupState;
    rep->reserved = 0u;
    return (grp->groupState & XRING_MALI_GROUP_STATE_FATAL_FAULT) ? STATUS_IO_DEVICE_ERROR : STATUS_TIMEOUT;
}

static void o1g_teardown_hw(O1GPU_EXT *e) {
    if (!e) return;
    o1g_mutex_lock(&e->devLock);
    e->hwReady = 0u;
    for (uint32_t s = 0; s < 8u; ++s) {
        if (e->csgBind[s].group) o1g_evict_csg_slot_locked(e, s);
    }
    for (uint32_t a = 1u; a <= 7u; ++a) {
        if (e->asOwnerClient[a] != 0ULL) {
            (void)o1g_disable_as(e, a);
            e->asOwnerClient[a] = 0ULL;
        }
    }
    if (e->mcuOn) {
        mmio_wr32(&e->maliGpu, MALI_REG_MCU_CONTROL, MALI_MCU_CONTROL_DISABLE);
        for (uint32_t i = 0; i < 50000u; ++i) {
            if (mmio_rd32(&e->maliGpu, MALI_REG_MCU_STATUS) == MALI_MCU_STATUS_DISABLED) break;
            KeStallExecutionProcessor(1u);
        }
        e->mcuOn = 0;
    }
    if (e->as0On) {
        (void)o1g_disable_as(e, 0u);
        e->as0On = 0;
    }
    if (e->l2On) {
        uint32_t l2Mask = (uint32_t)(e->info.l2_present & 0xFFFFFFFFULL);
        if (l2Mask == 0u) l2Mask = 1u;
        (void)o1g_l2_power(e, 0, l2Mask);
        e->l2On = 0;
    }
    if (e->subsysOn) {
        (void)o1g_subsys_power_off(e);
        e->subsysOn = 0;
        KeStallExecutionProcessor(5000u);
    }
    if (e->vddOn) {
        (void)o1g_vdd_gpu_vote(e, XRING_MEDIA_POWER_OFF, 0);
        e->vddOn = 0;
    }
    for (uint32_t i = 0; i < XRING_MALI_FW_MAX_SECTIONS; ++i) dmabuf_free(&e->fwSecBufs[i]);
    dmabuf_free(&e->as0Pt);
    if (e->fwBlob) { ExFreePoolWithTag(e->fwBlob, O1GPU_POOL_TAG); e->fwBlob = NULL; }
    mmio_unmap(&e->maliGpu);
    mmio_unmap(&e->lpctrlGpu);
    mmio_unmap(&e->gpuCtrl);
    mmio_unmap(&e->hwSpinlock);
    mmio_unmap(&e->voteMng);
    mmio_unmap(&e->periCrg);
    o1g_mutex_unlock(&e->devLock);
}

/* =========================================================================
 * Bringup Worker Thread (Stage G1 Silicon Proof -> Persistent Stage G2 KMD)
 * ========================================================================= */

static void o1g_bringup_worker(PVOID ctx) {
    O1GPU_EXT *e = (O1GPU_EXT *)ctx;
    e->info.abi_version = XRING_MALI_ABI_VERSION;
    e->info.stage = 1u;

    LARGE_INTEGER delay;
    delay.QuadPart = -1000000LL; /* 100 ms chunks -> 2.5 s settle, interruptible on StopDevice! */
    for (int i = 0; i < 25; ++i) {
        if (__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) goto exit_thread;
        (void)KeDelayExecutionThread(0, 0, &delay);
    }
    if (__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) goto exit_thread;

    o1g_mutex_lock(&e->devLock);
    o1g_log_str(e, "=== o1gpu v2.2.0.1 (Immortalis-G925 MC16 / Mali CSF v13 Stage G2+G3 Compute+CDO KMD) ===\r\n");
    o1g_log_flush(e);

    e->info.stage = 2u;
    int mapped =
        mmio_map(&e->periCrg,    XRING_PERI_CRG_BASE,       0x1000u, 0x800u) &&
        mmio_map(&e->voteMng,    XRING_VOTE_MNG_XCTRL_BASE, 0x1000u, 0x1000u) &&
        mmio_map(&e->hwSpinlock, XRING_HWSPINLOCK_BASE,     0x1000u, 0x1000u) &&
        mmio_map(&e->gpuCtrl,    XRING_GPU_CTRL_BASE,       0x1000u, 0x1000u) &&
        mmio_map(&e->lpctrlGpu,  XRING_GPU_LPCTRL_BASE,     0x1000u, 0x800u) &&
        mmio_map(&e->maliGpu,    MALI_GPU_PHYS_BASE, MALI_GPU_KMD_MAP_SIZE, MALI_GPU_KMD_MAP_SIZE);
    if (!mapped) {
        o1g_log_str(e, "FAIL: MMIO map\r\n");
        o1g_log_flush(e);
        o1g_mutex_unlock(&e->devLock);
        goto exit_thread;
    }

    if (o1g_load_fw_file(e) != 0 || !o1g_build_as0_firmware(e)) {
        o1g_log_str(e, "FAIL: firmware load/AS0 build\r\n");
        o1g_log_flush(e);
        o1g_mutex_unlock(&e->devLock);
        goto exit_thread;
    }
    o1g_log_str(e, "FW OK bytes="); o1g_log_dec(e, e->fwSize);
    o1g_log_str(e, " sec="); o1g_log_dec(e, e->fwInfo.section_count);
    o1g_log_str(e, " pages="); o1g_log_dec(e, e->fwInfo.mapped_pages_non_prot);
    o1g_log_str(e, " as0_pgd=0x"); o1g_log_hex(e, xring_mali_lpae_pgd_pa(&e->as0Lpae), 12);
    o1g_log_str(e, "\r\n");
    o1g_log_flush(e);

    e->info.stage = 3u;
    uint64_t bl31Pre[4] = { 0, 0, 0, 0 };
    smc_call4_cpu0(XRING_FID_BL31_GPU_POWER_GET, 0, 0, 0, bl31Pre);
    o1g_log_str(e, "BL31_PRE rc=0x"); o1g_log_hex(e, bl31Pre[0], 8);
    o1g_log_str(e, " a2=0x"); o1g_log_hex(e, bl31Pre[2], 8);
    o1g_log_str(e, " a3=0x"); o1g_log_hex(e, bl31Pre[3], 8);
    o1g_log_str(e, "\r\n");
    o1g_log_flush(e);
    if (bl31Pre[0] != 0ULL) { o1g_mutex_unlock(&e->devLock); goto exit_thread; }

    uint64_t tPwr = now_us();
    int vddRc = o1g_vdd_gpu_vote(e, XRING_MEDIA_POWER_ON, 1);
    if (vddRc == 0) e->vddOn = 1;
    int subRc = (vddRc == 0 || bl31Pre[2] != 0ULL) ? o1g_subsys_power_on(e) : -99;
    if (subRc == 0) e->subsysOn = 1;
    e->info.pwr_us = now_us() - tPwr;
    o1g_log_str(e, "PWR vdd="); o1g_log_dec(e, vddRc);
    o1g_log_str(e, " sub="); o1g_log_dec(e, subRc);
    o1g_log_str(e, " us="); o1g_log_dec(e, (int64_t)e->info.pwr_us);
    o1g_log_str(e, "\r\n");
    o1g_log_flush(e);
    if (!e->subsysOn) { o1g_mutex_unlock(&e->devLock); goto exit_thread; }

    e->info.gpu_id         = mmio_rd32(&e->maliGpu, MALI_REG_GPU_ID);
    e->info.csf_id         = mmio_rd32(&e->maliGpu, MALI_REG_CSF_ID);
    e->info.shader_present = mmio_rd64(&e->maliGpu, MALI_REG_SHADER_PRESENT_LO);
    e->info.tiler_present  = mmio_rd64(&e->maliGpu, MALI_REG_TILER_PRESENT_LO);
    e->info.l2_present     = mmio_rd64(&e->maliGpu, MALI_REG_L2_PRESENT_LO);
    e->info.gpu_features   = mmio_rd64(&e->maliGpu, MALI_REG_GPU_FEATURES_LO);
    o1g_log_str(e, "SILICON gpu_id=0x"); o1g_log_hex(e, e->info.gpu_id, 8);
    o1g_log_str(e, " csf_id=0x"); o1g_log_hex(e, e->info.csf_id, 8);
    o1g_log_str(e, " sh=0x"); o1g_log_hex(e, e->info.shader_present, 8);
    o1g_log_str(e, " l2=0x"); o1g_log_hex(e, e->info.l2_present, 4);
    o1g_log_str(e, " tiler=0x"); o1g_log_hex(e, e->info.tiler_present, 4);
    o1g_log_str(e, " feat=0x"); o1g_log_hex(e, e->info.gpu_features, 16);
    o1g_log_str(e, "\r\n");
    o1g_log_flush(e);

    uint32_t l2Mask = (uint32_t)(e->info.l2_present & 0xFFFFFFFFULL);
    if (l2Mask == 0u) l2Mask = 1u;
    int rstRc = o1g_soft_reset(e);
    if (rstRc == 0) {
        uint32_t sc = mmio_rd32(&e->maliGpu, MALI_REG_SHADER_CONFIG);
        mmio_wr32(&e->maliGpu, MALI_REG_SHADER_CONFIG, sc | MALI_SC_DISABLE_CRC_AFBC_COMPRESSED);
        uint32_t amba = mmio_rd32(&e->maliGpu, MALI_REG_AMBA_ENABLE);
        mmio_wr32(&e->maliGpu, MALI_REG_AMBA_ENABLE, xring_mali_amba_enable_rmw(amba, MALI_COHERENCY_NONE));
        mmio_wr64(&e->maliGpu, MALI_REG_TIMESTAMP_OFFSET_LO, 0ULL);
        uint64_t gpuTs = mmio_rd64_coherent(&e->maliGpu, MALI_REG_TIMESTAMP_LO);
        mmio_wr64(&e->maliGpu, MALI_REG_TIMESTAMP_OFFSET_LO, read_cntpct() - gpuTs);
        mmio_wr32(&e->maliGpu, MALI_REG_GPU_IRQ_CLEAR, MALI_GPU_IRQ_REG_COMMON);
        mmio_wr32(&e->maliGpu, MALI_REG_GPU_IRQ_MASK,  MALI_GPU_IRQ_REG_COMMON);
        mmio_wr32(&e->maliGpu, MALI_REG_JOB_IRQ_CLEAR, 0xFFFFFFFFU);
        mmio_wr32(&e->maliGpu, MALI_REG_JOB_IRQ_MASK,  0xFFFFFFFFU);
        mmio_wr32(&e->maliGpu, MALI_REG_MMU_IRQ_CLEAR, 0xFFFFFFFFU);
        mmio_wr32(&e->maliGpu, MALI_REG_MMU_IRQ_MASK,  MALI_MMU_IRQ_PAGE_FAULT_MASK);
        o1g_apply_pwr_override(e, 0);
    }

    int l2Rc = (rstRc == 0) ? o1g_l2_power(e, 1, l2Mask) : -1;
    if (l2Rc == 0) e->l2On = 1;
    int mrRc = e->l2On ? o1g_shader_memrepair(e) : -1;
    int as0Rc = (e->l2On && mrRc == 0) ? o1g_load_as(e, 0u, xring_mali_lpae_pgd_pa(&e->as0Lpae)) : -1;
    if (as0Rc == 0) e->as0On = 1;
    if (!e->as0On || o1g_wait_as_idle(e, 0u, 1) != 0) {
        o1g_log_str(e, "FAIL: rst="); o1g_log_dec(e, rstRc);
        o1g_log_str(e, " l2="); o1g_log_dec(e, l2Rc);
        o1g_log_str(e, " mr="); o1g_log_dec(e, mrRc);
        o1g_log_str(e, " as0="); o1g_log_dec(e, as0Rc);
        o1g_log_str(e, "\r\n");
        o1g_log_flush(e);
        o1g_mutex_unlock(&e->devLock);
        goto exit_thread;
    }

    e->info.stage = 4u;
    uint64_t tMcu = now_us();
    mmio_wr32(&e->maliGpu, MALI_REG_MCU_CONTROL, MALI_MCU_CONTROL_AUTO);
    e->mcuOn = 1;
    int mcuOk = 0;
    for (uint32_t i = 0; i < 500000u; ++i) {
        if (mmio_rd32(&e->maliGpu, MALI_REG_JOB_IRQ_RAWSTAT) & MALI_JOB_IRQ_GLOBAL_IF) { mcuOk = 1; break; }
        if (mmio_rd32(&e->maliGpu, MALI_REG_MCU_STATUS) == MALI_MCU_STATUS_FATAL) break;
        KeStallExecutionProcessor(1u);
    }
    e->info.mcu_us = now_us() - tMcu;
    if (!mcuOk) {
        o1g_log_str(e, "FAIL: MCU boot timeout st="); o1g_log_dec(e, mmio_rd32(&e->maliGpu, MALI_REG_MCU_STATUS));
        o1g_log_str(e, " as0_flt=0x"); o1g_log_hex(e, mmio_rd32(&e->maliGpu, MALI_AS_FAULTSTATUS(0)), 8);
        o1g_log_str(e, "\r\n");
        o1g_log_flush(e);
        o1g_mutex_unlock(&e->devLock);
        goto exit_thread;
    }
    mmio_wr32(&e->maliGpu, MALI_REG_JOB_IRQ_CLEAR, MALI_JOB_IRQ_GLOBAL_IF);
    dmb_osh();

    e->info.stage = 5u;
    if (!o1g_run_glb_init_and_ping(e)) {
        o1g_log_flush(e);
        o1g_mutex_unlock(&e->devLock);
        goto exit_thread;
    }
    o1g_log_str(e, "MCU_READY glb=0x"); o1g_log_hex(e, e->info.glb_version, 8);
    o1g_log_str(e, " csg="); o1g_log_dec(e, e->info.group_num);
    o1g_log_str(e, " cs="); o1g_log_dec(e, e->info.stream_num);
    o1g_log_str(e, " regs="); o1g_log_dec(e, e->info.cs_reg_count);
    o1g_log_str(e, " mcu_us="); o1g_log_dec(e, (int64_t)e->info.mcu_us);
    o1g_log_str(e, " ping_us="); o1g_log_dec(e, (int64_t)e->info.ping_us);
    o1g_log_str(e, "\r\n");
    o1g_log_flush(e);

    if (o1g_run_hw_csg_selftest(e)) {
        o1g_populate_dev_info_from_silicon(e);
        e->hwReady = 1u;
        e->info.stage = 7u;
        o1g_log_str(e, "=== STAGE G2 KMD LIVE: AS1..7 + CSG0..7 + DB1..23 + ABI v2 IOCTLs READY ===\r\n");
    }
    o1g_log_flush(e);
    o1g_mutex_unlock(&e->devLock);

exit_thread:
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* =========================================================================
 * WDM Client Lookup, Create / Cleanup / Close & Stage G2 IOCTL Dispatch
 * ========================================================================= */

#ifndef O1GPU_WDDM_MODE
static O1GPU_CLIENT *o1g_find_client(O1GPU_EXT *e, PVOID fileObj) {
    if (!e || !fileObj) return NULL;
    O1GPU_CLIENT *found = NULL;
    o1g_mutex_lock(&e->devLock);
    for (uint32_t i = 0; i < O1G_MAX_CLIENTS; ++i) {
        if (e->clients[i] && e->clients[i]->fileObject == fileObj) {
            found = e->clients[i];
            break;
        }
    }
    o1g_mutex_unlock(&e->devLock);
    return found;
}

static O1GPU_EXT *o1g_dev_to_ext(DEVICE_OBJECT *dev) {
    if (!dev || !dev->DeviceExtension) return NULL;
    uint32_t m = *(uint32_t *)dev->DeviceExtension;
    if (m == O1G_DEV_MAGIC_CDO) return ((O1G_CDO_EXT *)dev->DeviceExtension)->ext;
    return (O1GPU_EXT *)dev->DeviceExtension;
}

static NTSTATUS o1g_dispatch_create(DEVICE_OBJECT *dev, IRP *irp) {
    O1GPU_EXT *e = o1g_dev_to_ext(dev);
    if (!e) {
        irp->IoStatus.Status = STATUS_DEVICE_NOT_READY;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_DEVICE_NOT_READY;
    }
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    PVOID fo = sp->FileObject;
    NTSTATUS st = STATUS_SUCCESS;

    if (fo) {
        O1GPU_CLIENT *c = (O1GPU_CLIENT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1GPU_CLIENT), O1GPU_POOL_TAG);
        if (!c) {
            st = STATUS_NO_MEMORY;
        } else {
            o1g_memzero(c, sizeof(*c));
            c->fileObject = fo;
            c->nextTilerHandle = 1ULL;
            o1g_mutex_init(&c->cliLock);
            xring_mali_kmd_client_init(&c->kmd, XRING_MALI_USER_VA_MIN, XRING_MALI_USER_VA_MAX);
            if (xring_mali_lpae_init_dynamic(&c->asLpae, &g_o1g_dyn_pt_ops, &c->ptPool,
                                             O1G_PT_MAX_SLABS * O1G_PT_TABLES_PER_SLAB) != XRING_MALI_OK) {
                o1g_pt_pool_release(&c->ptPool);
                ExFreePoolWithTag(c, O1GPU_POOL_TAG);
                st = STATUS_NO_MEMORY;
            } else {
                o1g_mutex_lock(&e->devLock);
                int slot = -1;
                for (uint32_t i = 0; i < O1G_MAX_CLIENTS; ++i) {
                    if (!e->clients[i]) { slot = (int)i; break; }
                }
                if (slot < 0) {
                    o1g_mutex_unlock(&e->devLock);
                    o1g_pt_pool_release(&c->ptPool);
                    ExFreePoolWithTag(c, O1GPU_POOL_TAG);
                    st = STATUS_INSUFFICIENT_RESOURCES;
                } else {
                    c->clientId = e->nextClientId++;
                    e->clients[slot] = c;
                    o1g_mutex_unlock(&e->devLock);
                }
            }
        }
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS o1g_dispatch_cleanup(DEVICE_OBJECT *dev, IRP *irp) {
    O1GPU_EXT *e = o1g_dev_to_ext(dev);
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    O1GPU_CLIENT *c = e ? o1g_find_client(e, sp->FileObject) : NULL;
    if (c) {
        /* IRP_MJ_CLEANUP runs in the owning user process context: unmap all user VA views safely! */
        o1g_cleanup_client(e, c, 1);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1g_dispatch_close(DEVICE_OBJECT *dev, IRP *irp) {
    O1GPU_EXT *e = o1g_dev_to_ext(dev);
    if (!e) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    PVOID fo = sp->FileObject;
    O1GPU_CLIENT *c = NULL;
    o1g_mutex_lock(&e->devLock);
    for (uint32_t i = 0; i < O1G_MAX_CLIENTS; ++i) {
        if (e->clients[i] && e->clients[i]->fileObject == fo) {
            c = e->clients[i];
            e->clients[i] = NULL;
            break;
        }
    }
    o1g_mutex_unlock(&e->devLock);
    if (c) {
        o1g_cleanup_client(e, c, 0);
        ExFreePoolWithTag(c, O1GPU_POOL_TAG);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}
#endif /* !O1GPU_WDDM_MODE */

static NTSTATUS o1g_client_create_core(O1GPU_EXT *e, PVOID ownerTag, O1GPU_CLIENT **outCli) {
    if (!e || !outCli) return STATUS_INVALID_PARAMETER;
    *outCli = NULL;
    O1GPU_CLIENT *c = (O1GPU_CLIENT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1GPU_CLIENT), O1GPU_POOL_TAG);
    if (!c) return STATUS_NO_MEMORY;
    o1g_memzero(c, sizeof(*c));
    c->fileObject = ownerTag;
    c->nextTilerHandle = 1ULL;
    o1g_mutex_init(&c->cliLock);
    xring_mali_kmd_client_init(&c->kmd, XRING_MALI_USER_VA_MIN, XRING_MALI_USER_VA_MAX);
    if (xring_mali_lpae_init_dynamic(&c->asLpae, &g_o1g_dyn_pt_ops, &c->ptPool,
                                     O1G_PT_MAX_SLABS * O1G_PT_TABLES_PER_SLAB) != XRING_MALI_OK) {
        o1g_pt_pool_release(&c->ptPool);
        ExFreePoolWithTag(c, O1GPU_POOL_TAG);
        return STATUS_NO_MEMORY;
    }
    o1g_mutex_lock(&e->devLock);
    int slot = -1;
    for (uint32_t i = 0; i < O1G_MAX_CLIENTS; ++i) {
        if (!e->clients[i]) { slot = (int)i; break; }
    }
    if (slot < 0) {
        o1g_mutex_unlock(&e->devLock);
        o1g_pt_pool_release(&c->ptPool);
        ExFreePoolWithTag(c, O1GPU_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    c->clientId = e->nextClientId++;
    e->clients[slot] = c;
    o1g_mutex_unlock(&e->devLock);
    *outCli = c;
    return STATUS_SUCCESS;
}

static void o1g_client_destroy_core(O1GPU_EXT *e, O1GPU_CLIENT *c, int unmapUser) {
    if (!e || !c) return;
    o1g_mutex_lock(&e->devLock);
    for (uint32_t i = 0; i < O1G_MAX_CLIENTS; ++i) {
        if (e->clients[i] == c) {
            e->clients[i] = NULL;
            break;
        }
    }
    o1g_mutex_unlock(&e->devLock);
    o1g_cleanup_client(e, c, unmapUser);
    ExFreePoolWithTag(c, O1GPU_POOL_TAG);
}

static NTSTATUS o1g_ioctl_core(O1GPU_EXT *e, O1GPU_CLIENT *c, ULONG code,
                               PVOID buf, ULONG inLen, ULONG outLen, ULONG_PTR *infoOut) {
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;
    if (infoOut) *infoOut = 0;
    if (!e) return STATUS_INVALID_PARAMETER;

    if (code == IOCTL_O1GPU_GET_INFO) {
        if (!buf || outLen < sizeof(O1GPU_INFO)) st = STATUS_BUFFER_TOO_SMALL;
        else { o1g_memcpy(buf, &e->info, sizeof(O1GPU_INFO)); info = sizeof(O1GPU_INFO); st = STATUS_SUCCESS; }
        goto done;
    }
    if (code == IOCTL_O1GPU_QUERY_DEV_INFO) {
        if (!buf || outLen < sizeof(XringMaliAbiDeviceInfo)) st = STATUS_BUFFER_TOO_SMALL;
        else {
            o1g_mutex_lock(&e->devLock);
            o1g_memcpy(buf, &e->devInfo, sizeof(XringMaliAbiDeviceInfo));
            o1g_mutex_unlock(&e->devLock);
            info = sizeof(XringMaliAbiDeviceInfo);
            st = STATUS_SUCCESS;
        }
        goto done;
    }
    if (code == IOCTL_O1GPU_GET_STATUS) {
        if (!buf || outLen < sizeof(XringMaliAbiStatus)) st = STATUS_BUFFER_TOO_SMALL;
        else {
            XringMaliAbiStatus out;
            o1g_mutex_lock(&e->devLock);
            out.submissions = e->totalSubmissions;
            out.completions = e->totalCompletions;
            out.faults      = e->totalFaults;
            out.mcu_status  = e->hwReady ? mmio_rd32(&e->maliGpu, MALI_REG_MCU_STATUS) : 0u;
            out.hw_ready    = e->hwReady ? 1u : 0u;
            o1g_mutex_unlock(&e->devLock);
            o1g_memcpy(buf, &out, sizeof(out));
            info = sizeof(out);
            st = STATUS_SUCCESS;
        }
        goto done;
    }
    if (code == IOCTL_O1GPU_GET_TIMESTAMP) {
        if (!buf || outLen < sizeof(XringMaliAbiTimestampReply)) st = STATUS_BUFFER_TOO_SMALL;
        else {
            XringMaliAbiTimestampReply out;
            o1g_mutex_lock(&e->devLock);
            if (e->hwReady) {
                out.timestamp    = mmio_rd64_coherent(&e->maliGpu, MALI_REG_TIMESTAMP_LO);
                out.latest_flush = mmio_rd32(&e->maliGpu, MALI_REG_USER_LATEST_FLUSH);
            } else {
                out.timestamp    = read_cntpct();
                out.latest_flush = 0u;
            }
            out.reserved = 0u;
            o1g_mutex_unlock(&e->devLock);
            o1g_memcpy(buf, &out, sizeof(out));
            info = sizeof(out);
            st = STATUS_SUCCESS;
        }
        goto done;
    }
    if (code == IOCTL_O1GPU_GET_DIAG) {
        if (!buf || outLen < sizeof(O1GPU_DIAG)) st = STATUS_BUFFER_TOO_SMALL;
        else {
            O1GPU_DIAG out;
            o1g_mutex_lock(&e->devLock);
            out = e->lastFaultDiag;
            if (e->hwReady) {
                out.shader_ready      = mmio_rd64(&e->maliGpu, MALI_REG_SHADER_READY_LO);
                e->shaderReadyPeak   |= out.shader_ready;
                out.shader_ready_peak = e->shaderReadyPeak;
                out.l2_ready          = mmio_rd64(&e->maliGpu, MALI_REG_L2_READY_LO);
                out.tiler_ready       = mmio_rd64(&e->maliGpu, MALI_REG_TILER_READY_LO);
                out.mcu_status        = mmio_rd32(&e->maliGpu, MALI_REG_MCU_STATUS);
                out.gpu_faultstatus   = mmio_rd32(&e->maliGpu, MALI_REG_GPU_FAULTSTATUS);
                out.gpu_faultaddress  = mmio_rd64(&e->maliGpu, MALI_REG_GPU_FAULTADDRESS_LO);
            }
            o1g_mutex_unlock(&e->devLock);
            o1g_memcpy(buf, &out, sizeof(out));
            info = sizeof(out);
            st = STATUS_SUCCESS;
        }
        goto done;
    }

    if (!e->hwReady) {
        st = STATUS_DEVICE_NOT_READY;
        goto done;
    }

    if (!c) {
        st = STATUS_INVALID_PARAMETER;
        goto done;
    }

    o1g_mutex_lock(&c->cliLock);
    if (c->cleanedUp) {
        o1g_mutex_unlock(&c->cliLock);
        st = STATUS_DEVICE_NOT_READY;
        goto done;
    }

    switch (code) {
        case IOCTL_O1GPU_BO_ALLOC: {
            if (!buf || inLen < sizeof(XringMaliAbiBoAlloc) || outLen < sizeof(XringMaliAbiBoAllocReply)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiBoAlloc req;
            o1g_memcpy(&req, buf, sizeof(req));
            if (req.bytes == 0ULL || (req.bytes & 4095ULL) != 0ULL ||
                req.bytes > O1G_MAX_SINGLE_BO_BYTES || req.align_log2 < 12u || req.align_log2 > 21u ||
                (req.flags & ~XRING_MALI_BO_FLAGS_MASK) != 0u) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            O1G_BO_OBJ *obj = (O1G_BO_OBJ *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1G_BO_OBJ), O1GPU_POOL_TAG);
            if (!obj) { st = STATUS_NO_MEMORY; break; }
            o1g_memzero(obj, sizeof(*obj));
            if (!dmabuf_alloc(&obj->buf, (SIZE_T)req.bytes, 1)) {
                ExFreePoolWithTag(obj, O1GPU_POOL_TAG);
                st = STATUS_NO_MEMORY; break;
            }
            uint64_t handle = 0ULL;
            if (xring_mali_kmd_bo_register(&c->kmd, obj->buf.bytes, req.flags, obj, &handle) != XRING_MALI_OK) {
                dmabuf_free(&obj->buf);
                ExFreePoolWithTag(obj, O1GPU_POOL_TAG);
                st = STATUS_INSUFFICIENT_RESOURCES; break;
            }
            XringMaliAbiBoAllocReply rep;
            rep.handle = handle;
            rep.bytes  = obj->buf.bytes;
            o1g_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_BO_FREE: {
            if (!buf || inLen < sizeof(XringMaliAbiBoFree)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            XringMaliAbiBoFree req;
            o1g_memcpy(&req, buf, sizeof(req));
            void *cookie = NULL;
            xring_mali_err_t rc = xring_mali_kmd_bo_unregister(&c->kmd, req.handle, 0, &cookie);
            if (rc == XRING_MALI_ERR_NOT_MAPPED) { st = STATUS_NOT_FOUND; break; }
            if (rc != XRING_MALI_OK) { st = STATUS_DEVICE_BUSY; break; }
            if (cookie) {
                O1G_BO_OBJ *obj = (O1G_BO_OBJ *)cookie;
                dmabuf_unmap_user(&obj->userMdl, &obj->userVa);
                dmabuf_free(&obj->buf);
                ExFreePoolWithTag(obj, O1GPU_POOL_TAG);
            }
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_BO_CPU_MAP: {
            if (!buf || inLen < sizeof(XringMaliAbiBoCpuMap) || outLen < sizeof(O1GPU_BO_CPU_MAP_REPLY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiBoCpuMap req;
            o1g_memcpy(&req, buf, sizeof(req));
            uint32_t tok = 0u;
            uint64_t bytes = 0ULL;
            if (xring_mali_kmd_bo_cpu_map_acquire(&c->kmd, req.handle, &tok, &bytes) != XRING_MALI_OK) {
                st = STATUS_NOT_FOUND; break;
            }
            xring_mali_kmd_bo_t *bo = xring_mali_kmd_bo_find(&c->kmd, req.handle);
            O1G_BO_OBJ *obj = bo ? (O1G_BO_OBJ *)bo->os_cookie : NULL;
            if (!obj) {
                (void)xring_mali_kmd_bo_cpu_map_release(&c->kmd, req.handle, tok);
                st = STATUS_NOT_FOUND; break;
            }
            if (!obj->userVa) {
                if (!dmabuf_map_user_wc(&obj->buf, &obj->userMdl, &obj->userVa)) {
                    (void)xring_mali_kmd_bo_cpu_map_release(&c->kmd, req.handle, tok);
                    st = STATUS_INSUFFICIENT_RESOURCES; break;
                }
            }
            obj->userMapRef++;
            O1GPU_BO_CPU_MAP_REPLY rep;
            rep.cpu_va   = (uint64_t)(uintptr_t)obj->userVa;
            rep.bytes    = bytes;
            rep.token    = tok;
            rep.reserved = 0u;
            o1g_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_BO_CPU_UNMAP: {
            if (!buf || inLen < sizeof(O1GPU_BO_CPU_UNMAP)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            O1GPU_BO_CPU_UNMAP req;
            o1g_memcpy(&req, buf, sizeof(req));
            if (xring_mali_kmd_bo_cpu_map_release(&c->kmd, req.handle, req.token) != XRING_MALI_OK) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            xring_mali_kmd_bo_t *bo = xring_mali_kmd_bo_find(&c->kmd, req.handle);
            O1G_BO_OBJ *obj = bo ? (O1G_BO_OBJ *)bo->os_cookie : NULL;
            if (obj && obj->userMapRef > 0u) {
                obj->userMapRef--;
                if (obj->userMapRef == 0u) dmabuf_unmap_user(&obj->userMdl, &obj->userVa);
            }
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_VM_MAP: {
            if (!buf || inLen < sizeof(XringMaliAbiVmMap) || outLen < sizeof(XringMaliAbiVmMapReply)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiVmMap req;
            o1g_memcpy(&req, buf, sizeof(req));
            if (req.reserved != 0u) { st = STATUS_INVALID_PARAMETER; break; }
            xring_mali_kmd_bo_t *bo = xring_mali_kmd_bo_find(&c->kmd, req.handle);
            O1G_BO_OBJ *obj = bo ? (O1G_BO_OBJ *)bo->os_cookie : NULL;
            if (!obj) { st = STATUS_NOT_FOUND; break; }
            if (xring_mali_kmd_vma_add_ex(&c->kmd, req.handle, req.gpu_va, req.size, req.bo_offset, req.flags) != XRING_MALI_OK) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            int forceNc = (req.flags & XRING_MALI_VM_FLAG_NON_CACHEABLE) != 0u;
            xring_mali_map_attr_t attr = {
                (req.flags & XRING_MALI_VM_FLAG_READ)  ? 1u : 0u,
                (req.flags & XRING_MALI_VM_FLAG_WRITE) ? 1u : 0u,
                (req.flags & XRING_MALI_VM_FLAG_EXEC)  ? 1u : 0u,
                forceNc ? MALI_MEMATTR_IDX_NON_CACHEABLE : MALI_MEMATTR_IDX_IMPL_DEF,
                forceNc ? 0u : 1u,
            };
            if (!o1g_map_dmabuf_into_lpae(&c->asLpae, req.gpu_va, &obj->buf, req.bo_offset, req.size, attr)) {
                (void)xring_mali_kmd_vma_remove(&c->kmd, req.gpu_va, req.size, NULL);
                st = STATUS_INSUFFICIENT_RESOURCES; break;
            }
            o1g_flush_client_as_if_resident(e, c->clientId, 0);
            XringMaliAbiVmMapReply rep;
            rep.gpu_va = req.gpu_va;
            o1g_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_VM_UNMAP: {
            if (!buf || inLen < sizeof(XringMaliAbiVmUnmap)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            XringMaliAbiVmUnmap req;
            o1g_memcpy(&req, buf, sizeof(req));
            if (xring_mali_kmd_vma_remove(&c->kmd, req.gpu_va, req.size, NULL) != XRING_MALI_OK) {
                st = STATUS_NOT_FOUND; break;
            }
            o1g_unmap_range_from_lpae(&c->asLpae, req.gpu_va, req.size);
            o1g_flush_client_as_if_resident(e, c->clientId, 1);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_GROUP_CREATE: {
            if (!buf || inLen < sizeof(XringMaliAbiGroupCreate) || outLen < sizeof(O1GPU_GROUP_CREATE_REPLY)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiGroupCreate req;
            o1g_memcpy(&req, buf, sizeof(req));
            if (req.subqueue_count == 0u || req.subqueue_count > XRING_MALI_GROUP_MAX_SUBQUEUES || req.priority > 15u) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            uint32_t ringBytes = req.ring_bytes ? req.ring_bytes : 65536u;
            if (ringBytes < 4096u || ringBytes > 65536u || (ringBytes & (ringBytes - 1u)) != 0u) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            int freeIdx = -1;
            for (uint32_t i = 0; i < O1G_MAX_CLIENT_GROUPS; ++i) {
                if (!c->groups[i].active) { freeIdx = (int)i; break; }
            }
            if (freeIdx < 0) { st = STATUS_INSUFFICIENT_RESOURCES; break; }

            O1G_GROUP *grp = &c->groups[freeIdx];
            o1g_memzero(grp, sizeof(*grp));
            o1g_mutex_lock(&e->devLock);
            grp->groupId = e->nextGroupId++;
            o1g_mutex_unlock(&e->devLock);
            grp->slotIdx       = (uint32_t)freeIdx;
            grp->clientId      = c->clientId;
            grp->subqueueCount = req.subqueue_count;
            grp->priority      = req.priority;
            grp->ringBytes     = ringBytes;
            grp->computeMask   = req.compute_core_mask;
            grp->fragmentMask  = req.fragment_core_mask;
            grp->tilerMask     = req.tiler_core_mask;
            grp->maxCompute    = (uint8_t)(req.max_compute_cores  ? req.max_compute_cores  : 16u);
            grp->maxFragment   = (uint8_t)(req.max_fragment_cores ? req.max_fragment_cores : 16u);
            grp->maxTiler      = (uint8_t)(req.max_tiler_cores    ? req.max_tiler_cores    : 1u);
            grp->hwCsgSlot     = ~0u;

            if (!dmabuf_alloc(&grp->fenceBuf, 4096u, 1) ||
                !dmabuf_alloc(&grp->suspendBuf, O1G_AS0_SUSPEND_PAGES * 4096u, 0)) {
                dmabuf_free(&grp->fenceBuf);
                dmabuf_free(&grp->suspendBuf);
                st = STATUS_NO_MEMORY; break;
            }
            uint64_t groupVaBase = XRING_MALI_KERN_GROUP_VA_BASE + (uint64_t)freeIdx * O1G_CLIENT_GROUP_VA_STRIDE;
            xring_mali_map_attr_t ncRo = { 1, 0, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
            xring_mali_map_attr_t ncRw = { 1, 1, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
            grp->fenceGpuVa = groupVaBase;
            if (!o1g_map_dmabuf_into_lpae(&c->asLpae, grp->fenceGpuVa, &grp->fenceBuf, 0ULL, grp->fenceBuf.bytes, ncRw)) {
                grp->fenceGpuVa = 0ULL;
                dmabuf_free(&grp->fenceBuf);
                dmabuf_free(&grp->suspendBuf);
                st = STATUS_INSUFFICIENT_RESOURCES; break;
            }
            int ok = 1;
            for (uint32_t q = 0; q < grp->subqueueCount; ++q) {
                if (!dmabuf_alloc(&grp->subq[q].ringBuf, ringBytes, 1) ||
                    !dmabuf_alloc(&grp->subq[q].userIn, 4096u, 1) ||
                    !dmabuf_alloc(&grp->subq[q].userOut, 4096u, 1)) {
                    ok = 0; break;
                }
                uint64_t rVa = groupVaBase + 0x10000ULL + (uint64_t)q * 0x20000ULL;
                if (!o1g_map_dmabuf_into_lpae(&c->asLpae, rVa, &grp->subq[q].ringBuf, 0ULL, ringBytes, ncRo)) {
                    ok = 0; break;
                }
                grp->subq[q].ringGpuVa = rVa;
            }
            grp->active = 1u;
            if (!ok || !dmabuf_map_user_wc(&grp->fenceBuf, &grp->fenceUserMdl, &grp->fenceUserVa)) {
                o1g_destroy_group_locked(e, c, grp, 1);
                st = STATUS_NO_MEMORY; break;
            }
            o1g_flush_client_as_if_resident(e, c->clientId, 0);

            O1GPU_GROUP_CREATE_REPLY rep;
            rep.base.group_id       = grp->groupId;
            rep.base.fence_gpu_va   = grp->fenceGpuVa;
            rep.base.fence_bytes    = grp->fenceBuf.bytes;
            rep.base.fence_token    = XRING_MALI_FENCE_TOKEN_BASE + (uint32_t)freeIdx;
            rep.base.subqueue_count = grp->subqueueCount;
            rep.fence_cpu_va        = (uint64_t)(uintptr_t)grp->fenceUserVa;
            o1g_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_GROUP_DESTROY: {
            if (!buf || inLen < sizeof(XringMaliAbiGroupDestroy)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            XringMaliAbiGroupDestroy req;
            o1g_memcpy(&req, buf, sizeof(req));
            st = STATUS_NOT_FOUND;
            for (uint32_t i = 0; i < O1G_MAX_CLIENT_GROUPS; ++i) {
                if (c->groups[i].active && c->groups[i].groupId == req.group_id) {
                    o1g_destroy_group_locked(e, c, &c->groups[i], 1);
                    st = STATUS_SUCCESS;
                    break;
                }
            }
            break;
        }
        case IOCTL_O1GPU_GROUP_SUBMIT: {
            if (!buf || inLen < sizeof(XringMaliAbiGroupSubmit) || outLen < sizeof(XringMaliAbiGroupSubmitReply)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiGroupSubmit req;
            o1g_memcpy(&req, buf, sizeof(req));
            O1G_GROUP *grp = NULL;
            for (uint32_t i = 0; i < O1G_MAX_CLIENT_GROUPS; ++i) {
                if (c->groups[i].active && c->groups[i].groupId == req.group_id) { grp = &c->groups[i]; break; }
            }
            if (!grp) { st = STATUS_NOT_FOUND; break; }
            if (req.subqueue_idx >= grp->subqueueCount || (req.stream_size & 7u) != 0u ||
                (req.flags & ~XRING_MALI_SUBMIT_FLAGS_MASK) != 0u) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            if (grp->groupState & XRING_MALI_GROUP_STATE_FATAL_FAULT) { st = STATUS_IO_DEVICE_ERROR; break; }

            uint64_t pgdPa = xring_mali_lpae_pgd_pa(&c->asLpae);
            uint64_t t0 = now_us();

            o1g_mutex_lock(&e->devLock);
            st = o1g_ensure_group_resident_locked(e, c->clientId, pgdPa, grp);
            if (!NT_SUCCESS(st)) {
                o1g_mutex_unlock(&e->devLock);
                break;
            }
            O1G_SUBQ *sq = &grp->subq[req.subqueue_idx];
            uint64_t nextFence = sq->lastSubmittedFence + 1ULL;
            uint64_t fenceAddr = grp->fenceGpuVa + (uint64_t)req.subqueue_idx * XRING_MALI_FENCE_SLOT_BYTES;
            uint64_t pkt[XRING_MALI_SUBMIT_PKT_QWORDS];
            if (xring_mali_cs_encode_submit_packet(
                    pkt, e->devInfo.cs_reg_count, req.stream_addr, req.stream_size,
                    0u /* unconditional L2/LSC clean+inv for COHERENCY_NONE */,
                    fenceAddr, nextFence) != XRING_MALI_OK) {
                o1g_mutex_unlock(&e->devLock);
                st = STATUS_INVALID_PARAMETER; break;
            }
            sq->lastSubmittedFence = nextFence;
            e->totalSubmissions++;

            volatile uint32_t *uIn  = (volatile uint32_t *)sq->userIn.cpu;
            volatile uint32_t *uOut = (volatile uint32_t *)sq->userOut.cpu;
            for (uint32_t spin = 0; spin < 200000u; ++spin) {
                dmb_osh();
                uint64_t ext = (uint64_t)uOut[MALI_CS_USER_EXTRACT_LO / 4u] |
                               ((uint64_t)uOut[MALI_CS_USER_EXTRACT_HI / 4u] << 32);
                if ((sq->insertOff - ext) + XRING_MALI_SUBMIT_PKT_BYTES < grp->ringBytes) break;
                KeStallExecutionProcessor(1u);
            }
            uint64_t ringOff = sq->insertOff & ((uint64_t)grp->ringBytes - 1ULL);
            o1g_memcpy(sq->ringBuf.cpu + ringOff, pkt, XRING_MALI_SUBMIT_PKT_BYTES);
            dsb_oshst();
            sq->insertOff += XRING_MALI_SUBMIT_PKT_BYTES;
            uIn[MALI_CS_USER_INSERT_LO / 4u] = (uint32_t)(sq->insertOff & 0xFFFFFFFFULL);
            uIn[MALI_CS_USER_INSERT_HI / 4u] = (uint32_t)(sq->insertOff >> 32);
            dmb_osh();
            uint32_t dbNr = o1g_csg_subq_db(grp->hwCsgSlot, req.subqueue_idx);
            mmio_wr32(&e->maliGpu, MALI_REG_DOORBELL(dbNr), 1u);
            o1g_mutex_unlock(&e->devLock);

            if (req.flags & XRING_MALI_SUBMIT_FLAG_WAIT_SYNC) {
                XringMaliAbiGroupWaitReply wrep;
                o1g_mutex_unlock(&c->cliLock);
                st = o1g_wait_group_unlocked(e, grp, req.subqueue_idx, nextFence, 2000000000ULL, &wrep);
                o1g_mutex_lock(&c->cliLock);
            }
            XringMaliAbiGroupSubmitReply rep;
            rep.fence   = nextFence;
            rep.exec_us = now_us() - t0;
            o1g_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }
        case IOCTL_O1GPU_GROUP_WAIT: {
            if (!buf || inLen < sizeof(XringMaliAbiGroupWait) || outLen < sizeof(XringMaliAbiGroupWaitReply)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiGroupWait req;
            o1g_memcpy(&req, buf, sizeof(req));
            O1G_GROUP *grp = NULL;
            for (uint32_t i = 0; i < O1G_MAX_CLIENT_GROUPS; ++i) {
                if (c->groups[i].active && c->groups[i].groupId == req.group_id) { grp = &c->groups[i]; break; }
            }
            if (!grp) { st = STATUS_NOT_FOUND; break; }
            XringMaliAbiGroupWaitReply rep;
            o1g_memzero(&rep, sizeof(rep));
            o1g_mutex_unlock(&c->cliLock);
            st = o1g_wait_group_unlocked(e, grp, req.subqueue_idx, req.fence, req.timeout_ns, &rep);
            o1g_mutex_lock(&c->cliLock);
            o1g_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            break;
        }
        case IOCTL_O1GPU_GROUP_GET_STATE: {
            if (!buf || inLen < sizeof(XringMaliAbiGroupGetState) || outLen < sizeof(XringMaliAbiGroupGetStateReply)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiGroupGetState req;
            o1g_memcpy(&req, buf, sizeof(req));
            st = STATUS_NOT_FOUND;
            for (uint32_t i = 0; i < O1G_MAX_CLIENT_GROUPS; ++i) {
                if (c->groups[i].active && c->groups[i].groupId == req.group_id) {
                    o1g_mutex_lock(&e->devLock);
                    o1g_check_group_faults_locked(e, &c->groups[i]);
                    XringMaliAbiGroupGetStateReply rep;
                    rep.state = c->groups[i].groupState;
                    rep.fatal_queues = c->groups[i].fatalQueues;
                    o1g_mutex_unlock(&e->devLock);
                    o1g_memcpy(buf, &rep, sizeof(rep));
                    info = sizeof(rep);
                    st = STATUS_SUCCESS;
                    break;
                }
            }
            break;
        }
        case IOCTL_O1GPU_TILER_HEAP_CREATE: {
            if (!buf || inLen < sizeof(XringMaliAbiTilerHeapCreate) || outLen < sizeof(XringMaliAbiTilerHeapCreateReply)) {
                st = STATUS_BUFFER_TOO_SMALL; break;
            }
            XringMaliAbiTilerHeapCreate req;
            o1g_memcpy(&req, buf, sizeof(req));
            if (req.chunk_size < MALI_TILER_HEAP_CHUNK_MIN_SIZE ||
                req.chunk_size > MALI_TILER_HEAP_CHUNK_MAX_SIZE ||
                (req.chunk_size & 4095u) != 0u ||
                req.initial_chunks == 0u || req.max_chunks < req.initial_chunks) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            int freeIdx = -1;
            for (uint32_t i = 0; i < O1G_MAX_CLIENT_HEAPS; ++i) {
                if (!c->heaps[i].active) { freeIdx = (int)i; break; }
            }
            if (freeIdx < 0) { st = STATUS_INSUFFICIENT_RESOURCES; break; }

            uint32_t count = req.initial_chunks;
            if (count > req.max_chunks) count = req.max_chunks;
            if (count > O1G_MAX_HEAP_CHUNKS) count = O1G_MAX_HEAP_CHUNKS;

            O1G_TILER_HEAP *h = &c->heaps[freeIdx];
            o1g_memzero(h, sizeof(*h));
            h->slotIdx   = (uint32_t)freeIdx;
            h->handle    = c->nextTilerHandle++;
            h->chunkSize = req.chunk_size;
            uint64_t baseVa = XRING_MALI_KERN_TILER_VA_BASE + (uint64_t)freeIdx * O1G_CLIENT_TILER_VA_STRIDE;
            h->ctxGpuVa        = baseVa;
            h->firstChunkGpuVa = baseVa + 0x10000ULL;

            xring_mali_map_attr_t ncRw = { 1, 1, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
            xring_mali_map_attr_t wbRw = { 1, 1, 0, MALI_MEMATTR_IDX_IMPL_DEF, 1 };
            if (!dmabuf_alloc(&h->ctxBuf, 4096u, 1) ||
                !o1g_map_dmabuf_into_lpae(&c->asLpae, h->ctxGpuVa, &h->ctxBuf, 0ULL, h->ctxBuf.bytes, ncRw)) {
                dmabuf_free(&h->ctxBuf);
                st = STATUS_NO_MEMORY; break;
            }
            int ok = 1;
            for (uint32_t i = 0; i < count; ++i) {
                if (!dmabuf_alloc(&h->chunks[i], req.chunk_size, 1)) { ok = 0; break; }
                uint64_t cVa = h->firstChunkGpuVa + (uint64_t)i * req.chunk_size;
                if (!o1g_map_dmabuf_into_lpae(&c->asLpae, cVa, &h->chunks[i], 0ULL, req.chunk_size, wbRw)) {
                    dmabuf_free(&h->chunks[i]);
                    ok = 0; break;
                }
                h->chunkCount = i + 1u;
            }
            h->active = 1u;
            if (!ok) {
                o1g_destroy_heap_locked(e, c, h);
                st = STATUS_NO_MEMORY; break;
            }
            for (uint32_t i = 0; i < h->chunkCount; ++i) {
                uint64_t nextVa = (i + 1u < h->chunkCount)
                                      ? (h->firstChunkGpuVa + (uint64_t)(i + 1u) * req.chunk_size)
                                      : 0ULL;
                volatile uint64_t *hdr = (volatile uint64_t *)h->chunks[i].cpu;
                hdr[0] = xring_mali_tiler_encode_chunk_ptr(nextVa, req.chunk_size);
                dsb_oshst();
            }
            o1g_flush_client_as_if_resident(e, c->clientId, 0);

            XringMaliAbiTilerHeapCreateReply rep;
            rep.handle                    = h->handle;
            rep.tiler_heap_ctx_gpu_va     = h->ctxGpuVa;
            rep.first_heap_chunk_gpu_va   = h->firstChunkGpuVa;
            o1g_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
            st = STATUS_SUCCESS;
            break;
        }
        case IOCTL_O1GPU_TILER_HEAP_DESTROY: {
            if (!buf || inLen < sizeof(XringMaliAbiTilerHeapDestroy)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            XringMaliAbiTilerHeapDestroy req;
            o1g_memcpy(&req, buf, sizeof(req));
            st = STATUS_NOT_FOUND;
            for (uint32_t i = 0; i < O1G_MAX_CLIENT_HEAPS; ++i) {
                if (c->heaps[i].active && c->heaps[i].handle == req.handle) {
                    o1g_destroy_heap_locked(e, c, &c->heaps[i]);
                    st = STATUS_SUCCESS;
                    break;
                }
            }
            break;
        }
        case IOCTL_O1GPU_BO_CPU_SYNC: {
            if (!buf || inLen < sizeof(XringMaliAbiBoCpuSync)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            XringMaliAbiBoCpuSync req;
            o1g_memcpy(&req, buf, sizeof(req));
            if (req.reserved != 0u ||
                (req.direction != XRING_MALI_SYNC_TO_DEVICE && req.direction != XRING_MALI_SYNC_FROM_DEVICE)) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            xring_mali_kmd_bo_t *bo = xring_mali_kmd_bo_find(&c->kmd, req.handle);
            O1G_BO_OBJ *obj = bo ? (O1G_BO_OBJ *)bo->os_cookie : NULL;
            if (!obj || !obj->buf.cpu) { st = STATUS_NOT_FOUND; break; }
            uint64_t syncSz = req.size ? req.size : (obj->buf.bytes - req.offset);
            if (req.offset > obj->buf.bytes || syncSz > (obj->buf.bytes - req.offset)) {
                st = STATUS_INVALID_PARAMETER; break;
            }
            if (syncSz > 0ULL) {
                dcache_civac_range(obj->buf.cpu + (size_t)req.offset, (SIZE_T)syncSz);
                dsb_oshst();
            }
            o1g_flush_client_as_if_resident(e, c->clientId, 1);
            st = STATUS_SUCCESS;
            break;
        }
        default:
            st = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    o1g_mutex_unlock(&c->cliLock);

done:
    if (infoOut) *infoOut = info;
    return st;
}

static void o1g_ext_init_core(O1GPU_EXT *e) {
    o1g_memzero(e, sizeof(*e));
    e->nextClientId = 1ULL;
    e->nextGroupId  = 1ULL;
    o1g_mutex_init(&e->devLock);
    (void)xring_mali_lru_init(&e->asLru,  XRING_MALI_HW_USER_AS_FIRST, 7u);
    (void)xring_mali_lru_init(&e->csgLru, 0u, XRING_MALI_HW_CSG_COUNT);
}

static void o1g_start_bringup_thread(O1GPU_EXT *e) {
    if (!e || e->WorkerThreadObj) return;
    __atomic_store_n(&e->StopFlag, 0, __ATOMIC_RELEASE);
    HANDLE th = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFU, NULL, NULL, NULL, o1g_bringup_worker, e))) {
        (void)ObReferenceObjectByHandle(th, 0x001F03FFU, NULL, 0, &e->WorkerThreadObj, NULL);
        ZwClose(th);
    }
}

static void o1g_stop_worker(O1GPU_EXT *e) {
    __atomic_store_n(&e->StopFlag, 1, __ATOMIC_RELEASE);
    if (e->WorkerThreadObj) {
        KeWaitForSingleObject(e->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(e->WorkerThreadObj);
        e->WorkerThreadObj = NULL;
    }
}

#ifndef O1GPU_WDDM_MODE

static NTSTATUS o1g_dispatch_ioctl(DEVICE_OBJECT *dev, IRP *irp) {
    O1GPU_EXT *e = o1g_dev_to_ext(dev);
    if (!e) {
        irp->IoStatus.Status = STATUS_DEVICE_NOT_READY;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_DEVICE_NOT_READY;
    }
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    O1GPU_CLIENT *c = o1g_find_client(e, sp->FileObject);
    ULONG_PTR info = 0;
    NTSTATUS st = o1g_ioctl_core(e, c,
                                 sp->Parameters.DeviceIoControl.IoControlCode,
                                 irp->AssociatedIrp.SystemBuffer,
                                 sp->Parameters.DeviceIoControl.InputBufferLength,
                                 sp->Parameters.DeviceIoControl.OutputBufferLength,
                                 &info);
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

/* =========================================================================
 * WDM PnP / Power Dispatch & DriverEntry
 * ========================================================================= */

static void o1g_skip_and_pass(IRP *irp) {
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS o1g_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx) {
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS o1g_forward_sync(DEVICE_OBJECT *lower, IRP *irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1g_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0U;
    nxt->CompletionRoutine = o1g_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static NTSTATUS o1g_dispatch_power(DEVICE_OBJECT *dev, IRP *irp) {
    O1GPU_EXT *e = (O1GPU_EXT *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    o1g_skip_and_pass(irp);
    return PoCallDriver(e->LowerDevice, irp);
}

static NTSTATUS o1g_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp) {
    O1GPU_EXT *e = (O1GPU_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1g_forward_sync(e->LowerDevice, irp);
        if (NT_SUCCESS(st) && !e->WorkerThreadObj) {
            __atomic_store_n(&e->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFU, NULL, NULL, NULL, o1g_bringup_worker, e))) {
                (void)ObReferenceObjectByHandle(th, 0x001F03FFU, NULL, 0, &e->WorkerThreadObj, NULL);
                ZwClose(th);
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_REMOVE_DEVICE) {
        o1g_stop_worker(e);
        o1g_teardown_hw(e);
        if (minor == IRP_MN_REMOVE_DEVICE) {
            if (e->SymLinkCreated) {
                UNICODE_STRING sym;
                RtlInitUnicodeString(&sym, L"\\DosDevices\\O1Gpu");
                (void)IoDeleteSymbolicLink(&sym);
                e->SymLinkCreated = 0;
            }
            if (e->Cdo) {
                O1G_CDO_EXT *ce = (O1G_CDO_EXT *)e->Cdo->DeviceExtension;
                if (ce) ce->ext = NULL;
                IoDeleteDevice(e->Cdo);
                e->Cdo = NULL;
            }
            DEVICE_OBJECT *lower = e->LowerDevice;
            irp->IoStatus.Status = STATUS_SUCCESS;
            o1g_skip_and_pass(irp);
            NTSTATUS st = IofCallDriver(lower, irp);
            IoDetachDevice(lower);
            IoDeleteDevice(dev);
            return st;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1g_skip_and_pass(irp);
        return IofCallDriver(e->LowerDevice, irp);
    }
    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
    }
    o1g_skip_and_pass(irp);
    return IofCallDriver(e->LowerDevice, irp);
}

static NTSTATUS o1g_dispatch_pass(DEVICE_OBJECT *dev, IRP *irp) {
    if (!dev || !dev->DeviceExtension || *(uint32_t *)dev->DeviceExtension == O1G_DEV_MAGIC_CDO) {
        irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    O1GPU_EXT *e = (O1GPU_EXT *)dev->DeviceExtension;
    o1g_skip_and_pass(irp);
    return IofCallDriver(e->LowerDevice, irp);
}

static NTSTATUS o1g_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *pdo) {
    UNICODE_STRING devName, symName;
    RtlInitUnicodeString(&devName, L"\\Device\\O1Gpu");
    RtlInitUnicodeString(&symName, L"\\DosDevices\\O1Gpu");

    /* Unnamed PnP FDO attached to Display PDO (avoids Display-class SYSTEM-only ACL on user CDO!) */
    DEVICE_OBJECT *fdo = NULL;
    NTSTATUS st = IoCreateDevice(drv, (ULONG)sizeof(O1GPU_EXT), NULL,
                                 FILE_DEVICE_UNKNOWN, 0U, 0, &fdo);
    if (!NT_SUCCESS(st) || !fdo) return st;

    O1GPU_EXT *e = (O1GPU_EXT *)fdo->DeviceExtension;
    o1g_memzero(e, sizeof(*e));
    e->devMagic = O1G_DEV_MAGIC_FDO;
    e->Fdo = fdo;
    e->nextClientId = 1ULL;
    e->nextGroupId  = 1ULL;
    o1g_mutex_init(&e->devLock);
    (void)xring_mali_lru_init(&e->asLru,  XRING_MALI_HW_USER_AS_FIRST, 7u);
    (void)xring_mali_lru_init(&e->csgLru, 0u, XRING_MALI_HW_CSG_COUNT);

    e->LowerDevice = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!e->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_UNSUCCESSFUL;
    }

    /* Standalone unattached Control Device Object (\Device\O1Gpu -> \\.\O1Gpu) with permissive user ACL */
    DEVICE_OBJECT *cdo = NULL;
    if (NT_SUCCESS(IoCreateDevice(drv, (ULONG)sizeof(O1G_CDO_EXT), &devName,
                                  FILE_DEVICE_UNKNOWN, 0U, 0, &cdo)) && cdo) {
        O1G_CDO_EXT *ce = (O1G_CDO_EXT *)cdo->DeviceExtension;
        ce->devMagic = O1G_DEV_MAGIC_CDO;
        ce->pad0     = 0U;
        ce->ext      = e;
        e->Cdo       = cdo;
        (void)IoDeleteSymbolicLink(&symName);
        if (NT_SUCCESS(IoCreateSymbolicLink(&symName, &devName))) {
            e->SymLinkCreated = 1;
        }
        cdo->Flags |= DO_BUFFERED_IO;
        cdo->Flags &= ~DO_DEVICE_INITIALIZING;
    }

    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void o1g_unload(DRIVER_OBJECT *drv) { (void)drv; }

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath) {
    (void)RegistryPath;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = o1g_dispatch_pass;
    }
    DriverObject->MajorFunction[IRP_MJ_CREATE]         = o1g_dispatch_create;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = o1g_dispatch_cleanup;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = o1g_dispatch_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = o1g_dispatch_ioctl;
    DriverObject->MajorFunction[IRP_MJ_POWER]          = o1g_dispatch_power;
    DriverObject->MajorFunction[IRP_MJ_PNP]            = o1g_dispatch_pnp;
    DriverObject->DriverExtension->AddDevice           = o1g_add_device;
    DriverObject->DriverUnload                         = o1g_unload;
    return STATUS_SUCCESS;
}

#else /* O1GPU_WDDM_MODE: Export clean C bridge to o1gpu_wddm.c (2-TU link) */

__declspec(dllimport) uint8_t KeGetCurrentIrql(void);

void *o1g_wddm_hw_start(void) {
    O1GPU_EXT *e = (O1GPU_EXT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1GPU_EXT), O1GPU_POOL_TAG);
    if (!e) return NULL;
    o1g_ext_init_core(e);
    o1g_log_str(e, "WDDM25_START v3.1.0.0 nodes=3 sources=0 children=0 (GpuMmu 0x8078 + VidSch MaliCSF)\r\n");
    o1g_log_flush(e);
    o1g_start_bringup_thread(e);
    return e;
}

void o1g_wddm_log(void *hw, const char *tag, uint64_t a, uint64_t b) {
    O1GPU_EXT *e = (O1GPU_EXT *)hw;
    if (!e || !tag) return;
    if (KeGetCurrentIrql() != 0u) return; /* Strictly PASSIVE_LEVEL only before ZwCreateFile */
    o1g_log_str(e, "WDDM ");
    o1g_log_str(e, tag);
    o1g_log_str(e, " a=0x"); o1g_log_hex(e, a, 16);
    o1g_log_str(e, " b=0x"); o1g_log_hex(e, b, 8);
    o1g_log_str(e, "\r\n");
    o1g_log_flush(e);
}

void o1g_wddm_hw_stop(void *hw) {
    O1GPU_EXT *e = (O1GPU_EXT *)hw;
    if (!e) return;
    o1g_stop_worker(e);
    o1g_teardown_hw(e);
    ExFreePoolWithTag(e, O1GPU_POOL_TAG);
}

int32_t o1g_wddm_client_create(void *hw, void *ownerTag, void **outCli) {
    O1GPU_CLIENT *c = NULL;
    NTSTATUS st = o1g_client_create_core((O1GPU_EXT *)hw, ownerTag, &c);
    if (outCli) *outCli = c;
    return (int32_t)st;
}

void o1g_wddm_client_destroy(void *hw, void *cli, int unmapUser) {
    o1g_client_destroy_core((O1GPU_EXT *)hw, (O1GPU_CLIENT *)cli, unmapUser);
}

int32_t o1g_wddm_ioctl(void *hw, void *cli, uint32_t code, void *buf, uint32_t inLen, uint32_t outLen, uint64_t *infoOut) {
    ULONG_PTR info = 0;
    NTSTATUS st = o1g_ioctl_core((O1GPU_EXT *)hw, (O1GPU_CLIENT *)cli, code, buf, inLen, outLen, &info);
    if (infoOut) *infoOut = (uint64_t)info;
    return (int32_t)st;
}

int o1g_wddm_get_hw_clock(void *hw, uint64_t *freqOut, uint64_t *tsOut) {
    O1GPU_EXT *e = (O1GPU_EXT *)hw;
    if (!e || !e->hwReady) return 0;
    if (tsOut) *tsOut = mmio_rd64_coherent(&e->maliGpu, MALI_REG_TIMESTAMP_LO);
    if (freqOut) *freqOut = e->devInfo.timestamp_frequency ? e->devInfo.timestamp_frequency : 38400000ULL;
    return 1;
}

#endif /* !O1GPU_WDDM_MODE */
#endif /* !O1GPU_HOST_TEST */
