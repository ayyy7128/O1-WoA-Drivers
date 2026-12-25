/*
 * o1batt.c - XRING O1 Windows 11 ARM64 Native Battery Miniclass (battc.sys) +
 *            Fast-Charge (SC6601A @ I2C6:0x61) + USB-C PD DRP Pass-Through
 *            (SC6601A_PD @ I2C6:0x62) + Fuel Gauge (bq27z561 @ I2C20:0x55) Driver.
 *
 * Targets:
 *   - O1BATT_TARGET_JINGHU : Xiaomi Pad 7 Ultra (O80, 2S pack, otg_en=GPIO_229)
 *   - O1BATT_TARGET_DIJUN  : Xiaomi 15S Pro     (O2S, 1S pack, otg_en=GPIO_230)
 *
 * Safety & Engineering Invariants:
 *   - Freestanding ARM64 (-mgeneral-regs-only, 0 SIMD/FP instructions)
 *   - Linked with /dll /driver (valid PE .reloc & CheckSum)
 *   - PRJ-060 TrustZone fence: NS-EL1 strictly < +0x800 on PERI_CRG/PERI_IOM/PERIR_IOC
 *   - Shared bus sync: IoCreateSynchronizationEvent on \BaseNamedObjects\O1SpmiFfaSync
 *     and \BaseNamedObjects\O1I2c6Sync (NEVER Mutant or NotificationEvent)
 *   - SC6601A @ 0x61 write fence: strictly allowlisted ICL/ICHG/CHG_EN/ADC_EN/WD_RST;
 *     hard-blocks 0x3B SHIP_MODE, 0x31 VBAT, 0x3C[7] HIZ, 0xFC TEST_MODE, and OVP regs
 *   - USB-PD Sink strictly caps at Fixed 5V (<= 5500 mV, <= 3000 mA) to protect 6V OVP
 */

#include <stddef.h>
#include <stdint.h>

#include "o1batt_ioctl.h"
#include "o1batt_core.h"

/* =========================================================================
 * Target Board Profile Selection
 * ========================================================================= */

#if defined(O1BATT_TARGET_VIOLIN)
#define O1BATT_DEFAULT_BOARD_ID     O1BATT_BOARD_JINGHU
#define O1BATT_DEFAULT_TOPO         O1BATT_TOPO_DUAL_PARALLEL
#define O1BATT_STR_DEVICE_NAME      L"O81A_10610mah_120w"
#define O1BATT_STR_UNIQUE_ID        L"XRNG_O1_VIOLIN_BATT0"
#define O1BATT_STR_SERIAL           L"O81A-BQ27Z561-01"
#elif defined(O1BATT_TARGET_DIJUN)
#define O1BATT_DEFAULT_BOARD_ID     O1BATT_BOARD_DIJUN
#define O1BATT_DEFAULT_TOPO         O1BATT_TOPO_DIJUN_1S
#define O1BATT_STR_DEVICE_NAME      L"O2S_6100mah_90w"
#define O1BATT_STR_UNIQUE_ID        L"XRNG_O1_DIJUN_BATT0"
#define O1BATT_STR_SERIAL           L"O2S-BQ27Z561-01"
#else
#define O1BATT_DEFAULT_BOARD_ID     O1BATT_BOARD_JINGHU
#define O1BATT_DEFAULT_TOPO         O1BATT_TOPO_JINGHU_2S
#define O1BATT_STR_DEVICE_NAME      L"O80_12000mah_120w"
#define O1BATT_STR_UNIQUE_ID        L"XRNG_O1_JINGHU_BATT0"
#define O1BATT_STR_SERIAL           L"O80-BQ27Z561-01"
#endif

#define O1BATT_STR_MFG_NAME         L"Xiaomi-XRING-O1"

/* =========================================================================
 * Minimal Windows 11 ARM64 WDM + battc.sys ABI (Verified Build 26200)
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
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_IO_DEVICE_ERROR          ((NTSTATUS)0xC0000185L)
#define STATUS_WMI_GUID_NOT_FOUND       ((NTSTATUS)0xC0000295L)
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
#define IRP_MN_QUERY_CAPABILITIES       0x09
#define IRP_MN_SURPRISE_REMOVAL         0x17

#define DO_BUFFERED_IO                  0x00000004U
#define DO_DEVICE_INITIALIZING          0x00000080U
#define DO_POWER_PAGABLE                0x00002000U
#define FILE_DEVICE_BATTERY             0x00000029U
#define POOL_FLAG_NON_PAGED             0x0000000000000040ULL
#define IO_NO_INCREMENT                 0
#define O1BATT_POOL_TAG                 0x54414231U /* '1BAT' */

#define WMIREG_FLAG_INSTANCE_PDO        0x00000004U
#define SYSCTL_IRP_PROCESSED            0U
#define SYSCTL_IRP_NOT_COMPLETED        1U
#define SYSCTL_IRP_NOT_WMI              2U
#define SYSCTL_IRP_FORWARD              3U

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

typedef struct _O1B_MUTEX {
    __attribute__((aligned(16))) uint8_t opaque[96];
} O1B_MUTEX;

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

/* Standard 64-byte WMILIB_CONTEXT (verified from BatteryClassSystemControl) */
typedef struct _O1_WMILIB_CONTEXT {
    ULONG GuidCount;
    ULONG _pad0;
    PVOID GuidList;
    PVOID QueryWmiRegInfo;
    PVOID QueryWmiDataBlock;
    PVOID SetWmiDataBlock;
    PVOID SetWmiDataItem;
    PVOID ExecuteWmiMethod;
    PVOID WmiFunctionControl;
} O1_WMILIB_CONTEXT;

_Static_assert(sizeof(O1_WMILIB_CONTEXT) == 64U, "WMILIB_CONTEXT must be 64 bytes");

/* Verified Build 26200 ARM64 ntoskrnl.exe imports */
__declspec(dllimport) PVOID          ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) void           ExFreePoolWithTag(PVOID P, ULONG Tag);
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
__declspec(dllimport) NTSTATUS       PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS       PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS       ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInformation);
__declspec(dllimport) void           ObfDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS       ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LARGE_INTEGER *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS       ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LARGE_INTEGER *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS       ZwClose(HANDLE Handle);

/* Standard Windows 11 battc.sys Battery Class Driver imports */
__declspec(dllimport) NTSTATUS       BatteryClassInitializeDevice(O1_BATTERY_MINIPORT_INFO_V1_1 *MiniportInfo, PVOID *ClassData);
__declspec(dllimport) NTSTATUS       BatteryClassUnload(PVOID ClassData);
__declspec(dllimport) NTSTATUS       BatteryClassIoctl(PVOID ClassData, IRP *Irp);
__declspec(dllimport) NTSTATUS       BatteryClassStatusNotify(PVOID ClassData);
__declspec(dllimport) NTSTATUS       BatteryClassSystemControl(PVOID ClassData, O1_WMILIB_CONTEXT *WmiLibContext, DEVICE_OBJECT *DeviceObject, IRP *Irp, ULONG *Disposition);
__declspec(dllimport) NTSTATUS       BatteryClassQueryWmiDataBlock(PVOID ClassData, DEVICE_OBJECT *DeviceObject, IRP *Irp, ULONG GuidIndex, ULONG *InstanceLengthArray, ULONG OutBufferSize, UCHAR *Buffer);

/* =========================================================================
 * Freestanding Memory & String Utilities (Zero CRT / Zero SIMD)
 * ========================================================================= */

static void o1b_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i;
    for (i = 0U; i < n; i++) p[i] = 0U;
}

static void o1b_memcpy(void *dst, const void *src, size_t n) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const volatile uint8_t *s = (const volatile uint8_t *)src;
    size_t i;
    for (i = 0U; i < n; i++) d[i] = s[i];
}

/* Provide freestanding symbols in case LLVM emits calls for struct initialization */
void *memset(void *dst, int c, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i;
    for (i = 0U; i < n; i++) p[i] = (uint8_t)c;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    o1b_memcpy(dst, src, n);
    return dst;
}

static size_t o1b_wcslen(const WCHAR *s) {
    size_t n = 0U;
    if (!s) return 0U;
    while (s[n] != 0U) n++;
    return n;
}

static inline IO_STACK_LOCATION *o1b_cur_irp_stack(IRP *irp) {
    return irp->Tail.Overlay.CurrentStackLocation;
}

static inline IO_STACK_LOCATION *o1b_next_irp_stack(IRP *irp) {
    return irp->Tail.Overlay.CurrentStackLocation - 1;
}

static inline void o1b_skip_irp_stack(IRP *irp) {
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static inline void o1b_copy_irp_stack(IRP *irp) {
    IO_STACK_LOCATION *cur  = o1b_cur_irp_stack(irp);
    IO_STACK_LOCATION *next = o1b_next_irp_stack(irp);
    next->MajorFunction = cur->MajorFunction;
    next->MinorFunction = cur->MinorFunction;
    next->Flags         = cur->Flags;
    next->Control       = 0U;
    next->Parameters    = cur->Parameters;
    next->FileObject    = cur->FileObject;
}

static inline void o1b_set_completion(IRP *irp, PIO_COMPLETION_ROUTINE fn, PVOID ctx) {
    IO_STACK_LOCATION *next = o1b_next_irp_stack(irp);
    next->CompletionRoutine = fn;
    next->Context           = ctx;
    next->Control           = 0xE0U; /* SL_INVOKE_ON_SUCCESS | ERROR | CANCEL */
}

/* =========================================================================
 * ARM64 MMIO Helpers (Device Memory Barriers, Strictly Integer)
 * ========================================================================= */

static inline uint32_t o1b_mmio_rd32(void *ctx, uint32_t offset) {
    volatile uint32_t *reg = (volatile uint32_t *)((uintptr_t)ctx + (uintptr_t)offset);
    uint32_t val = *reg;
    __asm__ volatile("dsb ld" ::: "memory");
    return val;
}

static inline void o1b_mmio_wr32(void *ctx, uint32_t offset, uint32_t val) {
    volatile uint32_t *reg = (volatile uint32_t *)((uintptr_t)ctx + (uintptr_t)offset);
    __asm__ volatile("dsb st" ::: "memory");
    *reg = val;
    __asm__ volatile("dsb st" ::: "memory");
}

static void o1b_delay_us(void *ctx, uint32_t us) {
    (void)ctx;
    if (us > 0U) KeStallExecutionProcessor(us);
}

static const O1BATT_MMIO_OPS g_mmio_ops = {
    o1b_mmio_rd32,
    o1b_mmio_wr32,
    o1b_delay_us
};

/* =========================================================================
 * Driver Globals & Device Extension
 * ========================================================================= */

static UNICODE_STRING g_reg_path;
static WCHAR          g_reg_path_buf[256];

typedef struct _O1BATT_DEV_EXT {
    DEVICE_OBJECT         *fdo;
    DEVICE_OBJECT         *pdo;
    DEVICE_OBJECT         *lower_device;
    PVOID                  class_data;
    O1_WMILIB_CONTEXT      wmi_ctx;
    UNICODE_STRING         dev_name;
    UNICODE_STRING         dos_link;
    uint32_t               dos_link_created;
    uint32_t               started;
    uint32_t               removing;

    /* Mapped MMIO bases (PRJ-060 strictly enforced: CRG/IOM/IOC mapped 0x800 ONLY!) */
    PVOID                  va_peri_crg;   /* 0xEC001000, size 0x800 */
    PVOID                  va_peri_iom;   /* 0xEC130000, size 0x800 */
    PVOID                  va_perir_ioc;  /* 0xEC139000, size 0x800 */
    PVOID                  va_i2c6;       /* 0xEC106000, size 0x1000 */
    PVOID                  va_i2c9;       /* 0xEC109000, size 0x1000 */
    PVOID                  va_i2c20;      /* 0xEC10E000, size 0x1000 */
    PVOID                  va_gpio6;      /* 0xEC128180, size 0x80 */
    PVOID                  va_gpio7;      /* 0xEC128200, size 0x80 */
    PVOID                  va_spmi;       /* 0xE0001000, size 0x1000 */

    O1BATT_I2C_BUS         bus_i2c20;     /* Primary bq27z561 @ 0x55 */
    O1BATT_I2C_BUS         bus_i2c9;      /* Optional slave bq27z561 @ 0x55 */
    O1BATT_I2C_BUS         bus_i2c6;      /* SC6601A @ 0x61 & TCPC @ 0x62 */
    uint32_t               i2c9_fg_probed;
    uint32_t               i2c9_fg_present;

    /* Cross-driver synchronization events (IoCreateSynchronizationEvent!) */
    HANDLE                 h_spmi_sync;
    KEVENT                *ev_spmi_sync;  /* \BaseNamedObjects\O1SpmiFfaSync */
    HANDLE                 h_i2c6_sync;
    KEVENT                *ev_i2c6_sync;  /* \BaseNamedObjects\O1I2c6Sync */

    /* Internal state lock & background worker */
    O1B_MUTEX              state_lock;
    KEVENT                 stop_event;
    HANDLE                 worker_handle;
    PVOID                  worker_obj;

    /* Cached telemetry, policy, PD state & battc notify state */
    uint32_t               board_id;
    uint32_t               configured_topo;
    uint32_t               battery_tag;
    uint32_t               charge_profile;
    uint32_t               custom_icl_ma;
    uint32_t               custom_ichg_ma;
    uint32_t               hw_policy_active;
    uint32_t               pd_active_control; /* 0 = strict RO telemetry (default, 0-SEI safe on unplug) */

    O1BATT_FG_SAMPLE       fg_master;
    O1BATT_FG_SAMPLE       fg_slave;
    O1BATT_SC6601A_SAMPLE  sc_sample;
    O1BATT_PD_STATE        pd_state;
    O1BATT_STATUS_INFO     status;
    O1BATT_DIAG_INFO       diag;

    int                    notify_enabled;
    O1_BATTERY_NOTIFY      notify_cfg;
} O1BATT_DEV_EXT;

/* =========================================================================
 * Cross-Driver Named Synchronization Helpers (\BaseNamedObjects\O1SpmiFfaSync & O1I2c6Sync)
 * ========================================================================= */

static void o1b_init_shared_sync(O1BATT_DEV_EXT *ext) {
    UNICODE_STRING u_spmi, u_i2c6;
    RtlInitUnicodeString(&u_spmi, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    ext->ev_spmi_sync = IoCreateSynchronizationEvent(&u_spmi, &ext->h_spmi_sync);

    RtlInitUnicodeString(&u_i2c6, L"\\BaseNamedObjects\\O1I2c6Sync");
    ext->ev_i2c6_sync = IoCreateSynchronizationEvent(&u_i2c6, &ext->h_i2c6_sync);
}

static void o1b_close_shared_sync(O1BATT_DEV_EXT *ext) {
    if (ext->h_i2c6_sync) {
        ZwClose(ext->h_i2c6_sync);
        ext->h_i2c6_sync = NULL;
        ext->ev_i2c6_sync = NULL;
    }
    if (ext->h_spmi_sync) {
        ZwClose(ext->h_spmi_sync);
        ext->h_spmi_sync = NULL;
        ext->ev_spmi_sync = NULL;
    }
}

static int o1b_lock_sync_event(KEVENT *ev, uint32_t timeout_ms, uint32_t *timeout_counter) {
    LARGE_INTEGER to;
    NTSTATUS st;
    if (!ev) return 1; /* Best-effort fallback if BaseNamedObjects unavailable early */
    to.QuadPart = -((LONGLONG)timeout_ms * 10000LL);
    st = KeWaitForSingleObject(ev, 0, 0, 0, &to);
    if (st == STATUS_SUCCESS) return 1;
    if (timeout_counter) (*timeout_counter)++;
    return 0;
}

static void o1b_unlock_sync_event(KEVENT *ev) {
    if (ev) (void)KeSetEvent(ev, 0, 0);
}

/* =========================================================================
 * Lightweight Diagnostic Log (\SystemRoot\O1Drivers\o1batt.log)
 * ========================================================================= */

static size_t o1b_fmt_u32(char *dst, uint32_t v) {
    char tmp[16];
    size_t n = 0U, i;
    if (v == 0U) { dst[0] = '0'; return 1U; }
    while (v > 0U && n < 15U) { tmp[n++] = (char)('0' + (v % 10U)); v /= 10U; }
    for (i = 0U; i < n; i++) dst[i] = tmp[n - 1U - i];
    return n;
}

static size_t o1b_fmt_i32(char *dst, int32_t v) {
    if (v < 0) {
        dst[0] = '-';
        return 1U + o1b_fmt_u32(dst + 1, (uint32_t)(-(int64_t)v));
    }
    return o1b_fmt_u32(dst, (uint32_t)v);
}

static size_t o1b_fmt_str(char *dst, const char *s) {
    size_t n = 0U;
    while (s[n] != '\0') { dst[n] = s[n]; n++; }
    return n;
}

static void o1b_log_line(const char *msg, size_t len) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hf = NULL;
    NTSTATUS st;

    RtlInitUnicodeString(&path, L"\\SystemRoot\\O1Drivers\\o1batt.log");
    o1b_memzero(&oa, sizeof(oa));
    oa.Length = (ULONG)sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240U; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */

    st = ZwCreateFile(&hf, 0x00100004U, &oa, &iosb, NULL, 0x80U, 0x03U, 3U, 0x22U /* SYNC_NONALERT | WRITE_THROUGH */, NULL, 0U);
    if (NT_SUCCESS(st) && hf) {
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, (PVOID)msg, (ULONG)len, NULL, NULL);
        ZwClose(hf);
    }
}

static void o1b_log_status(const char *tag, const O1BATT_STATUS_INFO *s) {
    char buf[256];
    size_t p = 0U;
    p += o1b_fmt_str(buf + p, "[o1batt] ");
    p += o1b_fmt_str(buf + p, tag);
    p += o1b_fmt_str(buf + p, " v=");   p += o1b_fmt_u32(buf + p, s->voltage_mv);
    p += o1b_fmt_str(buf + p, "mV i="); p += o1b_fmt_i32(buf + p, s->current_ma);
    p += o1b_fmt_str(buf + p, "mA soc="); p += o1b_fmt_u32(buf + p, s->soc_pct);
    p += o1b_fmt_str(buf + p, "% vbus="); p += o1b_fmt_u32(buf + p, s->vbus_mv);
    p += o1b_fmt_str(buf + p, "mV ibus="); p += o1b_fmt_u32(buf + p, s->ibus_ma);
    p += o1b_fmt_str(buf + p, "mA icl="); p += o1b_fmt_u32(buf + p, s->applied_icl_ma);
    p += o1b_fmt_str(buf + p, "mA pwr="); p += o1b_fmt_u32(buf + p, s->power_state);
    p += o1b_fmt_str(buf + p, " pd=");    p += o1b_fmt_u32(buf + p, s->pd_flags);
    buf[p++] = '\r'; buf[p++] = '\n';
    o1b_log_line(buf, p);
}

/* =========================================================================
 * Hardware Mapping, GPIO OTG Control, Pinmux & SPMI Ch1 Read
 * ========================================================================= */

static void o1b_gpio_set_bit(PVOID gpio_base, uint32_t bit, int val) {
    uint32_t ddr, sub, dr_off, dr_val;
    if (!gpio_base || bit >= 32U) return;
    ddr = o1b_mmio_rd32(gpio_base, O1_GPIO_DDR);
    if ((ddr & (1U << bit)) == 0U) {
        o1b_mmio_wr32(gpio_base, O1_GPIO_DDR, ddr | (1U << bit));
    }
    if (bit < 16U) {
        sub    = bit;
        dr_off = O1_GPIO_DR0;
    } else {
        sub    = bit - 16U;
        dr_off = O1_GPIO_DR1;
    }
    dr_val = (1U << (sub + 16U)) | ((val ? 1U : 0U) << sub);
    o1b_mmio_wr32(gpio_base, dr_off, dr_val);
}

/* Safe board-aware OTG 5V boost GPIO control (otg_en differs: jinghu=GPIO_229, dijun=GPIO_230!) */
static void o1b_otg_gpio_cb(void *ctx, uint32_t board_id, int enable) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    uint32_t otg_en_bit;
    if (!ext || !ext->va_gpio6 || !ext->va_gpio7) return;
    otg_en_bit = (board_id == O1BATT_BOARD_DIJUN) ? O1_GPIO7_BIT_OTG_EN_DIJUN : O1_GPIO7_BIT_OTG_EN_JINGHU;

    if (enable) {
        o1b_gpio_set_bit(ext->va_gpio6, O1_GPIO6_BIT_VBUSP, 0);
        o1b_gpio_set_bit(ext->va_gpio6, O1_GPIO6_BIT_OTG_BOOST_EN, 1);
        o1b_gpio_set_bit(ext->va_gpio7, otg_en_bit, 1);
    } else {
        o1b_gpio_set_bit(ext->va_gpio7, otg_en_bit, 0);
        o1b_gpio_set_bit(ext->va_gpio6, O1_GPIO6_BIT_OTG_BOOST_EN, 0);
    }
}

/* Configure NS-safe (< 0x800) I2C6 pinmux via RMW ONLY if not already I2C6; NEVER touch I2C20 TZ pinmux! */
static void o1b_configure_ns_pinmux_i2c6(O1BATT_DEV_EXT *ext) {
    if (ext->va_perir_ioc) {
        if (o1batt_prj060_offset_allowed(O1_PERIR_IOC_I2C6_SCL)) {
            uint32_t v = o1b_mmio_rd32(ext->va_perir_ioc, O1_PERIR_IOC_I2C6_SCL);
            if ((v & 0xFFU) != 0x10U) o1b_mmio_wr32(ext->va_perir_ioc, O1_PERIR_IOC_I2C6_SCL, (v & ~0xFFU) | 0x10U);
        }
        if (o1batt_prj060_offset_allowed(O1_PERIR_IOC_I2C6_SDA)) {
            uint32_t v = o1b_mmio_rd32(ext->va_perir_ioc, O1_PERIR_IOC_I2C6_SDA);
            if ((v & 0xFFU) != 0x10U) o1b_mmio_wr32(ext->va_perir_ioc, O1_PERIR_IOC_I2C6_SDA, (v & ~0xFFU) | 0x10U);
        }
    }
    if (ext->va_peri_iom) {
        if (o1batt_prj060_offset_allowed(O1_PERI_IOM_I2C6_SCL)) {
            uint32_t v = o1b_mmio_rd32(ext->va_peri_iom, O1_PERI_IOM_I2C6_SCL);
            if ((v & 7U) != 1U) o1b_mmio_wr32(ext->va_peri_iom, O1_PERI_IOM_I2C6_SCL, (v & ~7U) | 1U);
        }
        if (o1batt_prj060_offset_allowed(O1_PERI_IOM_I2C6_SDA)) {
            uint32_t v = o1b_mmio_rd32(ext->va_peri_iom, O1_PERI_IOM_I2C6_SDA);
            if ((v & 7U) != 1U) o1b_mmio_wr32(ext->va_peri_iom, O1_PERI_IOM_I2C6_SDA, (v & ~7U) | 1U);
        }
    }
}

/* SPMI Ch1 read of PMIC TOP_REG_PCTRL_STATUS3 (0x0E04 bit 6 = CHG_DET) under O1SpmiFfaSync */
static int o1b_read_spmi_chg_det(O1BATT_DEV_EXT *ext, uint32_t *chg_det_out) {
    uint32_t cmd, i, st;
    uint8_t val = 0U;
    int rc = -1;

    if (!ext || !ext->va_spmi || !chg_det_out) return -1;
    if (!o1batt_spmi_addr_allowed(O1_PMIC_PCTRL_STATUS3)) return -2;

    if (!o1b_lock_sync_event(ext->ev_spmi_sync, 1000U, &ext->diag.spmi_lock_timeouts)) {
        return -3;
    }

    cmd = 0x80000000U | (O1_SPMI_PMIC_USID << 24) | ((uint32_t)O1_PMIC_PCTRL_STATUS3 << 8) | 0x38U;
    o1b_mmio_wr32(ext->va_spmi, O1_SPMI_CH1_CMD, cmd);
    for (i = 0U; i < 400U; i++) {
        st = o1b_mmio_rd32(ext->va_spmi, O1_SPMI_CH1_CMD) & ((1U << 29) | (1U << 30));
        if (st == 0U) {
            KeStallExecutionProcessor(5U);
            continue;
        }
        if (st == (1U << 29)) {
            val = (uint8_t)(o1b_mmio_rd32(ext->va_spmi, O1_SPMI_CH1_DATA) & 0xFFU);
            rc = 0;
        }
        break;
    }

    o1b_unlock_sync_event(ext->ev_spmi_sync);
    if (rc == 0) *chg_det_out = ((val & O1_PMIC_CHG_DET_BIT) != 0U) ? 1U : 0U;
    return rc;
}

static void o1b_unmap_mmio(O1BATT_DEV_EXT *ext) {
    if (ext->va_spmi)      { MmUnmapIoSpace(ext->va_spmi,      0x1000U); ext->va_spmi      = NULL; }
    if (ext->va_gpio7)     { MmUnmapIoSpace(ext->va_gpio7,     0x80U);   ext->va_gpio7     = NULL; }
    if (ext->va_gpio6)     { MmUnmapIoSpace(ext->va_gpio6,     0x80U);   ext->va_gpio6     = NULL; }
    if (ext->va_i2c20)     { MmUnmapIoSpace(ext->va_i2c20,     0x1000U); ext->va_i2c20     = NULL; }
    if (ext->va_i2c9)      { MmUnmapIoSpace(ext->va_i2c9,      0x1000U); ext->va_i2c9      = NULL; }
    if (ext->va_i2c6)      { MmUnmapIoSpace(ext->va_i2c6,      0x1000U); ext->va_i2c6      = NULL; }
    if (ext->va_perir_ioc) { MmUnmapIoSpace(ext->va_perir_ioc, 0x800U);  ext->va_perir_ioc = NULL; }
    if (ext->va_peri_iom)  { MmUnmapIoSpace(ext->va_peri_iom,  0x800U);  ext->va_peri_iom  = NULL; }
    if (ext->va_peri_crg)  { MmUnmapIoSpace(ext->va_peri_crg,  0x800U);  ext->va_peri_crg  = NULL; }
}

static NTSTATUS o1b_map_mmio(O1BATT_DEV_EXT *ext) {
    /* Strictly map ONLY non-secure < 0x800 windows for CRG/IOM/IOC (PRJ-060) */
    ext->va_peri_crg  = MmMapIoSpace(O1_PERI_CRG_PA,  O1BATT_PRJ060_SAFE_LIMIT, 0);
    ext->va_peri_iom  = MmMapIoSpace(O1_PERI_IOM_PA,  O1BATT_PRJ060_SAFE_LIMIT, 0);
    ext->va_perir_ioc = MmMapIoSpace(O1_PERIR_IOC_PA, O1BATT_PRJ060_SAFE_LIMIT, 0);
    ext->va_i2c6      = MmMapIoSpace(O1_I2C6_PA,      0x1000U, 0);
    ext->va_i2c9      = MmMapIoSpace(O1_I2C9_PA,      0x1000U, 0);
    ext->va_i2c20     = MmMapIoSpace(O1_I2C20_PA,     0x1000U, 0);
    ext->va_gpio6     = MmMapIoSpace(O1_GPIO6_PA,     0x80U,   0);
    ext->va_gpio7     = MmMapIoSpace(O1_GPIO7_PA,     0x80U,   0);
    ext->va_spmi      = MmMapIoSpace(O1_SPMI_PA,      0x1000U, 0);

    if (!ext->va_peri_crg || !ext->va_i2c20 || !ext->va_i2c6) {
        o1b_unmap_mmio(ext);
        return STATUS_NO_MEMORY;
    }

    o1b_memzero(&ext->bus_i2c20, sizeof(ext->bus_i2c20));
    ext->bus_i2c20.ops        = &g_mmio_ops;
    ext->bus_i2c20.i2c_ctx    = ext->va_i2c20;
    ext->bus_i2c20.crg_ops    = &g_mmio_ops;
    ext->bus_i2c20.crg_ctx    = ext->va_peri_crg;
    ext->bus_i2c20.crg_bit    = O1_CRG_BIT_I2C20;
    ext->bus_i2c20.poll_limit = 4000U;

    o1b_memzero(&ext->bus_i2c9, sizeof(ext->bus_i2c9));
    ext->bus_i2c9.ops         = &g_mmio_ops;
    ext->bus_i2c9.i2c_ctx     = ext->va_i2c9;
    ext->bus_i2c9.crg_ops     = &g_mmio_ops;
    ext->bus_i2c9.crg_ctx     = ext->va_peri_crg;
    ext->bus_i2c9.crg_bit     = O1_CRG_BIT_I2C9;
    ext->bus_i2c9.poll_limit  = 2000U;

    o1b_memzero(&ext->bus_i2c6, sizeof(ext->bus_i2c6));
    ext->bus_i2c6.ops         = &g_mmio_ops;
    ext->bus_i2c6.i2c_ctx     = ext->va_i2c6;
    ext->bus_i2c6.crg_ops     = &g_mmio_ops;
    ext->bus_i2c6.crg_ctx     = ext->va_peri_crg;
    ext->bus_i2c6.crg_bit     = O1_CRG_BIT_I2C6;
    ext->bus_i2c6.poll_limit  = 4000U;

    (void)o1batt_i2c_ensure_clocks(&ext->bus_i2c20);
    if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
        o1b_configure_ns_pinmux_i2c6(ext);
        (void)o1batt_i2c_ensure_clocks(&ext->bus_i2c6);
        o1b_unlock_sync_event(ext->ev_i2c6_sync);
    }
    /* CRITICAL (XringI2c.cpp parity): Detach crg_ops on ALL buses after initial W1S clock check so
     * o1batt_i2c_recover NEVER pulses PERI_CRG RST1_W1C/RST2_W1C on I2C6/I2C9/I2C20 at runtime
     * (prevents ARM64 SEI ESR=0xBE000011 / BugCheck 0x124 Arg1=0x12 on bus contention or lpcore access)! */
    ext->bus_i2c20.crg_ops = NULL;
    ext->bus_i2c20.crg_ctx = NULL;
    ext->bus_i2c9.crg_ops  = NULL;
    ext->bus_i2c9.crg_ctx  = NULL;
    ext->bus_i2c6.crg_ops  = NULL;
    ext->bus_i2c6.crg_ctx  = NULL;

    return STATUS_SUCCESS;
}

/* =========================================================================
 * Hardware Poll Cycle (Decoupled I2C20 FG + I2C6 SC6601A/PD + JEITA + battc Notify)
 * ========================================================================= */

static void o1b_apply_hw_policy_locked_i2c6(
    O1BATT_DEV_EXT *ext, const O1BATT_POLICY_RESULT *pol, uint32_t *hw_rc_out
) {
    int rc = 0, rc2 = 0, rc3 = 0;
    uint8_t icl_code  = o1batt_sc6601_encode_icl(pol->icl_ma);
    uint8_t ichg_code = o1batt_sc6601_encode_ichg(pol->ichg_ma);
    uint8_t en_bit    = pol->chg_en ? 1U : 0U;

    rc  = o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_IINDPM,   0x3FU, icl_code,  &ext->diag.forbidden_reg_blocked);
    rc2 = o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_ICHG,     0x7FU, ichg_code, &ext->diag.forbidden_reg_blocked);
    rc3 = o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_CHG_CTRL, 0x01U, en_bit,    &ext->diag.forbidden_reg_blocked);
    /* Kick SC6601A 40s watchdog timer (0x07 bit3) so ICL/ICHG stays raised while charging */
    (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_WD_CTRL,  0x08U, 0x08U,     &ext->diag.forbidden_reg_blocked);
    if (hw_rc_out) {
        *hw_rc_out = (rc != 0) ? (uint32_t)(-rc) : ((rc2 != 0) ? (uint32_t)(-rc2) : ((rc3 != 0) ? (uint32_t)(-rc3) : 0U));
    }
}

static void o1b_poll_hardware(O1BATT_DEV_EXT *ext) {
    O1BATT_FG_SAMPLE fg_m, fg_s;
    O1BATT_SC6601A_SAMPLE sc;
    O1BATT_POLICY_RESULT pol;
    O1BATT_STATUS_INFO new_st;
    O1_BATTERY_STATUS win_bs;
    uint32_t pmic_chg = 0U;
    int notify_now = 0;
    PVOID cls_data = NULL;

    o1b_memzero(&fg_m, sizeof(fg_m));
    o1b_memzero(&fg_s, sizeof(fg_s));
    o1b_memzero(&sc, sizeof(sc));
    o1b_memzero(&pol, sizeof(pol));
    o1b_memzero(&new_st, sizeof(new_st));

    /* 1. Read primary bq27z561 on I2C20 (decoupled from I2C6 so battery always updates!) */
    (void)o1batt_fg_read_sample(&ext->bus_i2c20, O1BATT_TOPO_AUTO, &fg_m);

    /* 2. Skip unused I2C9 slave probe on jinghu (2S single bq27z561 on I2C20 only) */
    if (ext->board_id != O1BATT_BOARD_JINGHU) {
        if (!ext->i2c9_fg_probed && ext->va_i2c9) {
            ext->i2c9_fg_probed = 1U;
            if (o1batt_i2c_ensure_clocks(&ext->bus_i2c9) == O1BATT_I2C_OK &&
                o1batt_fg_read_sample(&ext->bus_i2c9, O1BATT_TOPO_DUAL_PARALLEL, &fg_s) == O1BATT_I2C_OK) {
                ext->i2c9_fg_present = 1U;
            }
        } else if (ext->i2c9_fg_present) {
            (void)o1batt_fg_read_sample(&ext->bus_i2c9, O1BATT_TOPO_DUAL_PARALLEL, &fg_s);
        }
    }

    /* 3. Read SC6601A @ 0x61 + RO snapshot (or explicit active PD) of SC6601A_PD @ 0x62 under O1I2c6Sync */
    if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
        (void)o1batt_sc6601_read_sample(&ext->bus_i2c6, &sc);

        if (ext->pd_active_control) {
            (void)o1batt_pd_step(
                &ext->bus_i2c6,
                &ext->pd_state,
                sc.valid ? sc.vbus_mv : 0U,
                fg_m.valid ? fg_m.soc_pct : 50U,
                fg_m.valid ? fg_m.temp_dk : 2982U,
                o1b_otg_gpio_cb,
                ext
            );
        } else {
            /* Strict Read-Only TCPC telemetry: NEVER writes SC6601A_PD @ 0x62 or GPIO6/GPIO7 on unplug! */
            uint16_t vid = 0U, pid = 0U;
            uint8_t role = 0U, cc = 0U, pwr = 0U, rx_det = 0U;
            if (o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_VID, &vid) == O1BATT_I2C_OK &&
                o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_PID, &pid) == O1BATT_I2C_OK) {
                ext->pd_state.tcpc_vid = vid;
                ext->pd_state.tcpc_pid = pid;
                (void)o1batt_i2c_read_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ROLE_CTRL,  &role);
                (void)o1batt_i2c_read_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_CC_STATUS,  &cc);
                (void)o1batt_i2c_read_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_PWR_STATUS, &pwr);
                (void)o1batt_i2c_read_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_RX_DETECT,  &rx_det);
                ext->pd_state.last_role_ctrl  = role;
                ext->pd_state.last_cc_status  = cc;
                ext->pd_state.last_pwr_status = pwr;
                ext->pd_state.last_rx_detect  = rx_det;
                ext->pd_state.initialized     = 1U;
            }
        }

        /* Evaluate JEITA thermal safety; apply allowlisted ICL/ICHG/CHG_EN/WD_RST ONLY while external VBUS is online */
        o1batt_compute_safe_charge_policy(
            ext->charge_profile,
            ext->custom_icl_ma,
            ext->custom_ichg_ma,
            fg_m.valid ? fg_m.temp_dk : 2982U,
            sc.valid ? sc.die_temp_c : 30,
            &pol
        );
        if (sc.valid && sc.online && ext->hw_policy_active) {
            o1b_apply_hw_policy_locked_i2c6(ext, &pol, NULL);
        } else if (!ext->hw_policy_active) {
            pol.clamp_flags |= O1BATT_CLAMP_READONLY_GUARD;
        }

        o1b_unlock_sync_event(ext->ev_i2c6_sync);
    } else {
        o1batt_compute_safe_charge_policy(
            ext->charge_profile, ext->custom_icl_ma, ext->custom_ichg_ma,
            fg_m.valid ? fg_m.temp_dk : 2982U, 30, &pol
        );
    }

    /* 4. SPMI Ch1 CHG_DET fallback ONLY on non-jinghu when SC6601A unavailable (avoids boot SPMI contention) */
    if (!sc.valid && ext->board_id != O1BATT_BOARD_JINGHU) {
        (void)o1b_read_spmi_chg_det(ext, &pmic_chg);
    }

    /* 5. Combine all sources into unified status & update cached state under mutex */
    o1batt_combine_telemetry(
        ext->board_id, ext->configured_topo, &fg_m, &fg_s, &sc, pmic_chg, &new_st
    );
    if (ext->pd_state.initialized) new_st.active_sources |= O1BATT_SRC_SC6601A_PD;

    new_st.charge_profile   = ext->charge_profile;
    new_st.jeita_zone       = pol.jeita_zone;
    new_st.applied_icl_ma   = (sc.valid && !ext->hw_policy_active) ? sc.hw_icl_ma : pol.icl_ma;
    new_st.applied_ichg_ma  = (sc.valid && !ext->hw_policy_active) ? sc.hw_ichg_ma : pol.ichg_ma;
    new_st.chg_enabled      = pol.chg_en;
    new_st.clamp_flags      = pol.clamp_flags;

    new_st.drp_mode         = ext->pd_state.drp_mode;
    new_st.pd_flags         = ext->pd_state.flags;
    new_st.pd_power_role    = ext->pd_state.power_role;
    new_st.pd_data_role     = ext->pd_state.data_role;
    new_st.pd_orientation   = ext->pd_state.orientation;
    new_st.pd_contract_mv   = ext->pd_state.contract_mv;
    new_st.pd_contract_ma   = ext->pd_state.contract_ma;

    (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);

    uint32_t prev_pwr       = ext->status.power_state;
    new_st.poll_count       = ext->status.poll_count + 1U;
    new_st.i2c20_errors     = ext->bus_i2c20.error_count;
    new_st.i2c6_errors      = ext->bus_i2c6.error_count;
    new_st.i2c_recoveries   = ext->bus_i2c20.recovery_count + ext->bus_i2c6.recovery_count;
    new_st.battc_registered = (ext->class_data != NULL) ? 1U : 0U;

    ext->fg_master = fg_m;
    ext->fg_slave  = fg_s;
    ext->sc_sample = sc;
    ext->status    = new_st;

    /* Snapshot diagnostic struct */
    ext->diag.abi_version      = O1BATT_ABI_VERSION;
    ext->diag.board_id         = ext->board_id;
    ext->diag.fg_master_valid  = fg_m.valid;
    ext->diag.fg_slave_valid   = fg_s.valid;
    ext->diag.fg_master_mv     = fg_m.voltage_mv;
    ext->diag.fg_master_ma     = fg_m.current_ma;
    ext->diag.fg_master_soc    = fg_m.soc_pct;
    ext->diag.fg_slave_mv      = fg_s.voltage_mv;
    ext->diag.fg_slave_ma      = fg_s.current_ma;
    ext->diag.fg_slave_soc     = fg_s.soc_pct;
    ext->diag.sc_dev_id        = sc.dev_id;
    ext->diag.sc_hk_stat       = sc.hk_stat;
    ext->diag.sc_chg_stat0     = sc.chg_stat0;
    ext->diag.sc_chg_stat1     = sc.chg_stat1;
    ext->diag.sc_reg_iindpm    = sc.reg_iindpm;
    ext->diag.sc_reg_ichg      = sc.reg_ichg;
    ext->diag.sc_reg_chg_ctrl  = sc.reg_chg_ctrl;
    ext->diag.sc_reg_adc_ctrl  = sc.reg_adc_ctrl;
    ext->diag.tcpc_vid         = ext->pd_state.tcpc_vid;
    ext->diag.tcpc_pid         = ext->pd_state.tcpc_pid;
    ext->diag.tcpc_role_ctrl   = ext->pd_state.last_role_ctrl;
    ext->diag.tcpc_cc_status   = ext->pd_state.last_cc_status;
    ext->diag.tcpc_pwr_status  = ext->pd_state.last_pwr_status;
    ext->diag.tcpc_rx_detect   = ext->pd_state.last_rx_detect;
    ext->diag.prj060_blocked   = ext->bus_i2c20.prj060_blocked + ext->bus_i2c9.prj060_blocked + ext->bus_i2c6.prj060_blocked;
    ext->diag.i2c20_last_abrt  = ext->bus_i2c20.last_abrt;
    ext->diag.i2c6_last_abrt   = ext->bus_i2c6.last_abrt;
    ext->diag.i2c20_recoveries = ext->bus_i2c20.recovery_count;
    ext->diag.i2c6_recoveries  = ext->bus_i2c6.recovery_count;

    o1batt_fill_win_battery_status(&ext->status, &win_bs);
    if (ext->class_data && o1batt_should_notify_battc(ext->notify_enabled, &ext->notify_cfg, &win_bs)) {
        ext->notify_enabled = 0;
        ext->diag.battc_status_notifies++;
        notify_now = 1;
        cls_data   = ext->class_data;
    }

    (void)KeReleaseMutex(&ext->state_lock, 0);

    /* Log immediately on first 3 polls, every power_state transition (plug/unplug), or every 60s */
    if (new_st.poll_count <= 3U || prev_pwr != new_st.power_state || (new_st.poll_count % 12U) == 0U) {
        o1b_log_status((prev_pwr != new_st.power_state && new_st.poll_count > 1U) ? "pwr_chg" : "poll", &new_st);
    }

    /* Notify battc.sys outside state_lock to prevent lock inversion */
    if (notify_now && cls_data) {
        (void)BatteryClassStatusNotify(cls_data);
    }
}

static void o1b_worker_thread(PVOID ctx) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    LARGE_INTEGER period;
    period.QuadPart = -30000000LL; /* 3.0s responsive plug/unplug poll (sleeps first, no boot burst!) */

    for (;;) {
        NTSTATUS st = KeWaitForSingleObject(&ext->stop_event, 0, 0, 0, &period);
        if (st == STATUS_SUCCESS) break; /* Stop signaled */
        o1b_poll_hardware(ext);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* =========================================================================
 * Windows Battery Miniclass Callbacks (Verified ABI from battc.sys)
 * ========================================================================= */

static NTSTATUS o1b_mini_query_tag(PVOID ctx, ULONG *tag_out) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    if (!ext || !tag_out) return STATUS_INVALID_PARAMETER;
    *tag_out = ext->battery_tag;
    return (ext->battery_tag != O1_BATTERY_TAG_INVALID) ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS o1b_copy_wstr_out(const WCHAR *src, PVOID buf, ULONG buf_len, ULONG *ret_len) {
    ULONG need = (ULONG)((o1b_wcslen(src) + 1U) * sizeof(WCHAR));
    *ret_len = need;
    if (buf_len < need) return STATUS_BUFFER_TOO_SMALL;
    o1b_memcpy(buf, src, need);
    return STATUS_SUCCESS;
}

static NTSTATUS o1b_mini_query_info(
    PVOID ctx, ULONG tag, ULONG level, LONG at_rate,
    PVOID buf, ULONG buf_len, ULONG *ret_len
) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    O1BATT_STATUS_INFO snap;
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;

    if (!ext || !ret_len) return STATUS_INVALID_PARAMETER;
    if (tag != ext->battery_tag) return STATUS_NO_SUCH_DEVICE;
    *ret_len = 0U;

    (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
    snap = ext->status;
    (void)KeReleaseMutex(&ext->state_lock, 0);

    switch (level) {
    case O1_BATT_LEVEL_INFORMATION: {
        O1_BATTERY_INFORMATION bi;
        o1b_memzero(&bi, sizeof(bi));
        o1batt_fill_win_battery_info(&snap, &bi);
        *ret_len = (ULONG)sizeof(bi);
        if (buf_len < sizeof(bi)) return STATUS_BUFFER_TOO_SMALL;
        o1b_memcpy(buf, &bi, sizeof(bi));
        st = STATUS_SUCCESS;
        break;
    }
    case O1_BATT_LEVEL_GRANULARITY: {
        O1_BATTERY_REPORTING_SCALE scale;
        scale.Granularity = 10U; /* 10 mWh reporting step */
        scale.Capacity    = snap.full_charge_mwh ? snap.full_charge_mwh : snap.design_mwh;
        *ret_len = (ULONG)sizeof(scale);
        if (buf_len < sizeof(scale)) return STATUS_BUFFER_TOO_SMALL;
        o1b_memcpy(buf, &scale, sizeof(scale));
        st = STATUS_SUCCESS;
        break;
    }
    case O1_BATT_LEVEL_TEMPERATURE: {
        ULONG temp_dk = snap.temp_dk;
        *ret_len = (ULONG)sizeof(temp_dk);
        if (buf_len < sizeof(temp_dk)) return STATUS_BUFFER_TOO_SMALL;
        o1b_memcpy(buf, &temp_dk, sizeof(temp_dk));
        st = STATUS_SUCCESS;
        break;
    }
    case O1_BATT_LEVEL_ESTIMATED_TIME: {
        ULONG est = o1batt_compute_estimated_time_sec(&snap, at_rate);
        *ret_len = (ULONG)sizeof(est);
        if (buf_len < sizeof(est)) return STATUS_BUFFER_TOO_SMALL;
        o1b_memcpy(buf, &est, sizeof(est));
        st = STATUS_SUCCESS;
        break;
    }
    case O1_BATT_LEVEL_DEVICE_NAME:
        st = o1b_copy_wstr_out(O1BATT_STR_DEVICE_NAME, buf, buf_len, ret_len);
        break;
    case O1_BATT_LEVEL_MANUFACTURE_DATE: {
        O1_BATTERY_MANUFACTURE_DATE md;
        md.Day = 1U; md.Month = 5U; md.Year = 2025U;
        *ret_len = (ULONG)sizeof(md);
        if (buf_len < sizeof(md)) return STATUS_BUFFER_TOO_SMALL;
        o1b_memcpy(buf, &md, sizeof(md));
        st = STATUS_SUCCESS;
        break;
    }
    case O1_BATT_LEVEL_MANUFACTURE_NAME:
        st = o1b_copy_wstr_out(O1BATT_STR_MFG_NAME, buf, buf_len, ret_len);
        break;
    case O1_BATT_LEVEL_UNIQUE_ID:
        st = o1b_copy_wstr_out(O1BATT_STR_UNIQUE_ID, buf, buf_len, ret_len);
        break;
    case O1_BATT_LEVEL_SERIAL_NUMBER:
        st = o1b_copy_wstr_out(O1BATT_STR_SERIAL, buf, buf_len, ret_len);
        break;
    default:
        st = STATUS_INVALID_PARAMETER;
        break;
    }
    return st;
}

static NTSTATUS o1b_mini_set_info(PVOID ctx, ULONG tag, ULONG level, PVOID buf) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    (void)buf;
    if (!ext) return STATUS_INVALID_PARAMETER;
    if (tag != ext->battery_tag) return STATUS_NO_SUCH_DEVICE;
    /* BatteryCharge (1) / BatteryDischarge (2) / BatteryCriticalBias (0): gracefully accept/unsupported */
    return (level == 0U) ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

static NTSTATUS o1b_mini_query_status(PVOID ctx, ULONG tag, O1_BATTERY_STATUS *status_out) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    if (!ext || !status_out) return STATUS_INVALID_PARAMETER;
    if (tag != ext->battery_tag) return STATUS_NO_SUCH_DEVICE;

    (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
    o1batt_fill_win_battery_status(&ext->status, status_out);
    (void)KeReleaseMutex(&ext->state_lock, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS o1b_mini_set_status_notify(PVOID ctx, ULONG tag, O1_BATTERY_NOTIFY *notify) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    if (!ext || !notify) return STATUS_INVALID_PARAMETER;
    if (tag != ext->battery_tag) return STATUS_NO_SUCH_DEVICE;

    (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
    ext->notify_cfg     = *notify;
    ext->notify_enabled = 1;
    (void)KeReleaseMutex(&ext->state_lock, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS o1b_mini_disable_status_notify(PVOID ctx) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    if (!ext) return STATUS_INVALID_PARAMETER;
    (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
    ext->notify_enabled = 0;
    (void)KeReleaseMutex(&ext->state_lock, 0);
    return STATUS_SUCCESS;
}

/* =========================================================================
 * WMI Callbacks for BatteryClassSystemControl
 * ========================================================================= */

static NTSTATUS o1b_wmi_query_reg_info(
    DEVICE_OBJECT *dev, ULONG *reg_flags, PUNICODE_STRING inst_name,
    PUNICODE_STRING *reg_path, PUNICODE_STRING mof_name, DEVICE_OBJECT **pdo_out
) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)dev->DeviceExtension;
    (void)inst_name;
    (void)mof_name;
    *reg_flags = WMIREG_FLAG_INSTANCE_PDO;
    *reg_path  = &g_reg_path;
    *pdo_out   = ext->pdo;
    return STATUS_SUCCESS;
}

static NTSTATUS o1b_wmi_query_data_block(
    DEVICE_OBJECT *dev, IRP *irp, ULONG guid_idx, ULONG inst_idx,
    ULONG inst_cnt, ULONG *inst_len_arr, ULONG buf_avail, UCHAR *buf
) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)dev->DeviceExtension;
    NTSTATUS st;
    (void)inst_idx;
    (void)inst_cnt;

    if (!ext->class_data) {
        irp->IoStatus.Status      = STATUS_WMI_GUID_NOT_FOUND;
        irp->IoStatus.Information = 0U;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_WMI_GUID_NOT_FOUND;
    }

    st = BatteryClassQueryWmiDataBlock(
        ext->class_data, dev, irp, guid_idx, inst_len_arr, buf_avail, buf
    );
    if (st == STATUS_WMI_GUID_NOT_FOUND) {
        irp->IoStatus.Status      = STATUS_WMI_GUID_NOT_FOUND;
        irp->IoStatus.Information = 0U;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
    }
    return st;
}

/* =========================================================================
 * WDM IRP Handlers: Create / Close / Cleanup / Custom + battc IOCTLs
 * ========================================================================= */

static NTSTATUS o1b_dispatch_trivial(DEVICE_OBJECT *dev, IRP *irp) {
    (void)dev;
    irp->IoStatus.Status      = STATUS_SUCCESS;
    irp->IoStatus.Information = 0U;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1b_dispatch_ioctl(DEVICE_OBJECT *dev, IRP *irp) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sl = o1b_cur_irp_stack(irp);
    ULONG code    = sl->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len  = sl->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID sys_buf = irp->AssociatedIrp.SystemBuffer;
    NTSTATUS st   = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0U;

    /* 1. Give native Windows battc.sys first chance at standard battery IOCTLs */
    if (ext->class_data != NULL) {
        NTSTATUS cls_st = BatteryClassIoctl(ext->class_data, irp);
        if (cls_st != STATUS_NOT_SUPPORTED) {
            return cls_st;
        }
    }

    /* 2. Handle custom XRING O1 control/telemetry IOCTLs on \\.\O1Batt */
    switch (code) {
    case IOCTL_O1BATT_FORCE_POLL:
        if (ext->started) o1b_poll_hardware(ext);
        /* fall through to return fresh status */
    case IOCTL_O1BATT_GET_STATUS:
        if (out_len < sizeof(O1BATT_STATUS_INFO) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            o1b_memcpy(sys_buf, &ext->status, sizeof(O1BATT_STATUS_INFO));
            (void)KeReleaseMutex(&ext->state_lock, 0);
            info = sizeof(O1BATT_STATUS_INFO);
            st   = STATUS_SUCCESS;
        }
        break;

    case IOCTL_O1BATT_SET_CHARGE_POLICY:
        if (in_len < sizeof(O1BATT_CHARGE_POLICY_REQ) ||
            out_len < sizeof(O1BATT_CHARGE_POLICY_RESP) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1BATT_CHARGE_POLICY_REQ req;
            O1BATT_CHARGE_POLICY_RESP resp;
            O1BATT_POLICY_RESULT pol;
            uint32_t hw_rc = 0U;

            o1b_memcpy(&req, sys_buf, sizeof(req));
            o1b_memzero(&resp, sizeof(resp));

            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            ext->charge_profile   = req.profile;
            ext->custom_icl_ma    = req.requested_icl_ma;
            ext->custom_ichg_ma   = req.requested_ichg_ma;
            ext->hw_policy_active = req.apply_to_hw ? 1U : 0U;
            o1batt_compute_safe_charge_policy(
                ext->charge_profile, ext->custom_icl_ma, ext->custom_ichg_ma,
                ext->status.temp_dk ? ext->status.temp_dk : 2982U,
                ext->status.sc_die_temp_c,
                &pol
            );
            (void)KeReleaseMutex(&ext->state_lock, 0);

            if (req.apply_to_hw && ext->started) {
                if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
                    o1b_apply_hw_policy_locked_i2c6(ext, &pol, &hw_rc);
                    o1b_unlock_sync_event(ext->ev_i2c6_sync);
                } else {
                    hw_rc = 3U;
                }
            } else {
                pol.clamp_flags |= O1BATT_CLAMP_READONLY_GUARD;
            }

            resp.abi_version       = O1BATT_ABI_VERSION;
            resp.effective_profile = req.profile;
            resp.applied_icl_ma    = pol.icl_ma;
            resp.applied_ichg_ma   = pol.ichg_ma;
            resp.chg_enabled       = pol.chg_en;
            resp.jeita_zone        = pol.jeita_zone;
            resp.clamp_flags       = pol.clamp_flags;
            resp.hw_write_status   = hw_rc;

            o1b_memcpy(sys_buf, &resp, sizeof(resp));
            info = sizeof(resp);
            st   = STATUS_SUCCESS;
        }
        break;

    case IOCTL_O1BATT_SET_DRP_MODE:
        if (in_len < sizeof(O1BATT_DRP_MODE_REQ) ||
            out_len < sizeof(O1BATT_DRP_MODE_RESP) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1BATT_DRP_MODE_REQ req;
            O1BATT_DRP_MODE_RESP resp;
            uint32_t act_rc = 0U;

            o1b_memcpy(&req, sys_buf, sizeof(req));
            o1b_memzero(&resp, sizeof(resp));

            if (req.drp_mode > O1BATT_DRP_OTG_SOURCE_5V_SAFE) {
                st = STATUS_INVALID_PARAMETER;
                break;
            }

            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
                ext->pd_active_control = 1U;
                ext->pd_state.drp_mode = req.drp_mode;
                if (req.max_sink_ma > 0U) {
                    ext->pd_state.max_sink_ma = (req.max_sink_ma > O1BATT_MAX_SAFE_ICL_MA)
                                                ? O1BATT_MAX_SAFE_ICL_MA : req.max_sink_ma;
                }
                if (req.max_source_ma > 0U) {
                    uint32_t bmax = (ext->board_id == O1BATT_BOARD_DIJUN)
                                    ? O1BATT_MAX_SAFE_OTG_MA_DIJUN : O1BATT_MAX_SAFE_OTG_MA_JINGHU;
                    ext->pd_state.max_source_ma = (req.max_source_ma > bmax) ? bmax : req.max_source_ma;
                }
                if (req.drp_mode == O1BATT_DRP_FORCE_SINK && ext->pd_state.otg_boost_on) {
                    o1b_otg_gpio_cb(ext, ext->board_id, 0);
                    ext->pd_state.otg_boost_on = 0U;
                    ext->pd_state.flags &= ~O1BATT_PD_FLAG_OTG_BOOST_ON;
                }
                if (req.request_dr_swap &&
                    ext->pd_state.power_role == O1BATT_PD_PR_SINK &&
                    ext->pd_state.data_role == O1BATT_PD_DR_UFP) {
                    int rc = o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_CTRL_DR_SWAP, NULL, 0U);
                    if (rc != 0) act_rc = (uint32_t)(-rc);
                }
                if (ext->started) {
                    (void)o1batt_pd_step(
                        &ext->bus_i2c6, &ext->pd_state,
                        ext->status.vbus_mv, ext->status.soc_pct,
                        ext->status.temp_dk ? ext->status.temp_dk : 2982U,
                        o1b_otg_gpio_cb, ext
                    );
                }
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            } else {
                act_rc = 3U;
            }

            resp.abi_version     = O1BATT_ABI_VERSION;
            resp.active_drp_mode = ext->pd_state.drp_mode;
            resp.pd_flags        = ext->pd_state.flags;
            resp.pd_power_role   = ext->pd_state.power_role;
            resp.pd_data_role    = ext->pd_state.data_role;
            resp.pd_contract_mv  = ext->pd_state.contract_mv;
            resp.pd_contract_ma  = ext->pd_state.contract_ma;
            resp.otg_boost_on    = ext->pd_state.otg_boost_on;
            resp.action_status   = act_rc;

            o1b_memcpy(sys_buf, &resp, sizeof(resp));
            info = sizeof(resp);
            st   = STATUS_SUCCESS;
        }
        break;

    case IOCTL_O1BATT_GET_DIAG:
        if (out_len < sizeof(O1BATT_DIAG_INFO) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            o1b_memcpy(sys_buf, &ext->diag, sizeof(O1BATT_DIAG_INFO));
            (void)KeReleaseMutex(&ext->state_lock, 0);
            info = sizeof(O1BATT_DIAG_INFO);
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

static NTSTATUS o1b_dispatch_wmi(DEVICE_OBJECT *dev, IRP *irp) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)dev->DeviceExtension;
    ULONG disp = SYSCTL_IRP_FORWARD;
    NTSTATUS st;

    if (ext->class_data != NULL) {
        st = BatteryClassSystemControl(ext->class_data, &ext->wmi_ctx, dev, irp, &disp);
        if (disp == SYSCTL_IRP_PROCESSED) return st;
        if (disp == SYSCTL_IRP_NOT_COMPLETED) {
            IoCompleteRequest(irp, IO_NO_INCREMENT);
            return st;
        }
    }

    if (ext->lower_device) {
        o1b_skip_irp_stack(irp);
        return IoCallDriver(ext->lower_device, irp);
    }

    st = irp->IoStatus.Status;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS o1b_dispatch_power(DEVICE_OBJECT *dev, IRP *irp) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    if (ext->lower_device) {
        o1b_skip_irp_stack(irp);
        return PoCallDriver(ext->lower_device, irp);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/* =========================================================================
 * PnP Start / Stop / Remove & Worker Lifecycle
 * ========================================================================= */

static NTSTATUS o1b_pnp_sync_complete(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx) {
    (void)dev;
    (void)irp;
    (void)KeSetEvent((KEVENT *)ctx, 0, 0);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS o1b_forward_sync(O1BATT_DEV_EXT *ext, IRP *irp) {
    KEVENT ev;
    NTSTATUS st;
    if (!ext->lower_device) return STATUS_SUCCESS;
    KeInitializeEvent(&ev, 0, 0);
    o1b_copy_irp_stack(irp);
    o1b_set_completion(irp, o1b_pnp_sync_complete, &ev);
    st = IoCallDriver(ext->lower_device, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void o1b_stop_device_resources(O1BATT_DEV_EXT *ext) {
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

    /* Safe power-down: disable OTG 5V boost if we enabled it */
    if (ext->pd_state.otg_boost_on) {
        o1b_otg_gpio_cb(ext, ext->board_id, 0);
        ext->pd_state.otg_boost_on = 0U;
    }

    if (ext->class_data) {
        (void)BatteryClassUnload(ext->class_data);
        ext->class_data = NULL;
    }

    o1b_unmap_mmio(ext);
    o1b_close_shared_sync(ext);
    ext->started = 0U;
}

static NTSTATUS o1b_start_device(O1BATT_DEV_EXT *ext) {
    O1_BATTERY_MINIPORT_INFO_V1_1 bmi;
    NTSTATUS st;

    if (ext->started) return STATUS_SUCCESS;

    o1b_init_shared_sync(ext);
    st = o1b_map_mmio(ext);
    if (!NT_SUCCESS(st)) {
        o1b_close_shared_sync(ext);
        return st;
    }

    /* Initial synchronous poll so battc.sys sees live telemetry immediately on registration */
    o1b_poll_hardware(ext);

    /* Register with Windows native Battery Class Driver (battc.sys) */
    o1b_memzero(&bmi, sizeof(bmi));
    bmi.MajorVersion        = 1U;
    bmi.MinorVersion        = 1U; /* BATTERY_MINIPORT_INFO_V1_1 */
    bmi.Context             = ext;
    bmi.QueryTag            = (PVOID)o1b_mini_query_tag;
    bmi.QueryInformation    = (PVOID)o1b_mini_query_info;
    bmi.SetInformation      = (PVOID)o1b_mini_set_info;
    bmi.QueryStatus         = (PVOID)o1b_mini_query_status;
    bmi.SetStatusNotify     = (PVOID)o1b_mini_set_status_notify;
    bmi.DisableStatusNotify = (PVOID)o1b_mini_disable_status_notify;
    bmi.Pdo                 = ext->pdo;
    bmi.DeviceName          = &ext->dev_name;
    bmi.Fdo                 = ext->fdo;

    st = BatteryClassInitializeDevice(&bmi, &ext->class_data);
    if (!NT_SUCCESS(st)) {
        /* Keep custom \\.\O1Batt control device alive even if battc init fails */
        ext->class_data = NULL;
    } else {
        ext->status.battc_registered = 1U;
    }

    /* Launch background 2.5s telemetry, JEITA thermal & PD DRP worker thread */
    KeInitializeEvent(&ext->stop_event, 0, 0);
    st = PsCreateSystemThread(
        &ext->worker_handle, 0x001F03FFU, NULL, NULL, NULL, o1b_worker_thread, ext
    );
    if (NT_SUCCESS(st) && ext->worker_handle) {
        (void)ObReferenceObjectByHandle(
            ext->worker_handle, 0x001F03FFU, NULL, 0, &ext->worker_obj, NULL
        );
    }

    ext->started = 1U;
    o1b_log_status("start", &ext->status);
    return STATUS_SUCCESS;
}

static NTSTATUS o1b_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sl = o1b_cur_irp_stack(irp);
    NTSTATUS st;

    switch (sl->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = o1b_forward_sync(ext, irp);
        if (NT_SUCCESS(st)) st = o1b_start_device(ext);
        irp->IoStatus.Status = st;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return st;

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1b_skip_irp_stack(irp);
        return IoCallDriver(ext->lower_device, irp);

    case IRP_MN_STOP_DEVICE:
        o1b_stop_device_resources(ext);
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1b_skip_irp_stack(irp);
        return IoCallDriver(ext->lower_device, irp);

    case IRP_MN_SURPRISE_REMOVAL:
        ext->removing = 1U;
        o1b_stop_device_resources(ext);
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1b_skip_irp_stack(irp);
        return IoCallDriver(ext->lower_device, irp);

    case IRP_MN_REMOVE_DEVICE: {
        DEVICE_OBJECT *lower = ext->lower_device;
        ext->removing = 1U;
        o1b_stop_device_resources(ext);
        if (ext->dos_link_created) {
            (void)IoDeleteSymbolicLink(&ext->dos_link);
            ext->dos_link_created = 0U;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1b_skip_irp_stack(irp);
        st = lower ? IoCallDriver(lower, irp) : STATUS_SUCCESS;
        if (lower) IoDetachDevice(lower);
        IoDeleteDevice(dev);
        return st;
    }

    default:
        if (ext->lower_device) {
            o1b_skip_irp_stack(irp);
            return IoCallDriver(ext->lower_device, irp);
        }
        st = irp->IoStatus.Status;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
}

/* =========================================================================
 * AddDevice, Unload & DriverEntry
 * ========================================================================= */

static NTSTATUS o1b_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *pdo) {
    DEVICE_OBJECT *fdo = NULL;
    O1BATT_DEV_EXT *ext;
    UNICODE_STRING dev_name;
    NTSTATUS st;

    RtlInitUnicodeString(&dev_name, O1BATT_NT_DEVICE_NAME);
    st = IoCreateDevice(
        drv, (ULONG)sizeof(O1BATT_DEV_EXT), &dev_name,
        FILE_DEVICE_BATTERY, 0U, 0, &fdo
    );
    if (!NT_SUCCESS(st)) return st;

    ext = (O1BATT_DEV_EXT *)fdo->DeviceExtension;
    o1b_memzero(ext, sizeof(*ext));

    ext->fdo             = fdo;
    ext->pdo             = pdo;
    ext->board_id        = O1BATT_DEFAULT_BOARD_ID;
    ext->configured_topo = O1BATT_DEFAULT_TOPO;
    ext->battery_tag      = 1U;
    ext->charge_profile   = O1BATT_PROFILE_AUTO;
    ext->hw_policy_active = 1U; /* Safely raise SC6601A ICL/ICHG (<=3000mA JEITA-clamped) + kick WD when VBUS online */
    ext->pd_active_control = 1U; /* Active SC6601A_PD DRP hot-plug detection (safe under O1I2c6Sync + passive o1dp v1.0.0.2) */
    ext->pd_state.board_id      = O1BATT_DEFAULT_BOARD_ID;
    ext->pd_state.drp_mode      = O1BATT_DRP_AUTO;
    ext->pd_state.max_sink_ma   = O1BATT_MAX_SAFE_ICL_MA;
    ext->pd_state.max_source_ma = (O1BATT_DEFAULT_BOARD_ID == O1BATT_BOARD_DIJUN)
                                  ? O1BATT_MAX_SAFE_OTG_MA_DIJUN
                                  : O1BATT_MAX_SAFE_OTG_MA_JINGHU;

    RtlInitUnicodeString(&ext->dev_name, O1BATT_NT_DEVICE_NAME);
    RtlInitUnicodeString(&ext->dos_link, O1BATT_DOS_LINK_NAME);
    if (NT_SUCCESS(IoCreateSymbolicLink(&ext->dos_link, &ext->dev_name))) {
        ext->dos_link_created = 1U;
    }

    KeInitializeMutex(&ext->state_lock, 0U);

    ext->wmi_ctx.GuidCount         = 0U;
    ext->wmi_ctx.GuidList          = NULL;
    ext->wmi_ctx.QueryWmiRegInfo   = (PVOID)o1b_wmi_query_reg_info;
    ext->wmi_ctx.QueryWmiDataBlock = (PVOID)o1b_wmi_query_data_block;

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

static void o1b_unload(DRIVER_OBJECT *drv) {
    (void)drv;
}

NTSTATUS DriverEntry(DRIVER_OBJECT *drv, PUNICODE_STRING reg_path) {
    ULONG i;

    o1b_memzero(g_reg_path_buf, sizeof(g_reg_path_buf));
    if (reg_path && reg_path->Buffer && reg_path->Length > 0U) {
        USHORT copy_bytes = reg_path->Length;
        if (copy_bytes > (USHORT)(sizeof(g_reg_path_buf) - sizeof(WCHAR))) {
            copy_bytes = (USHORT)(sizeof(g_reg_path_buf) - sizeof(WCHAR));
        }
        o1b_memcpy(g_reg_path_buf, reg_path->Buffer, copy_bytes);
        g_reg_path.Length        = copy_bytes;
        g_reg_path.MaximumLength = (USHORT)sizeof(g_reg_path_buf);
        g_reg_path.Buffer        = g_reg_path_buf;
    }

    drv->DriverExtension->AddDevice = o1b_add_device;
    drv->DriverUnload               = o1b_unload;

    for (i = 0U; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        drv->MajorFunction[i] = o1b_dispatch_trivial;
    }
    drv->MajorFunction[IRP_MJ_CREATE]         = o1b_dispatch_trivial;
    drv->MajorFunction[IRP_MJ_CLOSE]          = o1b_dispatch_trivial;
    drv->MajorFunction[IRP_MJ_CLEANUP]        = o1b_dispatch_trivial;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = o1b_dispatch_ioctl;
    drv->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = o1b_dispatch_wmi;
    drv->MajorFunction[IRP_MJ_POWER]          = o1b_dispatch_power;
    drv->MajorFunction[IRP_MJ_PNP]            = o1b_dispatch_pnp;

    return STATUS_SUCCESS;
}
