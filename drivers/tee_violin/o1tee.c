/*
 * o1tee.c - Freestanding ARM64 WDM driver for Xiaomi Pad 7S Pro (violin / XRING O1)
 *           MiTEE ARM FF-A v1.1 Transport (SP 0x8003) + Fingerprint Power/Reset/Pinctrl
 *
 * Hard gates:
 *   - Freestanding C11, -mgeneral-regs-only, 0 SIMD/FP instructions
 *   - Synchronizes all FF-A SMCs with \BaseNamedObjects\O1SpmiFfaSync
 *   - PRJ-060 TZ Red Line: GPIO_005 & GPIO_162..166 pinctrl strictly via xsp1 (0x8001)
 *   - Supports MiTEE 12 KiB TX/RX msg queue (0x0C), 4 MiB static SHM (0x0A),
 *     FFA_MEM_SHARE (0x84000073) + FFA_MEM_FRAG_TX (0x8400007A),
 *     FFA_MEM_LEND (0x84000072) for MiTEE 0x5A dynamic memory RPC,
 *     and userspace RPC pump for LOAD_TA / REE_FS / RPMB.
 */

#include <stddef.h>
#include <stdint.h>
#include "o1tee_ioctl.h"

/* ---------- Minimal NT Kernel Types & Imports ---------- */

typedef int32_t   NTSTATUS;
typedef uint8_t   BOOLEAN, UCHAR, KIRQL;
typedef uint16_t  USHORT, WCHAR;
typedef uint32_t  ULONG;
typedef int32_t   LONG;
typedef uint64_t  ULONGLONG, ULONG_PTR;
typedef int64_t   LONGLONG;
typedef void     *PVOID, *HANDLE;

#define STATUS_SUCCESS                ((NTSTATUS)0x00000000L)
#define STATUS_UNSUCCESSFUL           ((NTSTATUS)0xC0000001L)
#define STATUS_INVALID_PARAMETER      ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010L)
#define STATUS_BUFFER_TOO_SMALL       ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009AL)
#define NT_SUCCESS(s)                 ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                 0x00
#define IRP_MJ_CLOSE                  0x02
#define IRP_MJ_DEVICE_CONTROL         0x0E
#define IRP_MJ_MAXIMUM_FUNCTION       0x1B

#define FILE_DEVICE_UNKNOWN           0x00000022u
#define DO_BUFFERED_IO                0x00000004u
#define DO_DEVICE_INITIALIZING        0x00000080u
#define IO_NO_INCREMENT               0
#define POOL_FLAG_NON_PAGED           0x0000000000000040ULL
#define MM_CACHED                     1u
#define MM_NON_CACHED                 0u

typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY;
typedef struct _UNICODE_STRING { USHORT Length, MaximumLength; WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct _IO_STATUS_BLOCK { union { NTSTATUS Status; PVOID Pointer; }; ULONG_PTR Information; } IO_STATUS_BLOCK;
typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length; HANDLE RootDirectory; PUNICODE_STRING ObjectName;
    ULONG Attributes; PVOID SecurityDescriptor; PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;
typedef struct _DISPATCHER_HEADER { UCHAR Type, Signalling, Size, Reserved; LONG SignalState; LIST_ENTRY WaitListHead; } DISPATCHER_HEADER;
typedef struct _KEVENT { DISPATCHER_HEADER Header; } KEVENT;
typedef struct _KMUTANT { DISPATCHER_HEADER Header; LIST_ENTRY MutantListEntry; PVOID OwnerThread; BOOLEAN Abandoned; UCHAR ApcDisable; } KMUTEX;
typedef struct _GROUP_AFFINITY { ULONG_PTR Mask; USHORT Group; USHORT Reserved[3]; } GROUP_AFFINITY;

struct _DEVICE_OBJECT; struct _DRIVER_OBJECT; struct _IRP;
typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);

typedef struct _DRIVER_OBJECT {
    int16_t Type, Size; struct _DEVICE_OBJECT *DeviceObject; ULONG Flags;
    PVOID DriverStart; ULONG DriverSize; PVOID DriverSection;
    PVOID DriverExtension; UNICODE_STRING DriverName;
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
    PVOID CompletionRoutine; PVOID Context;
} IO_STACK_LOCATION;

typedef struct _IRP {
    int16_t Type; uint16_t Size; ULONG _pad0; PVOID MdlAddress; ULONG Flags; ULONG _pad1;
    union { struct _IRP *MasterIrp; PVOID SystemBuffer; } AssociatedIrp;
    LIST_ENTRY ThreadListEntry; IO_STATUS_BLOCK IoStatus;
    char RequestorMode; BOOLEAN PendingReturned; char StackCount, CurrentLocation;
    BOOLEAN Cancel; KIRQL CancelIrql; char ApcEnvironment; UCHAR AllocationFlags;
    IO_STATUS_BLOCK *UserIosb; PVOID UserEvent; ULONGLONG Overlay[2];
    PVOID CancelRoutine; PVOID UserBuffer;
    union {
        struct { PVOID DriverContext[4]; PVOID Thread; char *AuxiliaryBuffer; LIST_ENTRY ListEntry; IO_STACK_LOCATION *CurrentStackLocation; PVOID OriginalFileObject; } Overlay;
    } Tail;
} IRP;

__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING Dst, const WCHAR *Src);
__declspec(dllimport) NTSTATUS IoCreateDevice(DRIVER_OBJECT *Drv, ULONG ExtSz, PUNICODE_STRING Name, ULONG Type, ULONG Chars, BOOLEAN Excl, DEVICE_OBJECT **Dev);
__declspec(dllimport) void     IoDeleteDevice(DEVICE_OBJECT *Dev);
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING SymLink, PUNICODE_STRING DevName);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING SymLink);
__declspec(dllimport) KEVENT  *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) void     IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) PVOID    MmMapIoSpace(LONGLONG PhysAddr, size_t NumBytes, ULONG CacheType);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddr, size_t NumBytes);
__declspec(dllimport) PVOID    MmAllocateContiguousMemorySpecifyCache(size_t NumberOfBytes, LONGLONG Lowest, LONGLONG Highest, LONGLONG Boundary, ULONG CacheType);
__declspec(dllimport) void     MmFreeContiguousMemory(PVOID BaseAddress);
__declspec(dllimport) LONGLONG MmGetPhysicalAddress(PVOID BaseAddress);
__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, size_t NumberOfBytes, ULONG Tag);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) void     KeInitializeMutex(KMUTEX *Mutex, ULONG Level);
__declspec(dllimport) LONG     KeReleaseMutex(KMUTEX *Mutex, BOOLEAN Wait);
__declspec(dllimport) LONG     KeSetEvent(KEVENT *Ev, LONG Inc, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Obj, ULONG Reason, char Mode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char Mode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) void     KeQuerySystemTimePrecise(LONGLONG *CurrentTime);
__declspec(dllimport) void     KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *Prev);
__declspec(dllimport) void     KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *Prev);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LONGLONG *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LONGLONG *ByteOffset, ULONG *Key);

/* ---------- Helpers (0-SIMD) ---------- */

static void k_memzero(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void k_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

static void k_sleep_ms(uint32_t ms)
{
    LONGLONG interval = -(LONGLONG)ms * 10000LL;
    (void)KeDelayExecutionThread(0, 0, &interval);
}

/* ---------- FF-A v1.1 & MiTEE Constants ---------- */

#define FFA_ERROR_32              0x84000060ULL
#define FFA_SUCCESS_32            0x84000061ULL
#define FFA_SUCCESS_64            0xC4000061ULL
#define FFA_INTERRUPT_32          0x84000062ULL
#define FFA_VERSION_32            0x84000063ULL
#define FFA_FEATURES_32           0x84000064ULL
#define FFA_RX_RELEASE_32         0x84000065ULL
#define FFA_RXTX_MAP_64           0xC4000066ULL
#define FFA_RXTX_UNMAP_32         0x84000067ULL
#define FFA_PARTITION_INFO_GET_32 0x84000068ULL
#define FFA_ID_GET_32             0x84000069ULL
#define FFA_RUN_32                0x8400006DULL
#define FFA_DIRECT_REQ_64         0xC400006FULL
#define FFA_DIRECT_RESP_64        0xC4000070ULL
#define FFA_MEM_LEND_32           0x84000072ULL
#define FFA_MEM_SHARE_32          0x84000073ULL
#define FFA_MEM_RECLAIM_32        0x84000077ULL
#define FFA_MEM_OP_PAUSE_32       0x84000078ULL
#define FFA_MEM_OP_RESUME_32      0x84000079ULL
#define FFA_MEM_FRAG_RX_32        0x8400007AULL
#define FFA_MEM_FRAG_TX_32        0x8400007BULL

#define FFA_XSP1_ID               0x8001u
#define FFA_MITEE_ID              0x8003u

/* xsp1 FIDs (PMIC & Secure Pinctrl) */
#define FFA_FID_REG_ENABLE        0xC3001C00ULL
#define FFA_FID_REG_DISABLE       0xC3001C01ULL
#define FFA_FID_REG_IS_EN         0xC3001C02ULL
#define FFA_FID_REG_SET_VOLT      0xC3001C03ULL
#define FFA_FID_IOC_CFG_GET       0xC3001D00ULL
#define FFA_FID_IOC_CFG_SET       0xC3001D01ULL
#define FFA_FID_IOC_FUNC_GET      0xC3001D02ULL
#define FFA_FID_IOC_FUNC_SET      0xC3001D03ULL

#define PMIC_REG_ID_HLDO7         0x23ULL /* 3.30V FP VDD */

/* NS SPMI Ch1 & PMIC hldo7 (xr_regulator.ko .rodata+0x2b68 idx=35: ns_spmi=1, SID=15) */
#define O1_SPMI_PHYS              0xE0001000ULL
#define SPMI_CH1_DATA             0x1A0u
#define SPMI_CH1_ENTRY            0x1B0u
#define SPMI_SID                  15u
#define SPMI_EXT_WRITEL           0x30u
#define SPMI_EXT_READL            0x38u
#define SPMI_END                  (1u << 29)
#define SPMI_ERR                  (1u << 30)
#define PMIC_HLDO7_EN             0x0A38u
#define PMIC_HLDO7_VGET           0x0A3Au
#define PMIC_HLDO7_VSET           0x0A3Bu
#define PMIC_HLDO7_3V30           0x18u /* (3300 - 2700) / 25 */

/* Fingerprint GPIO MMIO (DW APB GPIO) */
#define O1_LPIS_GPIO0_PHYS        0xE000C000ULL /* GPIO_000..031 -> GPIO_005 = bit 5 */
#define O1_PERI_GPIO2_PHYS        0xEC128100ULL /* GPIO_145..170 -> GPIO_162 = bit 17 */
#define DW_GPIO_DDR               0x04u
#define DW_GPIO_DR0               0x08u
#define DW_GPIO_DR1               0x0Cu
#define DW_GPIO_EXT               0x50u
#define FP_IRQ_PIN                5u
#define FP_RST_PIN                162u
#define FP_RST_BIT                17u  /* 162 - 145 */

/* GICv3 Redistributor (FDT-verified: gic@EBC00000 -> GICR @ 0xEBC80000, stride 0x40000, 10 cores) */
#define O1_GICR_PHYS              0xEBC80000ULL
#define O1_GICR_SIZE              0x00280000u
#define O1_GICR_STRIDE            0x00040000u
#define O1_GICR_CORES             10u
#define O1_GICR_TYPER             0x00000008u /* 64-bit GICR_TYPER: Affinity_Value in [63:32] */
#define O1_GICR_SGI_ISENABLER0    0x00010100u /* SGI_base (+0x10000) + GICR_ISENABLER0 (+0x100) */
#define O1_GICR_SGI_ICENABLER0    0x00010180u /* SGI_base (+0x10000) + GICR_ICENABLER0 (+0x180) */
#define O1_GICR_SGI_ISPENDR0      0x00010200u /* SGI_base (+0x10000) + GICR_ISPENDR0 (+0x200) */
#define O1_GICR_SGI_ICPENDR0      0x00010280u /* SGI_base (+0x10000) + GICR_ICPENDR0 (+0x280) */

/* MiTEE Message Queue layout (3 x 4 KiB = 12 KiB) */
#define MITEE_MQ_SIZE             0x3000u
#define MITEE_MQ_CAP              16u
#define MITEE_MQ_SLOT_SZ          256u
#define MITEE_MQ_MAGIC            0x00004D49u /* "IM" */
#define MITEE_MQ_VER              1u
#define MITEE_MSG_REQ             1u
#define MITEE_MSG_RPC_RESP        2u
#define MITEE_MSG_RESP_DONE       0x80000001u
#define MITEE_MSG_RESP_RPC        0x80000002u

/* MiTEE fast SMC direct req commands */
#define MITEE_CMD_GET_SHM         0x0AULL
#define MITEE_CMD_GET_MEMLOG      0x0BULL
#define MITEE_CMD_REG_MQ          0x0CULL
#define MITEE_CMD_CALL_STD        0x80000000ULL
#define MITEE_CMD_CALL_RESUME     0x80000002ULL

typedef struct {
    volatile uint64_t head;
    volatile uint64_t tail;
    volatile uint64_t cap;
} MITEE_RING_HDR;

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t reserved;
    uint32_t task_id;
    uint32_t msg_type;
    O1TEE_MSG_ARG arg; /* MUST be at offset +0x14 (matches mitee_worker_fn 0x6d8c)! 20 + 224 = 244 <= 256 B */
} MITEE_MQ_SLOT;
#pragma pack(pop)

_Static_assert(offsetof(MITEE_MQ_SLOT, arg) == 0x14u, "MITEE_MQ_SLOT.arg must be at offset 0x14");

/* ---------- SHM & Dynamic Mem Tracking ---------- */

#define O1TEE_MAX_SHM      64u
#define O1TEE_MAX_DYNMEM   32u
#define O1TEE_MAX_CHUNKS   64u
#define O1TEE_LOG_SIZE     8192u

typedef struct {
    uint8_t *va;
    uint64_t pa;
    uint32_t pages;
} O1TEE_PHYS_CHUNK;

typedef struct {
    uint32_t in_use;
    uint32_t kind;          /* O1TEE_SHM_STATIC or O1TEE_SHM_FFA */
    uint32_t size;          /* requested size */
    uint32_t alloc_size;    /* aligned size */
    uint32_t static_off;    /* offset into static 4 MiB pool if STATIC */
    uint32_t page_count;    /* pages if FFA */
    uint32_t chunk_count;   /* chunks if FFA */
    uint8_t *va;            /* kernel VA (for STATIC) */
    uint64_t pa;            /* physical address (for STATIC) */
    uint64_t ffa_handle;    /* FF-A handle (for FFA) */
    uint64_t cookie;        /* shm_ref cookie */
    O1TEE_PHYS_CHUNK chunks[O1TEE_MAX_CHUNKS];
} O1TEE_SHM_ENTRY;

typedef struct {
    uint32_t         in_use;
    uint32_t         size;
    uint32_t         chunk_count;
    uint64_t         ffa_handle;
    O1TEE_PHYS_CHUNK chunks[O1TEE_MAX_CHUNKS];
} O1TEE_DYNMEM_ENTRY;

typedef struct {
    DEVICE_OBJECT *DeviceObject;
    KMUTEX         IoLock;
    KEVENT        *SpmiFfaEvent;
    HANDLE         SpmiFfaEventHandle;

    /* FF-A state */
    uint32_t       Probed;
    uint32_t       MiteeCpu;
    uint32_t       FfaVersion;
    uint16_t       HostId;
    uint16_t       MiteeSpId;
    uint8_t       *TxVa;
    uint64_t       TxPa;
    uint8_t       *RxVa;
    uint64_t       RxPa;

    /* MiTEE static 4 MiB SHM & 12 KiB MQ */
    uint64_t       ShmPa;
    uint64_t       ShmSize;
    uint64_t       ShmCacheAttr;
    uint8_t       *ShmVa;
    uint64_t       StaticBitmap[16]; /* 1024-bit page bitmap for 4 MiB static SHM (1024 x 4 KiB) */

    uint8_t       *MqVa;
    uint64_t       MqPa;
    uint32_t       NextTaskId;

    /* Active yielding call state (for userspace RPC pump) */
    uint32_t       CallActive;
    uint32_t       ActiveTaskId;
    uint32_t       ActiveRpcCount;

    /* SHM & dynamic memory tables */
    O1TEE_SHM_ENTRY    Shm[O1TEE_MAX_SHM];
    O1TEE_DYNMEM_ENTRY DynMem[O1TEE_MAX_DYNMEM];

    /* GPIO, SPMI & GICR MMIO */
    volatile uint32_t *SpmiRegs;
    volatile uint32_t *LpisGpio0;
    volatile uint32_t *PeriGpio2;
    volatile uint8_t  *GicrBase;
    uint8_t            CpuToGicr[16]; /* 0xFF = unresolved, else GICR frame index 0..9 */

    /* Ring log */
    uint32_t       LogLen;
    char           LogBuf[O1TEE_LOG_SIZE];
} O1TEE_EXT;

static O1TEE_EXT *g_Ext = NULL;
static void (* const volatile g_reloc_anchor)(DRIVER_OBJECT *) = NULL; /* ensures .reloc */

/* ---------- Ring Logger ---------- */

static void tee_log_ch(O1TEE_EXT *ext, char c)
{
    if (ext->LogLen + 1u < O1TEE_LOG_SIZE) {
        ext->LogBuf[ext->LogLen++] = c;
        ext->LogBuf[ext->LogLen] = '\0';
    }
}

static void tee_log_str(O1TEE_EXT *ext, const char *s)
{
    while (*s) tee_log_ch(ext, *s++);
}

static void tee_log_hex(O1TEE_EXT *ext, uint64_t v, unsigned digits)
{
    static const char hx[] = "0123456789ABCDEF";
    for (unsigned i = digits; i > 0u; --i) {
        tee_log_ch(ext, hx[(v >> ((i - 1u) * 4u)) & 0xFu]);
    }
}

static void tee_log_dec(O1TEE_EXT *ext, int64_t v)
{
    char tmp[24];
    unsigned n = 0;
    uint64_t u;
    if (v < 0) { tee_log_ch(ext, '-'); u = (uint64_t)(-v); }
    else u = (uint64_t)v;
    if (u == 0) { tee_log_ch(ext, '0'); return; }
    while (u > 0 && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n > 0) tee_log_ch(ext, tmp[--n]);
}

/* Flush kernel log synchronously (FILE_WRITE_THROUGH) so traces survive any S-EL1 hang/BSOD */
static void tee_trace_flush(O1TEE_EXT *ext)
{
    if (!ext || ext->LogLen == 0u) return;
    static const WCHAR kTracePath[] = L"\\??\\C:\\Windows\\O1Drivers\\o1tee\\o1tee_trace.log";
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, kTracePath);
    OBJECT_ATTRIBUTES oa;
    k_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &us;
    oa.Attributes = 0x00000240u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    IO_STATUS_BLOCK iosb;
    k_memzero(&iosb, sizeof(iosb));
    HANDLE hf = NULL;
    /* GENERIC_WRITE|SYNCHRONIZE=0x40100080, FILE_OVERWRITE_IF=5, FILE_SYNCHRONOUS_IO_NONALERT|FILE_WRITE_THROUGH=0x22 */
    if (NT_SUCCESS(ZwCreateFile(&hf, 0x40100080u, &oa, &iosb, NULL, 0x80u, 0x3u, 5u, 0x22u, NULL, 0u)) && hf) {
        LONGLONG off = 0;
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, ext->LogBuf, ext->LogLen, &off, NULL);
        (void)ZwClose(hf);
    }
}

/* Clean + invalidate data cache to PoC across [va, va+len) before handing memory exclusively to S-EL1 */
static void tee_dcache_civac_range(const void *va, size_t len)
{
    uintptr_t p = (uintptr_t)va & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)va + len;
    __asm__ volatile("dsb ishst" ::: "memory");
    for (; p < end; p += 64u) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
}

/* Greedy power-of-2 contiguous chunk allocator (2 MiB -> 4 KiB) matching mitee_alloc_memory_sgt */
static uint32_t tee_alloc_phys_chunks(O1TEE_PHYS_CHUNK *chunks, uint32_t max_chunks,
                                      uint32_t total_pages, ULONG cache_type, int zero_mem)
{
    uint32_t pages_left = total_pages;
    uint32_t nchunks = 0u;
    uint32_t order_pages = 512u; /* 2 MiB max */
    while (pages_left > 0u && nchunks < max_chunks) {
        while (order_pages > pages_left && order_pages > 1u) order_pages >>= 1;
        uint32_t try_pg = order_pages;
        uint8_t *va = NULL;
        while (try_pg >= 1u) {
            va = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
                (size_t)try_pg << 12, 0LL, 0xFFFFFFFFFFFFLL, 0LL, cache_type);
            if (va) break;
            if (try_pg == 1u) break;
            try_pg >>= 1;
        }
        if (!va) break;
        if (zero_mem) k_memzero(va, (size_t)try_pg << 12);
        chunks[nchunks].va    = va;
        chunks[nchunks].pa    = (uint64_t)MmGetPhysicalAddress(va);
        chunks[nchunks].pages = try_pg;
        nchunks++;
        pages_left -= try_pg;
        order_pages = try_pg;
    }
    if (pages_left != 0u) {
        for (uint32_t i = 0; i < nchunks; ++i) MmFreeContiguousMemory(chunks[i].va);
        return 0u;
    }
    return nchunks;
}

/* ---------- Cross-Driver FF-A Lock & Pinned SMC ---------- */

static uint32_t tee_gicr_read32(O1TEE_EXT *ext, uint32_t gicr_idx, uint32_t off)
{
    if (!ext->GicrBase || gicr_idx >= O1_GICR_CORES) return 0u;
    volatile uint32_t *reg = (volatile uint32_t *)(ext->GicrBase + (size_t)gicr_idx * O1_GICR_STRIDE + off);
    uint32_t v = *reg;
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static void tee_gicr_write32(O1TEE_EXT *ext, uint32_t gicr_idx, uint32_t off, uint32_t val)
{
    if (!ext->GicrBase || gicr_idx >= O1_GICR_CORES) return;
    volatile uint32_t *reg = (volatile uint32_t *)(ext->GicrBase + (size_t)gicr_idx * O1_GICR_STRIDE + off);
    *reg = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Must be called while pinned to target logical cpu. Matches MPIDR_EL1 against GICR_TYPER[63:32]. */
static uint32_t tee_resolve_gicr_idx(O1TEE_EXT *ext, uint32_t cpu)
{
    if (!ext->GicrBase || cpu >= 16u) return O1_GICR_CORES;
    if (ext->CpuToGicr[cpu] < O1_GICR_CORES) return ext->CpuToGicr[cpu];
    uint64_t mpidr = 0;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    uint32_t aff = (uint32_t)((mpidr & 0x00FFFFFFULL) | ((mpidr >> 8) & 0xFF000000ULL));
    for (uint32_t i = 0; i < O1_GICR_CORES; ++i) {
        volatile uint32_t *typer_hi = (volatile uint32_t *)(ext->GicrBase + (size_t)i * O1_GICR_STRIDE + O1_GICR_TYPER + 4u);
        uint32_t gaff = *typer_hi;
        __asm__ volatile("dsb ld" ::: "memory");
        if (gaff == aff) {
            ext->CpuToGicr[cpu] = (uint8_t)i;
            return i;
        }
    }
    return (cpu < O1_GICR_CORES) ? cpu : O1_GICR_CORES;
}

static void tee_ffa_lock(O1TEE_EXT *ext)
{
    if (!ext->SpmiFfaEvent) {
        UNICODE_STRING ev_name;
        RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
        ext->SpmiFfaEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SpmiFfaEventHandle);
    }
    if (ext->SpmiFfaEvent)
        (void)KeWaitForSingleObject(ext->SpmiFfaEvent, 0, 0, 0, NULL);
}

static void tee_ffa_unlock(O1TEE_EXT *ext)
{
    if (ext->SpmiFfaEvent)
        (void)KeSetEvent(ext->SpmiFfaEvent, 0, 0);
}

static void tee_smc_raw(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
                        uint64_t out[8])
{
    register uint64_t x0 __asm__("x0") = a0;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    register uint64_t x4 __asm__("x4") = a4;
    register uint64_t x5 __asm__("x5") = a5;
    register uint64_t x6 __asm__("x6") = a6;
    register uint64_t x7 __asm__("x7") = a7;
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
                       "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                     :: "memory");
    out[0] = x0; out[1] = x1; out[2] = x2; out[3] = x3;
    out[4] = x4; out[5] = x5; out[6] = x6; out[7] = x7;
}

static void tee_smc_cpu(uint32_t cpu,
                        uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
                        uint64_t out[8])
{
    GROUP_AFFINITY ga, prev;
    k_memzero(&ga, sizeof(ga));
    k_memzero(&prev, sizeof(prev));
    ga.Mask = (1ULL << (cpu & 31u));
    ga.Group = 0;
    KeSetSystemGroupAffinityThread(&ga, &prev);
    tee_smc_raw(a0, a1, a2, a3, a4, a5, a6, a7, out);
    KeRevertToUserGroupAffinityThread(&prev);
}

/* Disable and clear pending SGI #2 across all 10 GICR cores.
 * Binary-verified in ntoskrnl.exe (Build 26300): SGI #2 is registered as vector 0xF05
 * (RVA 0x47ffe0) with ISR 0x498c20 -> 0x482f20 -> GicV3RequestInterrupt(Target=3 SelfOnly),
 * which unconditionally returns STATUS_NOT_SUPPORTED (0xC00000BB) and bugchecks 0x5C/0x201!
 * Disabling SGI #2 in GICR_ICENABLER0 + clearing GICR_ICPENDR0 on all cores prevents
 * MiTEE's async notification SGI #2 from ever triggering Windows' broken 0xF05 ISR on any core. */
static uint32_t tee_gicr_suppress_sgi2_all(O1TEE_EXT *ext)
{
    if (!ext->GicrBase) return 0u;
    uint32_t pending_cores = 0u;
    for (uint32_t c = 0; c < O1_GICR_CORES; ++c) {
        uint32_t pend = tee_gicr_read32(ext, c, O1_GICR_SGI_ISPENDR0);
        if (pend & (1u << 2u)) {
            pending_cores |= (1u << c);
            tee_gicr_write32(ext, c, O1_GICR_SGI_ICPENDR0, (1u << 2u));
        }
        uint32_t en = tee_gicr_read32(ext, c, O1_GICR_SGI_ISENABLER0);
        if (en & (1u << 2u)) {
            tee_gicr_write32(ext, c, O1_GICR_SGI_ICENABLER0, (1u << 2u));
        }
    }
    return pending_cores;
}

static int tee_ffa_direct_req(O1TEE_EXT *ext, uint32_t cpu, uint16_t sp_id,
                              uint64_t d[5], uint64_t *raw_x0_out)
{
    uint64_t out[8];
    uint64_t route = ((uint64_t)ext->HostId << 16) | (uint64_t)sp_id;
    GROUP_AFFINITY ga, prev;
    k_memzero(&ga, sizeof(ga));
    k_memzero(&prev, sizeof(prev));
    ga.Mask = (1ULL << (cpu & 31u));
    ga.Group = 0;

    uint32_t irq_preempts = 0u;
    int timed_out = 0;
    LONGLONG t_start = 0, t_now = 0;
    KeQuerySystemTimePrecise(&t_start);

    /* Never mask DAIF.I across SMC (matches Linux xr_ffa.s::ffa_sync_send_receive).
     * SGI #2 is disabled in hardware in GICR_ICENABLER0 across all 10 cores in DriverEntry;
     * verify once before entering MiTEE SP without spamming 20 uncached MMIOs per loop. */
    tee_ffa_lock(ext);
    KeSetSystemGroupAffinityThread(&ga, &prev);
    if (ext->GicrBase && sp_id == ext->MiteeSpId) {
        uint32_t gidx = tee_resolve_gicr_idx(ext, cpu);
        if (gidx < O1_GICR_CORES) {
            uint32_t en = tee_gicr_read32(ext, gidx, O1_GICR_SGI_ISENABLER0);
            if (en & (1u << 2u)) {
                (void)tee_gicr_suppress_sgi2_all(ext);
            }
        }
    }

    tee_smc_raw(FFA_DIRECT_REQ_64, route, 0,
                d[0], d[1], d[2], d[3], d[4], out);
    for (unsigned i = 0; i < 4096u && (uint32_t)out[0] == (uint32_t)FFA_INTERRUPT_32; ++i) {
        irq_preempts++;
        if ((irq_preempts & 31u) == 0u) {
            KeQuerySystemTimePrecise(&t_now);
            if (t_now - t_start > 30000000LL) { /* 3.0 s hard wall-clock guard */
                timed_out = 1;
                break;
            }
            /* Yield briefly so timer/watchdog & other threads stay responsive */
            KeRevertToUserGroupAffinityThread(&prev);
            k_sleep_ms(1);
            KeSetSystemGroupAffinityThread(&ga, &prev);
        }
        uint64_t run_arg = out[1] ? out[1] : ((uint64_t)sp_id << 16);
        tee_smc_raw(FFA_RUN_32, run_arg, 0, 0, 0, 0, 0, 0, out);
    }

    KeRevertToUserGroupAffinityThread(&prev);
    tee_ffa_unlock(ext);

    if (timed_out) {
        tee_log_str(ext, "FFA_DIRECT_REQ TIMEOUT intr="); tee_log_dec(ext, irq_preempts);
        tee_log_str(ext, " x0=0x"); tee_log_hex(ext, out[0], 8);
        tee_log_str(ext, " x1=0x"); tee_log_hex(ext, out[1], 8);
        tee_log_str(ext, "\r\n");
        if (raw_x0_out) *raw_x0_out = out[0];
        return -110;
    }
    if (irq_preempts >= 16u) {
        tee_log_str(ext, "MiTEE intr="); tee_log_dec(ext, irq_preempts);
        tee_log_str(ext, " x0=0x"); tee_log_hex(ext, out[0], 8);
        tee_log_str(ext, "\r\n");
    }

    if (raw_x0_out) *raw_x0_out = out[0];
    if (out[0] != FFA_DIRECT_RESP_64) {
        return (out[0] == FFA_ERROR_32) ? (int)(int32_t)out[2] : -100;
    }
    d[0] = out[3];
    d[1] = out[4];
    d[2] = out[5];
    d[3] = out[6];
    d[4] = out[7];
    return 0;
}

/* ---------- xsp1 (0x8001) PMIC & Secure Pinctrl ---------- */

static int tee_xsp1_req(O1TEE_EXT *ext, uint64_t fid,
                        uint64_t d0, uint64_t d1, uint64_t d2, uint64_t d3,
                        uint64_t *r0, uint64_t *r1, uint64_t *r2)
{
    uint64_t d[5] = { fid, d0, d1, d2, d3 };
    int rc = tee_ffa_direct_req(ext, 0u, FFA_XSP1_ID, d, NULL);
    if (rc != 0) return rc;
    if (r0) *r0 = d[0];
    if (r1) *r1 = d[1];
    if (r2) *r2 = d[2];
    return 0;
}

static void dw_gpio_set_out(volatile uint32_t *bank, uint32_t bit, int high)
{
    uint32_t off = (bit < 16u) ? DW_GPIO_DR0 : DW_GPIO_DR1;
    uint32_t b   = (bit < 16u) ? bit : (bit - 16u);
    __asm__ volatile("dsb st" ::: "memory");
    bank[off / 4u] = (1u << (b + 16u)) | ((high ? 1u : 0u) << b);
    bank[DW_GPIO_DDR / 4u] |= (1u << bit);
    __asm__ volatile("dsb sy" ::: "memory");
}

static void dw_gpio_set_in(volatile uint32_t *bank, uint32_t bit)
{
    bank[DW_GPIO_DDR / 4u] &= ~(1u << bit);
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t dw_gpio_read(volatile uint32_t *bank, uint32_t bit)
{
    uint32_t v = bank[DW_GPIO_EXT / 4u];
    __asm__ volatile("dsb ld" ::: "memory");
    return (v >> bit) & 1u;
}

static int tee_spmi_xfer(O1TEE_EXT *ext, uint16_t reg, uint8_t *val, int is_write)
{
    if (!ext->SpmiRegs || !val) return -1;
    tee_ffa_lock(ext);
    volatile uint32_t *ch_data  = ext->SpmiRegs + (SPMI_CH1_DATA / 4u);
    volatile uint32_t *ch_entry = ext->SpmiRegs + (SPMI_CH1_ENTRY / 4u);
    uint32_t cmd = 0x80000000u |
                   ((uint32_t)SPMI_SID << 24) |
                   ((uint32_t)reg << 8) |
                   (is_write ? SPMI_EXT_WRITEL : SPMI_EXT_READL);
    if (is_write) {
        __asm__ volatile("dsb st" ::: "memory");
        *ch_data = (uint32_t)(*val);
    }
    __asm__ volatile("dsb st" ::: "memory");
    *ch_entry = cmd;
    __asm__ volatile("dsb sy" ::: "memory");
    int rc = -3;
    for (unsigned t = 0; t < 2000u; ++t) {
        uint32_t st = *ch_entry;
        __asm__ volatile("dsb ld" ::: "memory");
        if (st & SPMI_ERR) { rc = -2; break; }
        if (st & SPMI_END) {
            if (!is_write) {
                *val = (uint8_t)(*ch_data & 0xFFu);
                __asm__ volatile("dsb ld" ::: "memory");
            }
            rc = 0;
            break;
        }
        KeStallExecutionProcessor(5);
    }
    tee_ffa_unlock(ext);
    return rc;
}

static int tee_fp_hw_op(O1TEE_EXT *ext, O1TEE_FP_HW_DATA *req)
{
    int rc = 0;

    /* Ensure HostId is initialized even before full MiTEE probe */
    if (ext->HostId == 0u) {
        uint64_t out[8];
        tee_ffa_lock(ext);
        tee_smc_cpu(0u, FFA_VERSION_32, 0x00010001ULL, 0, 0, 0, 0, 0, 0, out);
        tee_smc_cpu(0u, FFA_ID_GET_32, 0, 0, 0, 0, 0, 0, 0, out);
        tee_ffa_unlock(ext);
        if ((uint32_t)out[0] == (uint32_t)FFA_SUCCESS_32)
            ext->HostId = (uint16_t)(out[2] & 0xFFFFu);
    }

    if (req->op == O1TEE_FP_POWER_ON) {
        /* hldo7 (reg_id 0x23) is Non-Secure SPMI Ch1 (xr_regulator.ko .rodata+0x2b68 idx=35):
         * VSET 0x0A3B = 0x18 (2700 + 24*25 = 3300 mV), EN 0x0A38 = 0x01 */
        uint8_t vsel = PMIC_HLDO7_3V30;
        uint8_t en   = 0x01u;
        uint8_t r_en = 0u, r_vg = 0u;
        rc = tee_spmi_xfer(ext, PMIC_HLDO7_VSET, &vsel, 1);
        if (rc == 0) rc = tee_spmi_xfer(ext, PMIC_HLDO7_EN, &en, 1);
        k_sleep_ms(10);
        (void)tee_spmi_xfer(ext, PMIC_HLDO7_EN, &r_en, 0);
        (void)tee_spmi_xfer(ext, PMIC_HLDO7_VGET, &r_vg, 0);
        req->hldo7_en = (uint32_t)(r_en >> 7);
        req->extra0 = ((uint64_t)r_en << 8) | (uint64_t)r_vg;
        tee_log_str(ext, "fp_pwr_on spmi rc="); tee_log_dec(ext, rc);
        tee_log_str(ext, " en=0x"); tee_log_hex(ext, r_en, 2);
        tee_log_str(ext, " vget=0x"); tee_log_hex(ext, r_vg, 2);
        tee_log_str(ext, "\r\n");
    } else if (req->op == O1TEE_FP_POWER_OFF) {
        uint8_t en = 0x00u, r_en = 0u, r_vg = 0u;
        rc = tee_spmi_xfer(ext, PMIC_HLDO7_EN, &en, 1);
        k_sleep_ms(5);
        (void)tee_spmi_xfer(ext, PMIC_HLDO7_EN, &r_en, 0);
        (void)tee_spmi_xfer(ext, PMIC_HLDO7_VGET, &r_vg, 0);
        req->hldo7_en = (uint32_t)(r_en >> 7);
        req->extra0 = ((uint64_t)r_en << 8) | (uint64_t)r_vg;
    } else if (req->op == O1TEE_FP_PINCTRL_INIT) {
        /* Secure pins via xsp1 (pinctrl-xr.ko: d[0]=status, d[1]=echoed pin, d[2]=reg_val):
         * GPIO_005 = func 0 (GPIO IRQ input)
         * GPIO_162 = func 0 (GPIO RESET output)
         * GPIO_163..166 = func 1 (SPI1 CLK/MOSI/MISO/CS)
         */
        static const struct { uint32_t pin, func, cfg; } pins[6] = {
            {   5u, 0u, (2u << 4) | (2u << 2) }, /* IRQ: GPIO, ds=2, pull-down */
            { 162u, 0u, (2u << 4) | (0u << 2) }, /* RST: GPIO, ds=2, bias-disable */
            { 163u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_CLK: SPI1, ds=1, bias-disable */
            { 164u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_MOSI: SPI1, ds=1, bias-disable */
            { 165u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_MISO: SPI1, ds=1, bias-disable */
            { 166u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_CS: SPI1, ds=1, bias-disable */
        };
        for (unsigned i = 0; i < 6u; ++i) {
            uint64_t st0 = 0, epin = 0, val = 0;
            int grc = tee_xsp1_req(ext, FFA_FID_IOC_FUNC_GET, pins[i].pin, 0, 0, 0, &st0, &epin, &val);
            if (grc == 0 && st0 == 0) {
                uint32_t nv = ((uint32_t)val & ~7u) | (pins[i].func & 7u);
                uint64_t st1 = 0;
                int src = tee_xsp1_req(ext, FFA_FID_IOC_FUNC_SET, pins[i].pin, nv, 0, 0, &st1, NULL, NULL);
                if (src != 0 || st1 != 0) rc = src ? src : (int)(int32_t)st1;
            } else {
                rc = grc ? grc : (int)(int32_t)st0;
            }
            st0 = 0; epin = 0; val = 0;
            grc = tee_xsp1_req(ext, FFA_FID_IOC_CFG_GET, pins[i].pin, 0, 0, 0, &st0, &epin, &val);
            if (grc == 0 && st0 == 0) {
                uint32_t nc = ((uint32_t)val & ~0xFFu) | (pins[i].cfg & 0xFFu);
                uint64_t st1 = 0;
                (void)tee_xsp1_req(ext, FFA_FID_IOC_CFG_SET, pins[i].pin, nc, 0, 0, &st1, NULL, NULL);
            }
        }
        /* Configure GPIO_005 as input, GPIO_162 as output high, GPIO_165 as input */
        if (ext->LpisGpio0) dw_gpio_set_in(ext->LpisGpio0, FP_IRQ_PIN);
        if (ext->PeriGpio2) {
            dw_gpio_set_out(ext->PeriGpio2, FP_RST_BIT, 1);
            dw_gpio_set_in (ext->PeriGpio2, 20u); /* GPIO_165 MISO */
        }
        tee_log_str(ext, "fp_pinctrl rc="); tee_log_dec(ext, rc); tee_log_str(ext, "\r\n");
    } else if (req->op == O1TEE_FP_RESET) {
        uint32_t post_ms = req->arg0 ? req->arg0 : 20u;
        if (ext->PeriGpio2) {
            dw_gpio_set_out(ext->PeriGpio2, FP_RST_BIT, 0);
            k_sleep_ms(10);
            dw_gpio_set_out(ext->PeriGpio2, FP_RST_BIT, 1);
            k_sleep_ms(post_ms);
        } else {
            rc = -2;
        }
        tee_log_str(ext, "fp_reset post_ms="); tee_log_dec(ext, (int64_t)post_ms);
        tee_log_str(ext, "\r\n");
    } else if (req->op == O1TEE_FP_READ_IRQ) {
        uint8_t r_en = 0u, r_vg = 0u;
        (void)tee_spmi_xfer(ext, PMIC_HLDO7_EN, &r_en, 0);
        (void)tee_spmi_xfer(ext, PMIC_HLDO7_VGET, &r_vg, 0);
        req->hldo7_en = (uint32_t)(r_en >> 7);
        if (ext->PeriGpio2) {
            req->extra0 = ((uint64_t)ext->PeriGpio2[DW_GPIO_DDR / 4u] << 32) |
                           (uint64_t)ext->PeriGpio2[DW_GPIO_EXT / 4u];
            req->extra1 = ((uint64_t)r_en << 8) | (uint64_t)r_vg;
        }
    } else if (req->op == 6u) { /* Set GPIO_163..166 DDR/DR: arg0 bit0=cs_high, bit1=cs_out */
        if (ext->PeriGpio2) {
            dw_gpio_set_out(ext->PeriGpio2, 18u, 0); /* GPIO_163 CLK */
            dw_gpio_set_out(ext->PeriGpio2, 19u, 0); /* GPIO_164 MOSI */
            dw_gpio_set_in (ext->PeriGpio2, 20u);    /* GPIO_165 MISO */
            if (req->arg0 & 2u)
                dw_gpio_set_out(ext->PeriGpio2, 21u, (req->arg0 & 1u) ? 1 : 0);
            else
                dw_gpio_set_in(ext->PeriGpio2, 21u);
            req->extra0 = ((uint64_t)ext->PeriGpio2[DW_GPIO_DDR / 4u] << 32) |
                           (uint64_t)ext->PeriGpio2[DW_GPIO_EXT / 4u];
        }
    } else {
        rc = -1;
    }

    if (ext->LpisGpio0) req->irq_level = dw_gpio_read(ext->LpisGpio0, FP_IRQ_PIN);
    if (ext->PeriGpio2) req->rst_level = dw_gpio_read(ext->PeriGpio2, FP_RST_BIT);
    req->status = rc;
    return rc;
}

/* ---------- FF-A Memory Share / Lend / Reclaim ---------- */

#pragma pack(push, 1)
typedef struct {
    uint16_t receiver;
    uint8_t  attrs;
    uint8_t  flags;
    uint32_t composite_off;
    uint64_t reserved;
} FFA_MEM_REGION_ATTR;

typedef struct {
    uint16_t sender_id;
    uint8_t  attributes;
    uint8_t  reserved_0;
    uint32_t flags;
    uint64_t handle;
    uint64_t tag;
    uint32_t reserved_1;
    uint32_t ep_count;
} FFA_MEM_REGION_HDR;

typedef struct {
    uint32_t total_page_count;
    uint32_t addr_range_count;
    uint64_t reserved;
} FFA_COMPOSITE_HDR;

typedef struct {
    uint64_t address;
    uint32_t page_count;
    uint32_t reserved;
} FFA_ADDR_RANGE;
#pragma pack(pop)

/* Helper: issue memory SMC and handle FFA_MEM_OP_PAUSE_32 -> FFA_MEM_OP_RESUME_32 loop */
static void tee_ffa_mem_smc(O1TEE_EXT *ext, uint64_t a0, uint64_t a1, uint64_t a2,
                            uint64_t a3, uint64_t a4, uint64_t out[8])
{
    tee_smc_cpu(ext->MiteeCpu, a0, a1, a2, a3, a4, 0, 0, 0, out);
    for (unsigned p = 0; p < 1024u && (uint32_t)out[0] == (uint32_t)FFA_MEM_OP_PAUSE_32; ++p) {
        uint64_t hlo = out[1], hhi = out[2];
        tee_smc_cpu(ext->MiteeCpu, FFA_MEM_OP_RESUME_32, hlo, hhi, 0, 0, 0, 0, 0, out);
    }
}

/*
 * Shares or lends a list of physically contiguous chunks with SP 0x8003 via TX buffer,
 * supporting multi-fragment FFA_MEM_FRAG_TX_32 and FFA_MEM_OP_PAUSE/RESUME.
 */
static int tee_ffa_mem_op_chunks(O1TEE_EXT *ext, uint64_t ffa_fid,
                                 const O1TEE_PHYS_CHUNK *chunks, uint32_t chunk_count,
                                 uint64_t *handle_out)
{
    if (!ext->TxVa || !chunks || chunk_count == 0u) return -1;

    uint32_t total_pages = 0u;
    for (uint32_t i = 0; i < chunk_count; ++i) total_pages += chunks[i].pages;
    if (total_pages == 0u) return -1;

    uint32_t total_len = 0x30u + 16u + chunk_count * 16u;
    uint32_t frag_off = 0u;
    uint64_t handle = 0ULL;
    int first = 1;
    int rc = 0;

    tee_ffa_lock(ext);

    k_memzero(ext->TxVa, 4096u);
    FFA_MEM_REGION_HDR *hdr = (FFA_MEM_REGION_HDR *)ext->TxVa;
    hdr->sender_id  = ext->HostId;
    hdr->attributes = (ffa_fid == FFA_MEM_LEND_32) ? 0x00u : 0x2Fu; /* Normal WB-RA-WA Inner Shareable */
    hdr->flags      = 0u;
    hdr->handle     = 0ULL;
    hdr->tag        = 0ULL;
    hdr->ep_count   = 1u;

    FFA_MEM_REGION_ATTR *ep = (FFA_MEM_REGION_ATTR *)(ext->TxVa + 0x20u);
    ep->receiver      = ext->MiteeSpId;
    ep->attrs         = 0x02u; /* RW */
    ep->flags         = 0u;
    ep->composite_off = 0x30u;
    ep->reserved      = 0ULL;

    FFA_COMPOSITE_HDR *comp = (FFA_COMPOSITE_HDR *)(ext->TxVa + 0x30u);
    comp->total_page_count = total_pages;
    comp->addr_range_count = chunk_count;
    comp->reserved         = 0ULL;

    frag_off = 0x40u;

    for (uint32_t idx = 0u; idx < chunk_count; ++idx) {
        if (frag_off + 16u > 4096u) {
            uint64_t out[8];
            __asm__ volatile("dsb sy" ::: "memory");
            if (first) {
                tee_ffa_mem_smc(ext, ffa_fid, total_len, frag_off, 0, 0, out);
                first = 0;
                if ((uint32_t)out[0] == (uint32_t)FFA_MEM_FRAG_RX_32) {
                    handle = (out[1] & 0xFFFFFFFFULL) | ((out[2] & 0xFFFFFFFFULL) << 32);
                } else {
                    rc = ((uint32_t)out[0] == (uint32_t)FFA_ERROR_32) ? (int)(int32_t)out[2] : -201;
                    break;
                }
        } else {
            tee_ffa_mem_smc(ext, FFA_MEM_FRAG_TX_32,
                            handle & 0xFFFFFFFFULL, (handle >> 32) & 0xFFFFFFFFULL,
                            frag_off, 0ULL, out);
            if ((uint32_t)out[0] != (uint32_t)FFA_MEM_FRAG_RX_32) {
                rc = ((uint32_t)out[0] == (uint32_t)FFA_ERROR_32) ? (int)(int32_t)out[2] : -202;
                break;
            }
        }
            frag_off = 0u;
        }

        FFA_ADDR_RANGE *ar = (FFA_ADDR_RANGE *)(ext->TxVa + frag_off);
        ar->address    = chunks[idx].pa;
        ar->page_count = chunks[idx].pages;
        ar->reserved   = 0u;
        frag_off += 16u;
    }

    if (rc == 0) {
        uint64_t out[8];
        __asm__ volatile("dsb sy" ::: "memory");
        if (first) {
            tee_ffa_mem_smc(ext, ffa_fid, total_len, frag_off, 0, 0, out);
        } else {
            tee_ffa_mem_smc(ext, FFA_MEM_FRAG_TX_32,
                            handle & 0xFFFFFFFFULL, (handle >> 32) & 0xFFFFFFFFULL,
                            frag_off, 0ULL, out);
        }
        if ((uint32_t)out[0] == (uint32_t)FFA_SUCCESS_32 || out[0] == FFA_SUCCESS_64) {
            if (first)
                handle = (out[2] & 0xFFFFFFFFULL) | ((out[3] & 0xFFFFFFFFULL) << 32);
        } else {
            rc = ((uint32_t)out[0] == (uint32_t)FFA_ERROR_32) ? (int)(int32_t)out[2] : -203;
        }
    }

    tee_ffa_unlock(ext);
    if (rc == 0 && handle_out) *handle_out = handle;
    return rc;
}

static int tee_ffa_mem_reclaim(O1TEE_EXT *ext, uint64_t handle)
{
    uint64_t out[8];
    tee_ffa_lock(ext);
    tee_smc_cpu(ext->MiteeCpu, FFA_MEM_RECLAIM_32,
                handle & 0xFFFFFFFFULL, (handle >> 32) & 0xFFFFFFFFULL,
                0, 0, 0, 0, 0, out);
    tee_ffa_unlock(ext);
    if ((uint32_t)out[0] == (uint32_t)FFA_SUCCESS_32 || out[0] == FFA_SUCCESS_64)
        return 0;
    return ((uint32_t)out[0] == (uint32_t)FFA_ERROR_32) ? (int)(int32_t)out[2] : -204;
}

/* ---------- Probe MiTEE SP 0x8003 + 0x0A SHM + 0x0C MQ ---------- */

static int tee_probe(O1TEE_EXT *ext, O1TEE_PROBE_DATA *p)
{
    uint64_t out[8];
    uint32_t cpu = (p->cpu_index < 10u) ? p->cpu_index : 2u;

    if (ext->Probed && !(p->flags & 1u)) {
        p->ffa_version    = ext->FfaVersion;
        p->host_id        = ext->HostId;
        p->mitee_sp_id    = ext->MiteeSpId;
        p->probe_stage    = 6u;
        p->probe_err      = 0;
        p->shm_pa         = ext->ShmPa;
        p->shm_size       = ext->ShmSize;
        p->shm_cache_attr = ext->ShmCacheAttr;
        p->mq_pa          = ext->MqPa;
        p->tx_pa          = ext->TxPa;
        p->rx_pa          = ext->RxPa;
        return 0;
    }

    ext->MiteeCpu = cpu;
    p->probe_stage = 0u;
    p->probe_err   = 0;

    /* Stage 1: FFA_VERSION & FFA_ID_GET */
    tee_ffa_lock(ext);
    tee_smc_cpu(cpu, FFA_VERSION_32, 0x00010001ULL, 0, 0, 0, 0, 0, 0, out);
    ext->FfaVersion = (uint32_t)out[0];
    if ((int32_t)ext->FfaVersion < 0) {
        tee_ffa_unlock(ext);
        p->probe_stage = 1u;
        p->probe_err = (int32_t)ext->FfaVersion;
        return p->probe_err;
    }

    tee_smc_cpu(cpu, FFA_ID_GET_32, 0, 0, 0, 0, 0, 0, 0, out);
    if ((uint32_t)out[0] != (uint32_t)FFA_SUCCESS_32) {
        tee_ffa_unlock(ext);
        p->probe_stage = 2u;
        p->probe_err = (int32_t)out[2];
        return p->probe_err;
    }
    ext->HostId = (uint16_t)(out[2] & 0xFFFFu);
    tee_ffa_unlock(ext);

    /* Stage 2: Allocate & map 4 KiB TX / RX buffers (MmCached) */
    if (!ext->TxVa) {
        ext->TxVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
            4096u, 0LL, 0xFFFFFFFFFFFFLL, 0LL, MM_CACHED);
        ext->RxVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
            4096u, 0LL, 0xFFFFFFFFFFFFLL, 0LL, MM_CACHED);
        if (!ext->TxVa || !ext->RxVa) {
            p->probe_stage = 3u;
            p->probe_err = -12;
            return -12;
        }
        k_memzero(ext->TxVa, 4096u);
        k_memzero(ext->RxVa, 4096u);
        ext->TxPa = (uint64_t)MmGetPhysicalAddress(ext->TxVa);
        ext->RxPa = (uint64_t)MmGetPhysicalAddress(ext->RxVa);

        tee_ffa_lock(ext);
        /* Try unmap first in case UEFI/prior driver left one mapped */
        tee_smc_cpu(cpu, FFA_RXTX_UNMAP_32, ((uint64_t)ext->HostId << 16), 0, 0, 0, 0, 0, 0, out);
        tee_smc_cpu(cpu, FFA_RXTX_MAP_64, ext->TxPa, ext->RxPa, 1ULL, 0, 0, 0, 0, out);
        tee_ffa_unlock(ext);
        if ((uint32_t)out[0] != (uint32_t)FFA_SUCCESS_32 && out[0] != FFA_SUCCESS_64) {
            tee_log_str(ext, "RXTX_MAP failed x0="); tee_log_hex(ext, out[0], 8);
            tee_log_str(ext, " err="); tee_log_dec(ext, (int32_t)out[2]); tee_log_str(ext, "\r\n");
            p->probe_stage = 3u;
            p->probe_err = (int32_t)out[2];
            return p->probe_err;
        }
    }

    /* Stage 3: Discover MiTEE SP 0x8003 via FFA_PARTITION_INFO_GET */
    ext->MiteeSpId = FFA_MITEE_ID;
    tee_ffa_lock(ext);
    /* MiTEE UUID 06bb3aea-7b38-4dad-a70f-f59986572611 in FF-A 4x32-bit LE words */
    tee_smc_cpu(cpu, FFA_PARTITION_INFO_GET_32, 0, 0, 0, 0, 0, 0, 0, out);
    if ((uint32_t)out[0] == (uint32_t)FFA_SUCCESS_32) {
        uint32_t cnt = (uint32_t)out[2];
        uint32_t desc_sz = (out[3] >= 8u) ? (uint32_t)out[3] : 8u;
        tee_log_str(ext, "SPs count="); tee_log_dec(ext, cnt);
        tee_log_str(ext, " dsz="); tee_log_dec(ext, desc_sz);
        for (uint32_t i = 0; i < cnt && (i + 1u) * desc_sz <= 4096u; ++i) {
            uint16_t sp = *(const uint16_t *)(ext->RxVa + i * desc_sz);
            tee_log_str(ext, " 0x"); tee_log_hex(ext, sp, 4);
        }
        tee_log_str(ext, "\r\n");
        tee_smc_cpu(cpu, FFA_RX_RELEASE_32, 0, 0, 0, 0, 0, 0, 0, out);
    }
    tee_ffa_unlock(ext);

    /* Stage 4: MiTEE 0x0A -> Get static 4 MiB SHM PA/size/cache */
    uint64_t d[5] = { MITEE_CMD_GET_SHM, 0, 0, 0, 0 };
    uint64_t raw_x0 = 0;
    int rc = tee_ffa_direct_req(ext, cpu, ext->MiteeSpId, d, &raw_x0);
    if (rc != 0) {
        tee_log_str(ext, "MITEE 0x0A failed rc="); tee_log_dec(ext, rc);
        tee_log_str(ext, " x0="); tee_log_hex(ext, raw_x0, 8); tee_log_str(ext, "\r\n");
        p->probe_stage = 4u;
        p->probe_err = rc;
        return rc;
    }
    ext->ShmPa        = d[0];
    ext->ShmSize      = d[1];
    ext->ShmCacheAttr = d[2];

    if (!ext->ShmVa && ext->ShmPa && ext->ShmSize) {
        ext->ShmVa = (uint8_t *)MmMapIoSpace((LONGLONG)ext->ShmPa, (size_t)ext->ShmSize,
                                             ext->ShmCacheAttr ? MM_CACHED : MM_NON_CACHED);
        if (!ext->ShmVa) {
            p->probe_stage = 4u;
            p->probe_err = -14;
            return -14;
        }
    }

    /* Stage 5: Allocate & register 12 KiB MiTEE Message Queue (0x0C) */
    if (!ext->MqVa) {
        ext->MqVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
            MITEE_MQ_SIZE, 0LL, 0xFFFFFFFFFFFFLL, 0LL, MM_CACHED);
        if (!ext->MqVa) {
            p->probe_stage = 5u;
            p->probe_err = -15;
            return -15;
        }
        k_memzero(ext->MqVa, MITEE_MQ_SIZE);
        /* Verified from mitee.s mitee_msg_queue_init (0x6694..0x66b0) & mitee_worker_fn (0x6d44..0x6e5c):
         *   RX (TEE -> REE) = header +0x0000, slots +0x1000
         *   TX (REE -> TEE) = header +0x0800, slots +0x2000
         */
        MITEE_RING_HDR *rxh = (MITEE_RING_HDR *)(ext->MqVa + 0x0000u);
        MITEE_RING_HDR *txh = (MITEE_RING_HDR *)(ext->MqVa + 0x0800u);
        rxh->head = 0ULL; rxh->tail = 0ULL; rxh->cap = MITEE_MQ_CAP;
        txh->head = 0ULL; txh->tail = 0ULL; txh->cap = MITEE_MQ_CAP;
        __asm__ volatile("dsb sy" ::: "memory");

        ext->MqPa = (uint64_t)MmGetPhysicalAddress(ext->MqVa);
        uint64_t mqd[5] = { MITEE_CMD_REG_MQ, ext->MqPa, MITEE_MQ_SIZE, 0, 0 };
        rc = tee_ffa_direct_req(ext, cpu, ext->MiteeSpId, mqd, &raw_x0);
        if (rc != 0) {
            tee_log_str(ext, "MITEE 0x0C failed rc="); tee_log_dec(ext, rc);
            tee_log_str(ext, " x0="); tee_log_hex(ext, raw_x0, 8); tee_log_str(ext, "\r\n");
            p->probe_stage = 5u;
            p->probe_err = rc;
            return rc;
        }
        tee_log_str(ext, "MITEE 0x0C ok d0="); tee_log_hex(ext, mqd[0], 8); tee_log_str(ext, "\r\n");
    }

    ext->Probed = 1u;
    p->ffa_version    = ext->FfaVersion;
    p->host_id        = ext->HostId;
    p->mitee_sp_id    = ext->MiteeSpId;
    p->probe_stage    = 6u;
    p->probe_err      = 0;
    p->shm_pa         = ext->ShmPa;
    p->shm_size       = ext->ShmSize;
    p->shm_cache_attr = ext->ShmCacheAttr;
    p->mq_pa          = ext->MqPa;
    p->tx_pa          = ext->TxPa;
    p->rx_pa          = ext->RxPa;

    tee_log_str(ext, "PROBE OK ver="); tee_log_hex(ext, ext->FfaVersion, 8);
    tee_log_str(ext, " shm="); tee_log_hex(ext, ext->ShmPa, 8);
    tee_log_str(ext, "/"); tee_log_hex(ext, ext->ShmSize, 8);
    tee_log_str(ext, " mq="); tee_log_hex(ext, ext->MqPa, 12);
    tee_log_str(ext, "\r\n");
    return 0;
}

/* ---------- SHM Pool Management ---------- */

static int tee_shm_alloc(O1TEE_EXT *ext, uint32_t kind, uint32_t size, O1TEE_SHM_ALLOC_DATA *out)
{
    if (!ext->Probed || size == 0u) return -1;

    uint32_t slot = 0u;
    for (uint32_t i = 0; i < O1TEE_MAX_SHM; ++i) {
        if (!ext->Shm[i].in_use) { slot = i + 1u; break; }
    }
    if (slot == 0u) return -2;

    O1TEE_SHM_ENTRY *e = &ext->Shm[slot - 1u];
    k_memzero(e, sizeof(*e));

    if (kind == O1TEE_SHM_STATIC) {
        uint32_t asz = (size + 4095u) & ~4095u;
        uint32_t need_pages = asz >> 12;
        uint32_t max_pages = (uint32_t)(ext->ShmSize >> 12);
        if (max_pages > 1024u) max_pages = 1024u;
        if (need_pages == 0u || need_pages > max_pages) return -3;

        /* Reserve page 0 ([0xA0A00000, 0xA0A01000)) for priv_mgr matching Linux mitee.ko init_module
         * (0x3b0..0x3e0); dmabuf/tee_shm_alloc starts at page 1 (+0x1000). */
        uint32_t run_start = 1u, run_len = 0u, found = 0u;
        for (uint32_t pg = 1u; pg < max_pages; ++pg) {
            int used = (ext->StaticBitmap[pg >> 6] & (1ULL << (pg & 63u))) != 0ULL;
            if (!used) {
                if (run_len == 0u) run_start = pg;
                run_len++;
                if (run_len == need_pages) { found = 1u; break; }
            } else {
                run_len = 0u;
            }
        }
        if (!found) return -3;
        for (uint32_t pg = run_start; pg < run_start + need_pages; ++pg) {
            ext->StaticBitmap[pg >> 6] |= (1ULL << (pg & 63u));
        }

        uint32_t off = run_start << 12;
        e->in_use     = 1u;
        e->kind       = O1TEE_SHM_STATIC;
        e->size       = size;
        e->alloc_size = asz;
        e->static_off = off;
        e->page_count = need_pages;
        e->va         = ext->ShmVa + off;
        e->pa         = ext->ShmPa + off;
        e->cookie     = 0x53540000ULL | (uint64_t)slot;
        k_memzero(e->va, asz);
        tee_dcache_civac_range(e->va, asz);

        out->shm_id       = slot;
        out->status       = 0;
        out->pa_or_handle = e->pa;
        out->cookie       = e->cookie;
        return 0;
    } else if (kind == O1TEE_SHM_FFA) {
        uint32_t asz = (size + 4095u) & ~4095u;
        uint32_t pages = asz >> 12;
        uint32_t nchunks = tee_alloc_phys_chunks(e->chunks, O1TEE_MAX_CHUNKS, pages, MM_CACHED, 1);
        if (nchunks == 0u) return -4;
        uint64_t handle = 0ULL;
        int rc = tee_ffa_mem_op_chunks(ext, FFA_MEM_SHARE_32, e->chunks, nchunks, &handle);
        if (rc != 0) {
            for (uint32_t i = 0; i < nchunks; ++i) MmFreeContiguousMemory(e->chunks[i].va);
            k_memzero(e, sizeof(*e));
            tee_log_str(ext, "FFA_MEM_SHARE failed rc="); tee_log_dec(ext, rc);
            tee_log_str(ext, " pages="); tee_log_dec(ext, pages);
            tee_log_str(ext, " ch="); tee_log_dec(ext, nchunks); tee_log_str(ext, "\r\n");
            return rc;
        }
        e->in_use      = 1u;
        e->kind        = O1TEE_SHM_FFA;
        e->size        = size;
        e->alloc_size  = asz;
        e->page_count  = pages;
        e->chunk_count = nchunks;
        e->va          = e->chunks[0].va;
        e->ffa_handle  = handle;
        e->cookie      = handle;

        out->shm_id       = slot;
        out->status       = 0;
        out->pa_or_handle = handle;
        out->cookie       = handle;
        tee_log_str(ext, "FFA_MEM_SHARE ok id="); tee_log_dec(ext, slot);
        tee_log_str(ext, " pages="); tee_log_dec(ext, pages);
        tee_log_str(ext, " ch="); tee_log_dec(ext, nchunks);
        tee_log_str(ext, " h="); tee_log_hex(ext, handle, 16); tee_log_str(ext, "\r\n");
        return 0;
    }
    return -6;
}

static int tee_shm_free_by_id(O1TEE_EXT *ext, uint32_t shm_id)
{
    if (shm_id == 0u || shm_id > O1TEE_MAX_SHM) return -1;
    O1TEE_SHM_ENTRY *e = &ext->Shm[shm_id - 1u];
    if (!e->in_use) return 0;

    if (e->kind == O1TEE_SHM_STATIC) {
        uint32_t start_pg = e->static_off >> 12;
        for (uint32_t pg = start_pg; pg < start_pg + e->page_count && pg < 1024u; ++pg) {
            ext->StaticBitmap[pg >> 6] &= ~(1ULL << (pg & 63u));
        }
    } else if (e->kind == O1TEE_SHM_FFA) {
        int rc = tee_ffa_mem_reclaim(ext, e->ffa_handle);
        if (rc != 0) {
            tee_log_str(ext, "FFA_MEM_RECLAIM warn id="); tee_log_dec(ext, shm_id);
            tee_log_str(ext, " rc="); tee_log_dec(ext, rc); tee_log_str(ext, "\r\n");
        } else {
            for (uint32_t k = 0; k < e->chunk_count; ++k) {
                if (e->chunks[k].va) MmFreeContiguousMemory(e->chunks[k].va);
            }
        }
    }
    k_memzero(e, sizeof(*e));
    return 0;
}

static int tee_shm_free_by_cookie(O1TEE_EXT *ext, uint64_t cookie)
{
    for (uint32_t i = 0; i < O1TEE_MAX_SHM; ++i) {
        if (ext->Shm[i].in_use && ext->Shm[i].cookie == cookie) {
            return tee_shm_free_by_id(ext, i + 1u);
        }
    }
    return -1;
}

/* ---------- MiTEE Dynamic Memory (RPC 0x5A subcmd 4/5 via FFA_MEM_LEND) ---------- */

static uint32_t tee_handle_rpc_callback_0x5a(O1TEE_EXT *ext, O1TEE_MSG_ARG *arg)
{
    /* param[0].a = subcmd (4=alloc, 5=free), param[0].b = flags/0, param[0].c = size or handle */
    uint32_t subcmd = (uint32_t)arg->params[0].a;
    uint32_t flags  = (uint32_t)arg->params[0].b;
    uint64_t val    = arg->params[0].c;

    tee_log_str(ext, "RPC 0x5A sub="); tee_log_dec(ext, subcmd);
    tee_log_str(ext, " flg="); tee_log_dec(ext, flags);
    tee_log_str(ext, " val="); tee_log_hex(ext, val, 16); tee_log_str(ext, "\r\n");

    if (subcmd == 4u && flags == 0u) {
        uint32_t asz = ((uint32_t)val + 4095u) & ~4095u;
        uint32_t pages_want = asz >> 12;
        uint32_t slot = O1TEE_MAX_DYNMEM;
        for (uint32_t i = 0; i < O1TEE_MAX_DYNMEM; ++i) {
            if (!ext->DynMem[i].in_use) { slot = i; break; }
        }
        if (slot == O1TEE_MAX_DYNMEM || pages_want == 0u) return 0xFFFF000Cu; /* OUT_OF_MEMORY */

        /* Allocate standalone MM_NON_CACHED contiguous chunks + dc civac BEFORE FFA_MEM_LEND_32
         * so NS CPU has ZERO dirty/speculative cache lines pointing at Secure-Only TZASC DRAM! */
        O1TEE_DYNMEM_ENTRY *dm = &ext->DynMem[slot];
        k_memzero(dm, sizeof(*dm));
        uint32_t nchunks = tee_alloc_phys_chunks(dm->chunks, O1TEE_MAX_CHUNKS, pages_want, MM_NON_CACHED, 0);
        if (nchunks == 0u) {
            tee_log_str(ext, "DYNMEM alloc OOM want="); tee_log_dec(ext, asz); tee_log_str(ext, "\r\n");
            tee_trace_flush(ext);
            return 0xFFFF000Cu;
        }
        for (uint32_t i = 0; i < nchunks; ++i) {
            tee_dcache_civac_range(dm->chunks[i].va, (size_t)dm->chunks[i].pages << 12);
        }

        tee_log_str(ext, "FFA_MEM_LEND start sz="); tee_log_dec(ext, asz);
        tee_log_str(ext, " ch="); tee_log_dec(ext, nchunks);
        tee_log_str(ext, " pa0=0x"); tee_log_hex(ext, dm->chunks[0].pa, 12); tee_log_str(ext, "\r\n");
        tee_trace_flush(ext);

        uint64_t handle = 0ULL;
        int rc = tee_ffa_mem_op_chunks(ext, FFA_MEM_LEND_32, dm->chunks, nchunks, &handle);
        if (rc != 0) {
            for (uint32_t i = 0; i < nchunks; ++i) MmFreeContiguousMemory(dm->chunks[i].va);
            k_memzero(dm, sizeof(*dm));
            tee_log_str(ext, "FFA_MEM_LEND failed rc="); tee_log_dec(ext, rc);
            tee_log_str(ext, " chunks="); tee_log_dec(ext, nchunks); tee_log_str(ext, "\r\n");
            tee_trace_flush(ext);
            return 0xFFFF000Cu;
        }
        dm->in_use      = 1u;
        dm->size        = asz;
        dm->chunk_count = nchunks;
        dm->ffa_handle  = handle;
        arg->params[0].a = handle;
        arg->params[0].b = (uint64_t)asz;
        tee_log_str(ext, "FFA_MEM_LEND ok sz="); tee_log_dec(ext, asz);
        tee_log_str(ext, " chunks="); tee_log_dec(ext, nchunks);
        tee_log_str(ext, " h="); tee_log_hex(ext, handle, 16); tee_log_str(ext, "\r\n");
        tee_trace_flush(ext);
        return 0u;
    } else if (subcmd == 5u && flags == 0u) {
        for (uint32_t i = 0; i < O1TEE_MAX_DYNMEM; ++i) {
            if (ext->DynMem[i].in_use && ext->DynMem[i].ffa_handle == val) {
                int rc = tee_ffa_mem_reclaim(ext, val);
                if (rc == 0) {
                    for (uint32_t k = 0; k < ext->DynMem[i].chunk_count; ++k) {
                        if (ext->DynMem[i].chunks[k].va)
                            MmFreeContiguousMemory(ext->DynMem[i].chunks[k].va);
                    }
                    k_memzero(&ext->DynMem[i], sizeof(ext->DynMem[i]));
                }
                return (rc == 0) ? 0u : 0xFFFF0006u;
            }
        }
        return 0xFFFF0006u;
    }
    return 0xFFFF000Au; /* NOT_SUPPORTED */
}

/* ---------- MiTEE Message Queue Yielding Call Engine ---------- */

static int tee_mq_tx_push(O1TEE_EXT *ext, uint32_t task_id, uint32_t msg_type, const O1TEE_MSG_ARG *arg)
{
    /* TX (REE -> TEE): header +0x0800, slots +0x2000 */
    MITEE_RING_HDR *txh = (MITEE_RING_HDR *)(ext->MqVa + 0x0800u);
    uint64_t head = txh->head;
    uint64_t tail = txh->tail;
    uint64_t cap  = txh->cap ? txh->cap : MITEE_MQ_CAP;
    uint64_t next = (head + 1ULL) % cap;
    if (next == tail) return -301; /* TX full */

    uint8_t *slot_ptr = ext->MqVa + 0x2000u + (size_t)(head * MITEE_MQ_SLOT_SZ);
    k_memzero(slot_ptr, MITEE_MQ_SLOT_SZ);
    MITEE_MQ_SLOT *s = (MITEE_MQ_SLOT *)slot_ptr;
    s->magic    = MITEE_MQ_MAGIC;
    s->version  = MITEE_MQ_VER;
    s->reserved = 0u;
    s->task_id  = task_id;
    s->msg_type = msg_type;
    k_memcpy(&s->arg, arg, sizeof(O1TEE_MSG_ARG));
    /* Mirror mitee_worker_fn (mitee.s 0x71f0..0x720c): store Unix tv_sec at slot+0xF4 */
    LONGLONG ft = 0;
    KeQuerySystemTimePrecise(&ft);
    uint64_t tv_sec = (ft > 116444736000000000LL) ? (uint64_t)(ft - 116444736000000000LL) / 10000000ULL : 0ULL;
    *(uint64_t *)(slot_ptr + 0xF4u) = tv_sec;
    *(uint32_t *)(slot_ptr + 0xFCu) = 0u;

    __asm__ volatile("dsb st" ::: "memory");
    __asm__ volatile("stlr %0, [%1]" :: "r"(next), "r"(&txh->head) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

static int tee_mq_rx_pop(O1TEE_EXT *ext, MITEE_MQ_SLOT *out_slot)
{
    /* RX (TEE -> REE): header +0x0000, slots +0x1000 */
    MITEE_RING_HDR *rxh = (MITEE_RING_HDR *)(ext->MqVa + 0x0000u);
    uint64_t head, tail;
    __asm__ volatile("ldar %0, [%1]" : "=r"(head) : "r"(&rxh->head) : "memory");
    tail = rxh->tail;
    if (tail == head) return -302; /* RX empty */

    uint64_t cap = rxh->cap ? rxh->cap : MITEE_MQ_CAP;
    uint8_t *slot_ptr = ext->MqVa + 0x1000u + (size_t)(tail * MITEE_MQ_SLOT_SZ);
    k_memcpy(out_slot, slot_ptr, sizeof(MITEE_MQ_SLOT));
    k_memzero(slot_ptr, MITEE_MQ_SLOT_SZ);

    uint64_t next = (tail + 1ULL) % cap;
    __asm__ volatile("dsb sy" ::: "memory");
    __asm__ volatile("stlr %0, [%1]" :: "r"(next), "r"(&rxh->tail) : "memory");
    return 0;
}

/*
 * Pumps MiTEE until either:
 *   - call finishes (returns O1TEE_CALL_DONE),
 *   - an RPC needs userspace supplicant (returns O1TEE_CALL_RPC_PENDING), or
 *   - transport error (returns O1TEE_CALL_ERROR).
 * Kernel-handled RPCs (GET_TIME=3, SUSPEND=5, SHM_ALLOC=6, SHM_FREE=7, CALLBACK=0x5A)
 * are serviced inline automatically!
 */
static void tee_call_pump(O1TEE_EXT *ext, uint32_t msg_type, O1TEE_CALL_DATA *cd, uint32_t max_resume)
{
    if (!ext->Probed || !ext->MqVa) {
        cd->state = O1TEE_CALL_ERROR;
        cd->err   = -1;
        return;
    }

    uint32_t cur_msg_type = msg_type;
    O1TEE_MSG_ARG cur_arg;
    k_memcpy(&cur_arg, &cd->arg, sizeof(cur_arg));

    for (unsigned iter = 0; iter < 512u; ++iter) {
        if (iter < 48u) {
            tee_log_str(ext, "TX#"); tee_log_dec(ext, ext->ActiveRpcCount);
            tee_log_str(ext, " t="); tee_log_dec(ext, cur_msg_type);
            tee_log_str(ext, " cmd="); tee_log_dec(ext, cur_arg.cmd);
            tee_log_str(ext, " ret=0x"); tee_log_hex(ext, cur_arg.ret, 8);
            tee_log_str(ext, " np="); tee_log_dec(ext, cur_arg.num_params);
            tee_log_str(ext, "\r\n");
            tee_trace_flush(ext);
        }
        int rc = tee_mq_tx_push(ext, ext->ActiveTaskId, cur_msg_type, &cur_arg);
        if (rc != 0) {
            cd->state = O1TEE_CALL_ERROR;
            cd->err   = rc;
            ext->CallActive = 0u;
            return;
        }

        uint64_t d[5] = { MITEE_CMD_CALL_STD, 0, 0, 0, 0 };
        uint64_t raw_x0 = 0;
        rc = tee_ffa_direct_req(ext, ext->MiteeCpu, ext->MiteeSpId, d, &raw_x0);
        if (rc != 0) {
            tee_log_str(ext, "CALL_STD err="); tee_log_dec(ext, rc);
            tee_log_str(ext, " x0="); tee_log_hex(ext, raw_x0, 8); tee_log_str(ext, "\r\n");
            tee_trace_flush(ext);
            cd->state = O1TEE_CALL_ERROR;
            cd->err   = rc;
            ext->CallActive = 0u;
            return;
        }

        if (iter < 16u || d[0] == 2ULL) {
            MITEE_RING_HDR *rxh = (MITEE_RING_HDR *)(ext->MqVa + 0x0000u);
            MITEE_RING_HDR *txh = (MITEE_RING_HDR *)(ext->MqVa + 0x0800u);
            tee_log_str(ext, "STD_RET x0=0x"); tee_log_hex(ext, raw_x0, 8);
            tee_log_str(ext, " d0=0x"); tee_log_hex(ext, d[0], 16);
            tee_log_str(ext, " d1=0x"); tee_log_hex(ext, d[1], 16);
            tee_log_str(ext, " d2=0x"); tee_log_hex(ext, d[2], 16);
            tee_log_str(ext, " tx="); tee_log_dec(ext, (int64_t)txh->head);
            tee_log_str(ext, "/"); tee_log_dec(ext, (int64_t)txh->tail);
            tee_log_str(ext, " rx="); tee_log_dec(ext, (int64_t)rxh->head);
            tee_log_str(ext, "/"); tee_log_dec(ext, (int64_t)rxh->tail);
            tee_log_str(ext, "\r\n");
            tee_trace_flush(ext);
        }

        /* Handle MiTEE thread preemption (d[0] == 2) with wall-clock guard and optional max_resume */
        if (d[0] == 2ULL && max_resume == 0u) {
            tee_log_str(ext, "STOP before CALL_RESUME (max_resume=0)\r\n");
            tee_trace_flush(ext);
            cd->state = O1TEE_CALL_ERROR;
            cd->err   = -112;
            ext->CallActive = 0u;
            return;
        }
        LONGLONG pre_start = 0, pre_now = 0;
        KeQuerySystemTimePrecise(&pre_start);
        for (unsigned pre = 0; pre < max_resume && d[0] == 2ULL; ++pre) {
            if ((pre & 15u) == 15u) {
                KeQuerySystemTimePrecise(&pre_now);
                if (pre_now - pre_start > 50000000LL) { /* 5.0 s guard */
                    tee_log_str(ext, "CALL_RESUME TIMEOUT pre="); tee_log_dec(ext, pre); tee_log_str(ext, "\r\n");
                    tee_trace_flush(ext);
                    cd->state = O1TEE_CALL_ERROR;
                    cd->err   = -111;
                    ext->CallActive = 0u;
                    return;
                }
                k_sleep_ms(1);
            }
            d[0] = MITEE_CMD_CALL_RESUME;
            d[1] = 0; d[2] = 0; d[3] = 0; d[4] = 0;
            rc = tee_ffa_direct_req(ext, ext->MiteeCpu, ext->MiteeSpId, d, &raw_x0);
            if (rc != 0) {
                cd->state = O1TEE_CALL_ERROR;
                cd->err   = rc;
                ext->CallActive = 0u;
                return;
            }
            if (pre < 8u) {
                tee_log_str(ext, "RES#"); tee_log_dec(ext, pre);
                tee_log_str(ext, " d0=0x"); tee_log_hex(ext, d[0], 16);
                tee_log_str(ext, " d1=0x"); tee_log_hex(ext, d[1], 16);
                tee_log_str(ext, "\r\n");
                tee_trace_flush(ext);
            }
        }

        MITEE_MQ_SLOT rx;
        rc = tee_mq_rx_pop(ext, &rx);
        if (rc != 0) {
            tee_log_str(ext, "RX_POP empty d0="); tee_log_hex(ext, d[0], 8); tee_log_str(ext, "\r\n");
            tee_trace_flush(ext);
            cd->state = O1TEE_CALL_ERROR;
            cd->err   = rc;
            ext->CallActive = 0u;
            return;
        }

        if (iter < 48u) {
            tee_log_str(ext, "RX#"); tee_log_dec(ext, ext->ActiveRpcCount);
            tee_log_str(ext, " mt=0x"); tee_log_hex(ext, rx.msg_type, 8);
            tee_log_str(ext, " cmd="); tee_log_dec(ext, rx.arg.cmd);
            tee_log_str(ext, " ret=0x"); tee_log_hex(ext, rx.arg.ret, 8);
            tee_log_str(ext, " np="); tee_log_dec(ext, rx.arg.num_params);
            tee_log_str(ext, "\r\n");
            tee_trace_flush(ext);
        }

        if (rx.msg_type == MITEE_MSG_RESP_DONE) {
            k_memcpy(&cd->arg, &rx.arg, sizeof(O1TEE_MSG_ARG));
            cd->state     = O1TEE_CALL_DONE;
            cd->task_id   = rx.task_id;
            cd->rpc_count = ext->ActiveRpcCount;
            cd->err       = 0;
            ext->CallActive = 0u;
            return;
        }

        if (rx.msg_type != MITEE_MSG_RESP_RPC) {
            tee_log_str(ext, "RX unexpected msg_type="); tee_log_hex(ext, rx.msg_type, 8);
            tee_log_str(ext, "\r\n");
            cd->state = O1TEE_CALL_ERROR;
            cd->err   = -305;
            ext->CallActive = 0u;
            return;
        }

        ext->ActiveRpcCount++;
        k_memcpy(&cur_arg, &rx.arg, sizeof(O1TEE_MSG_ARG));
        cur_msg_type = MITEE_MSG_RPC_RESP;

        /* Check kernel-handled RPCs first (mitee.s 0x6f14 sets ret_origin = 2 TEEC_ORIGIN_COMMS for all RPC responses) */
        cur_arg.ret_origin = 2u;
        if (cur_arg.cmd == OPTEE_MSG_RPC_CMD_GET_TIME) {
            LONGLONG ft = 0;
            KeQuerySystemTimePrecise(&ft);
            /* Convert Windows FILETIME (100ns since 1601) to Unix epoch (1970) */
            uint64_t unix100ns = (uint64_t)(ft - 116444736000000000LL);
            cur_arg.params[0].a = unix100ns / 10000000ULL;
            cur_arg.params[0].b = (unix100ns % 10000000ULL) * 100ULL;
            cur_arg.ret = 0u;
            continue;
        }

        if (cur_arg.cmd == OPTEE_MSG_RPC_CMD_SUSPEND) {
            uint32_t ms = (uint32_t)cur_arg.params[0].a;
            if (ms > 0u && ms < 10000u) k_sleep_ms(ms);
            cur_arg.ret = 0u;
            continue;
        }

        if (cur_arg.cmd == OPTEE_MSG_RPC_CMD_SHM_ALLOC) {
            /* param[0].a = type (0=SUPPL, 1=APPL, 2=KERNEL), param[0].b = size */
            uint64_t stype = cur_arg.params[0].a;
            uint32_t ssize = (uint32_t)cur_arg.params[0].b;
            O1TEE_SHM_ALLOC_DATA ad;
            k_memzero(&ad, sizeof(ad));
            /* mitee.ko always allocates RPC SHM from the 4 MiB static TMEM pool first;
             * only fall back to FFA_MEM_SHARE if larger than static pool capacity. */
            uint32_t kind = O1TEE_SHM_STATIC;
            int arc = tee_shm_alloc(ext, kind, ssize, &ad);
            if (arc != 0 && ssize > 0x100000u) {
                kind = O1TEE_SHM_FFA;
                arc = tee_shm_alloc(ext, kind, ssize, &ad);
            }
            tee_log_str(ext, "RPC SHM_ALLOC t="); tee_log_dec(ext, (int64_t)stype);
            tee_log_str(ext, " sz="); tee_log_dec(ext, ssize);
            tee_log_str(ext, " k="); tee_log_dec(ext, kind);
            tee_log_str(ext, " rc="); tee_log_dec(ext, arc); tee_log_str(ext, "\r\n");
            if (arc == 0) {
                if (kind == O1TEE_SHM_STATIC) {
                    cur_arg.params[0].attr = OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT;
                    cur_arg.params[0].a    = ad.pa_or_handle; /* PA */
                    cur_arg.params[0].b    = (uint64_t)((ssize + 4095u) & ~4095u);
                    cur_arg.params[0].c    = ad.cookie;
                } else {
                    cur_arg.params[0].attr = OPTEE_MSG_ATTR_TYPE_FMEM_OUTPUT;
                    cur_arg.params[0].a    = 0ULL; /* offs=0, page_offs=0 */
                    cur_arg.params[0].b    = (uint64_t)((ssize + 4095u) & ~4095u);
                    cur_arg.params[0].c    = ad.pa_or_handle; /* FFA handle */
                }
                cur_arg.ret = 0u;
            } else {
                cur_arg.ret = 0xFFFF000Cu; /* OUT_OF_MEMORY */
            }
            continue;
        }

        if (cur_arg.cmd == OPTEE_MSG_RPC_CMD_SHM_FREE) {
            uint64_t cookie = cur_arg.params[0].b;
            (void)tee_shm_free_by_cookie(ext, cookie);
            cur_arg.ret = 0u;
            continue;
        }

        if (cur_arg.cmd == OPTEE_MSG_RPC_CMD_CALLBACK) {
            cur_arg.ret = tee_handle_rpc_callback_0x5a(ext, &cur_arg);
            continue;
        }

        /* Otherwise, hand off to userspace supplicant (LOAD_TA=0, RPMB=1, FS=2, etc.) */
        k_memcpy(&cd->arg, &cur_arg, sizeof(O1TEE_MSG_ARG));
        cd->state     = O1TEE_CALL_RPC_PENDING;
        cd->task_id   = ext->ActiveTaskId;
        cd->rpc_count = ext->ActiveRpcCount;
        cd->err       = 0;
        return;
    }

    cd->state = O1TEE_CALL_ERROR;
    cd->err   = -309; /* too many RPC iterations */
    ext->CallActive = 0u;
}

/* ---------- IRP Dispatch ---------- */

static NTSTATUS o1tee_create_close(DEVICE_OBJECT *Dev, IRP *Irp)
{
    (void)Dev;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1tee_ioctl(DEVICE_OBJECT *Dev, IRP *Irp)
{
    O1TEE_EXT *ext = (O1TEE_EXT *)Dev->DeviceExtension;
    IO_STACK_LOCATION *sl = Irp->Tail.Overlay.CurrentStackLocation;
    ULONG code   = sl->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len = sl->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf    = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS st  = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    (void)KeWaitForSingleObject(&ext->IoLock, 0, 0, 0, NULL);

    switch (code) {
    case IOCTL_O1TEE_PROBE: {
        if (in_len < sizeof(O1TEE_PROBE_DATA) || out_len < sizeof(O1TEE_PROBE_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        (void)tee_probe(ext, (O1TEE_PROBE_DATA *)buf);
        info = sizeof(O1TEE_PROBE_DATA);
        break;
    }
    case IOCTL_O1TEE_FP_HW: {
        if (in_len < sizeof(O1TEE_FP_HW_DATA) || out_len < sizeof(O1TEE_FP_HW_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        (void)tee_fp_hw_op(ext, (O1TEE_FP_HW_DATA *)buf);
        info = sizeof(O1TEE_FP_HW_DATA);
        break;
    }
    case IOCTL_O1TEE_SHM_ALLOC: {
        if (in_len < sizeof(O1TEE_SHM_ALLOC_DATA) || out_len < sizeof(O1TEE_SHM_ALLOC_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_SHM_ALLOC_DATA *ad = (O1TEE_SHM_ALLOC_DATA *)buf;
        ad->status = tee_shm_alloc(ext, ad->kind, ad->size, ad);
        info = sizeof(O1TEE_SHM_ALLOC_DATA);
        break;
    }
    case IOCTL_O1TEE_SHM_FREE: {
        if (in_len < sizeof(O1TEE_SHM_FREE_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_SHM_FREE_DATA *fd = (O1TEE_SHM_FREE_DATA *)buf;
        (void)tee_shm_free_by_id(ext, fd->shm_id);
        info = 0;
        break;
    }
    case IOCTL_O1TEE_SHM_WRITE: {
        if (in_len < sizeof(O1TEE_SHM_RW_HDR)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_SHM_RW_HDR *h = (O1TEE_SHM_RW_HDR *)buf;
        if (h->shm_id == 0u || h->shm_id > O1TEE_MAX_SHM || !ext->Shm[h->shm_id - 1u].in_use) {
            h->status = -1;
        } else {
            O1TEE_SHM_ENTRY *e = &ext->Shm[h->shm_id - 1u];
            if (in_len < sizeof(O1TEE_SHM_RW_HDR) + h->length ||
                (uint64_t)h->offset + (uint64_t)h->length > (uint64_t)e->alloc_size) {
                h->status = -2;
            } else {
                const uint8_t *src = (const uint8_t *)buf + sizeof(O1TEE_SHM_RW_HDR);
                if (e->kind == O1TEE_SHM_STATIC) {
                    k_memcpy(e->va + h->offset, src, h->length);
                    tee_dcache_civac_range(e->va + h->offset, h->length);
                } else {
                    uint32_t rem = h->length, pos = h->offset, src_off = 0u;
                    uint32_t cbase = 0u;
                    for (uint32_t ci = 0; ci < e->chunk_count && rem > 0u; ++ci) {
                        uint32_t clen = e->chunks[ci].pages << 12;
                        if (pos < cbase + clen) {
                            uint32_t in_c = pos - cbase;
                            uint32_t take = clen - in_c;
                            if (take > rem) take = rem;
                            k_memcpy(e->chunks[ci].va + in_c, src + src_off, take);
                            tee_dcache_civac_range(e->chunks[ci].va + in_c, take);
                            pos += take; src_off += take; rem -= take;
                        }
                        cbase += clen;
                    }
                }
                __asm__ volatile("dsb sy" ::: "memory");
                h->status = 0;
            }
        }
        if (out_len >= sizeof(O1TEE_SHM_RW_HDR)) info = sizeof(O1TEE_SHM_RW_HDR);
        break;
    }
    case IOCTL_O1TEE_SHM_READ: {
        if (in_len < sizeof(O1TEE_SHM_RW_HDR) || out_len < sizeof(O1TEE_SHM_RW_HDR)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_SHM_RW_HDR *h = (O1TEE_SHM_RW_HDR *)buf;
        if (h->shm_id == 0u || h->shm_id > O1TEE_MAX_SHM || !ext->Shm[h->shm_id - 1u].in_use) {
            h->status = -1;
            info = sizeof(O1TEE_SHM_RW_HDR);
        } else {
            O1TEE_SHM_ENTRY *e = &ext->Shm[h->shm_id - 1u];
            if (out_len < sizeof(O1TEE_SHM_RW_HDR) + h->length ||
                (uint64_t)h->offset + (uint64_t)h->length > (uint64_t)e->alloc_size) {
                h->status = -2;
                info = sizeof(O1TEE_SHM_RW_HDR);
            } else {
                __asm__ volatile("dsb ld" ::: "memory");
                uint8_t *dst = (uint8_t *)buf + sizeof(O1TEE_SHM_RW_HDR);
                if (e->kind == O1TEE_SHM_STATIC) {
                    k_memcpy(dst, e->va + h->offset, h->length);
                } else {
                    uint32_t rem = h->length, pos = h->offset, dst_off = 0u;
                    uint32_t cbase = 0u;
                    for (uint32_t ci = 0; ci < e->chunk_count && rem > 0u; ++ci) {
                        uint32_t clen = e->chunks[ci].pages << 12;
                        if (pos < cbase + clen) {
                            uint32_t in_c = pos - cbase;
                            uint32_t take = clen - in_c;
                            if (take > rem) take = rem;
                            k_memcpy(dst + dst_off, e->chunks[ci].va + in_c, take);
                            pos += take; dst_off += take; rem -= take;
                        }
                        cbase += clen;
                    }
                }
                h->status = 0;
                info = sizeof(O1TEE_SHM_RW_HDR) + h->length;
            }
        }
        break;
    }
    case IOCTL_O1TEE_CALL_START: {
        if (in_len < sizeof(O1TEE_CALL_DATA) || out_len < sizeof(O1TEE_CALL_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_CALL_DATA *cd = (O1TEE_CALL_DATA *)buf;
        uint32_t max_resume = 1024u;
        if ((cd->task_id & 0xFFFF0000u) == 0xDEAD0000u) {
            max_resume = cd->task_id & 0xFFFFu;
        }
        ext->ActiveTaskId   = ++ext->NextTaskId;
        ext->ActiveRpcCount = 0u;
        ext->CallActive     = 1u;
        tee_call_pump(ext, MITEE_MSG_REQ, cd, max_resume);
        info = sizeof(O1TEE_CALL_DATA);
        break;
    }
    case IOCTL_O1TEE_CALL_RESUME: {
        if (in_len < sizeof(O1TEE_CALL_DATA) || out_len < sizeof(O1TEE_CALL_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_CALL_DATA *cd = (O1TEE_CALL_DATA *)buf;
        if (!ext->CallActive) {
            cd->state = O1TEE_CALL_ERROR;
            cd->err   = -310;
        } else {
            tee_call_pump(ext, MITEE_MSG_RPC_RESP, cd, 1024u);
        }
        info = sizeof(O1TEE_CALL_DATA);
        break;
    }
    case IOCTL_O1TEE_RAW_FFA: {
        if (in_len < sizeof(O1TEE_RAW_FFA_DATA) || out_len < sizeof(O1TEE_RAW_FFA_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_RAW_FFA_DATA *rf = (O1TEE_RAW_FFA_DATA *)buf;
        uint16_t sp = rf->sp_id ? (uint16_t)rf->sp_id : FFA_MITEE_ID;
        rf->err = tee_ffa_direct_req(ext, rf->cpu_index, sp, rf->d, &rf->raw_x0);
        info = sizeof(O1TEE_RAW_FFA_DATA);
        break;
    }
    case IOCTL_O1TEE_GET_LOG: {
        ULONG copy = ext->LogLen;
        if (copy > out_len) copy = out_len;
        if (copy > 0u) k_memcpy(buf, ext->LogBuf, copy);
        info = copy;
        break;
    }
    case IOCTL_O1TEE_SHM_FIND: {
        if (in_len < sizeof(O1TEE_SHM_ALLOC_DATA) || out_len < sizeof(O1TEE_SHM_ALLOC_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_SHM_ALLOC_DATA *ad = (O1TEE_SHM_ALLOC_DATA *)buf;
        uint64_t want = ad->cookie;
        uint64_t hint_pa = ad->pa_or_handle;
        ad->shm_id = 0u;
        ad->status = -1;
        for (uint32_t i = 0; i < O1TEE_MAX_SHM; ++i) {
            if (ext->Shm[i].in_use && (ext->Shm[i].cookie == want || ext->Shm[i].ffa_handle == want)) {
                ad->shm_id       = i + 1u;
                ad->kind         = ext->Shm[i].kind;
                ad->size         = ext->Shm[i].size;
                ad->pa_or_handle = (ext->Shm[i].kind == O1TEE_SHM_STATIC) ? ext->Shm[i].pa : ext->Shm[i].ffa_handle;
                ad->status       = 0;
                break;
            }
        }
        /* Resilient fallback: if S-EL1 kept a static-pool TMEM buffer from before driver reload,
         * adopt its PA directly into a tracking slot so SHM_READ/WRITE still works! */
        if (ad->status != 0 && ext->ShmVa && hint_pa >= ext->ShmPa &&
            hint_pa < ext->ShmPa + ext->ShmSize) {
            uint32_t off = (uint32_t)((hint_pa - ext->ShmPa) & ~0xFFFu);
            uint32_t avail = (uint32_t)(ext->ShmSize - off);
            uint32_t adopt_sz = (avail > 0x40000u) ? 0x40000u : avail;
            for (uint32_t i = 0; i < O1TEE_MAX_SHM; ++i) {
                if (!ext->Shm[i].in_use) {
                    O1TEE_SHM_ENTRY *e = &ext->Shm[i];
                    k_memzero(e, sizeof(*e));
                    e->in_use     = 1u;
                    e->kind       = O1TEE_SHM_STATIC;
                    e->size       = adopt_sz;
                    e->alloc_size = adopt_sz;
                    e->static_off = off;
                    e->page_count = adopt_sz >> 12;
                    e->va         = ext->ShmVa + off;
                    e->pa         = ext->ShmPa + off;
                    e->cookie     = want ? want : (0x53540000ULL | (uint64_t)(i + 1u));
                    ad->shm_id       = i + 1u;
                    ad->kind         = O1TEE_SHM_STATIC;
                    ad->size         = adopt_sz;
                    ad->pa_or_handle = e->pa;
                    ad->status       = 0;
                    break;
                }
            }
        }
        info = sizeof(O1TEE_SHM_ALLOC_DATA);
        break;
    }
    case IOCTL_O1TEE_MEMLOG: {
        if (in_len < sizeof(O1TEE_MEMLOG_DATA) || out_len < sizeof(O1TEE_MEMLOG_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_MEMLOG_DATA *ml = (O1TEE_MEMLOG_DATA *)buf;
        uint32_t raw_arg = ml->cpu_index;
        uint32_t from_head = (raw_arg >= 100u);
        uint32_t cpu = ((raw_arg % 100u) < 10u) ? (raw_arg % 100u) : 2u;
        uint64_t req_off = ml->pa;
        uint64_t req_flag = ml->size;
        k_memzero(ml, sizeof(*ml));
        ml->cpu_index = cpu;

        uint64_t d[5] = { MITEE_CMD_GET_MEMLOG, 0, 0, 0, 0 };
        uint64_t raw_x0 = 0;
        int rc = tee_ffa_direct_req(ext, cpu, FFA_MITEE_ID, d, &raw_x0);
        ml->err = rc;
        ml->pa = d[0];
        ml->size = d[1];
        if (rc == 0 && d[0] != 0ULL && d[1] >= 0x1000ULL && d[1] <= 0x200000ULL) {
            uint64_t map_pa  = (d[0] + 0xFFFULL) & ~0xFFFULL;
            uint64_t map_end = (d[0] + d[1]) & ~0xFFFULL;
            if (map_end > map_pa) {
                size_t map_sz = (size_t)(map_end - map_pa);
                uint8_t *va = (uint8_t *)MmMapIoSpace((LONGLONG)map_pa, map_sz, MM_CACHED);
                if (va) {
                    __asm__ volatile("dsb ld" ::: "memory");
                    k_memcpy(ml->hdr, va, sizeof(ml->hdr));
                    /* Collect live memlog tail starting at va + 0x3DB (+0=alloc,+8=put,+16=sz) */
                    uint64_t put_pos = *(const uint64_t *)(va + 8u);
                    uint32_t ring_sz = *(const uint32_t *)(va + 16u);
                    size_t data_base = (map_sz > 0x400u) ? 0x3DBu : 0x40u;
                    if (ring_sz == 0u || data_base + ring_sz > map_sz) {
                        ring_sz = (uint32_t)(map_sz - data_base);
                    }
                    uint32_t n = 0u;
                    if (put_pos > 0ULL && ring_sz > 0u) {
                        uint64_t avail = (put_pos > ring_sz) ? (uint64_t)ring_sz : put_pos;
                        uint64_t base_pos = put_pos - avail;
                        uint64_t start_pos, end_pos;
                        if (req_flag == 1ULL) {
                            start_pos = (req_off < base_pos) ? base_pos : req_off;
                            end_pos = start_pos + 3900ULL;
                            if (end_pos > put_pos) end_pos = put_pos;
                        } else if (from_head) {
                            start_pos = base_pos;
                            end_pos = base_pos + 3900ULL;
                            if (end_pos > put_pos) end_pos = put_pos;
                        } else {
                            uint64_t take = (avail > 3900ULL) ? 3900ULL : avail;
                            start_pos = put_pos - take;
                            end_pos = put_pos;
                        }
                        for (uint64_t pp = start_pos; pp < end_pos && n + 1u < sizeof(ml->text); ++pp) {
                            uint8_t ch = va[data_base + (size_t)(pp % ring_sz)];
                            if ((ch >= 0x20u && ch <= 0x7Eu) || ch == 13u || ch == 10u || ch == 9u) {
                                ml->text[n++] = (char)ch;
                            }
                        }
                    }
                    ml->text[n] = 0;
                    ml->text_len = n;
                    MmUnmapIoSpace(va, map_sz);
                } else {
                    ml->err = -14;
                }
            }
        }
        info = sizeof(O1TEE_MEMLOG_DATA);
        break;
    }
    case IOCTL_O1TEE_FFA_FEATURES: {
        if (in_len < sizeof(O1TEE_FFA_FEAT_DATA) || out_len < sizeof(O1TEE_FFA_FEAT_DATA)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1TEE_FFA_FEAT_DATA *ff = (O1TEE_FFA_FEAT_DATA *)buf;
        uint64_t out[8];
        tee_ffa_lock(ext);
        tee_smc_cpu(0u, FFA_FEATURES_32, (uint64_t)ff->feature_id, (uint64_t)ff->input_props,
                    0, 0, 0, 0, 0, out);
        tee_ffa_unlock(ext);
        ff->out_x0 = out[0];
        ff->out_x2 = out[2];
        ff->out_x3 = out[3];
        info = sizeof(O1TEE_FFA_FEAT_DATA);
        break;
    }
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    (void)KeReleaseMutex(&ext->IoLock, 0);

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static void o1tee_unload(DRIVER_OBJECT *Drv)
{
    UNICODE_STRING dos_name;
    RtlInitUnicodeString(&dos_name, O1TEE_DOS_NT);
    (void)IoDeleteSymbolicLink(&dos_name);

    if (g_Ext) {
        for (uint32_t i = 0; i < O1TEE_MAX_SHM; ++i) {
            if (g_Ext->Shm[i].in_use) (void)tee_shm_free_by_id(g_Ext, i + 1u);
        }
        /* NOTE: Do NOT free MqVa if registered with MiTEE S-EL1 (mitee_msg_queue_deinit
         * does not unregister from S-EL1). Keep only safe unmaps on unload. */
        if (g_Ext->ShmVa)     MmUnmapIoSpace(g_Ext->ShmVa, (size_t)g_Ext->ShmSize);
        if (g_Ext->SpmiRegs)  MmUnmapIoSpace((PVOID)g_Ext->SpmiRegs, 0x1000u);
        if (g_Ext->LpisGpio0) MmUnmapIoSpace((PVOID)g_Ext->LpisGpio0, 0x100u);
        if (g_Ext->PeriGpio2) MmUnmapIoSpace((PVOID)g_Ext->PeriGpio2, 0x100u);
        if (g_Ext->GicrBase)  MmUnmapIoSpace((PVOID)g_Ext->GicrBase, O1_GICR_SIZE);
        if (g_Ext->SpmiFfaEventHandle) (void)ZwClose(g_Ext->SpmiFfaEventHandle);
        if (g_Ext->DeviceObject) IoDeleteDevice(g_Ext->DeviceObject);
        g_Ext = NULL;
    }
    (void)Drv;
}

static void o1tee_unload(DRIVER_OBJECT *Drv);
static void (* volatile g_reloc_ptr)(DRIVER_OBJECT *) = o1tee_unload;

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    (void)RegistryPath;
    (void)g_reloc_anchor;
    DriverObject->DriverUnload = g_reloc_ptr;
    UNICODE_STRING dev_name, dos_name, ev_name;
    RtlInitUnicodeString(&dev_name, O1TEE_DEVICE_NT);
    RtlInitUnicodeString(&dos_name, O1TEE_DOS_NT);

    DEVICE_OBJECT *dev = NULL;
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(O1TEE_EXT), &dev_name,
                                 FILE_DEVICE_UNKNOWN, 0, 0, &dev);
    if (!NT_SUCCESS(st)) return st;

    st = IoCreateSymbolicLink(&dos_name, &dev_name);
    if (!NT_SUCCESS(st)) {
        IoDeleteDevice(dev);
        return st;
    }

    O1TEE_EXT *ext = (O1TEE_EXT *)dev->DeviceExtension;
    k_memzero(ext, sizeof(*ext));
    ext->DeviceObject = dev;
    KeInitializeMutex(&ext->IoLock, 0);

    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->SpmiFfaEvent = IoCreateSynchronizationEvent(&ev_name, &ext->SpmiFfaEventHandle);

    ext->SpmiRegs  = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_SPMI_PHYS, 0x1000u, MM_NON_CACHED);
    ext->LpisGpio0 = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_LPIS_GPIO0_PHYS, 0x100u, MM_NON_CACHED);
    ext->PeriGpio2 = (volatile uint32_t *)MmMapIoSpace((LONGLONG)O1_PERI_GPIO2_PHYS, 0x100u, MM_NON_CACHED);
    ext->GicrBase  = (volatile uint8_t  *)MmMapIoSpace((LONGLONG)O1_GICR_PHYS, O1_GICR_SIZE, MM_NON_CACHED);
    for (unsigned i = 0; i < 16u; ++i) ext->CpuToGicr[i] = 0xFFu;

    g_Ext = ext;
    if (ext->GicrBase) {
        uint32_t en0_before = tee_gicr_read32(ext, 0u, O1_GICR_SGI_ISENABLER0);
        (void)tee_gicr_suppress_sgi2_all(ext);
        uint32_t en0_after = tee_gicr_read32(ext, 0u, O1_GICR_SGI_ISENABLER0);
        tee_log_str(ext, "o1tee v1.9 loaded (GICR en0=0x");
        tee_log_hex(ext, en0_before, 8);
        tee_log_str(ext, "->0x");
        tee_log_hex(ext, en0_after, 8);
        tee_log_str(ext, ")\r\n");
    } else {
        tee_log_str(ext, "o1tee v1.7 loaded (GICR map failed)\r\n");
    }

    DriverObject->DriverUnload = o1tee_unload;
    DriverObject->MajorFunction[IRP_MJ_CREATE]         = o1tee_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = o1tee_create_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = o1tee_ioctl;

    dev->Flags |= DO_BUFFERED_IO;
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
