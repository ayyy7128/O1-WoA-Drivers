/*
 * o1audio.c — XRING O1 Dual-Device Complete Audio Pipeline WDM Kernel Driver
 *
 * Targets:
 *   - Xiaomi Pad 7 Ultra (jinghu / XRING O1): -DO1AUDIO_TARGET_JINGHU=1
 *       * I2C0 (0xEC100000): CS35L43 @ 0x40 (WUL), 0x41 (WUR) + CS35L45 @ 0x30 (TUL), 0x31 (TUR) [LOCKED MUTED]
 *       * I2C1 (0xEC101000): CS35L43 @ 0x42 (WDL), 0x43 (WDR) + CS35L45 @ 0x32 (TDL), 0x33 (TDR) [LOCKED MUTED]
 *       * I2C2 (0xEC102000): CS47L92 Madera Codec @ 0x1A (MICBIAS1/2 = 2.8V; 0x75 buckboost2 FORBIDDEN!)
 *       * I2C13 (0xEC10D000): HL5281 / FSA4480 USB-C Audio Switch @ 0x42 + PAD_GPIO_111
 *   - Xiaomi 15S Pro (dijun / XRING O1): -DO1AUDIO_TARGET_DIJUN=1
 *       * I2C0 (0xEC100000): CS35L43 @ 0x40 (B), 0x42 (T) (0x43 CS40L26A haptic FORBIDDEN!)
 *       * I2C1 (0xEC101000): Disabled on dijun
 *       * I2C2 (0xEC102000): CS47L92 Madera Codec @ 0x1A (MICBIAS1=2.8V, MICBIAS2=1.8V; 0x75 FORBIDDEN!)
 *       * I2C13 (0xEC10D000): HL5281 / FSA4480 USB-C Audio Switch @ 0x42 + PAD_GPIO_111
 *   - Shared SoC Audio Subsystem:
 *       * AUDIF @ 0xE1310000 (GSI 378/379), AXI DMAC @ 0xED014000 (GSI 201),
 *         XRING IPC @ 0xEC011000 (vc_id=0x05/0x48), ADSP Shared Mem @ 0x49180000 (2MB)
 *
 * Safety & Engineering Guarantees:
 *   - Pure WDM ARM64 freestanding (-mgeneral-regs-only, 0 SIMD/FP instructions)
 *   - 100% imports verified against Build 26200 ntoskrnl.exe
 *   - PRJ-060 TrustZone Firewall strictly enforced (< 0x800 on PERI_CRG / IOC / IOM)
 *   - SmartPA anti-burn iron laws enforced on every boot, volume change, fault, and teardown
 *   - Physically contiguous WaveRT-ready 64KB render & capture DMA rings
 */

#include <stddef.h>
#include <stdint.h>

#include "o1audio_ioctl.h"
#include "o1audio_smartpa.h"

#if !defined(O1AUDIO_TARGET_JINGHU) && !defined(O1AUDIO_TARGET_DIJUN)
#define O1AUDIO_TARGET_JINGHU 1
#endif

#if defined(O1AUDIO_TARGET_DIJUN) && O1AUDIO_TARGET_DIJUN
#define O1AUDIO_TARGET_ID   O1AUDIO_TARGET_ID_DIJUN
#define O1AUDIO_TAG_STR     "dijun"
#else
#define O1AUDIO_TARGET_ID   O1AUDIO_TARGET_ID_JINGHU
#define O1AUDIO_TAG_STR     "jinghu"
#endif

#ifndef O1AUDIO_HOST_TEST

/* =========================================================================
 * Minimal Windows ARM64 NT Kernel ABI (Verified Build 26100/26200)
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
#define STATUS_PENDING                  ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001L)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_ACCESS_DENIED            ((NTSTATUS)0xC0000022L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009AL)
#define STATUS_DEVICE_HARDWARE_ERROR    ((NTSTATUS)0xC0000185L)
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                   0x00
#define IRP_MJ_CLOSE                    0x02
#define IRP_MJ_DEVICE_CONTROL           0x0E
#define IRP_MJ_SHUTDOWN                 0x10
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
#define POOL_FLAG_NON_PAGED             0x0000000000000040ULL
#define O1AUDIO_POOL_TAG                0x44554131U /* '1AUD' */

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
} OBJECT_ATTRIBUTES;

typedef struct _IO_STATUS_BLOCK {
    union { NTSTATUS Status; PVOID Pointer; };
    ULONG_PTR Information;
} IO_STATUS_BLOCK;

typedef union _LARGE_INTEGER {
    struct { ULONG LowPart; LONG HighPart; };
    LONGLONG QuadPart;
} LARGE_INTEGER;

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

typedef struct _KMUTEX {
    __attribute__((aligned(16))) uint8_t opaque[96];
} KMUTEX;

struct _DEVICE_OBJECT;
struct _DRIVER_OBJECT;
struct _IRP;

typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *, struct _DEVICE_OBJECT *);
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *, struct _IRP *, PVOID);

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
    int16_t  Type;
    uint16_t Size;
    PVOID    MdlAddress;
    ULONG    Flags;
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
    PVOID            UserEvent;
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
            PVOID              DriverContext[4];
            PVOID              Thread;
            char              *AuxiliaryBuffer;
            LIST_ENTRY         ListEntry;
            IO_STACK_LOCATION *CurrentStackLocation;
            PVOID              OriginalFileObject;
        } Overlay;
    } Tail;
} IRP;

_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction) == 0x70, "DRIVER_OBJECT.MajorFunction");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DEVICE_OBJECT.DeviceExtension");
_Static_assert(offsetof(IO_STACK_LOCATION, Parameters.DeviceIoControl.IoControlCode) == 0x18, "IOCTL offset");
_Static_assert(offsetof(IRP, Tail.Overlay.CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation");

__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) DEVICE_OBJECT *IoAttachDeviceToDeviceStack(DEVICE_OBJECT *, DEVICE_OBJECT *);
__declspec(dllimport) NTSTATUS IoCreateDevice(DRIVER_OBJECT *, ULONG, PUNICODE_STRING, ULONG, ULONG, BOOLEAN, DEVICE_OBJECT **);
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING, PUNICODE_STRING);
__declspec(dllimport) void     IoDeleteDevice(DEVICE_OBJECT *);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING);
__declspec(dllimport) void     IoDetachDevice(DEVICE_OBJECT *);
__declspec(dllimport) NTSTATUS IoRegisterShutdownNotification(DEVICE_OBJECT *);
__declspec(dllimport) void     IoUnregisterShutdownNotification(DEVICE_OBJECT *);
__declspec(dllimport) NTSTATUS IofCallDriver(DEVICE_OBJECT *, IRP *);
__declspec(dllimport) void     IofCompleteRequest(IRP *, char);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char, BOOLEAN, LARGE_INTEGER *);
__declspec(dllimport) void     KeInitializeEvent(KEVENT *, ULONG, BOOLEAN);
__declspec(dllimport) void     KeInitializeMutex(KMUTEX *, ULONG);
__declspec(dllimport) LONG     KeReleaseMutex(KMUTEX *, BOOLEAN);
__declspec(dllimport) LONG     KeSetEvent(KEVENT *, LONG, BOOLEAN);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG Microseconds);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID, ULONG, char, BOOLEAN, LARGE_INTEGER *);
__declspec(dllimport) PVOID    MmAllocateContiguousMemorySpecifyCache(SIZE_T, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, ULONG);
__declspec(dllimport) void     MmFreeContiguousMemorySpecifyCache(PVOID, SIZE_T, ULONG);
__declspec(dllimport) LARGE_INTEGER MmGetPhysicalAddress(PVOID);
__declspec(dllimport) PVOID    MmMapIoSpace(ULONGLONG PhysicalAddress, SIZE_T NumberOfBytes, ULONG CacheType);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) void     ObDereferenceObject(PVOID);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE, ULONG, PVOID, char, PVOID *, PVOID);
__declspec(dllimport) NTSTATUS PoCallDriver(DEVICE_OBJECT *, IRP *);
__declspec(dllimport) void     PoStartNextPowerIrp(IRP *);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *, ULONG, OBJECT_ATTRIBUTES *, HANDLE, PVOID, void (*)(PVOID), PVOID);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING, const WCHAR *);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *, ULONG, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, LARGE_INTEGER *, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE, HANDLE, PVOID, PVOID, IO_STATUS_BLOCK *, PVOID, ULONG, LARGE_INTEGER *, ULONG *);

/* =========================================================================
 * Freestanding Memory & PRJ-060 Guarded MMIO Windows
 * ========================================================================= */

static void aud_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void aud_memcpy(void *dst, const void *src, size_t n) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const volatile uint8_t *s = (const volatile uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

void *memset(void *dst, int v, size_t n) {
    volatile uint8_t *b = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) b[i] = (uint8_t)v;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    aud_memcpy(dst, src, n);
    return dst;
}

typedef struct {
    volatile uint8_t *va;
    SIZE_T mapped_len;
    uint32_t safe_limit;
} O1AUD_MMIO;

static int aud_mmio_map(O1AUD_MMIO *m, uint64_t pa, SIZE_T len, uint32_t safe_limit) {
    m->va = (volatile uint8_t *)MmMapIoSpace(pa, len, 0 /* MmNonCached */);
    m->mapped_len = m->va ? len : 0;
    m->safe_limit = safe_limit;
    return m->va != NULL;
}

static void aud_mmio_unmap(O1AUD_MMIO *m) {
    if (m->va) {
        MmUnmapIoSpace((PVOID)m->va, m->mapped_len);
        m->va = NULL;
        m->mapped_len = 0;
        m->safe_limit = 0;
    }
}

static inline uint32_t aud_mmio_rd32(const O1AUD_MMIO *m, uint32_t off) {
    if (!m || !m->va || off + 4u > m->safe_limit) return 0xDEAD0600u;
    uint32_t v = *(const volatile uint32_t *)(m->va + off);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static inline void aud_mmio_wr32(const O1AUD_MMIO *m, uint32_t off, uint32_t val) {
    if (!m || !m->va || off + 4u > m->safe_limit) return;
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(m->va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

/* =========================================================================
 * Driver Extension
 * ========================================================================= */

typedef struct _O1AUDIO_EXT {
    DEVICE_OBJECT *Fdo;
    DEVICE_OBJECT *LowerDevice;
    KMUTEX         Lock;
    volatile LONG  StopFlag;
    PVOID          WorkerObj;
    int            SymLinkCreated;
    int            ShutdownRegistered;
    int            HwMapped;

    /* PRJ-060 Guarded MMIO Windows */
    O1AUD_MMIO periCrg;    /* 0xEC001000, limit 0x800 */
    O1AUD_MMIO gpioPeri;   /* 0xEC128000, size 0x1000 */
    O1AUD_MMIO i2c0;       /* 0xEC100000 */
    O1AUD_MMIO i2c1;       /* 0xEC101000 (jinghu only) */
    O1AUD_MMIO i2c2;       /* 0xEC102000 (CS47L92 @ 0x1A) */
    O1AUD_MMIO i2c13;      /* 0xEC10D000 (HL5281 @ 0x42) */
    O1AUD_MMIO audif;      /* 0xE1310000, size 0x1000 */
    O1AUD_MMIO dmac;       /* 0xED014000, size 0x4000 */
    O1AUD_MMIO ipc;        /* 0xEC011000, size 0x1000 */
    O1AUD_MMIO adspShm;    /* 0x49180000, size 0x1000 (header window) */

    uint32_t   i2cClkMask;

    /* Physically contiguous WaveRT-ready DMA ring buffers (64 KB each) */
    uint8_t   *renderDmaVa;
    uint64_t   renderDmaPa;
    uint8_t   *captureDmaVa;
    uint64_t   captureDmaPa;

    O1AudPcmRing      renderRing;
    O1AudPcmRing      captureRing;
    O1AudPcmSanitizer sanitizer;
    uint32_t          renderWrittenFrames;

    O1AudState        aud;

    char       logBuf[16384];
    ULONG      logPos;
} O1AUDIO_EXT;

static void aud_log_str(O1AUDIO_EXT *e, const char *s) {
    while (*s && e->logPos + 1u < sizeof(e->logBuf)) e->logBuf[e->logPos++] = *s++;
    e->logBuf[e->logPos] = '\0';
}

static void aud_log_hex(O1AUDIO_EXT *e, uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789ABCDEF";
    char tmp[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) tmp[i] = hx[(v >> ((digits - 1u - i) * 4u)) & 0xFu];
    tmp[digits] = '\0';
    aud_log_str(e, "0x");
    aud_log_str(e, tmp);
}

static void aud_log_flush(O1AUDIO_EXT *e) {
    if (!e || e->logPos == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1audio.log");
    OBJECT_ATTRIBUTES oa;
    aud_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x240u;
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    aud_memzero(&iosb, sizeof(iosb));
    if (NT_SUCCESS(ZwCreateFile(&h, 0x40100080u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x22u, NULL, 0u)) && h) {
        (void)ZwWriteFile(h, NULL, NULL, NULL, &iosb, e->logBuf, e->logPos, NULL, NULL);
        ZwClose(h);
    }
}

static void aud_delay_us_impl(void *ctx, uint32_t us) {
    (void)ctx;
    if (us >= 2000u) {
        LARGE_INTEGER li;
        li.QuadPart = -((LONGLONG)us * 10LL);
        (void)KeDelayExecutionThread(0, 0, &li);
    } else if (us > 0u) {
        KeStallExecutionProcessor(us);
    }
}

static void aud_lock(O1AUDIO_EXT *e) {
    (void)KeWaitForSingleObject(&e->Lock, 0, 0, 0, NULL);
}

static void aud_unlock(O1AUDIO_EXT *e) {
    (void)KeReleaseMutex(&e->Lock, 0);
}

/* =========================================================================
 * PERI_CRG (<0x800 PRJ-060 Safe), DW-APB GPIO & DW-APB I2C0/1/2/13 Master
 * ========================================================================= */

static int aud_peri_i2c_check_or_enable_clk(O1AUDIO_EXT *e, uint32_t bit) {
    if (bit >= 32u) return 0;
    uint32_t mask = 1u << bit;
    /* All offsets 0x010/0x018/0x020/0x028/0x110/0x118/0x120/0x128 are strictly < 0x800! */
    if ((aud_mmio_rd32(&e->periCrg, 0x018u) & mask) == 0u) aud_mmio_wr32(&e->periCrg, 0x010u, mask);
    if ((aud_mmio_rd32(&e->periCrg, 0x028u) & mask) == 0u) aud_mmio_wr32(&e->periCrg, 0x020u, mask);
    if ((aud_mmio_rd32(&e->periCrg, 0x118u) & mask) == 0u) aud_mmio_wr32(&e->periCrg, 0x110u, mask);
    if ((aud_mmio_rd32(&e->periCrg, 0x128u) & mask) == 0u) aud_mmio_wr32(&e->periCrg, 0x120u, mask);
    KeStallExecutionProcessor(100u);
    uint32_t all = aud_mmio_rd32(&e->periCrg, 0x018u) & aud_mmio_rd32(&e->periCrg, 0x028u) &
                   aud_mmio_rd32(&e->periCrg, 0x118u) & aud_mmio_rd32(&e->periCrg, 0x128u);
    return (all & mask) != 0u;
}

static int aud_gpio_set_impl(void *ctx, uint32_t gpio, int high) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    uint32_t bank_off = 0u, bit = 0u;
    if (gpio >= 81u && gpio <= 112u)       { bank_off = 0x000u; bit = gpio - 81u;  }
    else if (gpio >= 113u && gpio <= 144u) { bank_off = 0x080u; bit = gpio - 113u; }
    else if (gpio >= 145u && gpio <= 170u) { bank_off = 0x100u; bit = gpio - 145u; }
    else if (gpio >= 177u && gpio <= 182u) { bank_off = 0x100u; bit = 26u + (gpio - 177u); }
    else return -1;

    uint32_t sub = bit & 15u;
    uint32_t dr_off = bank_off + ((bit < 16u) ? 0x08u : 0x0Cu);
    uint32_t dr_val = (1u << (sub + 16u)) | (high ? (1u << sub) : 0u);
    aud_mmio_wr32(&e->gpioPeri, dr_off, dr_val);
    uint32_t ddr = aud_mmio_rd32(&e->gpioPeri, bank_off + 0x04u);
    aud_mmio_wr32(&e->gpioPeri, bank_off + 0x04u, ddr | (1u << bit));
    return 0;
}

static const O1AUD_MMIO *aud_i2c_bus(O1AUDIO_EXT *e, uint8_t bus) {
    if (bus == 0u)  return &e->i2c0;
    if (bus == 1u)  return &e->i2c1;
    if (bus == 2u)  return &e->i2c2;
    if (bus == 13u) return &e->i2c13;
    return NULL;
}

static int dw_i2c_set_en(const O1AUD_MMIO *b, int en) {
    aud_mmio_wr32(b, 0x6Cu, en ? 1u : 0u);
    for (uint32_t i = 0; i < 400u; ++i) {
        if ((aud_mmio_rd32(b, 0x9Cu) & 1u) == (uint32_t)(en ? 1u : 0u)) return 1;
        KeStallExecutionProcessor(10u);
    }
    return 0;
}

static int dw_i2c_prepare(const O1AUD_MMIO *b, uint8_t addr7) {
    if (!b || !b->va) return 0;
    if (aud_mmio_rd32(b, 0xFCu) != 0x44570140u) return 0; /* Verify Synopsys DW I2C COMP_TYPE */
    for (uint32_t i = 0; i < 2000u; ++i) {
        if ((aud_mmio_rd32(b, 0x70u) & 0x21u) == 0u) break;
        KeStallExecutionProcessor(10u);
    }
    if (!dw_i2c_set_en(b, 0)) return 0;
    aud_mmio_wr32(b, 0x30u, 0u);
    aud_mmio_wr32(b, 0x00u, 0x65u); /* Fast Master 400kHz + Restart + SlaveDis */
    aud_mmio_wr32(b, 0x1Cu, 0x58u); /* FS_SCL_HCNT */
    aud_mmio_wr32(b, 0x20u, 0xA4u); /* FS_SCL_LCNT */
    aud_mmio_wr32(b, 0x04u, (uint32_t)(addr7 & 0x7Fu));
    (void)aud_mmio_rd32(b, 0x9Cu);
    (void)aud_mmio_rd32(b, 0x40u);
    if (!dw_i2c_set_en(b, 1)) return 0;
    for (uint32_t i = 0; i < 64u && aud_mmio_rd32(b, 0x78u) != 0u; ++i) (void)aud_mmio_rd32(b, 0x10u);
    return 1;
}

static int dw_i2c_xfer_raw(const O1AUD_MMIO *b, uint8_t addr7,
                           const uint8_t *tx, uint32_t tx_len,
                           uint8_t *rx, uint32_t rx_len)
{
    if (!dw_i2c_prepare(b, addr7)) return -1;
    int aborted = 0;
    for (uint32_t i = 0; i < tx_len; ++i) {
        uint32_t wait = 0u;
        while ((aud_mmio_rd32(b, 0x70u) & (1u << 1)) == 0u && wait < 2000u) {
            if (aud_mmio_rd32(b, 0x34u) & (1u << 6)) { (void)aud_mmio_rd32(b, 0x54u); aborted = 1; break; }
            KeStallExecutionProcessor(10u);
            wait++;
        }
        if (aborted || wait >= 2000u) { aborted = 1; break; }
        uint32_t cmd = (uint32_t)tx[i];
        if (rx_len == 0u && i + 1u == tx_len) cmd |= 0x200u; /* STOP on pure write */
        aud_mmio_wr32(b, 0x10u, cmd);
    }

    uint32_t r_issued = 0u, r_got = 0u, elapsed = 0u;
    while (!aborted && r_got < rx_len && elapsed < 30000u) {
        if (aud_mmio_rd32(b, 0x34u) & (1u << 6)) { (void)aud_mmio_rd32(b, 0x54u); aborted = 1; break; }
        while (r_issued < rx_len && (r_issued - r_got) < 8u) {
            uint32_t cmd = 0x100u;
            if (r_issued == 0u) cmd |= 0x400u; /* RESTART */
            if (r_issued + 1u == rx_len) cmd |= 0x200u; /* STOP */
            aud_mmio_wr32(b, 0x10u, cmd);
            r_issued++;
        }
        int got = 0;
        while (r_got < rx_len && (aud_mmio_rd32(b, 0x70u) & (1u << 3))) {
            rx[r_got++] = (uint8_t)(aud_mmio_rd32(b, 0x10u) & 0xFFu);
            got = 1;
        }
        if (!got && r_got < rx_len) { KeStallExecutionProcessor(10u); elapsed += 10u; }
    }

    int ok = 0;
    if (!aborted && r_got == rx_len) {
        for (uint32_t s = 0; s < 2500u; ++s) {
            uint32_t raw = aud_mmio_rd32(b, 0x34u);
            if (raw & (1u << 6)) { (void)aud_mmio_rd32(b, 0x54u); break; }
            uint32_t st = aud_mmio_rd32(b, 0x70u);
            if ((raw & (1u << 9)) && (st & (1u << 5)) == 0u) { ok = 1; break; }
            KeStallExecutionProcessor(10u);
        }
    }
    (void)aud_mmio_rd32(b, 0x40u);
    (void)dw_i2c_set_en(b, 0);
    return ok ? 0 : -1;
}

static int aud_i2c_rd8_impl(void *ctx, uint8_t bus, uint8_t addr7, uint8_t reg, uint8_t *out) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    if (!o1aud_i2c_target_is_allowed(e->aud.target_id, bus, addr7)) return -1;
    const O1AUD_MMIO *b = aud_i2c_bus(e, bus);
    if (!b || !b->va || !out) return -1;
    return dw_i2c_xfer_raw(b, addr7, &reg, 1u, out, 1u);
}

static int aud_i2c_wr8_impl(void *ctx, uint8_t bus, uint8_t addr7, uint8_t reg, uint8_t val) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    if (!o1aud_i2c_target_is_allowed(e->aud.target_id, bus, addr7)) return -1;
    const O1AUD_MMIO *b = aud_i2c_bus(e, bus);
    if (!b || !b->va) return -1;
    uint8_t tx[2] = { reg, val };
    return dw_i2c_xfer_raw(b, addr7, tx, 2u, NULL, 0u);
}

static int aud_i2c_rd32_be_impl(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t *out) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    if (!o1aud_i2c_target_is_allowed(e->aud.target_id, bus, addr7)) return -1;
    const O1AUD_MMIO *b = aud_i2c_bus(e, bus);
    if (!b || !b->va || !out) return -1;
    uint8_t tx[4] = {
        (uint8_t)(reg32 >> 24), (uint8_t)(reg32 >> 16),
        (uint8_t)(reg32 >> 8),  (uint8_t)(reg32 & 0xFFu)
    };
    uint8_t rx[4] = { 0, 0, 0, 0 };
    if (dw_i2c_xfer_raw(b, addr7, tx, 4u, rx, 4u) != 0) return -1;
    *out = ((uint32_t)rx[0] << 24) | ((uint32_t)rx[1] << 16) | ((uint32_t)rx[2] << 8) | rx[3];
    return 0;
}

static int aud_i2c_wr32_be_impl(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t val) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    if (!o1aud_i2c_target_is_allowed(e->aud.target_id, bus, addr7)) return -1;
    const O1AUD_MMIO *b = aud_i2c_bus(e, bus);
    if (!b || !b->va) return -1;
    uint8_t tx[8] = {
        (uint8_t)(reg32 >> 24), (uint8_t)(reg32 >> 16),
        (uint8_t)(reg32 >> 8),  (uint8_t)(reg32 & 0xFFu),
        (uint8_t)(val >> 24),   (uint8_t)(val >> 16),
        (uint8_t)(val >> 8),    (uint8_t)(val & 0xFFu)
    };
    return dw_i2c_xfer_raw(b, addr7, tx, 8u, NULL, 0u);
}

static const O1AUD_MMIO *aud_blk_ptr(O1AUDIO_EXT *e, O1AudMmioBlock blk) {
    switch (blk) {
    case O1AUD_BLK_PERI_CRG: return &e->periCrg;
    case O1AUD_BLK_AUDIF:    return &e->audif;
    case O1AUD_BLK_AXI_DMAC: return &e->dmac;
    case O1AUD_BLK_IPC:      return &e->ipc;
    case O1AUD_BLK_ADSP_SHM: return &e->adspShm;
    default:                 return NULL;
    }
}

static uint32_t aud_ops_rd32(void *ctx, O1AudMmioBlock blk, uint32_t off) {
    return aud_mmio_rd32(aud_blk_ptr((O1AUDIO_EXT *)ctx, blk), off);
}

static void aud_ops_wr32(void *ctx, O1AudMmioBlock blk, uint32_t off, uint32_t val) {
    aud_mmio_wr32(aud_blk_ptr((O1AUDIO_EXT *)ctx, blk), off, val);
}

static void aud_make_ops(O1AUDIO_EXT *e, O1AudOps *ops) {
    ops->ctx         = e;
    ops->mmio_rd32   = aud_ops_rd32;
    ops->mmio_wr32   = aud_ops_wr32;
    ops->i2c_rd8     = aud_i2c_rd8_impl;
    ops->i2c_wr8     = aud_i2c_wr8_impl;
    ops->i2c_rd32_be = aud_i2c_rd32_be_impl;
    ops->i2c_wr32_be = aud_i2c_wr32_be_impl;
    ops->gpio_set    = aud_gpio_set_impl;
    ops->delay_us    = aud_delay_us_impl;
}

/* =========================================================================
 * Hardware Mapping, Safe Non-Destructive Probe & Mandatory Auto-Mute Teardown
 * ========================================================================= */

static void aud_probe_hw_locked(O1AUDIO_EXT *e) {
    O1AudOps ops;
    aud_make_ops(e, &ops);

    /* Stage-1 Safe Boot Probe:
     *   - Only enable peripheral I2C0 / I2C1 / I2C2 clocks (< 0x800 PRJ-060 safe, zero W1C resets).
     *   - NEVER touch I2C13 at boot (owned by o1dp.sys -> zero bus contention!).
     *   - NEVER touch AUDIF (0xE1310000), AXI_DMAC (0xED014000), IPC, or ADSP_SHM (0x49180000)
     *     at boot while ASP audio power domain is OFF (prevents WHEA 0x124 / ESR 0xBE000011!). */
    e->i2cClkMask = 0u;
    if (aud_peri_i2c_check_or_enable_clk(e, 0u))  e->i2cClkMask |= (1u << 0);
    if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU && aud_peri_i2c_check_or_enable_clk(e, 1u))
        e->i2cClkMask |= (1u << 1);
    if (aud_peri_i2c_check_or_enable_clk(e, 2u))  e->i2cClkMask |= (1u << 2);

    e->aud.audif_probe_word = 0u;
    e->aud.dmac_id_word     = 0u;
    e->aud.ipc_status_word  = 0u;
    e->aud.adsp_shmem_magic = 0u;

    /* Probe & safely initialize all SmartPAs in MUTED & POWERED-DOWN state */
    e->aud.pa_present_mask = 0u;
    for (uint32_t i = 0u; i < e->aud.pa_count; ++i) {
        (void)o1aud_smartpa_init_one(&ops, &e->aud, i);
    }
    o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);

    /* Probe CS47L92 Madera Codec @ I2C2 0x1A (NEVER touches 0x75 buckboost2!) */
    (void)o1aud_codec_probe_init(&ops, &e->aud);

    aud_log_str(e, "PROBE_SAFE (" O1AUDIO_TAG_STR " v1.0.0.2) i2c_clk="); aud_log_hex(e, e->i2cClkMask, 4);
    aud_log_str(e, " pa_mask="); aud_log_hex(e, e->aud.pa_present_mask, 2);
    aud_log_str(e, " cs47l92="); aud_log_hex(e, e->aud.codec_devid, 4);
    aud_log_str(e, " rev="); aud_log_hex(e, e->aud.codec_revid, 4);
    aud_log_str(e, " (ASP/I2C13 skipped safely)\r\n");
    aud_log_flush(e);
}

static void aud_map_hw_locked(O1AUDIO_EXT *e) {
    if (e->HwMapped) return;
    (void)aud_mmio_map(&e->periCrg,  O1AUD_PA_PERI_CRG,   0x1000u, 0x800u); /* PRJ-060 < 0x800! */
    (void)aud_mmio_map(&e->gpioPeri, O1AUD_PA_GPIO_PERI,  0x1000u, 0x1000u);
    (void)aud_mmio_map(&e->i2c0,     O1AUD_PA_I2C0,       0x1000u, 0x1000u);
    if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU) {
        (void)aud_mmio_map(&e->i2c1, O1AUD_PA_I2C1,       0x1000u, 0x1000u);
    }
    (void)aud_mmio_map(&e->i2c2,     O1AUD_PA_I2C2,       0x1000u, 0x1000u);
    /* Stage-1 Safe Boot: keep I2C13 (o1dp-owned) and unpowered ASP/ADSP windows unmapped */

    LARGE_INTEGER low, high, bound;
    low.QuadPart = 0LL;
    high.QuadPart = 0x00000000FFFFFFFFLL; /* 32-bit DMA safe */
    bound.QuadPart = 0LL;
    e->renderDmaVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
        O1AUD_PCM_RING_DEFAULT_BYTES, low, high, bound, 1 /* MmCached */);
    if (e->renderDmaVa) {
        e->renderDmaPa = (uint64_t)MmGetPhysicalAddress(e->renderDmaVa).QuadPart;
        o1aud_ring_init(&e->renderRing, e->renderDmaVa, O1AUD_PCM_RING_DEFAULT_BYTES);
    }
    e->captureDmaVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
        O1AUD_PCM_RING_DEFAULT_BYTES, low, high, bound, 1);
    if (e->captureDmaVa) {
        e->captureDmaPa = (uint64_t)MmGetPhysicalAddress(e->captureDmaVa).QuadPart;
        o1aud_ring_init(&e->captureRing, e->captureDmaVa, O1AUD_PCM_RING_DEFAULT_BYTES);
    }
    o1aud_sanitizer_init(&e->sanitizer, O1AUDIO_SAFE_PCM_PEAK_PLAYBACK);
    e->HwMapped = 1;
}

static void aud_teardown_hw_locked(O1AUDIO_EXT *e) {
    /* MANDATORY IRON LAW: ALWAYS mute & power down ALL SmartPAs and zero PCM rings on exit! */
    O1AudOps ops;
    aud_make_ops(e, &ops);
    if (e->HwMapped) {
        o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
        (void)o1aud_codec_set_headset_out(&ops, &e->aud, 0);
        (void)o1aud_codec_set_mic(&ops, &e->aud, O1AUDIO_MIC_OFF);
        o1aud_ring_reset(&e->renderRing);
        o1aud_ring_reset(&e->captureRing);

        if (e->renderDmaVa) {
            MmFreeContiguousMemorySpecifyCache(e->renderDmaVa, O1AUD_PCM_RING_DEFAULT_BYTES, 1);
            e->renderDmaVa = NULL;
            e->renderDmaPa = 0ULL;
        }
        if (e->captureDmaVa) {
            MmFreeContiguousMemorySpecifyCache(e->captureDmaVa, O1AUD_PCM_RING_DEFAULT_BYTES, 1);
            e->captureDmaVa = NULL;
            e->captureDmaPa = 0ULL;
        }
        aud_mmio_unmap(&e->adspShm);
        aud_mmio_unmap(&e->ipc);
        aud_mmio_unmap(&e->dmac);
        aud_mmio_unmap(&e->audif);
        aud_mmio_unmap(&e->i2c13);
        aud_mmio_unmap(&e->i2c2);
        aud_mmio_unmap(&e->i2c1);
        aud_mmio_unmap(&e->i2c0);
        aud_mmio_unmap(&e->gpioPeri);
        aud_mmio_unmap(&e->periCrg);
        e->HwMapped = 0;
        aud_log_str(e, "TEARDOWN all SmartPAs muted & powered down safely\r\n");
        aud_log_flush(e);
    }
}

/* Watchdog thread: probes HW at boot (leaving everything safely muted) & monitors SmartPA faults */
static void aud_watchdog_worker(PVOID ctx) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    aud_lock(e);
    aud_map_hw_locked(e);
    aud_probe_hw_locked(e);
    aud_unlock(e);

    while (!__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) {
        LARGE_INTEGER li;
        li.QuadPart = -5000000LL; /* 500 ms */
        (void)KeDelayExecutionThread(0, 0, &li);
        if (__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) break;

        aud_lock(e);
        if (e->HwMapped && !e->aud.master_muted) {
            O1AudOps ops;
            aud_make_ops(e, &ops);
            if (o1aud_smartpa_check_faults(&ops, &e->aud)) {
                aud_log_str(e, "FAULT_WATCHDOG triggered emergency SmartPA mute!\r\n");
                aud_log_flush(e);
            }
        }
        aud_unlock(e);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void aud_fill_status(O1AUDIO_EXT *e, O1AUDIO_STATUS_INFO *s) {
    aud_memzero(s, sizeof(*s));
    s->abi_version          = O1AUDIO_ABI_VERSION;
    s->target_id            = e->aud.target_id;
    s->hw_mapped            = (uint32_t)e->HwMapped;
    s->i2c_clk_mask         = e->i2cClkMask;
    s->active_route         = e->aud.active_route;
    s->active_mic           = e->aud.active_mic;
    s->master_muted         = e->aud.master_muted;
    s->master_vol_eighth_db = e->aud.master_vol_eighth_db;
    s->sample_rate_hz       = 48000u;
    s->channels             = 2u;
    s->bits_per_sample      = 16u;
    s->pa_count             = e->aud.pa_count;
    s->pa_present_mask      = e->aud.pa_present_mask;
    s->safety_clamp_hits    = e->aud.safety_clamp_hits;
    s->fault_auto_mute_cnt  = e->aud.fault_auto_mute_cnt;
    for (uint32_t i = 0u; i < e->aud.pa_count && i < O1AUDIO_MAX_SMARTPA; ++i) {
        s->pa[i] = e->aud.pa[i];
    }
    s->codec_present        = e->aud.codec_present;
    s->codec_devid          = e->aud.codec_devid;
    s->codec_revid          = e->aud.codec_revid;
    s->micbias1_mv          = e->aud.micbias1_mv;
    s->micbias2_mv          = e->aud.micbias2_mv;
    s->usbc_sw_present      = e->aud.usbc_sw_present;
    s->usbc_dev_id          = e->aud.usbc_dev_id;
    s->usbc_sw_enable       = e->aud.usbc_sw_enable;
    s->usbc_sw_select       = e->aud.usbc_sw_select;
    s->usbc_sw_status1      = e->aud.usbc_sw_status1;
    s->usbc_mode            = e->aud.usbc_mode;
    s->audif_probe_word     = e->aud.audif_probe_word;
    s->adsp_shmem_magic     = e->aud.adsp_shmem_magic;
    s->dmac_id_word         = e->aud.dmac_id_word;
    s->ipc_status_word      = e->aud.ipc_status_word;
    s->render_ring_bytes    = e->renderRing.cap;
    s->render_avail_bytes   = o1aud_ring_avail(&e->renderRing);
    s->render_written_frames = e->renderWrittenFrames;
    s->render_xruns         = e->renderRing.xruns;
    s->capture_ring_bytes   = e->captureRing.cap;
    s->capture_avail_bytes  = o1aud_ring_avail(&e->captureRing);
    s->dc_blocked_blocks    = e->sanitizer.dc_blocked_blocks;
    s->peak_clamped_samples = e->sanitizer.peak_clamped_samples;
}

/* =========================================================================
 * WDM Dispatch Routines (CREATE / CLOSE / CLEANUP / IOCTL / SHUTDOWN / PNP)
 * ========================================================================= */

static NTSTATUS aud_dispatch_create_close(DEVICE_OBJECT *dev, IRP *irp) {
    (void)dev;
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS aud_dispatch_shutdown(DEVICE_OBJECT *dev, IRP *irp) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)dev->DeviceExtension;
    aud_lock(e);
    O1AudOps ops;
    aud_make_ops(e, &ops);
    o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
    aud_unlock(e);
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS aud_dispatch_ioctl(DEVICE_OBJECT *dev, IRP *irp) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = irp->AssociatedIrp.SystemBuffer;

    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    aud_lock(e);
    O1AudOps ops;
    aud_make_ops(e, &ops);

    switch (code) {
    case IOCTL_O1AUDIO_GET_STATUS:
        if (!buf || outLen < sizeof(O1AUDIO_STATUS_INFO)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        aud_fill_status(e, (O1AUDIO_STATUS_INFO *)buf);
        info = sizeof(O1AUDIO_STATUS_INFO);
        st = STATUS_SUCCESS;
        break;

    case IOCTL_O1AUDIO_PROBE_HW:
        if (!buf || outLen < sizeof(O1AUDIO_STATUS_INFO)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        if (!e->HwMapped) aud_map_hw_locked(e);
        aud_probe_hw_locked(e);
        aud_fill_status(e, (O1AUDIO_STATUS_INFO *)buf);
        info = sizeof(O1AUDIO_STATUS_INFO);
        st = STATUS_SUCCESS;
        break;

    case IOCTL_O1AUDIO_SET_ROUTE: {
        if (!buf || inLen < sizeof(O1AUDIO_ROUTE_REQ)) { st = STATUS_INVALID_PARAMETER; break; }
        const O1AUDIO_ROUTE_REQ *req = (const O1AUDIO_ROUTE_REQ *)buf;
        O1AudStatus rc = o1aud_apply_route(&ops, &e->aud, req->output_route, req->mic_profile,
                                           req->force_usbc_override ? 1 : 0);
        st = (rc == O1AUD_OK) ? STATUS_SUCCESS :
             (rc == O1AUD_ERR_DP_ALT_ACTIVE) ? STATUS_ACCESS_DENIED :
             (rc == O1AUD_ERR_PA_FAULT) ? STATUS_DEVICE_HARDWARE_ERROR : STATUS_INVALID_PARAMETER;
        break;
    }

    case IOCTL_O1AUDIO_SET_VOLUME: {
        if (!buf || inLen < sizeof(O1AUDIO_VOLUME_REQ)) { st = STATUS_INVALID_PARAMETER; break; }
        const O1AUDIO_VOLUME_REQ *req = (const O1AUDIO_VOLUME_REQ *)buf;
        int earp = (e->aud.active_route == O1AUDIO_ROUTE_EARPIECE) ? 1 : 0;
        O1AudStatus rc = o1aud_smartpa_set_volume(&ops, &e->aud, req->dig_vol_eighth_db,
                                                  req->analog_gain, req->mute ? 1 : 0, earp);
        st = (rc == O1AUD_OK) ? STATUS_SUCCESS : STATUS_DEVICE_HARDWARE_ERROR;
        break;
    }

    case IOCTL_O1AUDIO_EMERGENCY_MUTE:
        o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
        (void)o1aud_codec_set_headset_out(&ops, &e->aud, 0);
        o1aud_ring_reset(&e->renderRing);
        e->aud.active_route = O1AUDIO_ROUTE_MUTED;
        st = STATUS_SUCCESS;
        break;

    case IOCTL_O1AUDIO_WRITE_PCM: {
        if (!buf || inLen < 4u || (inLen & 3u) != 0u || !e->renderRing.buf) {
            st = STATUS_INVALID_PARAMETER;
            break;
        }
        uint32_t frames = inLen / 4u;
        uint32_t clamped = 0u;
        O1AudStatus sret = o1aud_sanitize_stereo_pcm16(&e->sanitizer, (int16_t *)buf, frames, &clamped);
        uint32_t accepted = 0u;
        if (sret == O1AUD_OK) {
            accepted = o1aud_ring_write(&e->renderRing, (const uint8_t *)buf, inLen);
            e->renderWrittenFrames += accepted / 4u;
        }
        if (outLen >= sizeof(O1AUDIO_PCM_XFER_REPLY)) {
            O1AUDIO_PCM_XFER_REPLY rep;
            rep.bytes_accepted     = accepted;
            rep.samples_clamped    = clamped;
            rep.dc_block_triggered = (sret == O1AUD_ERR_DC_REJECTED) ? 1u : 0u;
            aud_memcpy(buf, &rep, sizeof(rep));
            info = sizeof(rep);
        }
        st = (sret == O1AUD_ERR_DC_REJECTED) ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
        break;
    }

    case IOCTL_O1AUDIO_READ_PCM: {
        if (!buf || outLen < 4u || !e->captureRing.buf) { st = STATUS_BUFFER_TOO_SMALL; break; }
        uint32_t rd = o1aud_ring_read(&e->captureRing, (uint8_t *)buf, outLen & ~3u);
        info = rd;
        st = STATUS_SUCCESS;
        break;
    }

    case IOCTL_O1AUDIO_SELFTEST_TONE: {
        if (!buf || inLen < sizeof(O1AUDIO_TONE_REQ) || outLen < sizeof(O1AUDIO_TONE_REPLY)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        O1AUDIO_TONE_REQ req;
        aud_memcpy(&req, buf, sizeof(req));
        uint32_t dur_ms = req.duration_ms ? req.duration_ms : 500u;
        if (dur_ms < 50u) dur_ms = 50u;
        if (dur_ms > 2000u) dur_ms = 2000u;
        uint32_t freq = req.freq_hz ? req.freq_hz : 440u;
        uint32_t peak = req.peak_amplitude ? req.peak_amplitude : O1AUDIO_SAFE_PCM_PEAK_SELFTEST;
        if (peak > (uint32_t)O1AUDIO_SAFE_PCM_PEAK_SELFTEST) peak = (uint32_t)O1AUDIO_SAFE_PCM_PEAK_SELFTEST;

        /* Generate 100ms chunks into DMA ring using safe low-volume integer sine LUT */
        uint32_t frames = (48000u * dur_ms) / 1000u;
        if (frames > (O1AUD_PCM_RING_DEFAULT_BYTES / 4u)) frames = O1AUD_PCM_RING_DEFAULT_BYTES / 4u;

        int32_t max_abs = 0, dc_mean = 0;
        int16_t *tmp = (int16_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)frames * 4u, O1AUDIO_POOL_TAG);
        if (!tmp) { st = STATUS_INSUFFICIENT_RESOURCES; break; }

        o1aud_gen_safe_sine_stereo(tmp, frames, 48000u, freq, peak, &max_abs, &dc_mean);
        uint32_t clamped = 0u;
        (void)o1aud_sanitize_stereo_pcm16(&e->sanitizer, tmp, frames, &clamped);
        if (e->renderRing.buf) {
            o1aud_ring_reset(&e->renderRing);
            (void)o1aud_ring_write(&e->renderRing, (const uint8_t *)tmp, frames * 4u);
            e->renderWrittenFrames += frames;
        }
        ExFreePoolWithTag(tmp, O1AUDIO_POOL_TAG);

        /* Safely route at -18dB -> brief dwell -> MANDATORY AUTO-MUTE & POWER DOWN */
        uint32_t rsel = req.route ? req.route : O1AUDIO_ROUTE_SPEAKER;
        O1AudStatus rrc = o1aud_apply_route(&ops, &e->aud, rsel, e->aud.active_mic, 0);
        if (rrc == O1AUD_OK) {
            aud_delay_us_impl(NULL, 50000u); /* 50 ms safe verification dwell */
        }
        o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
        (void)o1aud_codec_set_headset_out(&ops, &e->aud, 0);
        e->aud.active_route = O1AUDIO_ROUTE_MUTED;

        O1AUDIO_TONE_REPLY rep;
        rep.frames_generated = frames;
        rep.max_sample_abs   = max_abs;
        rep.dc_mean_sample   = dc_mean;
        rep.auto_muted_after = e->aud.master_muted ? 1u : 0u;
        rep.hw_rc            = (int32_t)rrc;
        aud_memcpy(buf, &rep, sizeof(rep));
        info = sizeof(rep);
        st = STATUS_SUCCESS;
        break;
    }

    case IOCTL_O1AUDIO_GET_WAVERT_INFO: {
        if (!buf || outLen < sizeof(O1AUDIO_WAVERT_INFO)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        O1AUDIO_WAVERT_INFO wi;
        aud_memzero(&wi, sizeof(wi));
        wi.portcls_bound     = 0u; /* Stage-1 Pure WDM; Stage-2 WaveRT documented in AUDIO_ARCH_NOTES.md */
        wi.render_dma_bytes  = e->renderRing.cap;
        wi.capture_dma_bytes = e->captureRing.cap;
        wi.render_dma_pa     = e->renderDmaPa;
        wi.capture_dma_pa    = e->captureDmaPa;
        wi.sample_rate_hz    = 48000u;
        wi.channels          = 2u;
        wi.bits_per_sample   = 16u;
        aud_memcpy(buf, &wi, sizeof(wi));
        info = sizeof(wi);
        st = STATUS_SUCCESS;
        break;
    }

    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    aud_unlock(e);
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

/* =========================================================================
 * WDM PnP / Power Stack & DriverEntry
 * ========================================================================= */

static void aud_skip_and_pass(IRP *irp) {
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS aud_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx) {
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS aud_forward_sync(DEVICE_OBJECT *lower, IRP *irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    aud_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0U;
    nxt->CompletionRoutine = aud_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void aud_stop_worker(O1AUDIO_EXT *e) {
    __atomic_store_n(&e->StopFlag, 1, __ATOMIC_RELEASE);
    if (e->WorkerObj) {
        KeWaitForSingleObject(e->WorkerObj, 0, 0, 0, NULL);
        ObDereferenceObject(e->WorkerObj);
        e->WorkerObj = NULL;
    }
}

static NTSTATUS aud_dispatch_power(DEVICE_OBJECT *dev, IRP *irp) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)dev->DeviceExtension;
    /* Mute SmartPAs safely across power state transitions */
    aud_lock(e);
    if (e->HwMapped && !e->aud.master_muted) {
        O1AudOps ops;
        aud_make_ops(e, &ops);
        o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
    }
    aud_unlock(e);
    PoStartNextPowerIrp(irp);
    aud_skip_and_pass(irp);
    return PoCallDriver(e->LowerDevice, irp);
}

static NTSTATUS aud_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = aud_forward_sync(e->LowerDevice, irp);
        if (NT_SUCCESS(st) && !e->WorkerObj) {
            __atomic_store_n(&e->StopFlag, 0, __ATOMIC_RELEASE);
            HANDLE th = NULL;
            if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFU, NULL, NULL, NULL, aud_watchdog_worker, e))) {
                (void)ObReferenceObjectByHandle(th, 0x001F03FFU, NULL, 0, &e->WorkerObj, NULL);
                ZwClose(th);
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }

    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_REMOVE_DEVICE) {
        aud_stop_worker(e);
        aud_lock(e);
        aud_teardown_hw_locked(e);
        aud_unlock(e);

        if (minor == IRP_MN_REMOVE_DEVICE) {
            if (e->ShutdownRegistered) {
                IoUnregisterShutdownNotification(dev);
                e->ShutdownRegistered = 0;
            }
            if (e->SymLinkCreated) {
                UNICODE_STRING sym;
                RtlInitUnicodeString(&sym, L"\\DosDevices\\O1Audio");
                (void)IoDeleteSymbolicLink(&sym);
                e->SymLinkCreated = 0;
            }
            DEVICE_OBJECT *lower = e->LowerDevice;
            irp->IoStatus.Status = STATUS_SUCCESS;
            aud_skip_and_pass(irp);
            NTSTATUS st = IofCallDriver(lower, irp);
            IoDetachDevice(lower);
            IoDeleteDevice(dev);
            return st;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        aud_skip_and_pass(irp);
        return IofCallDriver(e->LowerDevice, irp);
    }

    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
    }
    aud_skip_and_pass(irp);
    return IofCallDriver(e->LowerDevice, irp);
}

static NTSTATUS aud_dispatch_pass(DEVICE_OBJECT *dev, IRP *irp) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)dev->DeviceExtension;
    aud_skip_and_pass(irp);
    return IofCallDriver(e->LowerDevice, irp);
}

static NTSTATUS aud_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *pdo) {
    UNICODE_STRING devName, symName;
    RtlInitUnicodeString(&devName, L"\\Device\\O1Audio");
    RtlInitUnicodeString(&symName, L"\\DosDevices\\O1Audio");

    DEVICE_OBJECT *fdo = NULL;
    NTSTATUS st = IoCreateDevice(drv, (ULONG)sizeof(O1AUDIO_EXT), &devName,
                                 FILE_DEVICE_UNKNOWN, 0U, 0, &fdo);
    if (!NT_SUCCESS(st) || !fdo) return st;

    O1AUDIO_EXT *e = (O1AUDIO_EXT *)fdo->DeviceExtension;
    aud_memzero(e, sizeof(*e));
    e->Fdo = fdo;
    KeInitializeMutex(&e->Lock, 0u);
    o1aud_state_init(&e->aud, O1AUDIO_TARGET_ID);

    e->LowerDevice = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!e->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_UNSUCCESSFUL;
    }
    if (NT_SUCCESS(IoCreateSymbolicLink(&symName, &devName))) {
        e->SymLinkCreated = 1;
    }
    if (NT_SUCCESS(IoRegisterShutdownNotification(fdo))) {
        e->ShutdownRegistered = 1;
    }

    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void aud_unload(DRIVER_OBJECT *drv) { (void)drv; }

typedef struct {
    UCHAR mj;
    PDRIVER_DISPATCH fn;
} O1AUD_MJ_ENTRY;

static const O1AUD_MJ_ENTRY g_aud_mj_table[] = {
    { IRP_MJ_CREATE,         aud_dispatch_create_close },
    { IRP_MJ_CLEANUP,        aud_dispatch_create_close },
    { IRP_MJ_CLOSE,          aud_dispatch_create_close },
    { IRP_MJ_DEVICE_CONTROL, aud_dispatch_ioctl        },
    { IRP_MJ_SHUTDOWN,       aud_dispatch_shutdown     },
    { IRP_MJ_POWER,          aud_dispatch_power        },
    { IRP_MJ_PNP,            aud_dispatch_pnp          },
};

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath) {
    (void)RegistryPath;
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = aud_dispatch_pass;
    }
    const O1AUD_MJ_ENTRY * volatile tbl = g_aud_mj_table;
    for (unsigned i = 0; i < (unsigned)(sizeof(g_aud_mj_table) / sizeof(g_aud_mj_table[0])); ++i) {
        DriverObject->MajorFunction[tbl[i].mj] = tbl[i].fn;
    }
    DriverObject->DriverExtension->AddDevice           = aud_add_device;
    DriverObject->DriverUnload                         = aud_unload;
    return STATUS_SUCCESS;
}

#endif /* !O1AUDIO_HOST_TEST */
