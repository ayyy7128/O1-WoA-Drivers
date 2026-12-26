/*
 * o1audio.c — XRING O1 Dual-Device Complete Audio Pipeline WDM Kernel Driver (v1.0.1.0)
 *
 * Targets:
 *   - Xiaomi Pad 7 Ultra (jinghu / XRING O1): -DO1AUDIO_TARGET_JINGHU=1
 *       * PMIC MLDO7 (1.8V VA) via O1SpmiFfaSync-serialized SPMI CH1 (0xE0001000, SID=15, 0x0A18..0x0A1B)
 *       * Pinmux (<0x800 PRJ-060 safe): I2C0/I2C1, I2S7/I2S8, gpio_len_enable (GPIO_109/110/122),
 *         SmartPA shared reset (GPIO_155), CS47L92 reset (GPIO_081)
 *       * I2C0 (0xEC100000): CS35L43 @ 0x40 (WUL), 0x41 (WUR) + CS35L45 @ 0x30 (TUL), 0x31 (TUR) [LOCKED MUTED]
 *       * I2C1 (0xEC101000): CS35L43 @ 0x42 (WDL), 0x43 (WDR) + CS35L45 @ 0x32 (TDL), 0x33 (TDR) [LOCKED MUTED]
 *       * I2C2 (0xEC102000): CS47L92 Madera Codec @ 0x1A (0x75 buckboost2 FORBIDDEN!)
 *       * ADSP Boot & IPC: vote_mng@0xE0106000 (m1_arbiter_lpctrl arb=2 ASP_ID=16) +
 *         LPIS_ACTRL@0xE1508000 + PERI_IPC1_NS@0xEC011000 (vc_id=5) +
 *         ADSP Image 0x41680000 -> Run 0x47D80000 + MBX 0x49280000 + PCM DMA 0x60000000
 *
 * Safety & Engineering Guarantees:
 *   - Pure WDM ARM64 freestanding (-mgeneral-regs-only, 0 SIMD/FP instructions)
 *   - 100% imports verified against Build 26200 ntoskrnl.exe
 *   - PRJ-060 TrustZone Firewall strictly enforced (< 0x800 on PERI_CRG/IOM/IOC & LPIS_IOM/IOC)
 *   - SmartPA anti-burn iron laws enforced on every boot, volume change, fault, and teardown
 */

#include <stddef.h>
#include <stdint.h>

#include "o1audio_ioctl.h"
#include "o1audio_smartpa.h"
#include "o1audio_halodsp.h"
#include "o1audio_portcls.h"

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
#define STATUS_BUFFER_OVERFLOW          ((NTSTATUS)0x80000005L)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_IMPLEMENTED          ((NTSTATUS)0xC0000002L)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_ACCESS_DENIED            ((NTSTATUS)0xC0000022L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_DATA_OVERRUN             ((NTSTATUS)0xC000003CL)
#define STATUS_DATA_LATE_ERROR          ((NTSTATUS)0xC000003DL)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009AL)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_DEVICE_HARDWARE_ERROR    ((NTSTATUS)0xC0000185L)
#define STATUS_NO_MATCH                 ((NTSTATUS)0xC0000272L)
#define STATUS_NOINTERFACE              ((NTSTATUS)0xC00002B9L)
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
#define IRP_MN_SET_POWER                0x02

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

typedef uint8_t  KIRQL;
typedef uint64_t KSPIN_LOCK;
typedef void (*PEXT_CALLBACK)(PVOID Timer, PVOID Context);
#define EX_TIMER_HIGH_RESOLUTION        0x00000004U

__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) PVOID    ExAllocateTimer(PEXT_CALLBACK Callback, PVOID CallbackContext, ULONG Attributes);
__declspec(dllimport) BOOLEAN  ExCancelTimer(PVOID Timer, PVOID Parameters);
__declspec(dllimport) BOOLEAN  ExDeleteTimer(PVOID Timer, BOOLEAN Cancel, BOOLEAN Wait, PVOID Parameters);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) BOOLEAN  ExSetTimer(PVOID Timer, LONGLONG DueTime, LONGLONG Period, PVOID Parameters);
__declspec(dllimport) NTSTATUS IoCreateDevice(DRIVER_OBJECT *, ULONG, PUNICODE_STRING, ULONG, ULONG, BOOLEAN, DEVICE_OBJECT **);
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING, PUNICODE_STRING);
__declspec(dllimport) KEVENT  *IoCreateSynchronizationEvent(PUNICODE_STRING, HANDLE *);
__declspec(dllimport) void     IoDeleteDevice(DEVICE_OBJECT *);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING);
__declspec(dllimport) NTSTATUS IoRegisterShutdownNotification(DEVICE_OBJECT *);
__declspec(dllimport) void     IoUnregisterShutdownNotification(DEVICE_OBJECT *);
__declspec(dllimport) void     IofCompleteRequest(IRP *, char);
__declspec(dllimport) KIRQL    KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *SpinLock);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char, BOOLEAN, LARGE_INTEGER *);
__declspec(dllimport) void     KeFlushQueuedDpcs(void);
__declspec(dllimport) void     KeInitializeEvent(KEVENT *, ULONG, BOOLEAN);
__declspec(dllimport) void     KeInitializeMutex(KMUTEX *, ULONG);
__declspec(dllimport) void     KeInitializeSpinLock(KSPIN_LOCK *SpinLock);
__declspec(dllimport) LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *PerformanceFrequency);
__declspec(dllimport) LONG     KeReleaseMutex(KMUTEX *, BOOLEAN);
__declspec(dllimport) void     KeReleaseSpinLock(KSPIN_LOCK *SpinLock, KIRQL NewIrql);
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
__declspec(dllimport) void     PoStartNextPowerIrp(IRP *);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *, ULONG, OBJECT_ATTRIBUTES *, HANDLE, PVOID, void (*)(PVOID), PVOID);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING, const WCHAR *);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *, ULONG, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *, LARGE_INTEGER *, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
__declspec(dllimport) NTSTATUS ZwReadFile(HANDLE, HANDLE, PVOID, PVOID, IO_STATUS_BLOCK *, PVOID, ULONG, LARGE_INTEGER *, ULONG *);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE, HANDLE, PVOID, PVOID, IO_STATUS_BLOCK *, PVOID, ULONG, LARGE_INTEGER *, ULONG *);

/* PortCls (portcls.sys) imports — all 6 verified against jinghu Build 26200 portcls.sys */
typedef NTSTATUS (*O1_PCPFNSTARTDEVICE)(DEVICE_OBJECT *DeviceObject, IRP *Irp, PVOID ResourceList);
__declspec(dllimport) NTSTATUS PcInitializeAdapterDriver(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPathName, PDRIVER_ADD_DEVICE AddDevice);
__declspec(dllimport) NTSTATUS PcAddAdapterDevice(DRIVER_OBJECT *DriverObject, DEVICE_OBJECT *PhysicalDeviceObject, O1_PCPFNSTARTDEVICE StartDevice, ULONG MaxObjects, ULONG DeviceExtensionSize);
__declspec(dllimport) NTSTATUS PcNewPort(O1_IPort **OutPort, const O1_GUID *ClassId);
__declspec(dllimport) NTSTATUS PcRegisterSubdevice(DEVICE_OBJECT *DeviceObject, const WCHAR *Name, PVOID Unknown);
__declspec(dllimport) NTSTATUS PcRegisterPhysicalConnection(DEVICE_OBJECT *DeviceObject, PVOID FromUnknown, ULONG FromPin, PVOID ToUnknown, ULONG ToPin);
__declspec(dllimport) NTSTATUS PcDispatchIrp(DEVICE_OBJECT *DeviceObject, IRP *Irp);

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

static int aud_ram_map(O1AUD_MMIO *m, uint64_t pa, SIZE_T len) {
    /* Normal Non-Cacheable (MmWriteCombined=2) for ADSP shared RAM / DMA rings:
     * avoids ARM64 Device-nGnRnE alignment faults (0x80000002) and matches Linux ioremap_wc */
    m->va = (volatile uint8_t *)MmMapIoSpace(pa, len, 2 /* MmWriteCombined */);
    m->mapped_len = m->va ? len : 0;
    m->safe_limit = (uint32_t)len;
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
    KEVENT        *SharedSyncEvent;
    HANDLE         SharedSyncHandle;
    volatile LONG  StopFlag;
    PVOID          WorkerObj;
    int            SymLinkCreated;
    int            ShutdownRegistered;
    int            HwMapped;

    /* PRJ-060 Guarded MMIO Windows */
    O1AUD_MMIO spmi;       /* 0xE0001000, size 0x1000 (SPMI CH1 for mldo7) */
    O1AUD_MMIO periCrg;    /* 0xEC001000, limit 0x800 */
    O1AUD_MMIO periIom;    /* 0xEC130000, limit 0x800 */
    O1AUD_MMIO perilIoc;   /* 0xEC138000, limit 0x800 */
    O1AUD_MMIO perirIoc;   /* 0xEC139000, limit 0x800 */
    O1AUD_MMIO lpisIom;    /* 0xE1506000, limit 0x800 */
    O1AUD_MMIO gpioLpis;   /* 0xE000C000, size 0x1000 (Bank2=+0x100 GPIO_064..080) */
    O1AUD_MMIO gpioPeri;   /* 0xEC128000, size 0x1000 */
    O1AUD_MMIO i2c0;       /* 0xEC100000 */
    O1AUD_MMIO i2c1;       /* 0xEC101000 (jinghu only) */
    O1AUD_MMIO i2c2;       /* 0xEC102000 (CS47L92 @ 0x1A) */
    O1AUD_MMIO i2c13;      /* 0xEC10D000 (HL5281 @ 0x42) */

    /* On-demand ADSP / IPC / Mailbox / DMA Windows */
    O1AUD_MMIO voteMng;    /* 0xE0106000, size 0x1000 */
    O1AUD_MMIO lpisActrl;  /* 0xE1508000, size 0x1000 */
    O1AUD_MMIO ipc;        /* 0xEC011000, size 0x1000 */
    O1AUD_MMIO adspMbx;    /* 0x49280000, size 0x4000 */
    O1AUD_MMIO adspDma;    /* 0x60000000, size 0x10000 */
    O1AUD_MMIO audif;      /* 0xE1310000 (mapped only after ASP ON) */
    O1AUD_MMIO dmac;       /* 0xED014000 */

    uint32_t   i2cClkMask;
    uint8_t    vaPwrReg;
    uint8_t    vaVsetReg;
    uint8_t    vaEnOk;
    uint8_t    _vaPad;

    uint32_t   adspBooted;
    uint32_t   adspPowerState;
    uint32_t   adspVoteRc;
    uint32_t   adspIpcTxCnt;
    uint32_t   adspIpcRxCnt;
    uint32_t   adspLastRspCmd;
    uint32_t   adspLastRspRes;
    uint32_t   adspSmemROff;
    uint32_t   adspSmemWOff;

    /* Scratch buffers in DevExt (keeps kernel stack tiny -> 0 __chkstk!) */
    O1AudAdspMsg txMsg;
    O1AudAdspMsg rxMsg;

    /* Physically contiguous WaveRT-ready DMA ring buffers (64 KB each) */
    uint8_t   *renderDmaVa;
    uint64_t   renderDmaPa;
    uint8_t   *captureDmaVa;
    uint64_t   captureDmaPa;

    O1AudPcmRing      renderRing;
    O1AudPcmRing      captureRing;
    O1AudPcmSanitizer sanitizer;
    O1AudLinearCond   waveCond;
    uint32_t          renderWrittenFrames;

    O1AudState        aud;
    O1HaloDspInfo     haloDsp[O1AUDIO_MAX_SMARTPA];
    uint32_t          haloInitDone;

    /* Native Windows 11 PortCls WaveRT + Topology state */
    KMUTEX            pumpCtrlLock;       /* Serializes pump start/force-stop (NEVER taken by pump thread!) */
    uint32_t          portclsBound;
    int32_t           ksVolDb16[2];       /* Windows KS volume L/R (16.16 dB, -66..0 dB) */
    uint32_t          ksMuted[2];         /* Windows KS mute L/R (0=unmuted, 1=muted) */
    volatile int32_t  ksGainQ15[2];       /* Lock-free per-channel Q15 software gain (0..32768) */
    uint32_t          topoLogCnt;         /* Rate-limited diagnostic trace counter */
    volatile LONG     waveStreamActive;   /* 1 while active WaveRT stream is in KSSTATE_RUN */
    volatile LONG     wavePumpState;      /* 0=STOPPED, 1=RUNNING/KEEPALIVE, 2=EXITING */
    volatile LONG     waveForceStop;      /* 1 to force immediate PA mute & ADSP shutdown */
    volatile LONG     Removing;           /* 1 during PnP STOP/REMOVE to prevent re-arming pump */
    uint32_t          waveKeepAliveHits;  /* Count of instant 0ms warm-PA stream restarts */
    uint32_t          lastEvCnt;
    uint32_t          lastGpCnt;
    uint32_t          lastWpCnt;
    uint32_t          lastWpLate;
    uint32_t          lastWpOvr;
    uint32_t          lastDtMinUs;
    uint32_t          lastDtMaxUs;
    KEVENT            waveKickEvent;      /* Pulsed by 1ms EX_TIMER DPC & SetWritePacket */
    KEVENT            waveReadyEvent;     /* Signaled once ADSP+8xPA are live */
    PVOID             wavePumpObj;
    void             *activeStream;       /* O1_WAVERT_STREAM* */
    int16_t           periodScratch[960 * 2]; /* 3840B 20ms stereo scratch (zero kernel stack!) */
    uint8_t           dpcPktScratch[4096];    /* Non-paged DPC packet scratch (<= 4KB/packet) */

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

static void aud_pcm_dump_flush(const void *buf, ULONG len) {
    if (!buf || len == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\wavert_cap.pcm");
    OBJECT_ATTRIBUTES oa;
    aud_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x240u;
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    aud_memzero(&iosb, sizeof(iosb));
    if (NT_SUCCESS(ZwCreateFile(&h, 0x40100080u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x22u, NULL, 0u)) && h) {
        (void)ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)buf, len, NULL, NULL);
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
 * O1SpmiFfaSync-Serialized SPMI CH1 Helper (PMIC MLDO7 1.8V VA)
 * ========================================================================= */

static int aud_spmi_ch1_xfer(O1AUDIO_EXT *e, uint16_t reg, uint8_t *val, int write) {
    if (!e->spmi.va || !val) return -1;
    uint32_t cmd = 0x80000000u |
                   ((uint32_t)O1AUD_SPMI_SID << 24) |
                   ((uint32_t)reg << 8) |
                   (write ? O1AUD_SPMI_EXT_WRITEL : O1AUD_SPMI_EXT_READL);
    if (write) {
        aud_mmio_wr32(&e->spmi, O1AUD_SPMI_CH1_DATA, (uint32_t)(*val));
    }
    aud_mmio_wr32(&e->spmi, O1AUD_SPMI_CH1_ENTRY, cmd);
    for (unsigned i = 0; i < 400u; ++i) {
        uint32_t st = aud_mmio_rd32(&e->spmi, O1AUD_SPMI_CH1_ENTRY);
        uint32_t flags = st & ((1u << 29) | (1u << 30));
        if (flags == 0u) { KeStallExecutionProcessor(5u); continue; }
        if (flags == (1u << 29)) {
            if (!write) *val = (uint8_t)(aud_mmio_rd32(&e->spmi, O1AUD_SPMI_CH1_DATA) & 0xFFu);
            return 0;
        }
        return -2;
    }
    return -3;
}

static void aud_enable_mldo7_va_locked(O1AUDIO_EXT *e) {
    e->vaEnOk = 0u;
    if (!e->spmi.va) return;

    if (e->SharedSyncEvent) {
        LARGE_INTEGER to;
        to.QuadPart = -50000000LL; /* 5 s */
        (void)KeWaitForSingleObject(e->SharedSyncEvent, 0, 0, 0, &to);
    }

    uint8_t vset = O1AUD_PMIC_MLDO7_VSET_1800MV; /* 1800 mV */
    uint8_t lp   = 0x00u;                        /* normal mode */
    uint8_t en   = 0x01u;                        /* enable */
    int rc0 = aud_spmi_ch1_xfer(e, O1AUD_PMIC_MLDO7_SW_VSET, &vset, 1);
    int rc1 = aud_spmi_ch1_xfer(e, O1AUD_PMIC_MLDO7_LP_REG,  &lp,   1);
    int rc2 = aud_spmi_ch1_xfer(e, O1AUD_PMIC_MLDO7_PWR_REG, &en,   1);
    KeStallExecutionProcessor(300u); /* >=240 us per pmic_regulator_def.h */
    uint8_t pwr_rb = 0u, vset_rb = 0u;
    int rc3 = aud_spmi_ch1_xfer(e, O1AUD_PMIC_MLDO7_PWR_REG, &pwr_rb,  0);
    int rc4 = aud_spmi_ch1_xfer(e, O1AUD_PMIC_MLDO7_VR_VSET, &vset_rb, 0);

    if (e->SharedSyncEvent) {
        (void)KeSetEvent(e->SharedSyncEvent, 0, 0);
    }

    e->vaPwrReg  = pwr_rb;
    e->vaVsetReg = vset_rb;
    e->vaEnOk    = (rc0 == 0 && rc1 == 0 && rc2 == 0 && rc3 == 0 && rc4 == 0 && (pwr_rb & 0x80u)) ? 1u : 0u;
}

/* =========================================================================
 * PERI_CRG (<0x800 PRJ-060 Safe), Pinmux, DW-APB GPIO & DW-APB I2C Master
 * ========================================================================= */

static int aud_peri_i2c_check_or_enable_clk(O1AUDIO_EXT *e, uint32_t bit) {
    if (bit >= 32u) return 0;
    uint32_t mask = 1u << bit;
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
    const O1AUD_MMIO *bank = &e->gpioPeri;
    uint32_t bank_off = 0u, bit = 0u;
    if (gpio >= 64u && gpio <= 80u)        { bank = &e->gpioLpis; bank_off = 0x100u; bit = gpio - 64u; }
    else if (gpio >= 81u && gpio <= 112u)  { bank_off = 0x000u; bit = gpio - 81u;  }
    else if (gpio >= 113u && gpio <= 144u) { bank_off = 0x080u; bit = gpio - 113u; }
    else if (gpio >= 145u && gpio <= 170u) { bank_off = 0x100u; bit = gpio - 145u; }
    else if (gpio >= 177u && gpio <= 182u) { bank_off = 0x100u; bit = 26u + (gpio - 177u); }
    else return -1;
    if (!bank->va) return -1;

    uint32_t sub = bit & 15u;
    uint32_t dr_off = bank_off + ((bit < 16u) ? 0x08u : 0x0Cu);
    uint32_t dr_val = (1u << (sub + 16u)) | (high ? (1u << sub) : 0u);
    aud_mmio_wr32(bank, dr_off, dr_val);
    uint32_t ddr = aud_mmio_rd32(bank, bank_off + 0x04u);
    aud_mmio_wr32(bank, bank_off + 0x04u, ddr | (1u << bit));
    return 0;
}

static void aud_config_pinmux_and_resets_locked(O1AUDIO_EXT *e) {
    /* All offsets verified strictly < 0x800 (PRJ-060 NS window safe) */
    if (e->periIom.va) {
        /* I2C0 (PAD_GPIO_116/117) -> func 1 */
        aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO116_I2C0, 1u);
        aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO117_I2C0, 1u);
        if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU) {
            /* I2C1 (PAD_GPIO_120/121) -> func 1 */
            aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO120_I2C1, 1u);
            aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO121_I2C1, 1u);
            /* gpio_len_enable (GPIO_109/110/122) + SmartPA reset (GPIO_155) + CS47L92 reset (GPIO_081) -> GPIO func 0 */
            aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO109, 0u);
            aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO110, 0u);
            aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO122, 0u);
            aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO155, 0u);
            aud_mmio_wr32(&e->periIom, O1AUD_PERI_IOM_GPIO081, 0u);
        }
    }

    if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU) {
        /* Enable SmartPA/I2C level shifters (gpio_len_enable = output-high in live_fdt.dts) */
        (void)aud_gpio_set_impl(e, O1AUD_GPIO_JINGHU_LEN0, 1);
        (void)aud_gpio_set_impl(e, O1AUD_GPIO_JINGHU_LEN1, 1);
        (void)aud_gpio_set_impl(e, O1AUD_GPIO_JINGHU_LEN2, 1);

        /* Release SmartPA shared reset (GPIO_155) and CS47L92 reset (GPIO_081) with spec pulse */
        (void)aud_gpio_set_impl(e, O1AUD_GPIO_JINGHU_PA_ALL_RST, 0);
        (void)aud_gpio_set_impl(e, O1AUD_GPIO_CS47L92_RESET,     0);
        aud_delay_us_impl(NULL, 3000u);
        (void)aud_gpio_set_impl(e, O1AUD_GPIO_JINGHU_PA_ALL_RST, 1);
        (void)aud_gpio_set_impl(e, O1AUD_GPIO_CS47L92_RESET,     1);
        /* Match cs35l43.c L3676: wait 210 ms for Cirrus SmartPA OTP/ROM boot */
        aud_delay_us_impl(NULL, 210000u);
    }

    /* Configure I2S7 (GPIO_041..044), I2S8 (GPIO_045..048) & CS35L45 boost pin (GPIO_066) */
    if (e->lpisIom.va) {
        for (uint32_t i = 0u; i < 4u; ++i) {
            aud_mmio_wr32(&e->lpisIom, O1AUD_LPIS_IOM_I2S7_BASE + i * 4u, 2u);
            if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU) {
                aud_mmio_wr32(&e->lpisIom, O1AUD_LPIS_IOM_I2S8_BASE + i * 4u, 2u);
            }
        }
        if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU) {
            aud_mmio_wr32(&e->lpisIom, O1AUD_LPIS_IOM_GPIO066, 0u); /* func 0 = GPIO */
            (void)aud_gpio_set_impl(e, O1AUD_GPIO_JINGHU_BOOST_EN, 0); /* Off until playback */
        }
    }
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
    if (aud_mmio_rd32(b, 0xFCu) != 0x44570140u) return 0;
    for (uint32_t i = 0; i < 2000u; ++i) {
        if ((aud_mmio_rd32(b, 0x70u) & 0x21u) == 0u) break;
        KeStallExecutionProcessor(10u);
    }
    if (!dw_i2c_set_en(b, 0)) return 0;
    aud_mmio_wr32(b, 0x30u, 0u);
    aud_mmio_wr32(b, 0x00u, 0x65u); /* Fast Master 400kHz + Restart + SlaveDis */
    aud_mmio_wr32(b, 0x1Cu, 0x58u);
    aud_mmio_wr32(b, 0x20u, 0xA4u);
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
        if (rx_len == 0u && i + 1u == tx_len) cmd |= 0x200u;
        aud_mmio_wr32(b, 0x10u, cmd);
    }

    uint32_t r_issued = 0u, r_got = 0u, elapsed = 0u;
    while (!aborted && r_got < rx_len && elapsed < 100000u) {
        if (aud_mmio_rd32(b, 0x34u) & (1u << 6)) { (void)aud_mmio_rd32(b, 0x54u); aborted = 1; break; }
        while (r_issued < rx_len && (r_issued - r_got) < 8u) {
            uint32_t cmd = 0x100u;
            if (r_issued == 0u) cmd |= 0x400u;
            if (r_issued + 1u == rx_len) cmd |= 0x200u;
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

static int aud_i2c_rd_blk_impl(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint8_t *out, uint32_t len) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    if (!o1aud_i2c_target_is_allowed(e->aud.target_id, bus, addr7)) return -1;
    const O1AUD_MMIO *b = aud_i2c_bus(e, bus);
    if (!b || !b->va || !out || len == 0u || len > O1HALO_I2C_BURST_MAX) return -1;
    uint8_t tx[4] = {
        (uint8_t)(reg32 >> 24), (uint8_t)(reg32 >> 16),
        (uint8_t)(reg32 >> 8),  (uint8_t)(reg32 & 0xFFu)
    };
    return dw_i2c_xfer_raw(b, addr7, tx, 4u, out, len);
}

static int aud_i2c_wr_blk_impl(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, const uint8_t *data, uint32_t len) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    if (!o1aud_i2c_target_is_allowed(e->aud.target_id, bus, addr7)) return -1;
    const O1AUD_MMIO *b = aud_i2c_bus(e, bus);
    if (!b || !b->va || !data || len == 0u || len > O1HALO_I2C_BURST_MAX) return -1;
    uint8_t tx[4u + O1HALO_I2C_BURST_MAX];
    tx[0] = (uint8_t)(reg32 >> 24);
    tx[1] = (uint8_t)(reg32 >> 16);
    tx[2] = (uint8_t)(reg32 >> 8);
    tx[3] = (uint8_t)(reg32 & 0xFFu);
    aud_memcpy(tx + 4u, data, len);
    return dw_i2c_xfer_raw(b, addr7, tx, 4u + len, NULL, 0u);
}

static const O1AUD_MMIO *aud_blk_ptr(O1AUDIO_EXT *e, O1AudMmioBlock blk) {
    switch (blk) {
    case O1AUD_BLK_PERI_CRG:  return &e->periCrg;
    case O1AUD_BLK_PERI_IOM:  return &e->periIom;
    case O1AUD_BLK_PERIL_IOC: return &e->perilIoc;
    case O1AUD_BLK_PERIR_IOC: return &e->perirIoc;
    case O1AUD_BLK_LPIS_IOM:  return &e->lpisIom;
    case O1AUD_BLK_AUDIF:     return &e->audif;
    case O1AUD_BLK_AXI_DMAC:  return &e->dmac;
    case O1AUD_BLK_IPC:       return &e->ipc;
    default:                  return NULL;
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
    ops->i2c_rd_blk  = aud_i2c_rd_blk_impl;
    ops->i2c_wr_blk  = aud_i2c_wr_blk_impl;
    ops->gpio_set    = aud_gpio_set_impl;
    ops->delay_us    = aud_delay_us_impl;
}

/* Read a firmware/calibration file from \??\C:\Windows\O1Drivers\o1audio\fw\... at PASSIVE_LEVEL */
static int aud_read_fw_file(const WCHAR *nt_path, uint8_t *buf, uint32_t max_len, uint32_t *out_len) {
    if (!nt_path || !buf || max_len == 0u || !out_len) return -1;
    *out_len = 0u;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, nt_path);
    OBJECT_ATTRIBUTES oa;
    aud_memzero(&oa, sizeof(oa));
    oa.Length     = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x240u; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
    HANDLE h = NULL;
    IO_STATUS_BLOCK iosb;
    aud_memzero(&iosb, sizeof(iosb));
    NTSTATUS st = ZwCreateFile(&h, 0x80100080u /* GENERIC_READ|SYNCHRONIZE|FILE_READ_ATTRIBUTES */,
                               &oa, &iosb, NULL, 0x80u, 1u /* FILE_SHARE_READ */,
                               1u /* FILE_OPEN */, 0x20u /* FILE_SYNCHRONOUS_IO_NONALERT */, NULL, 0u);
    if (!NT_SUCCESS(st) || !h) return -2;

    uint32_t total = 0u;
    while (total < max_len) {
        aud_memzero(&iosb, sizeof(iosb));
        st = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf + total, max_len - total, NULL, NULL);
        if (!NT_SUCCESS(st) || iosb.Information == 0u) break;
        total += (uint32_t)iosb.Information;
    }
    ZwClose(h);
    *out_len = total;
    return (total > 0u) ? 0 : -3;
}

/* Load stock Halo DSP firmware, per-speaker tuning & factory ReDC into all 8 jinghu PAs */
static void aud_load_halo_dsp_all_locked(O1AUDIO_EXT *e) {
    if (!e || e->aud.target_id != O1AUDIO_TARGET_ID_JINGHU || e->aud.pa_present_mask == 0u) return;

    uint8_t *wmfw_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 65536u, O1AUDIO_POOL_TAG);
    uint8_t *bin1_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 24576u, O1AUDIO_POOL_TAG);
    uint8_t *bin2_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 16384u, O1AUDIO_POOL_TAG);
    if (!wmfw_buf || !bin1_buf || !bin2_buf) {
        if (wmfw_buf) ExFreePoolWithTag(wmfw_buf, O1AUDIO_POOL_TAG);
        if (bin1_buf) ExFreePoolWithTag(bin1_buf, O1AUDIO_POOL_TAG);
        if (bin2_buf) ExFreePoolWithTag(bin2_buf, O1AUDIO_POOL_TAG);
        return;
    }

    /* Wait briefly for C: volume if called very early in boot */
    uint32_t wmfw43_len = 0u;
    int got_l43 = -1;
    for (uint32_t tries = 0u; tries < 6u; ++tries) {
        got_l43 = aud_read_fw_file(L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\cs35l43-dsp1-spk-prot.wmfw",
                                   wmfw_buf, 65536u, &wmfw43_len);
        if (got_l43 == 0) break;
        aud_delay_us_impl(NULL, 500000u);
    }

    /* Load factory ReDC calibration (crus_calr.bin: 8 LE u32s = WUL,WUR,WDL,WDR,TUL,TUR,TDL,TDR) */
    uint32_t calr_raw[8] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    uint32_t calr_len = 0u;
    if (aud_read_fw_file(L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\crus_calr.bin",
                         bin2_buf, 64u, &calr_len) == 0 && calr_len >= 32u) {
        for (uint32_t i = 0u; i < 8u; ++i) calr_raw[i] = o1halo_rd_le32(bin2_buf + i * 4u);
    }
    /* Map e->aud.pa[0..7] (WUL,WUR,TUL,TUR,WDL,WDR,TDL,TDR) -> crus_calr.bin slot index */
    static const uint8_t pa_to_calr[8] = { 0u, 1u, 4u, 5u, 2u, 3u, 6u, 7u };

    static const WCHAR *const bin1_paths[8] = {
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\WUL-cs35l43-dsp1-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\WUR-cs35l43-dsp1-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TUL-cs35l45-dsp1-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TUR-cs35l45-dsp1-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\WDL-cs35l43-dsp1-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\WDR-cs35l43-dsp1-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TDL-cs35l45-dsp1-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TDR-cs35l45-dsp1-spk-prot.bin",
    };
    static const WCHAR *const bin2_paths[8] = {
        NULL,
        NULL,
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TUL-cs35l45-delta-music-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TUR-cs35l45-delta-music-spk-prot.bin",
        NULL,
        NULL,
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TDL-cs35l45-delta-music-spk-prot.bin",
        L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\TDR-cs35l45-delta-music-spk-prot.bin",
    };

    O1AudOps ops;
    aud_make_ops(e, &ops);
    e->aud.pa_dsp_mask = 0u;
    int32_t dsp_rc[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };

    /* Pass 1: Boot all 4x CS35L43 Woofers (indices 0, 1, 4, 5) using cached cs35l43 wmfw */
    if (got_l43 == 0 && wmfw43_len > 24u) {
        for (uint32_t i = 0u; i < e->aud.pa_count && i < 8u; ++i) {
            if (!e->aud.pa[i].present || e->aud.pa[i].chip_type != O1AUDIO_PA_CS35L43_WOOFER) continue;
            uint32_t b1_len = 0u;
            if (aud_read_fw_file(bin1_paths[i], bin1_buf, 24576u, &b1_len) != 0) {
                dsp_rc[i] = -10;
                continue;
            }
            dsp_rc[i] = (int32_t)o1halo_boot_one_pa(
                &ops, &e->aud, i, wmfw_buf, wmfw43_len,
                bin1_buf, b1_len, NULL, 0u, calr_raw[pa_to_calr[i]], &e->haloDsp[i]);
        }
    }

    /* Pass 2: Boot all 4x CS35L45 Tweeters (indices 2, 3, 6, 7) using cached cs35l45 wmfw */
    uint32_t wmfw45_len = 0u;
    if (aud_read_fw_file(L"\\??\\C:\\Windows\\O1Drivers\\o1audio\\fw\\cs35l45-dsp1-spk-prot.wmfw",
                         wmfw_buf, 65536u, &wmfw45_len) == 0 && wmfw45_len > 24u) {
        for (uint32_t i = 0u; i < e->aud.pa_count && i < 8u; ++i) {
            if (!e->aud.pa[i].present || e->aud.pa[i].chip_type != O1AUDIO_PA_CS35L45_TWEETER) continue;
            uint32_t b1_len = 0u, b2_len = 0u;
            if (aud_read_fw_file(bin1_paths[i], bin1_buf, 24576u, &b1_len) != 0 ||
                aud_read_fw_file(bin2_paths[i], bin2_buf, 16384u, &b2_len) != 0) {
                dsp_rc[i] = -11;
                continue;
            }
            dsp_rc[i] = (int32_t)o1halo_boot_one_pa(
                &ops, &e->aud, i, wmfw_buf, wmfw45_len,
                bin1_buf, b1_len, bin2_buf, b2_len, calr_raw[pa_to_calr[i]], &e->haloDsp[i]);
        }
    }

    ExFreePoolWithTag(bin2_buf, O1AUDIO_POOL_TAG);
    ExFreePoolWithTag(bin1_buf, O1AUDIO_POOL_TAG);
    ExFreePoolWithTag(wmfw_buf, O1AUDIO_POOL_TAG);
    e->haloInitDone = 1u;

    aud_log_str(e, "HALO_DSP dsp_mask="); aud_log_hex(e, e->aud.pa_dsp_mask, 2);
    aud_log_str(e, " wm43="); aud_log_hex(e, wmfw43_len, 4);
    aud_log_str(e, " wm45="); aud_log_hex(e, wmfw45_len, 4);
    aud_log_str(e, " calr_len="); aud_log_hex(e, calr_len, 2);
    aud_log_str(e, "\r\n");
    for (uint32_t i = 0u; i < e->aud.pa_count && i < 8u; ++i) {
        O1HaloDspInfo *hi = &e->haloDsp[i];
        aud_log_str(e, "  DSP "); aud_log_str(e, e->aud.pa[i].label);
        aud_log_str(e, " rc="); aud_log_hex(e, (uint32_t)dsp_rc[i], 2);
        aud_log_str(e, " run="); aud_log_hex(e, hi->running, 2);
        aud_log_str(e, " hst="); aud_log_hex(e, hi->halo_state, 2);
        aud_log_str(e, " fw="); aud_log_hex(e, hi->fw_id, 6);
        aud_log_str(e, " algs="); aud_log_hex(e, hi->n_algs, 2);
        aud_log_str(e, " blks="); aud_log_hex(e, hi->blocks_written, 4);
        aud_log_str(e, " cal="); aud_log_hex(e, hi->cal_r, 4);
        if (!hi->running) {
            aud_log_str(e, " ccm="); aud_log_hex(e, hi->dbg_ccm, 4);
            aud_log_str(e, " s1="); aud_log_hex(e, hi->dbg_scr1, 6);
            aud_log_str(e, " vio="); aud_log_hex(e, hi->dbg_vio, 6);
        } else if (e->aud.pa[i].chip_type == O1AUDIO_PA_CS35L45_TWEETER) {
            aud_log_str(e, " cspl="); aud_log_hex(e, hi->cspl_state, 2);
            aud_log_str(e, " mbx="); aud_log_hex(e, hi->mbox_sts, 2);
        } else {
            aud_log_str(e, " ast="); aud_log_hex(e, hi->audio_state, 2);
        }
        aud_log_str(e, "\r\n");
    }
    aud_log_flush(e);
}

/* =========================================================================
 * XRING O1 ADSP Boot (vote_mng@0xE0106000 + LPIS_ACTRL@0xE1508000) &
 * PERI_IPC1_NS (0xEC011000, vc_id=5) + Shared Mailbox (0x49280000)
 * ========================================================================= */

static int aud_adsp_vote_power_locked(O1AUDIO_EXT *e, uint32_t on) {
    if (!e->voteMng.va) return -1;
    uint32_t bit = 1u << O1AUD_VOTE_ASP_ARB;
    uint32_t tries = 0u;
    while ((aud_mmio_rd32(&e->voteMng, O1AUD_VOTE_M1_ACK) & bit) == 0u) {
        if (++tries > 500u) return -2;
        aud_delay_us_impl(NULL, 1000u);
    }
    aud_mmio_wr32(&e->voteMng, O1AUD_VOTE_M1_MSG_ARB2 + 0x0u, O1AUD_VOTE_ASP_REG_ID);
    aud_mmio_wr32(&e->voteMng, O1AUD_VOTE_M1_MSG_ARB2 + 0x4u, on ? 1u : 0u);
    aud_mmio_wr32(&e->voteMng, O1AUD_VOTE_M1_MSG_ARB2 + 0x8u, 0xFFu);
    aud_mmio_wr32(&e->voteMng, O1AUD_VOTE_M1_MSG_ARB2 + 0xCu, 0u);
    aud_mmio_wr32(&e->voteMng, O1AUD_VOTE_M1_EN, bit);

    tries = 0u;
    while ((aud_mmio_rd32(&e->voteMng, O1AUD_VOTE_M1_ACK) & bit) == 0u) {
        if (++tries > 500u) return -3;
        aud_delay_us_impl(NULL, 1000u);
    }
    e->adspVoteRc = aud_mmio_rd32(&e->voteMng, O1AUD_VOTE_M1_MSG_ARB2 + 0x8u);
    return (e->adspVoteRc == 0u) ? 0 : -4;
}

static int aud_adsp_copy_image_locked(O1AUDIO_EXT *e) {
    /* Copy 10 MB preloaded ADSP image 0x41680000 -> 0x47D80000 in 1 MB chunks (Normal NC) */
    const uint32_t chunk = 0x00100000u;
    for (uint32_t off = 0u; off < O1AUD_ADSP_IMG_SIZE; off += chunk) {
        volatile uint64_t *src = (volatile uint64_t *)MmMapIoSpace(O1AUD_PA_ADSP_IMG + off, chunk, 2);
        volatile uint64_t *dst = (volatile uint64_t *)MmMapIoSpace(O1AUD_PA_ADSP_RUN + off, chunk, 2);
        if (!src || !dst) {
            if (src) MmUnmapIoSpace((PVOID)src, chunk);
            if (dst) MmUnmapIoSpace((PVOID)dst, chunk);
            return -1;
        }
        for (uint32_t i = 0u; i < chunk / 8u; ++i) {
            dst[i] = src[i];
        }
        __asm__ volatile("dsb sy" ::: "memory");
        MmUnmapIoSpace((PVOID)dst, chunk);
        MmUnmapIoSpace((PVOID)src, chunk);
    }
    (void)e;
    return 0;
}

static int aud_adsp_boot_locked(O1AUDIO_EXT *e) {
    if (e->adspBooted) return 0;

    if (!e->voteMng.va)   (void)aud_mmio_map(&e->voteMng,   O1AUD_PA_VOTE_MNG_LPCTRL, 0x1000u, 0x1000u);
    if (!e->lpisActrl.va) (void)aud_mmio_map(&e->lpisActrl, O1AUD_PA_LPIS_ACTRL,      0x1000u, 0x1000u);
    if (!e->ipc.va)       (void)aud_mmio_map(&e->ipc,       O1AUD_PA_PERI_IPC1_NS,    0x1000u, 0x1000u);
    if (!e->adspMbx.va)   (void)aud_ram_map(&e->adspMbx,    O1AUD_PA_ADSP_MBX,        O1AUD_ADSP_MBX_SIZE);
    if (!e->adspDma.va)   (void)aud_ram_map(&e->adspDma,    O1AUD_PA_ADSP_PCM_DMA,    O1AUD_ADSP_PCM_DMA_SIZE);

    if (!e->voteMng.va || !e->lpisActrl.va || !e->ipc.va || !e->adspMbx.va || !e->adspDma.va) {
        return -1;
    }

    e->aud.ipc_status_word = aud_mmio_rd32(&e->ipc, 0x0900u); /* IPCM_CFG_STAT */

    /* Check preloaded ADSP image header at 0x41680000 */
    if (e->aud.adsp_shmem_magic == 0u || e->aud.adsp_shmem_magic == 0xFFFFFFFFu) {
        volatile uint32_t *hdr = (volatile uint32_t *)MmMapIoSpace(O1AUD_PA_ADSP_IMG, 0x1000u, 0);
        if (hdr) {
            e->aud.adsp_shmem_magic = hdr[0];
            __asm__ volatile("dsb ld" ::: "memory");
            MmUnmapIoSpace((PVOID)hdr, 0x1000u);
        }
    }
    if (e->aud.adsp_shmem_magic == 0u || e->aud.adsp_shmem_magic == 0xFFFFFFFFu) {
        aud_log_str(e, "ADSP_BOOT aborted: no image @ 0x41680000 magic=");
        aud_log_hex(e, e->aud.adsp_shmem_magic, 8);
        aud_log_str(e, "\r\n");
        aud_log_flush(e);
        return -2;
    }

    uint32_t cur_st = aud_mmio_rd32(&e->lpisActrl, O1AUD_LPIS_AUDSYS_PWR_STATE);
    e->adspPowerState = cur_st;

    /* Copy ADSP image & init mailbox rings BEFORE voting ASP power-on */
    if (cur_st != 1u && cur_st != 2u) {
        if (aud_adsp_copy_image_locked(e) != 0) return -3;
        o1aud_mbx_init(e->adspMbx.va, (uint32_t)O1AUD_PA_ADSP_MBX);
    }

    aud_mmio_wr32(&e->lpisActrl, O1AUD_LPIS_ACPU2ADSP_IRQ_LOCK, 1u);

    if (cur_st == 3u) {
        for (uint32_t t = 0u; t < 500u; ++t) {
            if (aud_mmio_rd32(&e->lpisActrl, O1AUD_LPIS_AUDSYS_PD_DONE) == 0u) break;
            aud_delay_us_impl(NULL, 1000u);
        }
    }

    int vrc = 0;
    if (cur_st != 1u && cur_st != 2u) {
        vrc = aud_adsp_vote_power_locked(e, 1u);
        if (vrc != 0) {
            aud_log_str(e, "ADSP_BOOT vote_mng failed rc="); aud_log_hex(e, (uint32_t)vrc, 8);
            aud_log_str(e, " vote_ack="); aud_log_hex(e, e->adspVoteRc, 8);
            aud_log_str(e, "\r\n");
            aud_log_flush(e);
            return -4;
        }
    }

    /* Wait for ADSP firmware to signal AUDSYS_POWERON_STATE (1) or PREPARE_POWERDOWN (2) */
    uint32_t pwr_st = aud_mmio_rd32(&e->lpisActrl, O1AUD_LPIS_AUDSYS_PWR_STATE);
    for (uint32_t t = 0u; t < 1000u && pwr_st != 1u && pwr_st != 2u; ++t) {
        aud_delay_us_impl(NULL, 1000u);
        pwr_st = aud_mmio_rd32(&e->lpisActrl, O1AUD_LPIS_AUDSYS_PWR_STATE);
    }
    e->adspPowerState = pwr_st;
    e->adspBooted = (pwr_st == 1u || pwr_st == 2u) ? 1u : 0u;

    /* Snapshot MBX heads right after ADSP boot so we see if ADSP touched 0x49280000 */
    volatile O1AudMbxHead *txh = (volatile O1AudMbxHead *)e->adspMbx.va;
    uint32_t rx_off = (uint32_t)sizeof(O1AudMbxHead) + O1AUD_MBX_AP_DSP_BLKS * O1AUD_MBX_BLK_SIZE;
    volatile O1AudMbxHead *rxh = (volatile O1AudMbxHead *)(e->adspMbx.va + rx_off);
    __asm__ volatile("dsb ld" ::: "memory");

    aud_log_str(e, "ADSP_BOOT magic="); aud_log_hex(e, e->aud.adsp_shmem_magic, 8);
    aud_log_str(e, " vote_rc="); aud_log_hex(e, e->adspVoteRc, 4);
    aud_log_str(e, " pwr_st="); aud_log_hex(e, pwr_st, 4);
    aud_log_str(e, " booted="); aud_log_hex(e, e->adspBooted, 2);
    aud_log_str(e, " ipc_cfg="); aud_log_hex(e, e->aud.ipc_status_word, 8);
    aud_log_str(e, " txBase="); aud_log_hex(e, txh->msg_base, 8);
    aud_log_str(e, " rxBase="); aud_log_hex(e, rxh->msg_base, 8);
    aud_log_str(e, " rxPut="); aud_log_hex(e, rxh->put_msg_cnt, 4);
    aud_log_str(e, "\r\n");
    aud_log_flush(e);
    return e->adspBooted ? 0 : -5;
}

/* PERI_IPC1_NS (0xEC011000) tx_mbox=5 (src=2, dst=23, bypass_prot=1, fast_ack=1) */
static int aud_ipc_send_adsp_locked(O1AUDIO_EXT *e, const O1AudAdspMsg *msg, uint32_t len) {
    if (!e->ipc.va || !e->adspMbx.va || !msg) return -1;
    if (o1aud_mbx_put(e->adspMbx.va, msg, len) != 0) return -2;

    const uint32_t m = O1AUD_IPC_TX_MBOX;
    const uint32_t src_mask = 1u << O1AUD_IPC_SRC_CHN;
    const uint32_t dst_mask = 1u << O1AUD_IPC_DST_CHN;
    const uint32_t base = m * 0x40u;

    /* 1. Acquire TX mailbox source */
    for (uint32_t t = 0u; t < 200u; ++t) {
        if (aud_mmio_rd32(&e->ipc, base + 0x00u) == 0u) break;
        aud_delay_us_impl(NULL, 500u);
    }
    int got_src = 0;
    for (uint32_t t = 0u; t < 10u; ++t) {
        aud_mmio_wr32(&e->ipc, base + 0x00u, src_mask);
        if (aud_mmio_rd32(&e->ipc, base + 0x00u) == src_mask) { got_src = 1; break; }
        KeStallExecutionProcessor(10u);
    }
    if (!got_src) return -3;

    /* 2. Configure MODE=0 (manual ack), DSET, MSET */
    aud_mmio_wr32(&e->ipc, base + 0x10u, 0u);
    aud_mmio_wr32(&e->ipc, base + 0x04u, dst_mask);
    aud_mmio_wr32(&e->ipc, base + 0x14u, dst_mask | src_mask);

    /* 3. Write up to 60 bytes (15 u32 words: 0..6 -> DR, 7..14 -> DR_NEW) */
    uint32_t copy_bytes = (len > 60u) ? 60u : len;
    uint32_t nwords = (copy_bytes + 3u) / 4u;
    const uint8_t *raw = (const uint8_t *)msg;
    for (uint32_t w = 0u; w < 15u; ++w) {
        uint32_t val = 0u;
        if (w < nwords) {
            for (uint32_t b = 0u; b < 4u; ++b) {
                uint32_t idx = w * 4u + b;
                if (idx < copy_bytes) val |= ((uint32_t)raw[idx]) << (b * 8u);
            }
        }
        uint32_t dr_off = (w < 7u) ? (base + 0x24u + w * 4u)
                                   : (0x0A00u + m * 0x20u + (w - 7u) * 4u);
        aud_mmio_wr32(&e->ipc, dr_off, val);
    }

    /* 4. Fire doorbell (IPCMxSEND = 1) & wait for ADSP ACK (bit 1) */
    aud_mmio_wr32(&e->ipc, base + 0x20u, 1u);
    int acked = 0;
    uint32_t last_send_st = 0u;
    for (uint32_t t = 0u; t < 400u; ++t) {
        last_send_st = aud_mmio_rd32(&e->ipc, base + 0x20u);
        if (last_send_st & 2u) { acked = 1; break; }
        aud_delay_us_impl(NULL, 500u);
    }
    uint32_t dstat = aud_mmio_rd32(&e->ipc, base + 0x0Cu);
    uint32_t mstat = aud_mmio_rd32(&e->ipc, base + 0x1Cu);

    /* Clear ACK interrupt, SEND, and release mailbox source */
    aud_mmio_wr32(&e->ipc, base + 0x08u, src_mask);
    aud_mmio_wr32(&e->ipc, base + 0x20u, 0u);
    aud_mmio_wr32(&e->ipc, base + 0x00u, 0u);
    e->adspIpcTxCnt++;
    if (!acked) {
        aud_log_str(e, "IPC_TX_NOACK send="); aud_log_hex(e, last_send_st, 4);
        aud_log_str(e, " dstat="); aud_log_hex(e, dstat, 8);
        aud_log_str(e, " mstat="); aud_log_hex(e, mstat, 8);
        aud_log_str(e, "\r\n");
    }
    return acked ? 0 : -4;
}

static int aud_ipc_poll_rx_locked(O1AUDIO_EXT *e, O1AudAdspMsg *out_msg) {
    if (!e->ipc.va || !e->adspMbx.va) return 0;

    /* ACK hardware RX mailbox 18 if ADSP rang our doorbell */
    const uint32_t rm = O1AUD_IPC_RX_MBOX;
    const uint32_t rbase = rm * 0x40u;
    const uint32_t src_mask = 1u << O1AUD_IPC_SRC_CHN;
    if (aud_mmio_rd32(&e->ipc, rbase + 0x20u) == 1u) {
        aud_mmio_wr32(&e->ipc, rbase + 0x08u, src_mask); /* IPCMxDCLEAR */
        if (aud_mmio_rd32(&e->ipc, rbase + 0x10u) == 0u) {
            aud_mmio_wr32(&e->ipc, rbase + 0x20u, 2u); /* manual ACK to ADSP */
        }
    }

    int got = o1aud_mbx_get(e->adspMbx.va, out_msg);
    if (got == 1) {
        e->adspIpcRxCnt++;
        e->adspLastRspCmd = ((uint32_t)out_msg->hdr.cmd_id << 8) | out_msg->hdr.func_id;
        e->adspLastRspRes = out_msg->hdr.result;
        return 1;
    }
    return 0;
}

/* =========================================================================
 * Hardware Mapping, Safe Non-Destructive Probe & Mandatory Auto-Mute Teardown
 * ========================================================================= */

static void aud_probe_hw_locked(O1AUDIO_EXT *e) {
    O1AudOps ops;
    aud_make_ops(e, &ops);

    /* 1. Enable PMIC MLDO7 (1.8V VA) via O1SpmiFfaSync-serialized SPMI CH1 on jinghu */
    if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU) {
        aud_enable_mldo7_va_locked(e);
    }

    /* 2. Enable peripheral I2C0 / I2C1 / I2C2 clocks (< 0x800 PRJ-060 safe) */
    e->i2cClkMask = 0u;
    if (aud_peri_i2c_check_or_enable_clk(e, 0u))  e->i2cClkMask |= (1u << 0);
    if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU && aud_peri_i2c_check_or_enable_clk(e, 1u))
        e->i2cClkMask |= (1u << 1);
    if (aud_peri_i2c_check_or_enable_clk(e, 2u))  e->i2cClkMask |= (1u << 2);

    /* 3. Configure I2C0/I2C1/I2S7/I2S8 pinmux, gpio_len_enable (109/110/122), resets (155/81) */
    aud_config_pinmux_and_resets_locked(e);

    /* 4. Read-only check of preloaded ADSP image header @ 0x41680000 (1 page only; ADSP stays OFF at boot!) */
    volatile uint32_t *adsp_hdr = (volatile uint32_t *)MmMapIoSpace(O1AUD_PA_ADSP_IMG, 0x1000u, 0);
    if (adsp_hdr) {
        e->aud.adsp_shmem_magic = adsp_hdr[0];
        __asm__ volatile("dsb ld" ::: "memory");
        MmUnmapIoSpace((PVOID)adsp_hdr, 0x1000u);
    }

    /* 5. Probe & safely initialize all SmartPAs in MUTED & POWERED-DOWN state */
    e->aud.pa_present_mask = 0u;
    int32_t pa_rc[O1AUDIO_MAX_SMARTPA];
    for (uint32_t i = 0u; i < O1AUDIO_MAX_SMARTPA; ++i) pa_rc[i] = 0;
    for (uint32_t i = 0u; i < e->aud.pa_count; ++i) {
        pa_rc[i] = (int32_t)o1aud_smartpa_init_one(&ops, &e->aud, i);
    }
    o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);

    /* 6. Probe CS47L92 Madera Codec @ I2C2 0x1A (NEVER touches 0x75 buckboost2!) */
    (void)o1aud_codec_probe_init(&ops, &e->aud);

    aud_log_str(e, "PROBE_V2 (" O1AUDIO_TAG_STR " v1.0.3.9) mldo7_ok="); aud_log_hex(e, e->vaEnOk, 2);
    aud_log_str(e, " pwr="); aud_log_hex(e, e->vaPwrReg, 2);
    aud_log_str(e, " vset="); aud_log_hex(e, e->vaVsetReg, 2);
    aud_log_str(e, " i2c_clk="); aud_log_hex(e, e->i2cClkMask, 4);
    aud_log_str(e, " pa_mask="); aud_log_hex(e, e->aud.pa_present_mask, 2);
    aud_log_str(e, " cs47l92="); aud_log_hex(e, e->aud.codec_devid, 4);
    aud_log_str(e, " adsp_img="); aud_log_hex(e, e->aud.adsp_shmem_magic, 8);
    aud_log_str(e, "\r\n");
    for (uint32_t i = 0u; i < e->aud.pa_count; ++i) {
        aud_log_str(e, "  PA "); aud_log_str(e, e->aud.pa[i].label);
        aud_log_str(e, " p="); aud_log_hex(e, e->aud.pa[i].present, 2);
        aud_log_str(e, " rc="); aud_log_hex(e, (uint32_t)pa_rc[i], 2);
        aud_log_str(e, " id="); aud_log_hex(e, e->aud.pa[i].devid, 8);
        aud_log_str(e, " rev="); aud_log_hex(e, e->aud.pa[i].revid, 4);
        aud_log_str(e, " boot_amp_ctrl="); aud_log_hex(e, e->aud.pa[i].boot_amp_ctrl, 8);
        aud_log_str(e, "\r\n");
    }
    aud_log_flush(e);

    /* 7. Load stock Cirrus Halo DSP firmware + per-speaker tuning + factory ReDC (fail-closed!) */
    aud_load_halo_dsp_all_locked(e);
}

static void aud_map_hw_locked(O1AUDIO_EXT *e) {
    if (e->HwMapped) return;
    (void)aud_mmio_map(&e->spmi,     O1AUD_PA_SPMI_CTRL,  0x1000u, 0x1000u);
    (void)aud_mmio_map(&e->periCrg,  O1AUD_PA_PERI_CRG,   0x1000u, 0x800u); /* PRJ-060 < 0x800! */
    (void)aud_mmio_map(&e->periIom,  O1AUD_PA_PERI_IOM,   0x1000u, 0x800u); /* PRJ-060 < 0x800! */
    (void)aud_mmio_map(&e->perilIoc, O1AUD_PA_PERIL_IOC,  0x1000u, 0x800u); /* PRJ-060 < 0x800! */
    (void)aud_mmio_map(&e->perirIoc, O1AUD_PA_PERIR_IOC,  0x1000u, 0x800u); /* PRJ-060 < 0x800! */
    (void)aud_mmio_map(&e->lpisIom,  O1AUD_PA_LPIS_IOM,   0x1000u, 0x800u); /* PRJ-060 < 0x800! */
    (void)aud_mmio_map(&e->gpioLpis, O1AUD_PA_GPIO_LPIS,  0x1000u, 0x1000u);
    (void)aud_mmio_map(&e->gpioPeri, O1AUD_PA_GPIO_PERI,  0x1000u, 0x1000u);
    (void)aud_mmio_map(&e->i2c0,     O1AUD_PA_I2C0,       0x1000u, 0x1000u);
    if (e->aud.target_id == O1AUDIO_TARGET_ID_JINGHU) {
        (void)aud_mmio_map(&e->i2c1, O1AUD_PA_I2C1,       0x1000u, 0x1000u);
    }
    (void)aud_mmio_map(&e->i2c2,     O1AUD_PA_I2C2,       0x1000u, 0x1000u);

    LARGE_INTEGER low, high, bound;
    low.QuadPart = 0LL;
    high.QuadPart = 0x00000000FFFFFFFFLL;
    bound.QuadPart = 0LL;
    e->renderDmaVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
        O1AUD_PCM_RING_DEFAULT_BYTES, low, high, bound, 1);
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
        o1aud_ring_detach(&e->renderRing);
        o1aud_ring_detach(&e->captureRing);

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
        aud_mmio_unmap(&e->adspDma);
        aud_mmio_unmap(&e->adspMbx);
        aud_mmio_unmap(&e->ipc);
        aud_mmio_unmap(&e->lpisActrl);
        aud_mmio_unmap(&e->voteMng);
        aud_mmio_unmap(&e->dmac);
        aud_mmio_unmap(&e->audif);
        aud_mmio_unmap(&e->i2c13);
        aud_mmio_unmap(&e->i2c2);
        aud_mmio_unmap(&e->i2c1);
        aud_mmio_unmap(&e->i2c0);
        aud_mmio_unmap(&e->gpioPeri);
        aud_mmio_unmap(&e->gpioLpis);
        aud_mmio_unmap(&e->lpisIom);
        aud_mmio_unmap(&e->perirIoc);
        aud_mmio_unmap(&e->perilIoc);
        aud_mmio_unmap(&e->periIom);
        aud_mmio_unmap(&e->periCrg);
        aud_mmio_unmap(&e->spmi);
        e->HwMapped = 0;
        aud_log_str(e, "TEARDOWN all SmartPAs muted & powered down safely\r\n");
        aud_log_flush(e);
    }
}

static void aud_watchdog_worker(PVOID ctx) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    aud_lock(e);
    if (!e->HwMapped) {
        aud_map_hw_locked(e);
        aud_probe_hw_locked(e);
    }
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
    s->va_pwr_reg           = e->vaPwrReg;
    s->va_vset_reg          = e->vaVsetReg;
    s->va_en_ok             = e->vaEnOk;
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
    s->adsp_power_state     = e->adspPowerState;
    s->adsp_booted          = e->adspBooted;
    s->adsp_vote_rc         = e->adspVoteRc;
    s->adsp_ipc_tx_cnt      = e->adspIpcTxCnt;
    s->adsp_ipc_rx_cnt      = e->adspIpcRxCnt;
    s->adsp_last_rsp_cmd    = e->adspLastRspCmd;
    s->adsp_last_rsp_res    = e->adspLastRspRes;
    s->adsp_smem_r_off      = e->adspSmemROff;
    s->adsp_smem_w_off      = e->adspSmemWOff;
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

static O1AUDIO_EXT   *g_ext       = NULL;
static DEVICE_OBJECT *g_ctl_dev   = NULL;

static NTSTATUS aud_dispatch_create_close(DEVICE_OBJECT *dev, IRP *irp) {
    if (dev != g_ctl_dev) return PcDispatchIrp(dev, irp);
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static void aud_wavert_force_stop_pump(O1AUDIO_EXT *e);

static NTSTATUS aud_dispatch_shutdown(DEVICE_OBJECT *dev, IRP *irp) {
    O1AUDIO_EXT *e = g_ext;
    if (e) {
        aud_wavert_force_stop_pump(e);
        aud_lock(e);
        if (e->HwMapped) {
            O1AudOps ops;
            aud_make_ops(e, &ops);
            o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
        }
        aud_unlock(e);
    }
    if (dev != g_ctl_dev) return PcDispatchIrp(dev, irp);
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS aud_dispatch_ioctl(DEVICE_OBJECT *dev, IRP *irp) {
    if (dev != g_ctl_dev) return PcDispatchIrp(dev, irp);
    O1AUDIO_EXT *e = g_ext;
    if (!e) {
        irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = irp->AssociatedIrp.SystemBuffer;

    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    /* Force-stop idle keep-alive pump OUTSIDE aud_lock before SELFTEST or EMERGENCY_MUTE */
    if (code == IOCTL_O1AUDIO_EMERGENCY_MUTE ||
        (code == IOCTL_O1AUDIO_SELFTEST_TONE && !__atomic_load_n(&e->waveStreamActive, __ATOMIC_ACQUIRE))) {
        aud_wavert_force_stop_pump(e);
    }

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

    case IOCTL_O1AUDIO_ADSP_BOOT:
        if (!buf || outLen < sizeof(O1AUDIO_STATUS_INFO)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        if (!e->HwMapped) aud_map_hw_locked(e);
        (void)aud_adsp_boot_locked(e);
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
        uint32_t dur_ms = req.duration_ms ? req.duration_ms : 800u;
        if (dur_ms < 50u) dur_ms = 50u;
        if (dur_ms > 2000u) dur_ms = 2000u;
        uint32_t freq = req.freq_hz ? req.freq_hz : 440u;
        uint32_t peak = req.peak_amplitude ? req.peak_amplitude : O1AUDIO_SAFE_PCM_PEAK_SELFTEST;
        if (peak > (uint32_t)O1AUDIO_SAFE_PCM_PEAK_SELFTEST) peak = (uint32_t)O1AUDIO_SAFE_PCM_PEAK_SELFTEST;

        /* 8 x 20ms periods (960 frames * 4B = 3840B/period = 30720B ring) */
        const uint32_t period_frames = 960u;
        const uint32_t period_bytes  = period_frames * 4u;
        const uint16_t period_num    = 8u;
        uint32_t total_periods       = (dur_ms + 19u) / 20u;
        if (total_periods < 4u) total_periods = 4u;
        if (total_periods > 100u) total_periods = 100u;

        if (__atomic_load_n(&e->waveStreamActive, __ATOMIC_ACQUIRE)) {
            st = STATUS_ACCESS_DENIED;
            break;
        }

        int32_t max_abs = 0, dc_mean = 0;
        uint64_t phase_acc = 0ULL;
        uint32_t startup_rsp = 0xFFu;
        uint32_t r_off_delta = 0u;
        int boot_rc = aud_adsp_boot_locked(e);
        uint32_t rsel = req.route ? req.route : O1AUDIO_ROUTE_SPEAKER;
        O1AudStatus rrc = O1AUD_OK;
        int irc = 0;

        if (boot_rc == 0 && e->adspDma.va) {
            /* Populate initial 4 x 20ms phase-continuous periods into ADSP DMA ring @ 0x60000000 */
            for (uint32_t i = 0u; i < O1AUD_SMEM_HEAD_SIZE; ++i) e->adspDma.va[i] = 0u;
            for (uint32_t i = 0u; i < (uint32_t)period_num * period_bytes; ++i)
                e->adspDma.va[O1AUD_SMEM_HEAD_SIZE + i] = 0u;

            uint32_t prefill = (total_periods < 4u) ? total_periods : 4u;
            for (uint32_t p = 0u; p < prefill; ++p) {
                uint32_t clamped = 0u;
                o1aud_gen_sine_period(e->periodScratch, period_frames, 48000u, freq, peak,
                                      &phase_acc, (p == 0u) ? 1 : 0, (p + 1u == total_periods) ? 1 : 0, &max_abs);
                (void)o1aud_sanitize_stereo_pcm16(&e->sanitizer, e->periodScratch, period_frames, &clamped);
                aud_memcpy((void *)(e->adspDma.va + O1AUD_SMEM_HEAD_SIZE + (p % period_num) * period_bytes),
                           e->periodScratch, period_bytes);
            }
            o1aud_smem_write_head(e->adspDma.va, 0u, prefill, 0u, period_bytes);
            __asm__ volatile("dsb sy" ::: "memory");

            /* Send ADSP_AUD_SCENE_STARTUP for NORMAL_PLAY -> XR_TDM7_RX (4ch, 48kHz, 16b) */
            uint32_t pmask = O1AUD_ADSP_PORT_BIT_IIS7;
            o1aud_adsp_build_startup_msg(
                &e->txMsg,
                O1AUD_ADSP_SCENE_NORMAL_PLAY,
                (uint32_t)O1AUD_PA_ADSP_PCM_DMA,
                (uint32_t)(O1AUD_PA_ADSP_PCM_DMA + O1AUD_SMEM_HEAD_SIZE),
                period_bytes,
                period_num,
                pmask,
                4u);
            irc = aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
            for (uint32_t t = 0u; t < 250u; ++t) {
                while (aud_ipc_poll_rx_locked(e, &e->rxMsg) == 1) {
                    if (e->rxMsg.hdr.cmd_id == O1AUD_ADSP_CMD_SCENE_STARTUP) {
                        startup_rsp = e->rxMsg.hdr.result;
                    }
                }
                if (startup_rsp != 0xFFu) break;
                aud_delay_us_impl(NULL, 2000u);
            }

            /* Safely unmute 4x CS35L43 woofers at -18 dB (tweeters remain LOCKED MUTED!) */
            rrc = o1aud_apply_route(&ops, &e->aud, rsel, e->aud.active_mic, 0);

            if (startup_rsp == 0u && rrc == O1AUD_OK) {
                o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                          O1AUD_ADSP_CMD_AUD_CTRL, O1AUD_ADSP_FUNC_START);
                (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);

                /* Track monotonic rel_blocks from ADSP_AUD_CTRL_WRITE (cmd=3, fn=4) RX completions! */
                uint32_t put_blocks = prefill;
                uint32_t rel_blocks = 0u;
                uint32_t wait_ms = 0u;
                uint32_t max_wait_ms = total_periods * 20u + 200u;
                while (rel_blocks < total_periods && wait_ms < max_wait_ms) {
                    aud_delay_us_impl(NULL, 5000u);
                    wait_ms += 5u;
                    while (aud_ipc_poll_rx_locked(e, &e->rxMsg) == 1) {
                        if (e->rxMsg.hdr.cmd_id == O1AUD_ADSP_CMD_AUD_CTRL &&
                            e->rxMsg.hdr.func_id == O1AUD_ADSP_FUNC_WRITE) {
                            rel_blocks++;
                        }
                    }
                    while (put_blocks < total_periods && put_blocks < rel_blocks + 4u) {
                        uint32_t clamped = 0u;
                        o1aud_gen_sine_period(e->periodScratch, period_frames, 48000u, freq, peak,
                                              &phase_acc, 0, (put_blocks + 1u == total_periods) ? 1 : 0, &max_abs);
                        (void)o1aud_sanitize_stereo_pcm16(&e->sanitizer, e->periodScratch, period_frames, &clamped);
                        aud_memcpy((void *)(e->adspDma.va + O1AUD_SMEM_HEAD_SIZE + (put_blocks % period_num) * period_bytes),
                                   e->periodScratch, period_bytes);
                        __asm__ volatile("dsb sy" ::: "memory");
                        put_blocks++;
                        o1aud_smem_write_w_off(e->adspDma.va, put_blocks);
                        __asm__ volatile("dsb sy" ::: "memory");
                    }
                    if ((wait_ms % 200u) == 0u && o1aud_smartpa_check_faults(&ops, &e->aud)) {
                        rrc = O1AUD_ERR_PA_FAULT;
                        break;
                    }
                }
                r_off_delta = rel_blocks;
                e->adspSmemROff = rel_blocks;
                e->adspSmemWOff = put_blocks;
                e->renderWrittenFrames += put_blocks * period_frames;

                /* Mute SmartPAs BEFORE stopping ADSP clocks -> zero pop! */
                o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);

                o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                          O1AUD_ADSP_CMD_AUD_CTRL, O1AUD_ADSP_FUNC_PAUSE);
                (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
                aud_delay_us_impl(NULL, 2000u);
                o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                          O1AUD_ADSP_CMD_AUD_CTRL, O1AUD_ADSP_FUNC_FLUSH);
                (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
                aud_delay_us_impl(NULL, 2000u);
                o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                          O1AUD_ADSP_CMD_SCENE_SHUTDOWN, 0u);
                (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
                for (uint32_t t = 0u; t < 25u; ++t) {
                    (void)aud_ipc_poll_rx_locked(e, &e->rxMsg);
                    aud_delay_us_impl(NULL, 2000u);
                }
            } else if (rrc == O1AUD_OK) {
                aud_delay_us_impl(NULL, 50000u);
            }
        } else {
            rrc = o1aud_apply_route(&ops, &e->aud, rsel, e->aud.active_mic, 0);
            if (rrc == O1AUD_OK) aud_delay_us_impl(NULL, 50000u);
        }

        /* MANDATORY IRON LAW: ALWAYS mute & power down ALL SmartPAs after selftest! */
        o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
        (void)o1aud_codec_set_headset_out(&ops, &e->aud, 0);
        e->aud.active_route = O1AUDIO_ROUTE_MUTED;

        aud_log_str(e, "SELFTEST boot_rc="); aud_log_hex(e, (uint32_t)boot_rc, 4);
        aud_log_str(e, " irc="); aud_log_hex(e, (uint32_t)irc, 4);
        aud_log_str(e, " startup_rsp="); aud_log_hex(e, startup_rsp, 2);
        aud_log_str(e, " rel_blks="); aud_log_hex(e, r_off_delta, 4);
        aud_log_str(e, " tx="); aud_log_hex(e, e->adspIpcTxCnt, 4);
        aud_log_str(e, " rx="); aud_log_hex(e, e->adspIpcRxCnt, 4);
        aud_log_str(e, " pa_mask="); aud_log_hex(e, e->aud.pa_present_mask, 2);
        aud_log_str(e, " hw_rc="); aud_log_hex(e, (uint32_t)rrc, 4);
        aud_log_str(e, "\r\n");
        aud_log_flush(e);

        O1AUDIO_TONE_REPLY rep;
        rep.frames_generated = total_periods * period_frames;
        rep.max_sample_abs   = max_abs;
        rep.dc_mean_sample   = dc_mean;
        rep.auto_muted_after = e->aud.master_muted ? 1u : 0u;
        rep.hw_rc            = (int32_t)rrc;
        rep.adsp_r_off_delta = r_off_delta;
        rep.adsp_startup_rsp = startup_rsp;
        aud_memcpy(buf, &rep, sizeof(rep));
        info = sizeof(rep);
        st = STATUS_SUCCESS;
        break;
    }

    case IOCTL_O1AUDIO_GET_WAVERT_INFO: {
        if (!buf || outLen < sizeof(O1AUDIO_WAVERT_INFO)) { st = STATUS_BUFFER_TOO_SMALL; break; }
        O1AUDIO_WAVERT_INFO wi;
        aud_memzero(&wi, sizeof(wi));
        wi.portcls_bound     = e->portclsBound;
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
 * Native Windows 11 PortCls WaveRT + Topology Miniports (Stage-2B)
 * ========================================================================= */

typedef struct _O1_WAVERT_STREAM {
    const O1_IMiniportWaveRTStreamNotificationVtbl *lpVtbl;
    const O1_IMiniportWaveRTOutputStreamVtbl       *outVtbl;
    volatile LONG          refCount;
    O1AUDIO_EXT           *ext;
    O1_IPortWaveRTStream  *portStream;
    KSPIN_LOCK             posLock;
    PVOID                  notifyTimer;
    void                  *dmaMdl;
    uint8_t               *dmaBuf;
    uint32_t               dmaSize;
    uint32_t               notifyCount;
    uint32_t               pktBytes;
    uint32_t               readCursor;
    uint32_t               timerActive;
    uint32_t               packetMode;
    uint32_t               outStreamQueried;
    KEVENT                *notifyEvents[4];
    uint32_t               ksState;
    uint64_t               playBytes;
    uint64_t               presBytes;
    uint64_t               notifiedPkts;
    uint64_t               lastWritePkt;
    uint64_t               qpcByteRem;
    int64_t                lastTickQpc;
    int64_t                lastEvQpc;
    int64_t                qpcFreq;
    uint32_t               evCnt;
    uint32_t               evDtMinUs;
    uint32_t               evDtMaxUs;
    uint32_t               gpCnt;
    uint32_t               wpCnt;
    uint32_t               wpLate;
    uint32_t               wpOvr;
} O1_WAVERT_STREAM;

typedef struct _O1_TOPO_MINIPORT {
    const O1_IMiniportTopologyVtbl *lpVtbl;
    volatile LONG                   refCount;
    O1AUDIO_EXT                    *ext;
} O1_TOPO_MINIPORT;

typedef struct _O1_WAVERT_MINIPORT {
    const O1_IMiniportWaveRTVtbl *lpVtbl;
    volatile LONG                 refCount;
    O1AUDIO_EXT                  *ext;
} O1_WAVERT_MINIPORT;

static void aud_stop_worker(O1AUDIO_EXT *e) {
    __atomic_store_n(&e->StopFlag, 1, __ATOMIC_RELEASE);
    if (e->WorkerObj) {
        KeWaitForSingleObject(e->WorkerObj, 0, 0, 0, NULL);
        ObDereferenceObject(e->WorkerObj);
        e->WorkerObj = NULL;
    }
}

/* Copy cyclic bytes out of WaveRT DMA buffer into contiguous 20ms scratch */
static void aud_wavert_copy_from_ring(const uint8_t *ring, uint32_t ring_sz,
                                      uint32_t *cursor, uint8_t *dst, uint32_t len)
{
    if (!ring || ring_sz == 0u || !dst || len == 0u) {
        aud_memzero(dst, len);
        return;
    }
    uint32_t pos = *cursor % ring_sz;
    uint32_t rem = len;
    uint32_t out_off = 0u;
    while (rem > 0u) {
        uint32_t chunk = ring_sz - pos;
        if (chunk > rem) chunk = rem;
        aud_memcpy(dst + out_off, ring + pos, chunk);
        pos += chunk;
        if (pos >= ring_sz) pos = 0u;
        out_off += chunk;
        rem -= chunk;
    }
    *cursor = pos;
}

static inline int32_t aud_ks_effective_vol_db16(const O1AUDIO_EXT *e) {
    return (e->ksVolDb16[0] >= e->ksVolDb16[1]) ? e->ksVolDb16[0] : e->ksVolDb16[1];
}

/*
 * Exact SimpleAudioSample UpdatePosition invariant (caller holds s->posLock!):
 *   EVERY byte reported as consumed in PlayOffset/WriteOffset is IMMEDIATELY
 *   copied out of s->dmaBuf into lock-free SPSC e->renderRing BEFORE playBytes
 *   advances! Thus AudioDG can NEVER overwrite an uncopied byte in s->dmaBuf!
 */
static void aud_ws_advance_and_copy_locked(O1_WAVERT_STREAM *s, int64_t now) {
    O1AUDIO_EXT *e = s->ext;
    if (!e || !s->timerActive || !s->dmaBuf || s->dmaSize == 0u || s->qpcFreq <= 0) return;
    if (s->lastTickQpc <= 0) {
        s->lastTickQpc = now;
        return;
    }
    if (now <= s->lastTickQpc) return;

    uint64_t dt_qpc = (uint64_t)(now - s->lastTickQpc);
    /* Adaptive ADSP-crystal rate lock (+/-0.25% gentle nudge keeps renderRing centered ~40ms) */
    uint64_t rate_bps = 192000ULL;
    uint32_t avail = o1aud_ring_avail(&e->renderRing);
    if (avail > 11520u)      rate_bps = 191520ULL; /* >60ms queued: -0.25% */
    else if (avail < 3840u)  rate_bps = 192480ULL; /* <20ms queued: +0.25% */

    uint64_t freq = (uint64_t)s->qpcFreq;
    /* Guard against overflow on long pauses (cap dt at 1 second) */
    if (dt_qpc > freq) dt_qpc = freq;

    uint64_t num = dt_qpc * rate_bps + s->qpcByteRem;
    uint64_t byte_disp = (num / freq) & ~3ULL; /* 4-byte stereo 16-bit frame aligned */
    s->qpcByteRem = num - byte_disp * freq;
    s->lastTickQpc = now;

    if (byte_disp == 0ULL) return;
    if (byte_disp > (uint64_t)s->dmaSize) byte_disp = (uint64_t)s->dmaSize;

    if (!s->packetMode) {
        /* Legacy WaveRT v1 fallback: copy every byte BEFORE advancing PlayOffset */
        uint32_t rem = (uint32_t)byte_disp;
        while (rem > 0u) {
            uint32_t chunk = (rem > sizeof(e->dpcPktScratch)) ? (uint32_t)sizeof(e->dpcPktScratch) : rem;
            aud_wavert_copy_from_ring(s->dmaBuf, s->dmaSize, &s->readCursor, e->dpcPktScratch, chunk);
            (void)o1aud_ring_write(&e->renderRing, e->dpcPktScratch, chunk);
            rem -= chunk;
        }
    } else {
        /* WaveRT v2 packet mode: SetWritePacket already copied each full packet synchronously! */
        s->readCursor = (uint32_t)((s->readCursor + (uint32_t)byte_disp) % s->dmaSize);
    }
    s->playBytes += byte_disp;
    if (s->playBytes > s->presBytes) s->presBytes = s->playBytes;
}

/*
 * High-Resolution 1 ms EX_TIMER_HIGH_RESOLUTION DPC (Stage A):
 *   Advances & copies elapsed DMA bytes smoothly every 1 ms (matching SimpleAudioSample
 *   TimerNotifyRT + UpdatePosition), and fires notifyEvent ONCE per completed packet
 *   with a >=90% minimum period guard so AudioDG never receives compressed windows!
 */
static void aud_ws_timer_cb(PVOID timer, PVOID ctx) {
    (void)timer;
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)ctx;
    if (!s || !s->ext) return;
    O1AUDIO_EXT *e = s->ext;

    int wake_worker = 0;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    if (!s->timerActive || !s->dmaBuf || s->dmaSize == 0u || s->pktBytes == 0u || s->qpcFreq <= 0) {
        KeReleaseSpinLock(&s->posLock, oldIrql);
        return;
    }

    int64_t now = KeQueryPerformanceCounter(NULL).QuadPart;
    aud_ws_advance_and_copy_locked(s, now);

    uint64_t completed_pkts = s->playBytes / (uint64_t)s->pktBytes;
    if (completed_pkts > s->notifiedPkts) {
        uint64_t min_dt_us = ((uint64_t)s->pktBytes * 900000ULL) / 192000ULL;
        if (s->lastEvQpc > 0 && now > s->lastEvQpc) {
            uint64_t dt_us = ((uint64_t)(now - s->lastEvQpc) * 1000000ULL) / (uint64_t)s->qpcFreq;
            if (dt_us < min_dt_us) {
                KeReleaseSpinLock(&s->posLock, oldIrql);
                return;
            }
            if (s->evDtMinUs == 0u || (uint32_t)dt_us < s->evDtMinUs) s->evDtMinUs = (uint32_t)dt_us;
            if ((uint32_t)dt_us > s->evDtMaxUs) s->evDtMaxUs = (uint32_t)dt_us;
        }
        /* Advance strictly +1 per tick in packet mode so OS never sees skipped packets */
        s->notifiedPkts = s->packetMode ? (s->notifiedPkts + 1ULL) : completed_pkts;
        s->lastEvQpc = now;

        for (uint32_t ei = 0u; ei < 4u; ++ei) {
            KEVENT *ev = s->notifyEvents[ei];
            if (ev) {
                (void)KeSetEvent(ev, 0, 0);
                s->evCnt++;
            }
        }
        wake_worker = 1;
    }
    KeReleaseSpinLock(&s->posLock, oldIrql);

    if (wake_worker) {
        (void)KeSetEvent(&e->waveKickEvent, 0, 0);
    }
}

static void aud_ws_stop_timer(O1_WAVERT_STREAM *s) {
    if (!s) return;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    s->timerActive = 0u;
    KeReleaseSpinLock(&s->posLock, oldIrql);
    if (s->notifyTimer) {
        (void)ExCancelTimer(s->notifyTimer, NULL);
        KeFlushQueuedDpcs();
    }
}

/*
 * Device-level real-time ADSP streaming pump thread (Stage B: PASSIVE_LEVEL 20ms block producer).
 * Decoupled from O1_WAVERT_STREAM lifecycle (ZERO dangling stream pointers!):
 *   - Drains partial <20ms chime tails cleanly when WaveRT pauses/stops (0% chime truncation!)
 *   - Maintains 3.0s silent hot-standby keep-alive (keeps ADSP BCLK + 8x SmartPAs warm & locked
 *     so consecutive taskbar slider chimes play in <40ms with 0ms PA wakeup & 0 I2C writes!)
 *   - Cleanly mutes & powers down all 8 PAs (PAD_GPIO_066=LOW) after 3.0s idle OR immediately on
 *     waveForceStop (Power / PnP Remove / Shutdown / Emergency Mute / Selftest / Fault).
 */
static void aud_wavert_pump_worker(PVOID ctx) {
    O1AUDIO_EXT *e = (O1AUDIO_EXT *)ctx;
    const uint32_t period_frames = 960u;
    const uint32_t period_bytes  = period_frames * 4u; /* 3840B = 20ms @ 48kHz 16b 2ch */
    const uint16_t period_num    = 8u;
    const uint32_t keepalive_max_blks = 150u;          /* 150 * 20ms = 3.0s warm PA standby */

    aud_lock(e);
    if (!e->HwMapped) {
        aud_map_hw_locked(e);
        aud_probe_hw_locked(e);
    }
    o1aud_linear_cond_init(&e->waveCond);
    /* Pre-seed gain to current volume so frame 0 of a short chime attacks cleanly! */
    e->waveCond.cur_gain_q15[0] = __atomic_load_n(&e->ksGainQ15[0], __ATOMIC_ACQUIRE);
    e->waveCond.cur_gain_q15[1] = __atomic_load_n(&e->ksGainQ15[1], __ATOMIC_ACQUIRE);

    const uint32_t cap_max = 128u * period_bytes; /* 491,520 B = 2.56s diagnostic PCM capture */
    uint8_t *cap_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, cap_max, O1AUDIO_POOL_TAG);
    uint32_t cap_off = 0u;
    O1AudOps ops;
    aud_make_ops(e, &ops);
    int boot_rc = aud_adsp_boot_locked(e);
    uint32_t startup_rsp = 0xFFu;
    uint32_t put_blocks = 0u;
    uint32_t rel_blocks = 0u;
    uint32_t underruns  = 0u;
    uint32_t drained_tails = 0u;
    uint32_t idle_blocks = 0u;
    uint32_t first_ur_blk = 0xFFFFu;
    int32_t  peak_abs   = 0;
    int32_t  raw_peak_abs = 0;
    int adsp_started = 0;

    if (boot_rc == 0 && e->adspDma.va) {
        /* Prefill 2 x 20ms silence periods (40ms) before starting ADSP clocks & waking 8 PAs */
        for (uint32_t i = 0u; i < O1AUD_SMEM_HEAD_SIZE; ++i) e->adspDma.va[i] = 0u;
        for (uint32_t i = 0u; i < (uint32_t)period_num * period_bytes; ++i)
            e->adspDma.va[O1AUD_SMEM_HEAD_SIZE + i] = 0u;

        put_blocks = 2u;
        o1aud_smem_write_head(e->adspDma.va, 0u, put_blocks, 0u, period_bytes);
        __asm__ volatile("dsb sy" ::: "memory");

        /* Send ADSP_AUD_SCENE_STARTUP for NORMAL_PLAY -> XR_TDM7_RX (4ch, 48kHz, 16b) */
        o1aud_adsp_build_startup_msg(
            &e->txMsg,
            O1AUD_ADSP_SCENE_NORMAL_PLAY,
            (uint32_t)O1AUD_PA_ADSP_PCM_DMA,
            (uint32_t)(O1AUD_PA_ADSP_PCM_DMA + O1AUD_SMEM_HEAD_SIZE),
            period_bytes,
            period_num,
            O1AUD_ADSP_PORT_BIT_IIS7,
            4u);
        (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
        for (uint32_t t = 0u; t < 250u; ++t) {
            while (aud_ipc_poll_rx_locked(e, &e->rxMsg) == 1) {
                if (e->rxMsg.hdr.cmd_id == O1AUD_ADSP_CMD_SCENE_STARTUP) {
                    startup_rsp = e->rxMsg.hdr.result;
                }
            }
            if (startup_rsp != 0xFFu) break;
            aud_delay_us_impl(NULL, 2000u);
        }

        if (startup_rsp == 0u) {
            /* IRON ZERO-POP SEQUENCE: start ADSP I2S7 BCLK/FSYNC on digital silence FIRST! */
            o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                      O1AUD_ADSP_CMD_AUD_CTRL, O1AUD_ADSP_FUNC_START);
            (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
            adsp_started = 1;
            aud_delay_us_impl(NULL, 2000u); /* Let 6.144 MHz BCLK + 48 kHz FSYNC stabilize */

            /* Power up all 8 speakers (4x CS35L43 + Halo-DSP-verified 4x CS35L45);
             * any PA without verified Halo DSP stays fail-closed (CS35L45 muted, CS35L43 <= -15dB/Gain=6)! */
            if (e->aud.pa_dsp_mask != 0u) {
                (void)o1aud_smartpa_set_volume(&ops, &e->aud, 0 /* 0.0 dB stock protected */, CS35L43_DSP_PROTECTED_GAIN, 0, 0);
            } else {
                (void)o1aud_smartpa_set_volume(&ops, &e->aud, O1AUDIO_CS35L43_MAX_DIG_EIGHTH_DB, 6u, 0, 0);
            }
            e->aud.active_route = O1AUDIO_ROUTE_SPEAKER;

            /* Reconcile blocks consumed during ~20ms cold PA wake-up -> crisp 20ms (1-block) lead for instant chimes! */
            while (aud_ipc_poll_rx_locked(e, &e->rxMsg) == 1) {
                if (e->rxMsg.hdr.cmd_id == O1AUD_ADSP_CMD_AUD_CTRL &&
                    e->rxMsg.hdr.func_id == O1AUD_ADSP_FUNC_WRITE) {
                    rel_blocks++;
                }
            }
            while (put_blocks < rel_blocks + 1u) {
                aud_memzero((void *)(e->adspDma.va + O1AUD_SMEM_HEAD_SIZE + (put_blocks % period_num) * period_bytes),
                            period_bytes);
                __asm__ volatile("dsb sy" ::: "memory");
                put_blocks++;
                o1aud_smem_write_w_off(e->adspDma.va, put_blocks);
                __asm__ volatile("dsb sy" ::: "memory");
            }
        }
    }
    aud_log_str(e, "WAVERT_RUN boot="); aud_log_hex(e, (uint32_t)boot_rc, 4);
    aud_log_str(e, " rsp="); aud_log_hex(e, startup_rsp, 2);
    aud_log_str(e, " dsp="); aud_log_hex(e, e->aud.pa_dsp_mask, 2);
    aud_log_str(e, " vol="); aud_log_hex(e, (uint32_t)aud_ks_effective_vol_db16(e), 8);
    aud_log_str(e, " q15="); aud_log_hex(e, (uint32_t)__atomic_load_n(&e->ksGainQ15[0], __ATOMIC_ACQUIRE), 4);
    aud_log_str(e, "\r\n");
    aud_log_flush(e);
    aud_unlock(e);

    /* Wake aud_ws_set_state(KSSTATE_RUN) so OS sees warm ADSP+8xPA immediately! */
    (void)KeSetEvent(&e->waveReadyEvent, 0, 0);

    uint32_t loop_ticks = 0u;
    int pa_faulted = 0;
    while (!__atomic_load_n(&e->waveForceStop, __ATOMIC_ACQUIRE)) {
        LARGE_INTEGER to;
        to.QuadPart = -100000LL; /* Wakes instantly on waveKickEvent (every 10ms) or 10ms fallback */
        (void)KeWaitForSingleObject(&e->waveKickEvent, 0, 0, 0, &to);
        if (__atomic_load_n(&e->waveForceStop, __ATOMIC_ACQUIRE)) break;
        loop_ticks++;

        if (!adsp_started) {
            if (!__atomic_load_n(&e->waveStreamActive, __ATOMIC_ACQUIRE)) break;
            continue;
        }

        /* 1. Poll ADSP 20ms crystal completions & feed 20ms blocks from lock-free renderRing */
        aud_lock(e);
        while (aud_ipc_poll_rx_locked(e, &e->rxMsg) == 1) {
            if (e->rxMsg.hdr.cmd_id == O1AUD_ADSP_CMD_AUD_CTRL &&
                e->rxMsg.hdr.func_id == O1AUD_ADSP_FUNC_WRITE) {
                rel_blocks++;
            }
        }

        while (put_blocks < rel_blocks + 3u) {
            int32_t blk_peak = 0;
            uint32_t av = o1aud_ring_avail(&e->renderRing);
            int active = (__atomic_load_n(&e->waveStreamActive, __ATOMIC_ACQUIRE) != 0) ? 1 : 0;

            if (av >= period_bytes) {
                (void)o1aud_ring_read(&e->renderRing, (uint8_t *)e->periodScratch, period_bytes);
                for (uint32_t k = 0u; k < period_frames * 2u; k += 16u) {
                    int32_t ra = (int32_t)e->periodScratch[k];
                    if (ra < 0) ra = -ra;
                    if (ra > raw_peak_abs) raw_peak_abs = ra;
                }
                int32_t gl = __atomic_load_n(&e->ksGainQ15[0], __ATOMIC_ACQUIRE);
                int32_t gr = __atomic_load_n(&e->ksGainQ15[1], __ATOMIC_ACQUIRE);
                (void)o1aud_condition_wavert_pcm16_gain(&e->waveCond, e->periodScratch, period_frames, gl, gr);
                idle_blocks = 0u;
                for (uint32_t k = 0u; k < period_frames * 2u; k += 16u) {
                    int32_t a = (int32_t)e->periodScratch[k];
                    if (a < 0) a = -a;
                    if (a > blk_peak) blk_peak = a;
                    if (a > peak_abs) peak_abs = a;
                }
            } else if (av > 0u && !active) {
                /* Drain partial <20ms chime tail padded with zeros so short sounds NEVER clip off! */
                aud_memzero(e->periodScratch, period_bytes);
                (void)o1aud_ring_read(&e->renderRing, (uint8_t *)e->periodScratch, av);
                for (uint32_t k = 0u; k < period_frames * 2u; k += 16u) {
                    int32_t ra = (int32_t)e->periodScratch[k];
                    if (ra < 0) ra = -ra;
                    if (ra > raw_peak_abs) raw_peak_abs = ra;
                }
                int32_t gl = __atomic_load_n(&e->ksGainQ15[0], __ATOMIC_ACQUIRE);
                int32_t gr = __atomic_load_n(&e->ksGainQ15[1], __ATOMIC_ACQUIRE);
                (void)o1aud_condition_wavert_pcm16_gain(&e->waveCond, e->periodScratch, period_frames, gl, gr);
                drained_tails++;
                idle_blocks = 0u;
                for (uint32_t k = 0u; k < period_frames * 2u; k += 16u) {
                    int32_t a = (int32_t)e->periodScratch[k];
                    if (a < 0) a = -a;
                    if (a > blk_peak) blk_peak = a;
                    if (a > peak_abs) peak_abs = a;
                }
            } else if (!active) {
                /* Warm PA hot-standby: feed digital silence (<=2 blocks ahead) for up to 3.0s */
                if (put_blocks >= rel_blocks + 2u) break;
                aud_memzero(e->periodScratch, period_bytes);
                idle_blocks++;
            } else if (put_blocks <= rel_blocks) {
                /* Genuine active-stream empty ADSP ring safety silence */
                aud_memzero(e->periodScratch, period_bytes);
                if (first_ur_blk == 0xFFFFu) first_ur_blk = put_blocks;
                underruns++;
            } else {
                break;
            }
            if (cap_buf && cap_off + period_bytes <= cap_max && (cap_off > 0u || blk_peak > 64)) {
                aud_memcpy(cap_buf + cap_off, e->periodScratch, period_bytes);
                cap_off += period_bytes;
            }
            aud_memcpy((void *)(e->adspDma.va + O1AUD_SMEM_HEAD_SIZE + (put_blocks % period_num) * period_bytes),
                       e->periodScratch, period_bytes);
            __asm__ volatile("dsb sy" ::: "memory");
            put_blocks++;
            o1aud_smem_write_w_off(e->adspDma.va, put_blocks);
            __asm__ volatile("dsb sy" ::: "memory");
            e->renderWrittenFrames += period_frames;
        }
        e->adspSmemROff = rel_blocks;
        e->adspSmemWOff = put_blocks;
        if ((loop_ticks % 50u) == 0u && !e->aud.master_muted) {
            if (o1aud_smartpa_check_faults(&ops, &e->aud)) {
                pa_faulted = 1;
            }
        }
        aud_unlock(e);

        if (pa_faulted) break;

        /* Race-free transition from 3.0s hot-standby -> EXITING */
        if (idle_blocks >= keepalive_max_blks && !__atomic_load_n(&e->waveStreamActive, __ATOMIC_ACQUIRE)) {
            LONG expected = 1;
            (void)__atomic_compare_exchange_n(&e->wavePumpState, &expected, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            if (!__atomic_load_n(&e->waveForceStop, __ATOMIC_ACQUIRE) &&
                __atomic_load_n(&e->waveStreamActive, __ATOMIC_ACQUIRE)) {
                __atomic_store_n(&e->wavePumpState, 1, __ATOMIC_RELEASE);
                idle_blocks = 0u;
                continue;
            }
            break;
        }
    }

    __atomic_store_n(&e->wavePumpState, 2, __ATOMIC_RELEASE);

    /* Clean shutdown: snapshot WUL & TUL hardware status BEFORE muting & powering down SmartPAs! */
    aud_lock(e);
    uint32_t pa_gs = 0u, pa_e1 = 0u, pa_e2 = 0u, pa_ac = 0u, pa_ast = 0u;
    uint32_t tw_e1 = 0u, tw_e2 = 0u, tw_ac = 0u, tw_mbx = 0u, tw_gs = 0u, tw_blk = 0u, tw_blk2 = 0u;
    uint32_t tw_hvlv = 0u, tw_bst = 0u, tw_g3 = 0u, tw_cspl = 0u, tw_extb = 0u;
    uint32_t tw_asp = 0u, tw_dac = 0u, tw_arb = 0u;
    if (e->aud.pa_count > 0u && e->aud.pa[0].present) {
        (void)o1aud_pa_rd32(&ops, &e->aud, e->aud.pa[0].bus_id, e->aud.pa[0].addr7, CS35L43_REG_GLOBAL_STATUS, &pa_gs);
        (void)o1aud_pa_rd32(&ops, &e->aud, e->aud.pa[0].bus_id, e->aud.pa[0].addr7, CS35L43_REG_IRQ1_EINT_1, &pa_e1);
        (void)o1aud_pa_rd32(&ops, &e->aud, e->aud.pa[0].bus_id, e->aud.pa[0].addr7, CS35L43_REG_IRQ1_EINT_2, &pa_e2);
        (void)o1aud_pa_rd32(&ops, &e->aud, e->aud.pa[0].bus_id, e->aud.pa[0].addr7, CS35L43_REG_AMP_CTRL, &pa_ac);
        if (e->haloDsp[0].running) {
            (void)o1halo_read_xm_word(&ops, &e->aud, e->aud.pa[0].bus_id, e->aud.pa[0].addr7,
                                      &e->haloDsp[0], CS35L43_ALG_AUDIO_CTRL, 0x0Bu, &pa_ast);
        }
    }
    if (e->aud.pa_count > 2u && e->aud.pa[2].present) {
        uint8_t tb = e->aud.pa[2].bus_id, ta = e->aud.pa[2].addr7;
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_IRQ1_EINT_1,     &tw_e1);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_IRQ1_EINT_2,     &tw_e2);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_AMP_PCM_CONTROL, &tw_ac);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_DSP_MBOX_2,      &tw_mbx);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L_REG_GLOBAL_ENABLES,    &tw_gs);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L_REG_BLOCK_ENABLES,     &tw_blk);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_BLOCK_ENABLES2,  &tw_blk2);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_HVLV_CONFIG,     &tw_hvlv);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_BOOST_STATUS,    &tw_bst);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_GPIO3_CTRL1,     &tw_g3);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_ASP_ENABLES1,    &tw_asp);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L_REG_DACPCM1_INPUT,     &tw_dac);
        (void)o1aud_pa_rd32(&ops, &e->aud, tb, ta, CS35L45_REG_STREAM_ARB_TX1,  &tw_arb);
        if (e->haloDsp[2].running) {
            (void)o1halo_read_xm_word(&ops, &e->aud, tb, ta, &e->haloDsp[2],
                                      CS35L45_ALG_CSPL, CS35L45_CSPL_XM_STATE, &tw_cspl);
            (void)o1halo_read_xm_word(&ops, &e->aud, tb, ta, &e->haloDsp[2],
                                      CS35L45_ALG_CSPL, CS35L45_CSPL_XM_EXT_BST_CTRL_ACT, &tw_extb);
        }
    }
    o1aud_smartpa_mute_all_and_powerdown(&ops, &e->aud);
    e->aud.active_route = O1AUDIO_ROUTE_MUTED;
    if (adsp_started) {
        o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                  O1AUD_ADSP_CMD_AUD_CTRL, O1AUD_ADSP_FUNC_PAUSE);
        (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
        aud_delay_us_impl(NULL, 2000u);
        o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                  O1AUD_ADSP_CMD_AUD_CTRL, O1AUD_ADSP_FUNC_FLUSH);
        (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
        aud_delay_us_impl(NULL, 2000u);
        o1aud_adsp_build_ctrl_msg(&e->txMsg, O1AUD_ADSP_SCENE_NORMAL_PLAY,
                                  O1AUD_ADSP_CMD_SCENE_SHUTDOWN, 0u);
        (void)aud_ipc_send_adsp_locked(e, &e->txMsg, e->txMsg.hdr.len);
        for (uint32_t t = 0u; t < 25u; ++t) {
            (void)aud_ipc_poll_rx_locked(e, &e->rxMsg);
            aud_delay_us_impl(NULL, 2000u);
        }
    }
    if (cap_buf) {
        if (cap_off >= period_bytes * 4u) {
            aud_pcm_dump_flush(cap_buf, cap_off);
        }
        ExFreePoolWithTag(cap_buf, O1AUDIO_POOL_TAG);
        cap_buf = NULL;
    }
    aud_log_str(e, "WAVERT_STOP rel="); aud_log_hex(e, rel_blocks, 4);
    aud_log_str(e, " put="); aud_log_hex(e, put_blocks, 4);
    aud_log_str(e, " ur="); aud_log_hex(e, underruns, 4);
    aud_log_str(e, " urB="); aud_log_hex(e, first_ur_blk, 4);
    aud_log_str(e, " drn="); aud_log_hex(e, drained_tails, 4);
    aud_log_str(e, " ka="); aud_log_hex(e, e->waveKeepAliveHits, 4);
    aud_log_str(e, " ev="); aud_log_hex(e, e->lastEvCnt, 4);
    aud_log_str(e, " gp="); aud_log_hex(e, e->lastGpCnt, 4);
    aud_log_str(e, " wp="); aud_log_hex(e, e->lastWpCnt, 4);
    aud_log_str(e, " wpl="); aud_log_hex(e, e->lastWpLate, 4);
    aud_log_str(e, " wpo="); aud_log_hex(e, e->lastWpOvr, 4);
    aud_log_str(e, " dtMin="); aud_log_hex(e, e->lastDtMinUs, 4);
    aud_log_str(e, " dtMax="); aud_log_hex(e, e->lastDtMaxUs, 4);
    aud_log_str(e, " gs="); aud_log_hex(e, pa_gs, 8);
    aud_log_str(e, " e1="); aud_log_hex(e, pa_e1, 8);
    aud_log_str(e, " e2="); aud_log_hex(e, pa_e2, 8);
    aud_log_str(e, " ac="); aud_log_hex(e, pa_ac, 8);
    aud_log_str(e, " ast="); aud_log_hex(e, pa_ast, 2);
    aud_log_str(e, " te1="); aud_log_hex(e, tw_e1, 8);
    aud_log_str(e, " te2="); aud_log_hex(e, tw_e2, 8);
    aud_log_str(e, " tac="); aud_log_hex(e, tw_ac, 8);
    aud_log_str(e, " tmbx="); aud_log_hex(e, tw_mbx, 2);
    aud_log_str(e, " tgs="); aud_log_hex(e, tw_gs, 2);
    aud_log_str(e, " tblk="); aud_log_hex(e, tw_blk, 4);
    aud_log_str(e, " tblk2="); aud_log_hex(e, tw_blk2, 8);
    aud_log_str(e, " tasp="); aud_log_hex(e, tw_asp, 8);
    aud_log_str(e, " tdac="); aud_log_hex(e, tw_dac, 2);
    aud_log_str(e, " tarb="); aud_log_hex(e, tw_arb, 4);
    aud_log_str(e, " thvlv="); aud_log_hex(e, tw_hvlv, 8);
    aud_log_str(e, " tbst="); aud_log_hex(e, tw_bst, 4);
    aud_log_str(e, " tcspl="); aud_log_hex(e, tw_cspl, 2);
    aud_log_str(e, " textb="); aud_log_hex(e, tw_extb, 2);
    aud_log_str(e, " tg3="); aud_log_hex(e, tw_g3, 8);
    aud_log_str(e, " rawPk="); aud_log_hex(e, (uint32_t)raw_peak_abs, 4);
    aud_log_str(e, " pk="); aud_log_hex(e, (uint32_t)peak_abs, 4);
    aud_log_str(e, "\r\n");
    aud_log_flush(e);
    aud_unlock(e);

    PsTerminateSystemThread(STATUS_SUCCESS);
}

static int aud_wavert_ensure_pump(O1AUDIO_EXT *e, O1_WAVERT_STREAM *s) {
    if (!e || __atomic_load_n(&e->Removing, __ATOMIC_ACQUIRE)) return 0;
    (void)KeWaitForSingleObject(&e->pumpCtrlLock, 0, 0, 0, NULL);
    if (__atomic_load_n(&e->Removing, __ATOMIC_ACQUIRE)) {
        (void)KeReleaseMutex(&e->pumpCtrlLock, 0);
        return 0;
    }
    e->activeStream = s;
    __atomic_store_n(&e->waveStreamActive, 1, __ATOMIC_RELEASE);

    LONG pst = __atomic_load_n(&e->wavePumpState, __ATOMIC_ACQUIRE);
    if (pst == 1 && e->wavePumpObj && !__atomic_load_n(&e->waveForceStop, __ATOMIC_ACQUIRE)) {
        /* Warm hot-standby hit: ADSP + 8x SmartPAs ALREADY running! 0ms wakeup! */
        e->waveKeepAliveHits++;
        (void)KeSetEvent(&e->waveKickEvent, 0, 0);
        LARGE_INTEGER to;
        to.QuadPart = -20000000LL;
        (void)KeWaitForSingleObject(&e->waveReadyEvent, 0, 0, 0, &to);
        (void)KeReleaseMutex(&e->pumpCtrlLock, 0);
        return 1;
    }

    /* Join any exiting pump thread cleanly before spawning fresh pump */
    if (e->wavePumpObj) {
        __atomic_store_n(&e->waveForceStop, 1, __ATOMIC_RELEASE);
        (void)KeSetEvent(&e->waveKickEvent, 0, 0);
        KeWaitForSingleObject(e->wavePumpObj, 0, 0, 0, NULL);
        ObDereferenceObject(e->wavePumpObj);
        e->wavePumpObj = NULL;
    }

    KeInitializeEvent(&e->waveReadyEvent, 0u /* NotificationEvent */, 0);
    __atomic_store_n(&e->waveForceStop, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&e->wavePumpState, 1, __ATOMIC_RELEASE);
    HANDLE th = NULL;
    int ok = 0;
    if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFU, NULL, NULL, NULL, aud_wavert_pump_worker, e))) {
        (void)ObReferenceObjectByHandle(th, 0x001F03FFU, NULL, 0, &e->wavePumpObj, NULL);
        ZwClose(th);
        LARGE_INTEGER to;
        to.QuadPart = -20000000LL; /* 2 s safety timeout */
        (void)KeWaitForSingleObject(&e->waveReadyEvent, 0, 0, 0, &to);
        ok = 1;
    } else {
        __atomic_store_n(&e->wavePumpState, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&e->waveStreamActive, 0, __ATOMIC_RELEASE);
    }
    (void)KeReleaseMutex(&e->pumpCtrlLock, 0);
    return ok;
}

static void aud_wavert_force_stop_pump(O1AUDIO_EXT *e) {
    if (!e) return;
    (void)KeWaitForSingleObject(&e->pumpCtrlLock, 0, 0, 0, NULL);
    if (e->activeStream) {
        aud_ws_stop_timer((O1_WAVERT_STREAM *)e->activeStream);
    }
    __atomic_store_n(&e->waveStreamActive, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&e->waveForceStop, 1, __ATOMIC_RELEASE);
    (void)KeSetEvent(&e->waveKickEvent, 0, 0);
    if (e->wavePumpObj) {
        KeWaitForSingleObject(e->wavePumpObj, 0, 0, 0, NULL);
        ObDereferenceObject(e->wavePumpObj);
        e->wavePumpObj = NULL;
    }
    __atomic_store_n(&e->wavePumpState, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&e->waveForceStop, 0, __ATOMIC_RELEASE);
    o1aud_ring_reset(&e->renderRing);
    (void)KeReleaseMutex(&e->pumpCtrlLock, 0);
}

/* --- IMiniportWaveRTStreamNotification Implementation --- */

static int32_t aud_ws_qi(void *This, const O1_GUID *riid, void **ppv) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    if (!ppv || !riid) return STATUS_INVALID_PARAMETER;
    if (o1_guid_eq(riid, &O1_IID_IUnknown) ||
        o1_guid_eq(riid, &O1_IID_IMiniportWaveRTStream) ||
        o1_guid_eq(riid, &O1_IID_IMiniportWaveRTStreamNotification)) {
        *ppv = s;
        __atomic_add_fetch(&s->refCount, 1, __ATOMIC_ACQ_REL);
        return STATUS_SUCCESS;
    }
    if (o1_guid_eq(riid, &O1_IID_IMiniportWaveRTOutputStream)) {
        KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
        s->outStreamQueried = 1u;
        s->packetMode       = 1u; /* Never allow v1 byte-copy to misalign renderRing! */
        KeReleaseSpinLock(&s->posLock, oldIrql);
        *ppv = &s->outVtbl;
        __atomic_add_fetch(&s->refCount, 1, __ATOMIC_ACQ_REL);
        return STATUS_SUCCESS;
    }
    *ppv = NULL;
    return STATUS_NOINTERFACE;
}

static uint32_t aud_ws_addref(void *This) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    return (uint32_t)__atomic_add_fetch(&s->refCount, 1, __ATOMIC_ACQ_REL);
}

static uint32_t aud_ws_release(void *This) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    LONG r = __atomic_sub_fetch(&s->refCount, 1, __ATOMIC_ACQ_REL);
    if (r == 0) {
        aud_ws_stop_timer(s);
        if (s->ext) {
            (void)KeWaitForSingleObject(&s->ext->pumpCtrlLock, 0, 0, 0, NULL);
            if (s->ext->activeStream == s) {
                __atomic_store_n(&s->ext->waveStreamActive, 0, __ATOMIC_RELEASE);
                s->ext->activeStream = NULL;
                (void)KeSetEvent(&s->ext->waveKickEvent, 0, 0);
            }
            (void)KeReleaseMutex(&s->ext->pumpCtrlLock, 0);
        }
        if (s->notifyTimer) {
            (void)ExDeleteTimer(s->notifyTimer, 1, 1, NULL);
            KeFlushQueuedDpcs();
            s->notifyTimer = NULL;
        }
        if (s->dmaMdl && s->portStream) {
            if (s->dmaBuf) {
                s->portStream->lpVtbl->UnmapAllocatedPages(s->portStream, s->dmaBuf, s->dmaMdl);
                s->dmaBuf = NULL;
            }
            s->portStream->lpVtbl->FreePagesFromMdl(s->portStream, s->dmaMdl);
            s->dmaMdl = NULL;
        }
        if (s->portStream) {
            s->portStream->lpVtbl->Release(s->portStream);
            s->portStream = NULL;
        }
        ExFreePoolWithTag(s, O1AUDIO_POOL_TAG);
    }
    return (uint32_t)r;
}

static int aud_validate_pcm_format(const O1_KSDATAFORMAT *fmt) {
    if (!fmt || fmt->FormatSize < sizeof(O1_KSDATAFORMAT_WAVEFORMATEX)) return 0;
    if (!o1_guid_eq(&fmt->MajorFormat, &O1_KSDATAFORMAT_TYPE_AUDIO)) return 0;
    if (!o1_guid_eq(&fmt->SubFormat, &O1_KSDATAFORMAT_SUBTYPE_PCM)) return 0;
    if (!o1_guid_eq(&fmt->Specifier, &O1_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)) return 0;
    const O1_KSDATAFORMAT_WAVEFORMATEX *w = (const O1_KSDATAFORMAT_WAVEFORMATEX *)fmt;
    if (w->WaveFormatEx.nChannels != 2u || w->WaveFormatEx.nSamplesPerSec != 48000u ||
        w->WaveFormatEx.wBitsPerSample != 16u) return 0;
    if (w->WaveFormatEx.wFormatTag == O1_WAVE_FORMAT_PCM) return 1;
    if (w->WaveFormatEx.wFormatTag == O1_WAVE_FORMAT_EXTENSIBLE &&
        fmt->FormatSize >= sizeof(O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE)) {
        const O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE *we = (const O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)fmt;
        if (o1_guid_eq(&we->WaveFormatExt.SubFormat, &O1_KSDATAFORMAT_SUBTYPE_PCM)) return 1;
    }
    return 0;
}

static int32_t aud_ws_set_format(void *This, const O1_KSDATAFORMAT *fmt) {
    (void)This;
    return aud_validate_pcm_format(fmt) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static int32_t aud_ws_set_state(void *This, uint32_t state) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    O1AUDIO_EXT *e = s->ext;
    if (!e) return STATUS_UNSUCCESSFUL;

    if (state == O1_KSSTATE_RUN) {
        if (!aud_wavert_ensure_pump(e, s)) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        uint32_t dma_sz = s->dmaSize ? s->dmaSize : 3840u;
        uint32_t pkt_bytes = (s->notifyCount > 0u && dma_sz >= s->notifyCount)
                           ? (dma_sz / s->notifyCount) : 1920u;
        if (pkt_bytes < 192u) pkt_bytes = 192u;
        pkt_bytes &= ~3u;

        LARGE_INTEGER qfreq;
        qfreq.QuadPart = 0;
        LARGE_INTEGER now_q = KeQueryPerformanceCounter(&qfreq);
        int64_t freq = qfreq.QuadPart ? qfreq.QuadPart : 19200000LL;
        KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
        s->qpcFreq      = freq;
        s->pktBytes     = pkt_bytes;
        s->playBytes    = s->notifiedPkts * (uint64_t)pkt_bytes;
        if (s->playBytes > s->presBytes) s->presBytes = s->playBytes;
        s->readCursor   = (uint32_t)(s->playBytes % dma_sz);
        s->qpcByteRem   = 0ULL;
        s->lastTickQpc  = now_q.QuadPart;
        s->lastEvQpc    = now_q.QuadPart;
        s->evCnt        = 0u;
        s->evDtMinUs    = 0u;
        s->evDtMaxUs    = 0u;
        s->gpCnt        = 0u;
        s->ksState      = O1_KSSTATE_RUN;
        s->timerActive  = 1u;
        KeReleaseSpinLock(&s->posLock, oldIrql);
        if (s->notifyTimer) {
            (void)ExSetTimer(s->notifyTimer, -10000LL /* 1ms */, 10000LL /* 1ms period */, NULL);
        }
        (void)KeSetEvent(&e->waveKickEvent, 0, 0);
    } else {
        aud_ws_stop_timer(s);
        if (e->activeStream == s) {
            /* Save stream telemetry and let pump thread drain chime tail + keep PAs warm 3.0s! */
            e->lastEvCnt   = s->evCnt;
            e->lastGpCnt   = s->gpCnt;
            e->lastWpCnt   = s->wpCnt;
            e->lastWpLate  = s->wpLate;
            e->lastWpOvr   = s->wpOvr;
            e->lastDtMinUs = s->evDtMinUs;
            e->lastDtMaxUs = s->evDtMaxUs;
            __atomic_store_n(&e->waveStreamActive, 0, __ATOMIC_RELEASE);
            (void)KeSetEvent(&e->waveKickEvent, 0, 0);
        }
        KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
        s->ksState      = state;
        s->lastWritePkt = 0xFFFFFFFFFFFFFFFFULL;
        if (state == O1_KSSTATE_STOP) {
            s->playBytes    = 0ULL;
            s->presBytes    = 0ULL;
            s->notifiedPkts = 0ULL;
            s->qpcByteRem   = 0ULL;
            s->lastTickQpc  = 0LL;
            s->lastEvQpc    = 0LL;
            s->readCursor   = 0u;
            s->wpCnt        = 0u;
            s->wpLate       = 0u;
            s->wpOvr        = 0u;
        } else if (state == O1_KSSTATE_PAUSE) {
            /* Align playBytes to exact packet boundary for a clean 10.0ms window on next RUN */
            if (s->pktBytes > 0u) {
                s->playBytes = s->notifiedPkts * (uint64_t)s->pktBytes;
                if (s->playBytes > s->presBytes) s->presBytes = s->playBytes;
            }
            s->qpcByteRem  = 0ULL;
            s->lastTickQpc = 0LL;
            s->lastEvQpc   = 0LL;
        }
        KeReleaseSpinLock(&s->posLock, oldIrql);
    }
    return STATUS_SUCCESS;
}

static int32_t aud_ws_get_position(void *This, O1_KSAUDIO_POSITION *pos) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    if (!pos) return STATUS_INVALID_PARAMETER;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    uint32_t sz = s->dmaSize;
    if (sz == 0u) {
        KeReleaseSpinLock(&s->posLock, oldIrql);
        pos->PlayOffset = 0ULL;
        pos->WriteOffset = 0ULL;
        return STATUS_SUCCESS;
    }
    if (s->timerActive) {
        int64_t now = KeQueryPerformanceCounter(NULL).QuadPart;
        aud_ws_advance_and_copy_locked(s, now);
    }
    s->gpCnt++;
    /* Unbreakable invariant: PlayOffset == WriteOffset == exact copied byte cursor! */
    uint64_t off = s->playBytes % (uint64_t)sz;
    KeReleaseSpinLock(&s->posLock, oldIrql);
    pos->PlayOffset  = off;
    pos->WriteOffset = off;
    return STATUS_SUCCESS;
}

static int32_t aud_ws_alloc_buf_common(O1_WAVERT_STREAM *s, uint32_t ncnt, uint32_t req_sz,
                                       void **out_mdl, uint32_t *out_sz,
                                       uint32_t *out_off, uint32_t *out_cache)
{
    if (!s || !s->portStream || !out_mdl || !out_sz || !out_off || !out_cache || req_sz < 4u)
        return STATUS_INVALID_PARAMETER;
    if (ncnt > 0u && (req_sz % ncnt) != 0u) {
        return STATUS_INVALID_PARAMETER;
    }
    req_sz -= (req_sz % 4u);
    if (req_sz < 4u) return STATUS_UNSUCCESSFUL;
    if (req_sz > 262144u) req_sz = 262144u;

    void *mdl = s->portStream->lpVtbl->AllocatePagesForMdl(s->portStream, 0x00000000FFFFFFFFLL, (size_t)req_sz);
    if (!mdl) return STATUS_INSUFFICIENT_RESOURCES;

    uint8_t *va = (uint8_t *)s->portStream->lpVtbl->MapAllocatedPages(s->portStream, mdl, 1u /* MmCached */);
    if (!va) {
        s->portStream->lpVtbl->FreePagesFromMdl(s->portStream, mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    aud_memzero(va, req_sz);

    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    s->dmaMdl       = mdl;
    s->dmaBuf       = va;
    s->dmaSize      = req_sz;
    s->notifyCount  = ncnt;
    s->pktBytes     = (ncnt > 0u) ? (req_sz / ncnt) : req_sz;
    s->playBytes    = 0ULL;
    s->presBytes    = 0ULL;
    s->notifiedPkts = 0ULL;
    s->lastWritePkt = 0xFFFFFFFFFFFFFFFFULL;
    s->qpcByteRem   = 0ULL;
    s->readCursor   = 0u;
    s->packetMode   = s->outStreamQueried ? 1u : 0u;
    s->wpCnt        = 0u;
    s->wpLate       = 0u;
    s->wpOvr        = 0u;
    KeReleaseSpinLock(&s->posLock, oldIrql);
    /* Only reset renderRing if pump is completely stopped (preserve draining chime tail!) */
    if (s->ext && __atomic_load_n(&s->ext->wavePumpState, __ATOMIC_ACQUIRE) == 0) {
        o1aud_ring_reset(&s->ext->renderRing);
    }

    *out_mdl   = mdl;
    *out_sz    = req_sz;
    *out_off   = 0u;
    *out_cache = 1u; /* MmCached */
    return STATUS_SUCCESS;
}

static int32_t aud_ws_alloc_buf(void *This, uint32_t req_sz, void **out_mdl, uint32_t *out_sz,
                                uint32_t *out_off, uint32_t *out_cache) {
    return aud_ws_alloc_buf_common((O1_WAVERT_STREAM *)This, 0u, req_sz, out_mdl, out_sz, out_off, out_cache);
}

static int32_t aud_ws_alloc_buf_notify(void *This, uint32_t ncnt, uint32_t req_sz, void **out_mdl,
                                       uint32_t *out_sz, uint32_t *out_off, uint32_t *out_cache) {
    if (ncnt == 0u) return STATUS_INVALID_PARAMETER;
    return aud_ws_alloc_buf_common((O1_WAVERT_STREAM *)This, ncnt, req_sz, out_mdl, out_sz, out_off, out_cache);
}

static void aud_ws_free_buf(void *This, void *mdl, uint32_t sz) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    (void)sz;
    aud_ws_stop_timer(s);
    if (s->ext && s->ext->activeStream == s) {
        __atomic_store_n(&s->ext->waveStreamActive, 0, __ATOMIC_RELEASE);
        (void)KeSetEvent(&s->ext->waveKickEvent, 0, 0);
    }
    if (mdl && s->portStream) {
        if (s->dmaBuf) {
            s->portStream->lpVtbl->UnmapAllocatedPages(s->portStream, s->dmaBuf, mdl);
            s->dmaBuf = NULL;
        }
        s->portStream->lpVtbl->FreePagesFromMdl(s->portStream, mdl);
    }
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    s->dmaMdl = NULL;
    s->dmaSize = 0u;
    s->notifyCount = 0u;
    s->pktBytes = 0u;
    KeReleaseSpinLock(&s->posLock, oldIrql);
}

static void aud_ws_get_hw_latency(void *This, O1_KSRTAUDIO_HWLATENCY *lat) {
    (void)This;
    if (lat) {
        /* MUST stay 0 (matching Microsoft SimpleAudioSample/SYSVAD): AudioDG allocates a 3840B
         * (20ms) WaveRT buffer and REJECTS the entire audio endpoint if FifoSize >= dmaSize! */
        lat->FifoSize     = 0u;
        lat->ChipsetDelay = 0u;
        lat->CodecDelay   = 0u;
    }
}

static int32_t aud_ws_get_pos_reg(void *This, O1_KSRTAUDIO_HWREGISTER *reg) {
    (void)This; (void)reg;
    return STATUS_NOT_IMPLEMENTED;
}

static int32_t aud_ws_get_clk_reg(void *This, O1_KSRTAUDIO_HWREGISTER *reg) {
    (void)This; (void)reg;
    return STATUS_NOT_IMPLEMENTED;
}

static int32_t aud_ws_reg_notify(void *This, void *ev) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    if (!ev) return STATUS_INVALID_PARAMETER;
    int32_t rc = STATUS_INSUFFICIENT_RESOURCES;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (s->notifyEvents[i] == (KEVENT *)ev) {
            KeReleaseSpinLock(&s->posLock, oldIrql);
            return STATUS_UNSUCCESSFUL;
        }
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (s->notifyEvents[i] == NULL) {
            s->notifyEvents[i] = (KEVENT *)ev;
            rc = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&s->posLock, oldIrql);
    return rc;
}

static int32_t aud_ws_unreg_notify(void *This, void *ev) {
    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)This;
    if (!ev) return STATUS_INVALID_PARAMETER;
    int32_t rc = STATUS_INVALID_PARAMETER;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (s->notifyEvents[i] == (KEVENT *)ev) {
            s->notifyEvents[i] = NULL;
            rc = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&s->posLock, oldIrql);
    return rc;
}

static const O1_IMiniportWaveRTStreamNotificationVtbl g_wavert_stream_vtbl = {
    aud_ws_qi,
    aud_ws_addref,
    aud_ws_release,
    aud_ws_set_format,
    aud_ws_set_state,
    aud_ws_get_position,
    aud_ws_alloc_buf,
    aud_ws_free_buf,
    aud_ws_get_hw_latency,
    aud_ws_get_pos_reg,
    aud_ws_get_clk_reg,
    aud_ws_alloc_buf_notify,
    aud_ws_free_buf,
    aud_ws_reg_notify,
    aud_ws_unreg_notify,
};

/* --- IMiniportWaveRTOutputStream (WaveRT v2 Packet-Based Zero-Race Handoff) --- */

static inline O1_WAVERT_STREAM *aud_ws_from_out(void *This) {
    return (O1_WAVERT_STREAM *)((uint8_t *)This - offsetof(O1_WAVERT_STREAM, outVtbl));
}

static int32_t aud_ws_out_qi(void *This, const O1_GUID *riid, void **ppv) {
    return aud_ws_qi(aud_ws_from_out(This), riid, ppv);
}

static uint32_t aud_ws_out_addref(void *This) {
    return aud_ws_addref(aud_ws_from_out(This));
}

static uint32_t aud_ws_out_release(void *This) {
    return aud_ws_release(aud_ws_from_out(This));
}

static int32_t aud_ws_out_set_write_packet(void *This, uint32_t pktNum, uint32_t flags, uint32_t eosLen) {
    O1_WAVERT_STREAM *s = aud_ws_from_out(This);
    O1AUDIO_EXT *e = s->ext;
    (void)eosLen;
    if (!e || s->notifyCount == 0u || !s->dmaBuf || s->pktBytes == 0u) return STATUS_NOT_SUPPORTED;
    if (flags & O1_KSSTREAM_HEADER_OPTIONSF_ENDOFSTREAM) return STATUS_INVALID_PARAMETER;

    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    s->packetMode = 1u;
    uint32_t cur_pkt  = (uint32_t)s->notifiedPkts;
    uint32_t expected = cur_pkt + ((s->ksState == O1_KSSTATE_RUN) ? 1u : 0u);
    int32_t  delta    = (int32_t)(pktNum - expected);
    if (delta < 0) {
        s->wpLate++;
        KeReleaseSpinLock(&s->posLock, oldIrql);
        return STATUS_DATA_LATE_ERROR;
    }
    if (delta > 0) {
        s->wpOvr++;
        KeReleaseSpinLock(&s->posLock, oldIrql);
        return STATUS_DATA_OVERRUN;
    }

    /* Deduplicate repeated SetWritePacket for the same packet number (zero stale ring bloat!) */
    if ((uint64_t)pktNum == s->lastWritePkt) {
        KeReleaseSpinLock(&s->posLock, oldIrql);
        return STATUS_SUCCESS;
    }

    /* Synchronous bit-for-bit copy while AudioDG is blocked inside SetWritePacket (0% race!) */
    uint32_t idx = pktNum % s->notifyCount;
    uint32_t off = idx * s->pktBytes;
    if (off + s->pktBytes <= s->dmaSize) {
        (void)o1aud_ring_write(&e->renderRing, s->dmaBuf + off, s->pktBytes);
    }
    s->lastWritePkt = (uint64_t)pktNum;
    s->wpCnt++;
    KeReleaseSpinLock(&s->posLock, oldIrql);

    (void)KeSetEvent(&e->waveKickEvent, 0, 0);
    return STATUS_SUCCESS;
}

static int32_t aud_ws_out_get_pres_pos(void *This, O1_KSAUDIO_PRESENTATION_POSITION *pos) {
    O1_WAVERT_STREAM *s = aud_ws_from_out(This);
    if (!pos) return STATUS_INVALID_PARAMETER;
    if (s->notifyCount == 0u) return STATUS_NOT_SUPPORTED;

    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    int64_t now = KeQueryPerformanceCounter(NULL).QuadPart;
    if (s->timerActive) {
        aud_ws_advance_and_copy_locked(s, now);
    }
    uint64_t frames = s->presBytes / 4ULL; /* Monotonic 48 kHz 16-bit 2ch = 4 B/frame */
    KeReleaseSpinLock(&s->posLock, oldIrql);

    pos->u64PositionInBlocks = frames;
    pos->u64QPCPosition      = (uint64_t)now;
    return STATUS_SUCCESS;
}

static int32_t aud_ws_out_get_pkt_cnt(void *This, uint32_t *outCnt) {
    O1_WAVERT_STREAM *s = aud_ws_from_out(This);
    if (!outCnt) return STATUS_INVALID_PARAMETER;
    if (s->notifyCount == 0u) return STATUS_NOT_SUPPORTED;

    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&s->posLock);
    if (s->timerActive) {
        int64_t now = KeQueryPerformanceCounter(NULL).QuadPart;
        aud_ws_advance_and_copy_locked(s, now);
    }
    uint32_t cnt = (uint32_t)s->notifiedPkts;
    KeReleaseSpinLock(&s->posLock, oldIrql);

    *outCnt = cnt;
    return STATUS_SUCCESS;
}

static const O1_IMiniportWaveRTOutputStreamVtbl g_wavert_out_vtbl = {
    aud_ws_out_qi,
    aud_ws_out_addref,
    aud_ws_out_release,
    aud_ws_out_set_write_packet,
    aud_ws_out_get_pres_pos,
    aud_ws_out_get_pkt_cnt,
};

/* --- WaveRT Filter Descriptor (Pin 0 Host Sink -> DAC -> Pin 1 Bridge Out) --- */

static const O1_KSDATARANGE_AUDIO g_wave_pcm_range = {
    .DataRange = { {
        .FormatSize  = sizeof(O1_KSDATARANGE_AUDIO),
        .Flags       = 0u,
        .SampleSize  = 0u,
        .Reserved    = 0u,
        .MajorFormat = { 0x73647561u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } },
        .SubFormat   = { 0x00000001u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } },
        .Specifier   = { 0x05589F81u, 0xC356u, 0x11CEu, { 0xBF, 0x01, 0x00, 0xAA, 0x00, 0x55, 0x59, 0x5A } },
    } },
    .MaximumChannels        = 2u,
    .MinimumBitsPerSample   = 16u,
    .MaximumBitsPerSample   = 16u,
    .MinimumSampleFrequency = 48000u,
    .MaximumSampleFrequency = 48000u,
};

static const O1_KSDATARANGE g_bridge_analog_range = { {
    .FormatSize  = sizeof(O1_KSDATARANGE),
    .Flags       = 0u,
    .SampleSize  = 0u,
    .Reserved    = 0u,
    .MajorFormat = { 0x73647561u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } },
    .SubFormat   = { 0x6DBA3190u, 0x67BDu, 0x11CFu, { 0xA0, 0xF7, 0x00, 0x20, 0xAF, 0xD1, 0x56, 0xE4 } },
    .Specifier   = { 0x00000000u, 0x0000u, 0x0000u, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } },
} };

static const O1_KSDATARANGE *const g_wave_pin0_ranges[] = { &g_wave_pcm_range.DataRange };
static const O1_KSDATARANGE *const g_bridge_pin_ranges[] = { &g_bridge_analog_range };

static const O1_PCPIN_DESCRIPTOR g_wave_pins[2] = {
    {
        .MaxGlobalInstanceCount = 1u,
        .MaxFilterInstanceCount = 1u,
        .MinFilterInstanceCount = 0u,
        .AutomationTable        = NULL,
        .KsPinDescriptor = {
            .InterfacesCount = 0u, .Interfaces = NULL,
            .MediumsCount    = 0u, .Mediums    = NULL,
            .DataRangesCount = 1u, .DataRanges = g_wave_pin0_ranges,
            .DataFlow        = O1_KSPIN_DATAFLOW_IN,
            .Communication   = O1_KSPIN_COMMUNICATION_SINK,
            .Category        = &O1_KSCATEGORY_AUDIO,
            .Name            = NULL,
            .Reserved        = 0,
        },
    },
    {
        .MaxGlobalInstanceCount = 0u,
        .MaxFilterInstanceCount = 0u,
        .MinFilterInstanceCount = 0u,
        .AutomationTable        = NULL,
        .KsPinDescriptor = {
            .InterfacesCount = 0u, .Interfaces = NULL,
            .MediumsCount    = 0u, .Mediums    = NULL,
            .DataRangesCount = 1u, .DataRanges = g_bridge_pin_ranges,
            .DataFlow        = O1_KSPIN_DATAFLOW_OUT,
            .Communication   = O1_KSPIN_COMMUNICATION_NONE,
            .Category        = &O1_KSCATEGORY_AUDIO,
            .Name            = NULL,
            .Reserved        = 0,
        },
    },
};

static const O1_PCCONNECTION_DESCRIPTOR g_wave_conns[1] = {
    { O1_PCFILTER_NODE, 0u, O1_PCFILTER_NODE, 1u },
};

static O1_PCFILTER_DESCRIPTOR g_wave_filter_desc = {
    .Version         = 0u,
    .AutomationTable = NULL,
    .PinSize         = sizeof(O1_PCPIN_DESCRIPTOR),
    .PinCount        = 2u,
    .Pins            = g_wave_pins,
    .NodeSize        = sizeof(O1_PCNODE_DESCRIPTOR),
    .NodeCount       = 0u,
    .Nodes           = NULL,
    .ConnectionCount = 1u,
    .Connections     = g_wave_conns,
    .CategoryCount   = 0u,
    .Categories      = NULL,
};

/* --- IMiniportWaveRT Implementation --- */

static int32_t aud_mw_qi(void *This, const O1_GUID *riid, void **ppv) {
    O1_WAVERT_MINIPORT *m = (O1_WAVERT_MINIPORT *)This;
    if (!ppv || !riid) return STATUS_INVALID_PARAMETER;
    if (o1_guid_eq(riid, &O1_IID_IUnknown) ||
        o1_guid_eq(riid, &O1_IID_IMiniport) ||
        o1_guid_eq(riid, &O1_IID_IMiniportWaveRT)) {
        *ppv = m;
        __atomic_add_fetch(&m->refCount, 1, __ATOMIC_ACQ_REL);
        return STATUS_SUCCESS;
    }
    *ppv = NULL;
    return STATUS_NOINTERFACE;
}

static uint32_t aud_mw_addref(void *This) {
    O1_WAVERT_MINIPORT *m = (O1_WAVERT_MINIPORT *)This;
    return (uint32_t)__atomic_add_fetch(&m->refCount, 1, __ATOMIC_ACQ_REL);
}

static uint32_t aud_mw_release(void *This) {
    O1_WAVERT_MINIPORT *m = (O1_WAVERT_MINIPORT *)This;
    return (uint32_t)__atomic_sub_fetch(&m->refCount, 1, __ATOMIC_ACQ_REL);
}

static int32_t aud_mw_get_desc(void *This, O1_PCFILTER_DESCRIPTOR **desc) {
    (void)This;
    if (!desc) return STATUS_INVALID_PARAMETER;
    *desc = &g_wave_filter_desc;
    return STATUS_SUCCESS;
}

static int32_t aud_mw_intersect(void *This, uint32_t pinId, const O1_KSDATARANGE *dr,
                                const O1_KSDATARANGE *mdr, uint32_t outLen,
                                void *outBuf, uint32_t *outNeeded)
{
    (void)This; (void)mdr;
    if (pinId != 0u || !outNeeded) return STATUS_NO_MATCH;
    if (dr && !o1_guid_eq(&dr->MajorFormat, &O1_GUID_NULL) &&
        !o1_guid_eq(&dr->MajorFormat, &O1_KSDATAFORMAT_TYPE_AUDIO)) {
        return STATUS_NO_MATCH;
    }
    if (outLen == 0u) {
        *outNeeded = sizeof(O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
        return STATUS_BUFFER_OVERFLOW;
    }
    if (outLen >= sizeof(O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE) && outBuf) {
        *outNeeded = sizeof(O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
        O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE *wf = (O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)outBuf;
        aud_memzero(wf, sizeof(*wf));
        wf->DataFormat.FormatSize   = sizeof(O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
        wf->DataFormat.SampleSize   = 4u;
        wf->DataFormat.MajorFormat  = O1_KSDATAFORMAT_TYPE_AUDIO;
        wf->DataFormat.SubFormat    = O1_KSDATAFORMAT_SUBTYPE_PCM;
        wf->DataFormat.Specifier    = O1_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
        wf->WaveFormatExt.Format.wFormatTag      = O1_WAVE_FORMAT_EXTENSIBLE;
        wf->WaveFormatExt.Format.nChannels       = 2u;
        wf->WaveFormatExt.Format.nSamplesPerSec  = 48000u;
        wf->WaveFormatExt.Format.nAvgBytesPerSec = 192000u;
        wf->WaveFormatExt.Format.nBlockAlign     = 4u;
        wf->WaveFormatExt.Format.wBitsPerSample  = 16u;
        wf->WaveFormatExt.Format.cbSize          = 22u;
        wf->WaveFormatExt.wValidBitsPerSample    = 16u;
        wf->WaveFormatExt.dwChannelMask          = 0x00000003u; /* FL | FR */
        wf->WaveFormatExt.SubFormat              = O1_KSDATAFORMAT_SUBTYPE_PCM;
        return STATUS_SUCCESS;
    }
    if (outLen >= sizeof(O1_KSDATAFORMAT_WAVEFORMATEX) && outBuf) {
        *outNeeded = sizeof(O1_KSDATAFORMAT_WAVEFORMATEX);
        O1_KSDATAFORMAT_WAVEFORMATEX *wf = (O1_KSDATAFORMAT_WAVEFORMATEX *)outBuf;
        aud_memzero(wf, sizeof(*wf));
        wf->DataFormat.FormatSize       = sizeof(O1_KSDATAFORMAT_WAVEFORMATEX);
        wf->DataFormat.SampleSize       = 4u;
        wf->DataFormat.MajorFormat      = O1_KSDATAFORMAT_TYPE_AUDIO;
        wf->DataFormat.SubFormat        = O1_KSDATAFORMAT_SUBTYPE_PCM;
        wf->DataFormat.Specifier        = O1_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
        wf->WaveFormatEx.wFormatTag     = O1_WAVE_FORMAT_PCM;
        wf->WaveFormatEx.nChannels      = 2u;
        wf->WaveFormatEx.nSamplesPerSec = 48000u;
        wf->WaveFormatEx.nAvgBytesPerSec = 192000u;
        wf->WaveFormatEx.nBlockAlign    = 4u;
        wf->WaveFormatEx.wBitsPerSample = 16u;
        wf->WaveFormatEx.cbSize         = 0u;
        return STATUS_SUCCESS;
    }
    *outNeeded = sizeof(O1_KSDATAFORMAT_WAVEFORMATEXTENSIBLE);
    return STATUS_BUFFER_TOO_SMALL;
}

static int32_t aud_mw_init(void *This, void *unkAdapter, void *resList, O1_IPort *port) {
    (void)This; (void)unkAdapter; (void)resList; (void)port;
    return STATUS_SUCCESS;
}

static int32_t aud_mw_new_stream(void *This, void **outStream, O1_IPortWaveRTStream *portStream,
                                 uint32_t pin, uint8_t capture, const O1_KSDATAFORMAT *fmt)
{
    O1_WAVERT_MINIPORT *m = (O1_WAVERT_MINIPORT *)This;
    if (!outStream || !portStream || pin != 0u || capture != 0u) return STATUS_INVALID_PARAMETER;
    if (!aud_validate_pcm_format(fmt)) {
        if (m->ext && m->ext->topoLogCnt < 24u) {
            m->ext->topoLogCnt++;
            aud_lock(m->ext);
            aud_log_str(m->ext, "WAVE_FMT_REJECT sz="); aud_log_hex(m->ext, fmt ? fmt->FormatSize : 0u, 4);
            aud_log_str(m->ext, "\r\n");
            aud_log_flush(m->ext);
            aud_unlock(m->ext);
        }
        return STATUS_INVALID_PARAMETER;
    }

    O1_WAVERT_STREAM *s = (O1_WAVERT_STREAM *)ExAllocatePool2(
        POOL_FLAG_NON_PAGED, sizeof(O1_WAVERT_STREAM), O1AUDIO_POOL_TAG);
    if (!s) return STATUS_INSUFFICIENT_RESOURCES;

    aud_memzero(s, sizeof(*s));
    s->lpVtbl     = &g_wavert_stream_vtbl;
    s->outVtbl    = &g_wavert_out_vtbl;
    s->refCount   = 1;
    s->ext        = m->ext;
    s->portStream = portStream;
    KeInitializeSpinLock(&s->posLock);
    s->notifyTimer = ExAllocateTimer(aud_ws_timer_cb, s, EX_TIMER_HIGH_RESOLUTION);
    if (!s->notifyTimer) {
        ExFreePoolWithTag(s, O1AUDIO_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    portStream->lpVtbl->AddRef(portStream);
    s->lastWritePkt = 0xFFFFFFFFFFFFFFFFULL;
    *outStream = s;
    /* Pre-boot ADSP (and run Halo DSP ONCE if boot worker hasn't finished yet) — NEVER stall on repeat streams! */
    if (m->ext && (!m->ext->adspBooted || (m->ext->aud.target_id == O1AUDIO_TARGET_ID_JINGHU && !m->ext->haloInitDone))) {
        aud_lock(m->ext);
        if (!m->ext->HwMapped) {
            aud_map_hw_locked(m->ext);
            aud_probe_hw_locked(m->ext);
        } else if (m->ext->aud.target_id == O1AUDIO_TARGET_ID_JINGHU && !m->ext->haloInitDone) {
            aud_load_halo_dsp_all_locked(m->ext);
        }
        if (!m->ext->adspBooted) {
            (void)aud_adsp_boot_locked(m->ext);
        }
        aud_unlock(m->ext);
    }
    if (m->ext && m->ext->topoLogCnt < 24u) {
        m->ext->topoLogCnt++;
        aud_lock(m->ext);
        aud_log_str(m->ext, "WAVE_NEWSTREAM ok\r\n");
        aud_log_flush(m->ext);
        aud_unlock(m->ext);
    }
    return STATUS_SUCCESS;
}

static int32_t aud_mw_get_dev_desc(void *This, O1_DEVICE_DESCRIPTION *dd) {
    (void)This;
    if (!dd) return STATUS_INVALID_PARAMETER;
    aud_memzero(dd, sizeof(*dd));
    dd->Master            = 1u;
    dd->ScatterGather     = 1u;
    dd->Dma32BitAddresses = 1u;
    dd->InterfaceType     = 5u; /* PCIBus — standard WaveRT descriptor matching SimpleAudioSample */
    dd->MaximumLength     = 0xFFFFFFFFu;
    return STATUS_SUCCESS;
}

static const O1_IMiniportWaveRTVtbl g_mini_wave_vtbl = {
    aud_mw_qi,
    aud_mw_addref,
    aud_mw_release,
    aud_mw_get_desc,
    aud_mw_intersect,
    aud_mw_init,
    aud_mw_new_stream,
    aud_mw_get_dev_desc,
};

/* --- Topology Filter Property Handlers (Matches Microsoft SimpleAudioSample kshelper.cpp) --- */

static int32_t aud_ks_validate_params(O1_PCPROPERTY_REQUEST *req, uint32_t cbVal, uint32_t cbInst) {
    if (!req || cbVal == 0u) return STATUS_INVALID_PARAMETER;
    if (req->ValueSize == 0u) {
        req->ValueSize = cbVal;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (req->ValueSize < cbVal || req->InstanceSize < cbInst || !req->Value ||
        (cbInst > 0u && !req->Instance)) {
        req->ValueSize = 0u;
        return STATUS_BUFFER_TOO_SMALL;
    }
    return STATUS_SUCCESS;
}

static int32_t aud_ks_basic_support_simple(O1_PCPROPERTY_REQUEST *req, uint32_t flags, uint32_t vt_id) {
    if (req->ValueSize >= sizeof(O1_KSPROPERTY_DESCRIPTION) && req->Value) {
        O1_KSPROPERTY_DESCRIPTION *d = (O1_KSPROPERTY_DESCRIPTION *)req->Value;
        aud_memzero(d, sizeof(*d));
        d->AccessFlags     = flags;
        d->DescriptionSize = sizeof(O1_KSPROPERTY_DESCRIPTION);
        if (vt_id != O1_VT_ILLEGAL) {
            d->PropTypeSet.Set = O1_KSPROPTYPESETID_General;
            d->PropTypeSet.Id  = vt_id;
        }
        req->ValueSize = sizeof(O1_KSPROPERTY_DESCRIPTION);
        return STATUS_SUCCESS;
    }
    if (req->ValueSize >= sizeof(uint32_t) && req->Value) {
        *(uint32_t *)req->Value = flags;
        req->ValueSize = sizeof(uint32_t);
        return STATUS_SUCCESS;
    }
    req->ValueSize = 0u;
    return STATUS_BUFFER_TOO_SMALL;
}

static int32_t aud_ks_basic_support_stepped2(O1_PCPROPERTY_REQUEST *req, uint32_t vt_id,
                                             int32_t smin, int32_t smax, uint32_t step)
{
    const uint32_t flags = O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_SET | O1_KSPROPERTY_TYPE_BASICSUPPORT;
    const uint32_t full_sz = sizeof(O1_KSPROPERTY_DESCRIPTION) +
                             sizeof(O1_KSPROPERTY_MEMBERSHEADER) +
                             sizeof(O1_KSPROPERTY_STEPPING_LONG) * 2u;

    if (req->ValueSize >= sizeof(O1_KSPROPERTY_DESCRIPTION) && req->Value) {
        uint8_t *p = (uint8_t *)req->Value;
        O1_KSPROPERTY_DESCRIPTION *d = (O1_KSPROPERTY_DESCRIPTION *)p;
        aud_memzero(d, sizeof(*d));
        d->AccessFlags      = flags;
        d->DescriptionSize  = full_sz;
        d->PropTypeSet.Set  = O1_KSPROPTYPESETID_General;
        d->PropTypeSet.Id   = vt_id;
        d->MembersListCount = 1u;
        if (req->ValueSize >= full_sz) {
            O1_KSPROPERTY_MEMBERSHEADER *mh = (O1_KSPROPERTY_MEMBERSHEADER *)(p + sizeof(*d));
            O1_KSPROPERTY_STEPPING_LONG *st = (O1_KSPROPERTY_STEPPING_LONG *)(p + sizeof(*d) + sizeof(*mh));
            mh->MembersFlags = O1_KSPROPERTY_MEMBER_STEPPEDRANGES;
            mh->MembersSize  = sizeof(O1_KSPROPERTY_STEPPING_LONG);
            mh->MembersCount = 2u;
            mh->Flags        = O1_KSPROPERTY_MEMBER_FLAG_MULTICHANNEL;
            for (uint32_t i = 0u; i < 2u; ++i) {
                st[i].SteppingDelta = step;
                st[i].Reserved      = 0u;
                st[i].SignedMinimum = smin;
                st[i].SignedMaximum = smax;
            }
            req->ValueSize = full_sz;
        } else {
            req->ValueSize = sizeof(O1_KSPROPERTY_DESCRIPTION);
        }
        return STATUS_SUCCESS;
    }
    if (req->ValueSize >= sizeof(uint32_t) && req->Value) {
        *(uint32_t *)req->Value = flags;
        req->ValueSize = sizeof(uint32_t);
        return STATUS_SUCCESS;
    }
    req->ValueSize = 0u;
    return STATUS_BUFFER_TOO_SMALL;
}

static void aud_topo_apply_live_gain(O1AUDIO_EXT *e) {
    /* Lock-free atomic Q15 software gain update (0 I2C writes, 0 mutex stall, 10ms click-free glide!) */
    int32_t gl = o1aud_ks_vol_to_gain_q15(e->ksVolDb16[0], e->ksMuted[0]);
    int32_t gr = o1aud_ks_vol_to_gain_q15(e->ksVolDb16[1], e->ksMuted[1]);
    __atomic_store_n(&e->ksGainQ15[0], gl, __ATOMIC_RELEASE);
    __atomic_store_n(&e->ksGainQ15[1], gr, __ATOMIC_RELEASE);
}

static int32_t aud_topo_prop_cpu(O1_PCPROPERTY_REQUEST *req) {
    if (req->Verb & O1_KSPROPERTY_TYPE_BASICSUPPORT) {
        return aud_ks_basic_support_simple(
            req, O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_BASICSUPPORT, O1_VT_UI4);
    }
    if (req->Verb & O1_KSPROPERTY_TYPE_GET) {
        int32_t st = aud_ks_validate_params(req, sizeof(uint32_t), 0u);
        if (st != STATUS_SUCCESS) return st;
        *(uint32_t *)req->Value = O1_KSAUDIO_CPU_RESOURCES_NOT_HOST_CPU;
        req->ValueSize = sizeof(uint32_t);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static int32_t aud_topo_prop_volume(O1_PCPROPERTY_REQUEST *req) {
    O1AUDIO_EXT *e = g_ext;
    if (!e) return STATUS_UNSUCCESSFUL;

    if (req->Verb & O1_KSPROPERTY_TYPE_BASICSUPPORT) {
        return aud_ks_basic_support_stepped2(
            req, O1_VT_I4, O1_KS_VOL_MIN_DB_16_16, O1_KS_VOL_MAX_DB_16_16, O1_KS_VOL_STEP_16_16);
    }

    int32_t st = aud_ks_validate_params(req, sizeof(int32_t), sizeof(uint32_t));
    if (st != STATUS_SUCCESS) return st;

    uint32_t ch = *(const uint32_t *)req->Instance;
    if (ch >= 2u && ch != O1_ALL_CHANNELS_ID) {
        req->ValueSize = 0u;
        return STATUS_INVALID_PARAMETER;
    }

    if (req->Verb & O1_KSPROPERTY_TYPE_GET) {
        *(int32_t *)req->Value = e->ksVolDb16[(ch == O1_ALL_CHANNELS_ID) ? 0u : ch];
        req->ValueSize = sizeof(int32_t);
        return STATUS_SUCCESS;
    }

    if (req->Verb & O1_KSPROPERTY_TYPE_SET) {
        int32_t v = *(int32_t *)req->Value;
        if (v < O1_KS_VOL_MIN_DB_16_16) v = O1_KS_VOL_MIN_DB_16_16;
        if (v > O1_KS_VOL_MAX_DB_16_16) v = O1_KS_VOL_MAX_DB_16_16;
        if (ch == O1_ALL_CHANNELS_ID) {
            e->ksVolDb16[0] = v;
            e->ksVolDb16[1] = v;
        } else {
            e->ksVolDb16[ch] = v;
        }
        aud_topo_apply_live_gain(e);
        if (e->topoLogCnt < 128u) {
            e->topoLogCnt++;
            aud_lock(e);
            aud_log_str(e, "TOPO_VOL_SET ch="); aud_log_hex(e, ch, 2);
            aud_log_str(e, " v="); aud_log_hex(e, (uint32_t)v, 8);
            aud_log_str(e, " q15="); aud_log_hex(e, (uint32_t)o1aud_ks_vol_to_gain_q15(v, e->ksMuted[0]), 4);
            aud_log_str(e, "\r\n");
            aud_log_flush(e);
            aud_unlock(e);
        }
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static int32_t aud_topo_prop_mute(O1_PCPROPERTY_REQUEST *req) {
    O1AUDIO_EXT *e = g_ext;
    if (!e) return STATUS_UNSUCCESSFUL;

    if (req->Verb & O1_KSPROPERTY_TYPE_BASICSUPPORT) {
        return aud_ks_basic_support_stepped2(req, O1_VT_BOOL, 0, 1, 1u);
    }

    int32_t st = aud_ks_validate_params(req, sizeof(uint32_t), sizeof(uint32_t));
    if (st != STATUS_SUCCESS) return st;

    uint32_t ch = *(const uint32_t *)req->Instance;
    if (ch >= 2u && ch != O1_ALL_CHANNELS_ID) {
        req->ValueSize = 0u;
        return STATUS_INVALID_PARAMETER;
    }

    if (req->Verb & O1_KSPROPERTY_TYPE_GET) {
        *(uint32_t *)req->Value = e->ksMuted[(ch == O1_ALL_CHANNELS_ID) ? 0u : ch] ? 1u : 0u;
        req->ValueSize = sizeof(uint32_t);
        return STATUS_SUCCESS;
    }

    if (req->Verb & O1_KSPROPERTY_TYPE_SET) {
        uint32_t m = (*(uint32_t *)req->Value) ? 1u : 0u;
        if (ch == O1_ALL_CHANNELS_ID) {
            e->ksMuted[0] = m;
            e->ksMuted[1] = m;
        } else {
            e->ksMuted[ch] = m;
        }
        if (e->topoLogCnt < 128u) {
            e->topoLogCnt++;
            aud_lock(e);
            aud_log_str(e, "TOPO_MUTE_SET ch="); aud_log_hex(e, ch, 2);
            aud_log_str(e, " m="); aud_log_hex(e, m, 2);
            aud_log_str(e, "\r\n");
            aud_log_flush(e);
            aud_unlock(e);
        }
        aud_topo_apply_live_gain(e);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static int32_t aud_topo_prop_jack(O1_PCPROPERTY_REQUEST *req) {
    if (req->InstanceSize < sizeof(uint32_t) || !req->Instance) return STATUS_INVALID_DEVICE_REQUEST;
    uint32_t pin = *(const uint32_t *)req->Instance;
    if (pin != 1u) return STATUS_INVALID_DEVICE_REQUEST;

    if (req->Verb & O1_KSPROPERTY_TYPE_BASICSUPPORT) {
        return aud_ks_basic_support_simple(
            req, O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_BASICSUPPORT, O1_VT_ILLEGAL);
    }

    if (!(req->Verb & O1_KSPROPERTY_TYPE_GET)) return STATUS_INVALID_DEVICE_REQUEST;

    if (req->PropertyItem && req->PropertyItem->Id == O1_KSPROPERTY_JACK_DESCRIPTION2) {
        uint32_t need = sizeof(O1_KSMULTIPLE_ITEM) + sizeof(O1_KSJACK_DESCRIPTION2);
        if (req->ValueSize == 0u) { req->ValueSize = need; return STATUS_BUFFER_OVERFLOW; }
        if (req->ValueSize < need || !req->Value) { req->ValueSize = 0u; return STATUS_BUFFER_TOO_SMALL; }
        O1_KSMULTIPLE_ITEM     *mi  = (O1_KSMULTIPLE_ITEM *)req->Value;
        O1_KSJACK_DESCRIPTION2 *jd2 = (O1_KSJACK_DESCRIPTION2 *)(mi + 1);
        mi->Size              = need;
        mi->Count             = 1u;
        jd2->DeviceStateInfo  = 0u;
        jd2->JackCapabilities = 0u;
        req->ValueSize        = need;
        return STATUS_SUCCESS;
    }

    uint32_t need = sizeof(O1_KSMULTIPLE_ITEM) + sizeof(O1_KSJACK_DESCRIPTION);
    if (req->ValueSize == 0u) { req->ValueSize = need; return STATUS_BUFFER_OVERFLOW; }
    if (req->ValueSize < need || !req->Value) { req->ValueSize = 0u; return STATUS_BUFFER_TOO_SMALL; }

    O1_KSMULTIPLE_ITEM    *mi = (O1_KSMULTIPLE_ITEM *)req->Value;
    O1_KSJACK_DESCRIPTION *jd = (O1_KSJACK_DESCRIPTION *)(mi + 1);
    mi->Size  = need;
    mi->Count = 1u;
    jd->ChannelMapping = 0x00000003u; /* SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT */
    jd->Color          = 0x00B3C98Cu;
    jd->ConnectionType = 0u;          /* eConnTypeUnknown (matches SimpleAudioSample) */
    jd->GeoLocation    = 2u;          /* eGeoLocFront */
    jd->GenLocation    = 0u;          /* eGenLocPrimaryBox */
    jd->PortConnection = 2u;          /* ePortConnIntegratedDevice */
    jd->IsConnected    = 1u;
    req->ValueSize     = need;
    return STATUS_SUCCESS;
}

static const O1_PCPROPERTY_ITEM g_topo_vol_props[2] = {
    { &O1_KSPROPSETID_Audio, O1_KSPROPERTY_AUDIO_VOLUMELEVEL,
      O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_SET | O1_KSPROPERTY_TYPE_BASICSUPPORT,
      aud_topo_prop_volume },
    { &O1_KSPROPSETID_Audio, O1_KSPROPERTY_AUDIO_CPU_RESOURCES,
      O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_BASICSUPPORT,
      aud_topo_prop_cpu },
};
static const O1_PCAUTOMATION_TABLE g_topo_vol_auto = {
    sizeof(O1_PCPROPERTY_ITEM), 2u, g_topo_vol_props, 0u, 0u, NULL, 0u, 0u, NULL, 0u
};

static const O1_PCPROPERTY_ITEM g_topo_mute_props[2] = {
    { &O1_KSPROPSETID_Audio, O1_KSPROPERTY_AUDIO_MUTE,
      O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_SET | O1_KSPROPERTY_TYPE_BASICSUPPORT,
      aud_topo_prop_mute },
    { &O1_KSPROPSETID_Audio, O1_KSPROPERTY_AUDIO_CPU_RESOURCES,
      O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_BASICSUPPORT,
      aud_topo_prop_cpu },
};
static const O1_PCAUTOMATION_TABLE g_topo_mute_auto = {
    sizeof(O1_PCPROPERTY_ITEM), 2u, g_topo_mute_props, 0u, 0u, NULL, 0u, 0u, NULL, 0u
};

static const O1_PCPROPERTY_ITEM g_topo_filter_props[2] = {
    { &O1_KSPROPSETID_Jack, O1_KSPROPERTY_JACK_DESCRIPTION,
      O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_BASICSUPPORT,
      aud_topo_prop_jack },
    { &O1_KSPROPSETID_Jack, O1_KSPROPERTY_JACK_DESCRIPTION2,
      O1_KSPROPERTY_TYPE_GET | O1_KSPROPERTY_TYPE_BASICSUPPORT,
      aud_topo_prop_jack },
};
static const O1_PCAUTOMATION_TABLE g_topo_filter_auto = {
    sizeof(O1_PCPROPERTY_ITEM), 2u, g_topo_filter_props, 0u, 0u, NULL, 0u, 0u, NULL, 0u
};

static const O1_PCPIN_DESCRIPTOR g_topo_pins[2] = {
    {
        .MaxGlobalInstanceCount = 0u, .MaxFilterInstanceCount = 0u, .MinFilterInstanceCount = 0u,
        .AutomationTable = NULL,
        .KsPinDescriptor = {
            .InterfacesCount = 0u, .Interfaces = NULL,
            .MediumsCount    = 0u, .Mediums    = NULL,
            .DataRangesCount = 1u, .DataRanges = g_bridge_pin_ranges,
            .DataFlow        = O1_KSPIN_DATAFLOW_IN,
            .Communication   = O1_KSPIN_COMMUNICATION_NONE,
            .Category        = &O1_KSCATEGORY_AUDIO,
            .Name            = NULL,
            .Reserved        = 0,
        },
    },
    {
        .MaxGlobalInstanceCount = 0u, .MaxFilterInstanceCount = 0u, .MinFilterInstanceCount = 0u,
        .AutomationTable = NULL,
        .KsPinDescriptor = {
            .InterfacesCount = 0u, .Interfaces = NULL,
            .MediumsCount    = 0u, .Mediums    = NULL,
            .DataRangesCount = 1u, .DataRanges = g_bridge_pin_ranges,
            .DataFlow        = O1_KSPIN_DATAFLOW_OUT,
            .Communication   = O1_KSPIN_COMMUNICATION_NONE,
            .Category        = &O1_KSNODETYPE_SPEAKER,
            .Name            = NULL,
            .Reserved        = 0,
        },
    },
};

static const O1_PCNODE_DESCRIPTOR g_topo_nodes[2] = {
    { .Flags = 0u, .AutomationTable = &g_topo_vol_auto,  .Type = &O1_KSNODETYPE_VOLUME, .Name = &O1_KSAUDFNAME_MASTER_VOLUME },
    { .Flags = 0u, .AutomationTable = &g_topo_mute_auto, .Type = &O1_KSNODETYPE_MUTE,   .Name = &O1_KSAUDFNAME_MASTER_MUTE },
};

static const O1_PCCONNECTION_DESCRIPTOR g_topo_conns[3] = {
    { O1_PCFILTER_NODE, 0u, 0u, 1u },
    { 0u, 0u, 1u, 1u },
    { 1u, 0u, O1_PCFILTER_NODE, 1u },
};

static O1_PCFILTER_DESCRIPTOR g_topo_filter_desc = {
    .Version         = 0u,
    .AutomationTable = &g_topo_filter_auto,
    .PinSize         = sizeof(O1_PCPIN_DESCRIPTOR),
    .PinCount        = 2u,
    .Pins            = g_topo_pins,
    .NodeSize        = sizeof(O1_PCNODE_DESCRIPTOR),
    .NodeCount       = 2u,
    .Nodes           = g_topo_nodes,
    .ConnectionCount = 3u,
    .Connections     = g_topo_conns,
    .CategoryCount   = 0u,
    .Categories      = NULL,
};

/* --- IMiniportTopology Implementation --- */

static int32_t aud_mt_qi(void *This, const O1_GUID *riid, void **ppv) {
    O1_TOPO_MINIPORT *m = (O1_TOPO_MINIPORT *)This;
    if (!ppv || !riid) return STATUS_INVALID_PARAMETER;
    if (o1_guid_eq(riid, &O1_IID_IUnknown) ||
        o1_guid_eq(riid, &O1_IID_IMiniport) ||
        o1_guid_eq(riid, &O1_IID_IMiniportTopology)) {
        *ppv = m;
        __atomic_add_fetch(&m->refCount, 1, __ATOMIC_ACQ_REL);
        return STATUS_SUCCESS;
    }
    *ppv = NULL;
    return STATUS_NOINTERFACE;
}

static uint32_t aud_mt_addref(void *This) {
    O1_TOPO_MINIPORT *m = (O1_TOPO_MINIPORT *)This;
    return (uint32_t)__atomic_add_fetch(&m->refCount, 1, __ATOMIC_ACQ_REL);
}

static uint32_t aud_mt_release(void *This) {
    O1_TOPO_MINIPORT *m = (O1_TOPO_MINIPORT *)This;
    return (uint32_t)__atomic_sub_fetch(&m->refCount, 1, __ATOMIC_ACQ_REL);
}

static int32_t aud_mt_get_desc(void *This, O1_PCFILTER_DESCRIPTOR **desc) {
    (void)This;
    if (!desc) return STATUS_INVALID_PARAMETER;
    *desc = &g_topo_filter_desc;
    return STATUS_SUCCESS;
}

static int32_t aud_mt_intersect(void *This, uint32_t pinId, const O1_KSDATARANGE *dr,
                                const O1_KSDATARANGE *mdr, uint32_t outLen,
                                void *outBuf, uint32_t *outNeeded) {
    (void)This; (void)pinId; (void)dr; (void)mdr; (void)outLen; (void)outBuf; (void)outNeeded;
    return STATUS_NOT_IMPLEMENTED;
}

static int32_t aud_mt_init(void *This, void *unkAdapter, void *resList, O1_IPort *port) {
    (void)This; (void)unkAdapter; (void)resList; (void)port;
    return STATUS_SUCCESS;
}

static const O1_IMiniportTopologyVtbl g_mini_topo_vtbl = {
    aud_mt_qi,
    aud_mt_addref,
    aud_mt_release,
    aud_mt_get_desc,
    aud_mt_intersect,
    aud_mt_init,
};

static O1_TOPO_MINIPORT   g_mini_topo = { &g_mini_topo_vtbl, 1, NULL };
static O1_WAVERT_MINIPORT g_mini_wave = { &g_mini_wave_vtbl, 1, NULL };

/* =========================================================================
 * PortCls Adapter Lifecycle (StartDevice / AddDevice / PnP / Power / DriverEntry)
 * ========================================================================= */

static PDRIVER_DISPATCH g_pc_pnp    = NULL;
static PDRIVER_DISPATCH g_pc_power  = NULL;
static PDRIVER_UNLOAD   g_pc_unload = NULL;

static void aud_cleanup_ctl_and_ext(void) {
    if (g_ext) {
        aud_wavert_force_stop_pump(g_ext);
        aud_stop_worker(g_ext);
        aud_lock(g_ext);
        aud_teardown_hw_locked(g_ext);
        aud_unlock(g_ext);
        if (g_ext->ShutdownRegistered && g_ctl_dev) {
            IoUnregisterShutdownNotification(g_ctl_dev);
            g_ext->ShutdownRegistered = 0;
        }
        if (g_ext->SymLinkCreated) {
            UNICODE_STRING sym;
            RtlInitUnicodeString(&sym, L"\\DosDevices\\O1Audio");
            (void)IoDeleteSymbolicLink(&sym);
            g_ext->SymLinkCreated = 0;
        }
        if (g_ext->SharedSyncHandle) {
            ZwClose(g_ext->SharedSyncHandle);
            g_ext->SharedSyncHandle = NULL;
            g_ext->SharedSyncEvent = NULL;
        }
        ExFreePoolWithTag(g_ext, O1AUDIO_POOL_TAG);
        g_ext = NULL;
    }
    if (g_ctl_dev) {
        IoDeleteDevice(g_ctl_dev);
        g_ctl_dev = NULL;
    }
}

static NTSTATUS aud_pc_start_device(DEVICE_OBJECT *dev, IRP *irp, PVOID resList) {
    if (!g_ext) {
        g_ext = (O1AUDIO_EXT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1AUDIO_EXT), O1AUDIO_POOL_TAG);
        if (!g_ext) return STATUS_INSUFFICIENT_RESOURCES;
        aud_memzero(g_ext, sizeof(*g_ext));
        g_ext->Fdo = dev;
        g_ext->ksVolDb16[0] = -17 * 65536; /* Safe -17 dB Windows (~30% -> -31 dB Xiaomi stock curve) */
        g_ext->ksVolDb16[1] = -17 * 65536;
        g_ext->ksMuted[0]   = 0u;
        g_ext->ksMuted[1]   = 0u;
        g_ext->ksGainQ15[0] = o1aud_ks_vol_to_gain_q15(g_ext->ksVolDb16[0], 0u);
        g_ext->ksGainQ15[1] = o1aud_ks_vol_to_gain_q15(g_ext->ksVolDb16[1], 0u);
        KeInitializeMutex(&g_ext->Lock, 0u);
        KeInitializeMutex(&g_ext->pumpCtrlLock, 0u);
        KeInitializeEvent(&g_ext->waveKickEvent, 1u /* SynchronizationEvent */, 0);
        KeInitializeEvent(&g_ext->waveReadyEvent, 0u /* NotificationEvent */, 0);
        UNICODE_STRING evName;
        RtlInitUnicodeString(&evName, L"\\BaseNamedObjects\\O1SpmiFfaSync");
        g_ext->SharedSyncEvent = IoCreateSynchronizationEvent(&evName, &g_ext->SharedSyncHandle);
        o1aud_state_init(&g_ext->aud, O1AUDIO_TARGET_ID);
    }
    __atomic_store_n(&g_ext->Removing, 0, __ATOMIC_RELEASE);

    if (!g_ctl_dev && dev->DriverObject) {
        UNICODE_STRING devName, symName;
        RtlInitUnicodeString(&devName, L"\\Device\\O1AudioCtl");
        RtlInitUnicodeString(&symName, L"\\DosDevices\\O1Audio");
        if (NT_SUCCESS(IoCreateDevice(dev->DriverObject, 0u, &devName,
                                      FILE_DEVICE_UNKNOWN, 0u, 0, &g_ctl_dev)) && g_ctl_dev) {
            g_ctl_dev->Flags |= DO_BUFFERED_IO;
            g_ctl_dev->Flags &= ~DO_DEVICE_INITIALIZING;
            if (NT_SUCCESS(IoCreateSymbolicLink(&symName, &devName))) {
                g_ext->SymLinkCreated = 1;
            }
            if (NT_SUCCESS(IoRegisterShutdownNotification(g_ctl_dev))) {
                g_ext->ShutdownRegistered = 1;
            }
        }
    }

    /* Start background hardware probe & fault watchdog */
    if (!g_ext->WorkerObj) {
        __atomic_store_n(&g_ext->StopFlag, 0, __ATOMIC_RELEASE);
        HANDLE th = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFU, NULL, NULL, NULL, aud_watchdog_worker, g_ext))) {
            (void)ObReferenceObjectByHandle(th, 0x001F03FFU, NULL, 0, &g_ext->WorkerObj, NULL);
            ZwClose(th);
        }
    }

    /* Register TopologySpeaker + WaveSpeaker PortCls subdevices and physical bridge */
    g_mini_topo.ext = g_ext;
    g_mini_wave.ext = g_ext;

    O1_IPort *portTopo = NULL;
    O1_IPort *portWave = NULL;
    NTSTATUS st = PcNewPort(&portTopo, &O1_CLSID_PortTopology);
    if (!NT_SUCCESS(st) || !portTopo) goto fail_pc;

    st = portTopo->lpVtbl->Init(portTopo, dev, irp, &g_mini_topo, NULL, resList);
    if (!NT_SUCCESS(st)) goto fail_pc;

    st = PcRegisterSubdevice(dev, L"TopologySpeaker", portTopo);
    if (!NT_SUCCESS(st)) goto fail_pc;

    st = PcNewPort(&portWave, &O1_CLSID_PortWaveRT);
    if (!NT_SUCCESS(st) || !portWave) goto fail_pc;

    st = portWave->lpVtbl->Init(portWave, dev, irp, &g_mini_wave, NULL, resList);
    if (!NT_SUCCESS(st)) goto fail_pc;

    st = PcRegisterSubdevice(dev, L"WaveSpeaker", portWave);
    if (!NT_SUCCESS(st)) goto fail_pc;

    st = PcRegisterPhysicalConnection(dev, portWave, 1u, portTopo, 0u);
    if (!NT_SUCCESS(st)) goto fail_pc;

    g_ext->portclsBound = 1u;
    aud_lock(g_ext);
    aud_log_str(g_ext, "PORTCLS_OK WaveSpeaker + TopologySpeaker registered (v1.0.3.9)\r\n");
    aud_log_flush(g_ext);
    aud_unlock(g_ext);

    portWave->lpVtbl->Release(portWave);
    portTopo->lpVtbl->Release(portTopo);
    return STATUS_SUCCESS;

fail_pc:
    if (portWave) portWave->lpVtbl->Release(portWave);
    if (portTopo) portTopo->lpVtbl->Release(portTopo);
    aud_lock(g_ext);
    aud_log_str(g_ext, "PORTCLS_FAIL st="); aud_log_hex(g_ext, (uint32_t)st, 8);
    aud_log_str(g_ext, "\r\n");
    aud_log_flush(g_ext);
    aud_unlock(g_ext);
    return st;
}

static NTSTATUS aud_pc_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *pdo) {
    return PcAddAdapterDevice(drv, pdo, aud_pc_start_device, 4u, 0u);
}

static NTSTATUS aud_dispatch_power(DEVICE_OBJECT *dev, IRP *irp) {
    if (dev == g_ctl_dev) {
        PoStartNextPowerIrp(irp);
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    if (g_ext && sp->MinorFunction == IRP_MN_SET_POWER) {
        ULONG pwrState = (ULONG)(ULONG_PTR)sp->Parameters.Others.Arg3;
        /* PowerSystemWorking==1 / PowerDeviceD0==1; only mute when entering low-power (>1) */
        if (pwrState > 1u) {
            aud_wavert_force_stop_pump(g_ext);
            aud_lock(g_ext);
            if (g_ext->HwMapped && !g_ext->aud.master_muted) {
                O1AudOps ops;
                aud_make_ops(g_ext, &ops);
                o1aud_smartpa_mute_all_and_powerdown(&ops, &g_ext->aud);
            }
            aud_unlock(g_ext);
        }
    }
    return g_pc_power ? g_pc_power(dev, irp) : PcDispatchIrp(dev, irp);
}

static NTSTATUS aud_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp) {
    if (dev == g_ctl_dev) {
        irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_REMOVE_DEVICE) {
        if (g_ext) {
            __atomic_store_n(&g_ext->Removing, 1, __ATOMIC_RELEASE);
            aud_wavert_force_stop_pump(g_ext);
            aud_stop_worker(g_ext);
            aud_lock(g_ext);
            if (g_ext->HwMapped) {
                O1AudOps ops;
                aud_make_ops(g_ext, &ops);
                o1aud_smartpa_mute_all_and_powerdown(&ops, &g_ext->aud);
            }
            aud_unlock(g_ext);
        }
        /* Let PortCls tear down all active WaveRT streams BEFORE freeing DMA rings & MMIO! */
        NTSTATUS st = g_pc_pnp ? g_pc_pnp(dev, irp) : PcDispatchIrp(dev, irp);
        if (g_ext) {
            aud_wavert_force_stop_pump(g_ext);
            aud_lock(g_ext);
            aud_teardown_hw_locked(g_ext);
            aud_unlock(g_ext);
        }
        if (minor == IRP_MN_REMOVE_DEVICE) {
            aud_cleanup_ctl_and_ext();
        }
        return st;
    }
    return g_pc_pnp ? g_pc_pnp(dev, irp) : PcDispatchIrp(dev, irp);
}

static void aud_unload(DRIVER_OBJECT *drv) {
    aud_cleanup_ctl_and_ext();
    if (g_pc_unload) g_pc_unload(drv);
}

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath) {
    NTSTATUS st = PcInitializeAdapterDriver(DriverObject, RegistryPath, aud_pc_add_device);
    if (!NT_SUCCESS(st)) return st;

    g_pc_pnp    = DriverObject->MajorFunction[IRP_MJ_PNP];
    g_pc_power  = DriverObject->MajorFunction[IRP_MJ_POWER];
    g_pc_unload = DriverObject->DriverUnload;

    DriverObject->MajorFunction[IRP_MJ_CREATE]         = aud_dispatch_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]        = aud_dispatch_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = aud_dispatch_create_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = aud_dispatch_ioctl;
    DriverObject->MajorFunction[IRP_MJ_SHUTDOWN]       = aud_dispatch_shutdown;
    DriverObject->MajorFunction[IRP_MJ_POWER]          = aud_dispatch_power;
    DriverObject->MajorFunction[IRP_MJ_PNP]            = aud_dispatch_pnp;
    DriverObject->DriverUnload                         = aud_unload;
    return STATUS_SUCCESS;
}

#endif /* !O1AUDIO_HOST_TEST */
