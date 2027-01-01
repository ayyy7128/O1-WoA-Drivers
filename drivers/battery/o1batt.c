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
#include "o1batt_mipps.h"

/* =========================================================================
 * Target Board Profile Selection
 * ========================================================================= */

#if defined(O1BATT_TARGET_VIOLIN)
#define O1BATT_DEFAULT_BOARD_ID     O1BATT_BOARD_VIOLIN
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
    PVOID                  va_gpio3;      /* 0xEC128000, size 0x80 (GPIO_107 SC8585 Master NLPM) */
    PVOID                  va_gpio4;      /* 0xEC128080, size 0x80 (GPIO_119 SC8585 Slave NLPM) */
    PVOID                  va_gpio6;      /* 0xEC128180, size 0x80 */
    PVOID                  va_gpio7;      /* 0xEC128200, size 0x80 */
    PVOID                  va_spmi;       /* 0xE0001000, size 0x1000 */

    O1BATT_I2C_BUS         bus_i2c20;     /* Primary bq27z561 @ 0x55 & SC8585 Master @ 0x6E */
    O1BATT_I2C_BUS         bus_i2c9;      /* Optional slave bq27z561 @ 0x55 & SC8585 Slave @ 0x6F */
    O1BATT_I2C_BUS         bus_i2c6;      /* SC6601A @ 0x61 & TCPC @ 0x62 */
    uint32_t               i2c9_fg_probed;
    uint32_t               i2c9_fg_present;
    uint32_t               uefi_otg_cleared;
    uint32_t               sc8585_awake;
    uint32_t               ovp14_verified;
    uint32_t               pd_negotiation_attempted;
    uint8_t                sc8585_dev_id;
    uint8_t                sc8585_usb_ovp;
    uint8_t                sc8585_bus_out_ovp;
    uint8_t                sc8585_ctrl1;
    uint8_t                sc8585_ovpgate_stat;
    uint8_t                _sc8585_pad[3];

    /* Cross-driver synchronization events (IoCreateSynchronizationEvent!) */
    HANDLE                 h_spmi_sync;
    KEVENT                *ev_spmi_sync;  /* \BaseNamedObjects\O1SpmiFfaSync */
    HANDLE                 h_i2c6_sync;
    KEVENT                *ev_i2c6_sync;  /* \BaseNamedObjects\O1I2c6Sync */

    /* Internal state lock, hardware poll serializer & background worker */
    O1B_MUTEX              state_lock;
    O1B_MUTEX              poll_lock;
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
    O1BATT_MIPPS_INFO      mipps;
    uint32_t               mipps_attempted;
    uint32_t               mipps_attempts;
    uint32_t               mipps_prng_state;

    /* Dual SC8585 Charge Pump + PD 3.0 PPS Engine state */
    O1BATT_CP_INFO         cp;
    uint32_t               cp_ovp22_verified;
    uint32_t               cp_slave_probed;
    uint32_t               cp_low_ibus_ticks;
    uint32_t               cp_keepalive_ticks;
    uint32_t               cp_buck_was_paused;
    uint32_t               cp_user_disabled;
    uint32_t               cp_fault_count;
    uint32_t               cp_fault_lockout;
    uint32_t               cp_cooldown_ticks;
    uint32_t               cp_prefer_2to1_fallback;
    uint32_t               cp_vbat_latched_full;
    uint32_t               cp_thermal_latched;
    uint32_t               cp_system_sleeping;
    uint32_t               otg_was_sourcing;
    uint32_t               otg_detach_cooldown;
    uint32_t               fg_miss_streak;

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

static size_t o1b_fmt_hex8(char *dst, uint8_t v) {
    static const char hx[] = "0123456789ABCDEF";
    dst[0] = hx[(v >> 4) & 0x0FU];
    dst[1] = hx[v & 0x0FU];
    return 2U;
}

static size_t o1b_fmt_hex32(char *dst, uint32_t v) {
    size_t p = 0U;
    p += o1b_fmt_hex8(dst + p, (uint8_t)((v >> 24) & 0xFFU));
    p += o1b_fmt_hex8(dst + p, (uint8_t)((v >> 16) & 0xFFU));
    p += o1b_fmt_hex8(dst + p, (uint8_t)((v >> 8) & 0xFFU));
    p += o1b_fmt_hex8(dst + p, (uint8_t)(v & 0xFFU));
    return p;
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

static void o1b_sleep_ms(O1BATT_DEV_EXT *ext, uint32_t ms) {
    LARGE_INTEGER dt;
    if (ms == 0U) return;
    if (ext && ext->started) {
        dt.QuadPart = -((LONGLONG)ms * 10000LL);
        (void)KeWaitForSingleObject(&ext->stop_event, 0, 0, 0, &dt);
    } else {
        uint32_t i;
        for (i = 0U; i < ms; i++) KeStallExecutionProcessor(1000U);
    }
}

static void o1b_gpio_set_bit(PVOID gpio_base, uint32_t bit, int val) {
    uint32_t ddr, sub, dr_off, dr_val;
    if (!gpio_base || bit >= 32U) return;
    if (bit < 16U) {
        sub    = bit;
        dr_off = O1_GPIO_DR0;
    } else {
        sub    = bit - 16U;
        dr_off = O1_GPIO_DR1;
    }
    /* Write hiword-masked DR before enabling DDR output to avoid output glitch */
    dr_val = (1U << (sub + 16U)) | ((val ? 1U : 0U) << sub);
    o1b_mmio_wr32(gpio_base, dr_off, dr_val);
    ddr = o1b_mmio_rd32(gpio_base, O1_GPIO_DDR);
    if ((ddr & (1U << bit)) == 0U) {
        o1b_mmio_wr32(gpio_base, O1_GPIO_DDR, ddr | (1U << bit));
    }
}

static uint32_t o1b_gpio_get_bit(PVOID gpio_base, uint32_t bit) {
    if (!gpio_base || bit >= 32U) return 0U;
    return (o1b_mmio_rd32(gpio_base, O1_GPIO_EXT) >> bit) & 1U;
}

/* Safe board-aware OTG 5V boost GPIO control (otg_en differs: jinghu/violin=GPIO_229, dijun=GPIO_230!) */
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
        o1b_gpio_set_bit(ext->va_gpio6, O1_GPIO6_BIT_VBUSP, 0);
    }
}

/* Configure NS-safe (< 0x800) PERI_IOM pinmux for I2C9 (PAD_GPIO_205/206 -> func 1) */
static void o1b_configure_ns_pinmux_i2c9(O1BATT_DEV_EXT *ext) {
    if (!ext || !ext->va_peri_iom) return;
    if (o1batt_prj060_offset_allowed(O1_PERI_IOM_I2C9_SCL)) {
        uint32_t v = o1b_mmio_rd32(ext->va_peri_iom, O1_PERI_IOM_I2C9_SCL);
        if ((v & 7U) != 1U) o1b_mmio_wr32(ext->va_peri_iom, O1_PERI_IOM_I2C9_SCL, (v & ~7U) | 1U);
    }
    if (o1batt_prj060_offset_allowed(O1_PERI_IOM_I2C9_SDA)) {
        uint32_t v = o1b_mmio_rd32(ext->va_peri_iom, O1_PERI_IOM_I2C9_SDA);
        if ((v & 7U) != 1U) o1b_mmio_wr32(ext->va_peri_iom, O1_PERI_IOM_I2C9_SDA, (v & ~7U) | 1U);
    }
}

/* Wake SC8585 Master (I2C20@0x6E) + optional Slave (I2C9@0x6F), configure verified 14V USB_OVP /
 * 12V BUS_OVP (2:1) / OVPGATE_EN with STRICT CHG_EN=0, and verify readback.
 * Returns 1 ONLY when Master readback proves 14V OVP + OVPGATE_EN active and CHG_EN==0! */
static int o1b_violin_ensure_sc8585_ovp14_and_gate(O1BATT_DEV_EXT *ext, int allow_write) {
    uint8_t dev_id = 0U, uovp = 0U, bovp = 0U, ctrl1 = 0U, ovp_stat = 0U;
    uint32_t saved_err;
    int rc, master_ok = 0;

    if (!ext || ext->board_id != O1BATT_BOARD_VIOLIN || !ext->va_i2c20) return 0;

    if (allow_write && ext->va_gpio3 &&
        (!ext->sc8585_awake || !o1b_gpio_get_bit(ext->va_gpio3, O1_GPIO3_BIT_SC8585_NLPM))) {
        if (ext->va_peri_iom && o1batt_prj060_offset_allowed(O1_PERI_IOM_GPIO107)) {
            uint32_t v = o1b_mmio_rd32(ext->va_peri_iom, O1_PERI_IOM_GPIO107);
            if ((v & 7U) != 0U) o1b_mmio_wr32(ext->va_peri_iom, O1_PERI_IOM_GPIO107, (v & ~7U));
        }
        if (ext->va_peri_iom && o1batt_prj060_offset_allowed(O1_PERI_IOM_GPIO119)) {
            uint32_t v = o1b_mmio_rd32(ext->va_peri_iom, O1_PERI_IOM_GPIO119);
            if ((v & 7U) != 0U) o1b_mmio_wr32(ext->va_peri_iom, O1_PERI_IOM_GPIO119, (v & ~7U));
        }
        o1b_gpio_set_bit(ext->va_gpio3, O1_GPIO3_BIT_SC8585_NLPM, 1);
        if (ext->va_gpio4) o1b_gpio_set_bit(ext->va_gpio4, O1_GPIO4_BIT_SC8585_SL_NLPM, 1);
        ext->sc8585_awake = 1U;
        o1b_sleep_ms(ext, 5U);
    }

    saved_err = ext->bus_i2c20.error_count;
    rc = o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_DEV_ID, &dev_id);
    if (rc != O1BATT_I2C_OK || dev_id != SC8585_DEV_ID_EXPECTED) {
        ext->bus_i2c20.error_count = saved_err;
        ext->sc8585_dev_id = dev_id;
        return 0;
    }

    (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_USB_OVP,      &uovp);
    (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_BUS_OUT_OVP,  &bovp);
    (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_CTRL1,        &ctrl1);
    (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_OVPGATE_STAT, &ovp_stat);

    if (allow_write &&
        (((uovp & 0x0FU) != SC8585_OVP_14V_VAL) ||
         ((bovp & 0x3FU) != SC8585_BUS_OUT_OVP_2_1_VAL) ||
         ((ctrl1 & 0xB8U) != SC8585_CTRL1_OVPGATE_ONLY) ||
         ((ovp_stat & 0x80U) == 0U))) {
        uint8_t next_ctrl1 = o1batt_sc8585_encode_ovpgate_only(ctrl1);
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_USB_OVP,     SC8585_OVP_14V_VAL,         &ext->diag.forbidden_reg_blocked);
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_WPC_OVP,     SC8585_WPC_OVP_21V_VAL,     &ext->diag.forbidden_reg_blocked);
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_BUS_OUT_OVP, SC8585_BUS_OUT_OVP_2_1_VAL, &ext->diag.forbidden_reg_blocked);
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_MODE,        SC8585_MODE_2TO1_VAL,       &ext->diag.forbidden_reg_blocked);
        if ((ovp_stat & 0x80U) == 0U) {
            /* Re-arm OVPGATE cleanly if previously tripped open: clear bit3 then set bit3 (CHG_EN stays 0) */
            (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_CTRL1, SC8585_CTRL1_ACDRV_MANUAL, &ext->diag.forbidden_reg_blocked);
            o1b_sleep_ms(ext, 15U);
        }
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_CTRL1,       next_ctrl1,                 &ext->diag.forbidden_reg_blocked);
        o1b_sleep_ms(ext, 20U);

        (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_USB_OVP,      &uovp);
        (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_BUS_OUT_OVP,  &bovp);
        (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_CTRL1,        &ctrl1);
        (void)o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_OVPGATE_STAT, &ovp_stat);

        /* Also align Slave SC8585 @ I2C9:0x6F OVP regs (strictly CHG_EN=0) when present */
        if (ext->va_i2c9) {
            uint8_t sl_id = 0U, sl_ctrl1 = 0U;
            uint32_t sl_err = ext->bus_i2c9.error_count;
            if (o1batt_i2c_read_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_DEV_ID, &sl_id) == O1BATT_I2C_OK &&
                sl_id == SC8585_DEV_ID_EXPECTED) {
                (void)o1batt_i2c_read_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_CTRL1, &sl_ctrl1);
                (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_USB_OVP,     SC8585_OVP_14V_VAL,         &ext->diag.forbidden_reg_blocked);
                (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_WPC_OVP,     SC8585_WPC_OVP_21V_VAL,     &ext->diag.forbidden_reg_blocked);
                (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_BUS_OUT_OVP, SC8585_BUS_OUT_OVP_2_1_VAL, &ext->diag.forbidden_reg_blocked);
                (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_MODE,        SC8585_MODE_2TO1_VAL,       &ext->diag.forbidden_reg_blocked);
                (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_CTRL1,       o1batt_sc8585_encode_ovpgate_only(sl_ctrl1), &ext->diag.forbidden_reg_blocked);
            } else {
                ext->bus_i2c9.error_count = sl_err;
            }
        }
    }

    ext->sc8585_dev_id       = dev_id;
    ext->sc8585_usb_ovp      = uovp;
    ext->sc8585_bus_out_ovp  = bovp;
    ext->sc8585_ctrl1        = ctrl1;
    ext->sc8585_ovpgate_stat = ovp_stat;

    master_ok = (((uovp & 0x0FU) == SC8585_OVP_14V_VAL) &&
                 ((bovp & 0x3FU) == SC8585_BUS_OUT_OVP_2_1_VAL) &&
                 ((ctrl1 & 0xB8U) == SC8585_CTRL1_OVPGATE_ONLY) &&
                 ((ovp_stat & 0x80U) != 0U)) ? 1 : 0;
    return master_ok;
}

/* Polite 1-shot USB-PD Sink negotiation (with strict SC6601A + SC8585 14V OVP interlock!)
 * Releases O1I2c6Sync between 20ms polls so coexisting I2C6 clients are never starved.
 * Allows up to 3 polite attempts across poll ticks if charger SOURCE_CAP reply is delayed. */
static void o1b_log_pd_neg(
    uint8_t rb04, int sc_ok, int cp_ok, uint32_t ovp14, int got_caps, uint8_t ndo,
    uint32_t mv, uint32_t ma, int rdy
) {
    char buf[220];
    size_t p = 0U;
    p += o1b_fmt_str(buf + p, "[o1batt] pd_neg sc04=0x"); p += o1b_fmt_hex8(buf + p, rb04);
    p += o1b_fmt_str(buf + p, " sc_ok="); p += o1b_fmt_u32(buf + p, sc_ok ? 1U : 0U);
    p += o1b_fmt_str(buf + p, " cp_ok="); p += o1b_fmt_u32(buf + p, cp_ok ? 1U : 0U);
    p += o1b_fmt_str(buf + p, " ovp14="); p += o1b_fmt_u32(buf + p, ovp14);
    p += o1b_fmt_str(buf + p, " caps=");  p += o1b_fmt_u32(buf + p, got_caps ? 1U : 0U);
    p += o1b_fmt_str(buf + p, " ndo=");   p += o1b_fmt_u32(buf + p, ndo);
    p += o1b_fmt_str(buf + p, " sel=");   p += o1b_fmt_u32(buf + p, mv);
    p += o1b_fmt_str(buf + p, "mV/");     p += o1b_fmt_u32(buf + p, ma);
    p += o1b_fmt_str(buf + p, "mA rdy="); p += o1b_fmt_u32(buf + p, rdy ? 1U : 0U);
    buf[p++] = '\r'; buf[p++] = '\n';
    o1b_log_line(buf, p);
}

static void o1b_log_pd_trace(
    uint16_t cap_hdr, const uint32_t *pdos, uint8_t ndo,
    uint32_t rdo, uint16_t tx_al, uint32_t rx_types, uint16_t vac_raw, uint16_t vbus_raw
) {
    char buf[280];
    size_t p = 0U;
    uint8_t i;
    p += o1b_fmt_str(buf + p, "[o1batt] pd_wire chdr=0x");
    p += o1b_fmt_hex8(buf + p, (uint8_t)(cap_hdr >> 8));
    p += o1b_fmt_hex8(buf + p, (uint8_t)(cap_hdr & 0xFFU));
    p += o1b_fmt_str(buf + p, " rdo=0x"); p += o1b_fmt_hex32(buf + p, rdo);
    p += o1b_fmt_str(buf + p, " txal=0x");
    p += o1b_fmt_hex8(buf + p, (uint8_t)(tx_al >> 8));
    p += o1b_fmt_hex8(buf + p, (uint8_t)(tx_al & 0xFFU));
    p += o1b_fmt_str(buf + p, " rx=0x"); p += o1b_fmt_hex32(buf + p, rx_types);
    p += o1b_fmt_str(buf + p, " vac="); p += o1b_fmt_u32(buf + p, (uint32_t)vac_raw * 5U);
    p += o1b_fmt_str(buf + p, " vbus="); p += o1b_fmt_u32(buf + p, ((uint32_t)vbus_raw * 3750U) / 1000U);
    p += o1b_fmt_str(buf + p, " pdos=");
    for (i = 0U; i < ndo && i < 7U; i++) {
        if (i) buf[p++] = ',';
        p += o1b_fmt_hex32(buf + p, pdos[i]);
    }
    buf[p++] = '\r'; buf[p++] = '\n';
    o1b_log_line(buf, p);
}

static int o1b_violin_negotiate_pd_sink(O1BATT_DEV_EXT *ext) {
    uint8_t rb_sc04 = 0U;
    int sc_ovp_ok = 0, cp_ovp_ok = 0;
    uint32_t pdos[7];
    uint16_t cap_hdr = 0U;
    uint8_t ndo = 0U;
    int got_caps = 0;
    int sent_req_early = 0;
    uint32_t rdo_early = 0U, sel_mv_early = 0U, sel_ma_early = 0U;
    uint32_t iter;

    if (!ext || ext->board_id != O1BATT_BOARD_VIOLIN || !ext->pd_active_control) return 0;

    ext->pd_negotiation_attempted++;

    /* Step 1: Verify BOTH SC6601A (0x04==0x43) AND SC8585 Master (0x03/0x05/0x0B/0x0F) 14V OVP interlock! */
    if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
        sc_ovp_ok = (o1batt_sc6601_set_ovp14_verified(
            &ext->bus_i2c6, &rb_sc04, &ext->diag.forbidden_reg_blocked
        ) == O1BATT_I2C_OK) ? 1 : 0;
        o1b_unlock_sync_event(ext->ev_i2c6_sync);
    }
    cp_ovp_ok = o1b_violin_ensure_sc8585_ovp14_and_gate(ext, 1);

    ext->ovp14_verified = (sc_ovp_ok && cp_ovp_ok) ? 1U : 0U;
    if (ext->ovp14_verified) {
        ext->pd_state.flags |= O1BATT_PD_FLAG_OVP14_VERIFIED;
    } else {
        ext->pd_state.flags &= ~O1BATT_PD_FLAG_OVP14_VERIFIED;
    }

    /* Step 2: Check pending SOURCE_CAP or send polite 1-shot Get_Source_Cap (0x07) */
    if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
        uint16_t alert = 0U;
        uint8_t clr[2];
        /* Check current TCPC_CTRL (0x19) and set polarity to match active CC pin (CC=0x13 -> CC1 -> pol=0, CC=0x1C -> CC2 -> pol=1) */
        {
            uint8_t cc_st = 0U, pol = 0U;
            if (o1batt_i2c_read_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_CC_STATUS, &cc_st) == O1BATT_I2C_OK) {
                if ((cc_st & 0x03U) != 0U) pol = 0U;
                else if ((cc_st & 0x0CU) != 0U) pol = 1U;
                ext->pd_state.orientation = pol;
            }
        }
        if ((ext->pd_state.flags & O1BATT_PD_FLAG_DP_PRESERVED) == 0U) {
            ext->pd_state.power_role = O1BATT_PD_PR_SINK;
            ext->pd_state.data_role  = O1BATT_PD_DR_UFP;
            ext->pd_state.spec_rev   = 2U; /* Always start in PD 3.0 so GoodCRC + Get_Source_Cap carry SpecRev=2! */
            (void)o1batt_i2c_write_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_TCPC_CTRL, (uint8_t)(ext->pd_state.orientation & 1U));
            (void)o1batt_pd_set_msg_header_rev(&ext->bus_i2c6, O1BATT_PD_PR_SINK, O1BATT_PD_DR_UFP, 2U);
            (void)o1batt_i2c_write_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_RX_DETECT, 0x21U);
        } else {
            /* Even when DP_PRESERVED is set, ensure TCPC_CTRL polarity & MSG_HDR_INFO (0x2E/0x52) match PD 3.0 Sink/UFP! */
            ext->pd_state.spec_rev = 2U;
            (void)o1batt_i2c_write_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_TCPC_CTRL, (uint8_t)(ext->pd_state.orientation & 1U));
            (void)o1batt_pd_set_msg_header_rev(&ext->bus_i2c6, O1BATT_PD_PR_SINK, O1BATT_PD_DR_UFP, 2U);
        }

        if (o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, &alert) == O1BATT_I2C_OK &&
            (alert & TCPC_ALERT_RX_STATUS) != 0U) {
            uint16_t hdr = 0U;
            if (o1batt_pd_read_rx_msg(&ext->bus_i2c6, &hdr, pdos, &ndo) == O1BATT_I2C_OK &&
                ndo > 0U && (hdr & 0x1FU) == PD_DATA_SOURCE_CAP) {
                cap_hdr = hdr;
                got_caps = 1;
                /* If SOURCE_CAP already arrived on fresh attach, immediately send REQUEST inside the same lock! */
                {
                    uint32_t rdo0 = 0U, smv0 = 0U, sma0 = 0U;
                    uint8_t rx_mid0 = (uint8_t)((cap_hdr >> 9) & 7U);
                    uint32_t srev0 = ((uint32_t)cap_hdr >> 6) & 3U;
                    ext->pd_state.spec_rev = (srev0 >= 2U) ? 2U : 1U;
                    if (rx_mid0 == 0U) ext->pd_state.msg_id = 0U;
                    if (o1batt_pd_select_safe_rdo_ex(
                            pdos, ndo, ext->pd_state.max_sink_ma, ext->ovp14_verified,
                            &rdo0, &smv0, &sma0
                        ) == 0 &&
                        smv0 <= (ext->ovp14_verified ? O1BATT_MAX_SAFE_PDO_9V_MV : O1BATT_MAX_SAFE_PDO_MV)) {
                        uint16_t tx_clr0 = TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_RX_HARD_RESET;
                        clr[0] = (uint8_t)(tx_clr0 & 0xFFU);
                        clr[1] = (uint8_t)((tx_clr0 >> 8) & 0xFFU);
                        (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
                        if (o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_DATA_REQUEST, &rdo0, 1U) == O1BATT_I2C_OK) {
                            sent_req_early = 1;
                            rdo_early = rdo0;
                            sel_mv_early = smv0;
                            sel_ma_early = sma0;
                        }
                    }
                }
            }
        }
        if (!got_caps) {
            uint16_t tx_clr = TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS;
            clr[0] = (uint8_t)(tx_clr & 0xFFU);
            clr[1] = (uint8_t)((tx_clr >> 8) & 0xFFU);
            (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
            (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_CTRL_GET_SOURCE_CAP, NULL, 0U);
        }
        o1b_unlock_sync_event(ext->ev_i2c6_sync);
    }

    /* Step 3: Poll up to 600ms (120 x 5ms) for SOURCE_CAP, and send REQUEST immediately under the same lock
     * so we stay well inside USB-PD tSenderResponse (24..30ms)! */
    {
        uint32_t rdo = rdo_early, sel_mv = sel_mv_early, sel_ma = sel_ma_early;
        uint16_t tx_seen = 0U, vac_raw = 0U, vbus_raw = 0U;
        uint32_t rx_hist = 0U;
        int sent_req = sent_req_early, got_ps_rdy = 0;

        for (iter = 0U; !got_caps && iter < 120U; iter++) {
            o1b_sleep_ms(ext, 5U);
            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 500U, &ext->diag.i2c6_lock_timeouts)) {
                uint16_t alert = 0U;
                if (o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, &alert) == O1BATT_I2C_OK) {
                    uint16_t tx_bits = alert & (TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_RX_HARD_RESET);
                    if (tx_bits != 0U) {
                        uint8_t clr[2] = { (uint8_t)(tx_bits & 0xFFU), (uint8_t)((tx_bits >> 8) & 0xFFU) };
                        if ((tx_bits & TCPC_ALERT_RX_HARD_RESET) != 0U) ext->pd_state.msg_id = 0U;
                        (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
                    }
                    if ((alert & TCPC_ALERT_RX_STATUS) != 0U) {
                        uint16_t hdr = 0U;
                        if (o1batt_pd_read_rx_msg(&ext->bus_i2c6, &hdr, pdos, &ndo) == O1BATT_I2C_OK &&
                            ndo > 0U && (hdr & 0x1FU) == PD_DATA_SOURCE_CAP) {
                            cap_hdr = hdr;
                            got_caps = 1;
                            /* Immediately select RDO & transmit REQUEST inside the same I2C6 lock */
                            if (o1batt_pd_select_safe_rdo_ex(
                                    pdos, ndo, ext->pd_state.max_sink_ma, ext->ovp14_verified,
                                    &rdo, &sel_mv, &sel_ma
                                ) == 0 &&
                                sel_mv <= (ext->ovp14_verified ? O1BATT_MAX_SAFE_PDO_9V_MV : O1BATT_MAX_SAFE_PDO_MV)) {
                                uint16_t tx_clr = TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_RX_HARD_RESET;
                                uint8_t clr2[2] = { (uint8_t)(tx_clr & 0xFFU), (uint8_t)((tx_clr >> 8) & 0xFFU) };
                                uint32_t srev = ((uint32_t)cap_hdr >> 6) & 3U;
                                uint8_t rx_mid = (uint8_t)((cap_hdr >> 9) & 7U);
                                ext->pd_state.spec_rev = (srev >= 2U) ? 2U : 1U;
                                /* If charger just sent msg_id=0 (post-HardReset fresh SOURCE_CAP), reset our TX msg_id=0 too! */
                                if (rx_mid == 0U) ext->pd_state.msg_id = 0U;
                                (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr2, 2U);
                                if (o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_DATA_REQUEST, &rdo, 1U) == O1BATT_I2C_OK) {
                                    sent_req = 1;
                                }
                            }
                        }
                    }
                }
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            }
        }

        if (!got_caps) {
            o1b_log_pd_neg(rb_sc04, sc_ovp_ok, cp_ovp_ok, ext->ovp14_verified, 0, 0U, 0U, 0U, 0);
            return 0;
        }

        /* Fallback if SOURCE_CAP was already pending in Step 2 before the poll loop */
        if (!sent_req) {
            if (o1batt_pd_select_safe_rdo_ex(
                    pdos, ndo, ext->pd_state.max_sink_ma, ext->ovp14_verified, &rdo, &sel_mv, &sel_ma
                ) != 0) {
                o1b_log_pd_neg(rb_sc04, sc_ovp_ok, cp_ovp_ok, ext->ovp14_verified, 1, ndo, 0U, 0U, 0);
                return 0;
            }
            if (sel_mv > (ext->ovp14_verified ? O1BATT_MAX_SAFE_PDO_9V_MV : O1BATT_MAX_SAFE_PDO_MV)) {
                return 0;
            }
            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
                uint16_t tx_clr = TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_RX_HARD_RESET;
                uint8_t clr[2] = { (uint8_t)(tx_clr & 0xFFU), (uint8_t)((tx_clr >> 8) & 0xFFU) };
                uint32_t srev = ((uint32_t)cap_hdr >> 6) & 3U;
                ext->pd_state.spec_rev = (srev >= 2U) ? 2U : 1U;
                (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
                if (o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_DATA_REQUEST, &rdo, 1U) == O1BATT_I2C_OK) {
                    sent_req = 1;
                }
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            }
        }
        if (!sent_req) {
            o1b_log_pd_neg(rb_sc04, sc_ovp_ok, cp_ovp_ok, ext->ovp14_verified, 1, ndo, sel_mv, sel_ma, 0);
            return 0;
        }

        /* Step 5: Poll up to 1500ms (300 x 5ms) for ACCEPT + PS_RDY.
         * Note: After a HardReset (VBUS drops to 0V then returns to 5V ~300-600ms later),
         * the charger sends a fresh SOURCE_CAP with msg_id=0; we MUST reset our TX msg_id=0
         * and reply REQUEST immediately inside the same I2C6 lock! */
        for (iter = 0U; !got_ps_rdy && iter < 300U; iter++) {
            o1b_sleep_ms(ext, 5U);
            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 500U, &ext->diag.i2c6_lock_timeouts)) {
                uint16_t alert = 0U;
                if (o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, &alert) == O1BATT_I2C_OK) {
                    uint16_t tx_bits = alert & (TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_RX_HARD_RESET);
                    if (tx_bits != 0U) {
                        uint8_t clr[2] = { (uint8_t)(tx_bits & 0xFFU), (uint8_t)((tx_bits >> 8) & 0xFFU) };
                        tx_seen |= tx_bits;
                        if ((tx_bits & TCPC_ALERT_RX_HARD_RESET) != 0U) {
                            ext->pd_state.msg_id = 0U;
                        }
                        (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
                    }
                    if ((alert & TCPC_ALERT_RX_STATUS) != 0U) {
                        uint16_t hdr = 0U;
                        uint32_t dummy[7];
                        uint8_t  d_ndo = 0U;
                        if (o1batt_pd_read_rx_msg(&ext->bus_i2c6, &hdr, dummy, &d_ndo) == O1BATT_I2C_OK) {
                            uint8_t mtype = (uint8_t)(hdr & 0x1FU);
                            uint8_t rx_mid = (uint8_t)((hdr >> 9) & 7U);
                            rx_hist = (rx_hist << 8) | (uint32_t)((d_ndo << 5) | mtype);
                            if (d_ndo == 0U && mtype == PD_CTRL_PS_RDY) {
                                got_ps_rdy = 1;
                            } else if (d_ndo > 0U && mtype == PD_DATA_SOURCE_CAP) {
                                uint32_t rdo2 = 0U, smv2 = 0U, sma2 = 0U;
                                uint32_t srev2 = ((uint32_t)hdr >> 6) & 3U;
                                ext->pd_state.spec_rev = (srev2 >= 2U) ? 2U : 1U;
                                if (rx_mid == 0U) ext->pd_state.msg_id = 0U;
                                if (o1batt_pd_select_safe_rdo_ex(
                                        dummy, d_ndo, ext->pd_state.max_sink_ma, ext->ovp14_verified,
                                        &rdo2, &smv2, &sma2
                                    ) == 0 &&
                                    smv2 <= (ext->ovp14_verified ? O1BATT_MAX_SAFE_PDO_9V_MV : O1BATT_MAX_SAFE_PDO_MV)) {
                                    uint32_t k;
                                    cap_hdr = hdr;
                                    ndo = d_ndo;
                                    for (k = 0U; k < d_ndo && k < 7U; k++) pdos[k] = dummy[k];
                                    (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_DATA_REQUEST, &rdo2, 1U);
                                    rdo = rdo2; sel_mv = smv2; sel_ma = sma2;
                                }
                            } else if (d_ndo == 0U && mtype == PD_CTRL_REJECT) {
                                o1b_unlock_sync_event(ext->ev_i2c6_sync);
                                ext->pd_negotiation_attempted = 3U;
                                o1b_log_pd_neg(rb_sc04, sc_ovp_ok, cp_ovp_ok, ext->ovp14_verified, 1, ndo, sel_mv, sel_ma, 0);
                                o1b_log_pd_trace(cap_hdr, pdos, ndo, rdo, tx_seen, rx_hist, 0U, 0U);
                                return 0;
                            }
                        }
                    }
                }
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            }
        }

        if (sel_mv >= 8500U) {
            o1b_sleep_ms(ext, 250U); /* Allow VBUS ramp to settle before buck VINDPM/ADC read */
        }
        if (o1b_lock_sync_event(ext->ev_i2c6_sync, 500U, &ext->diag.i2c6_lock_timeouts)) {
            (void)o1batt_i2c_read_be16(&ext->bus_i2c6, SC6601A_ADDR, SC6601A_REG_VAC_ADC,  &vac_raw);
            (void)o1batt_i2c_read_be16(&ext->bus_i2c6, SC6601A_ADDR, SC6601A_REG_VBUS_ADC, &vbus_raw);
            o1b_unlock_sync_event(ext->ev_i2c6_sync);
        }

        ext->pd_state.contract_mv = sel_mv;
        ext->pd_state.contract_ma = sel_ma;
        /* Record Source_Cap SpecRev & pre-auth PDO snapshot for PD 3.0 / MIPPS diagnostics */
        {
            uint32_t srev = ((uint32_t)cap_hdr >> 6) & 3U;
            uint32_t k;
            if (srev >= 2U) {
                ext->pd_state.spec_rev = 2U;
                ext->pd_state.flags |= O1BATT_PD_FLAG_PD3_REV;
            } else {
                ext->pd_state.spec_rev = 1U;
                ext->pd_state.flags &= ~O1BATT_PD_FLAG_PD3_REV;
            }
            ext->mipps.abi_version   = O1BATT_ABI_VERSION;
            ext->mipps.pd_rev        = srev + 1U;
            ext->mipps.pre_pdo_count = ndo;
            for (k = 0U; k < 7U; k++) {
                ext->mipps.pre_pdos[k] = (k < ndo) ? pdos[k] : 0U;
            }
        }
        if (got_ps_rdy) {
            ext->pd_state.flags |= O1BATT_PD_FLAG_CONTRACT_ACTIVE;
            ext->pd_negotiation_attempted = 3U; /* Settled — no further retries until detach */
        }
        o1b_log_pd_neg(rb_sc04, sc_ovp_ok, cp_ovp_ok, ext->ovp14_verified, 1, ndo, sel_mv, sel_ma, got_ps_rdy);
        o1b_log_pd_trace(cap_hdr, pdos, ndo, rdo, tx_seen, rx_hist, vac_raw, vbus_raw);
        return 1;
    }
}

/* =========================================================================
 * Xiaomi MIPPS (SVID 0x2717) PD 3.0 UVDM Bidirectional Authentication
 * (Read-only APDO unlock verification — does NOT enable SC8585 charge pumps!)
 * ========================================================================= */

static uint32_t o1b_mipps_prng_next(O1BATT_DEV_EXT *ext) {
    uint32_t x = ext->mipps_prng_state;
    if (x == 0U) {
        x = 0x9E3779B9U ^ (ext->status.poll_count * 0x85EBCA6BU) ^
            (ext->status.voltage_mv << 16) ^ (uint32_t)ext->status.current_ma ^
            (ext->status.vbus_mv << 8) ^ 0xA5A55A5AU;
        if (x == 0U) x = 0x13579BDFU;
    }
    x ^= (x << 13);
    x ^= (x >> 17);
    x ^= (x << 5);
    ext->mipps_prng_state = x;
    return x;
}

static void o1b_mipps_update_max_pps(O1BATT_MIPPS_INFO *mi, const uint32_t *pdos, uint32_t count) {
    uint32_t i;
    mi->max_pps_mv = 0U;
    mi->max_pps_ma = 0U;
    mi->max_pps_mw = 0U;
    for (i = 0U; i < count && i < 7U; i++) {
        uint32_t min_mv = 0U, max_mv = 0U, max_ma = 0U, is_pps = 0U;
        (void)o1batt_pd_decode_pdo(pdos[i], &min_mv, &max_mv, &max_ma, &is_pps);
        if (is_pps) {
            uint32_t mw = (max_mv / 100U) * (max_ma / 10U); /* mV*mA/1000 without overflow */
            if (mw > mi->max_pps_mw) {
                mi->max_pps_mv = max_mv;
                mi->max_pps_ma = max_ma;
                mi->max_pps_mw = mw;
            }
        }
    }
}

static void o1b_log_mipps_result(const O1BATT_MIPPS_INFO *mi) {
    char buf[320];
    size_t n = 0U;
    uint32_t i;
    const char *p;

    p = "mipps: state="; while (*p) buf[n++] = *p++;
    n += o1b_fmt_u32(buf + n, mi->auth_state);
    p = " step="; while (*p) buf[n++] = *p++;
    n += o1b_fmt_u32(buf + n, mi->fail_step);
    p = " ver="; while (*p) buf[n++] = *p++;
    n += o1b_fmt_u32(buf + n, mi->verified);
    p = " rev="; while (*p) buf[n++] = *p++;
    n += o1b_fmt_u32(buf + n, mi->reverse_auth_ok);
    p = " svid=0x"; while (*p) buf[n++] = *p++;
    n += o1b_fmt_hex8(buf + n, (uint8_t)((mi->svid >> 8) & 0xFFU));
    n += o1b_fmt_hex8(buf + n, (uint8_t)(mi->svid & 0xFFU));
    p = " id=0x"; while (*p) buf[n++] = *p++;
    n += o1b_fmt_hex8(buf + n, (uint8_t)((mi->adapter_id >> 8) & 0xFFU));
    n += o1b_fmt_hex8(buf + n, (uint8_t)(mi->adapter_id & 0xFFU));
    p = " pps="; while (*p) buf[n++] = *p++;
    n += o1b_fmt_u32(buf + n, mi->max_pps_mv);
    buf[n++] = '/';
    n += o1b_fmt_u32(buf + n, mi->max_pps_ma);
    p = " post="; while (*p) buf[n++] = *p++;
    n += o1b_fmt_u32(buf + n, mi->post_pdo_count);
    for (i = 0U; i < mi->post_pdo_count && i < 7U && n + 12U < sizeof(buf); i++) {
        buf[n++] = ' ';
        n += o1b_fmt_hex32(buf + n, mi->post_pdos[i]);
    }
    buf[n++] = 0x0DU; buf[n++] = 0x0AU;
    o1b_log_line(buf, n);
}

/* Send a PD message under O1I2c6Sync and wait up to timeout_ms for a matching RX message.
 * - expect_ndo_nonzero: 0 = expect Control msg (ndo==0), 1 = expect Data msg (ndo>0)
 * - expect_type: PD message type (e.g., PD_CTRL_ACCEPT, PD_DATA_VENDOR_DEFINED_MSG, PD_DATA_SOURCE_CAP)
 * - expect_vdm_mask / expect_vdm_val: if non-zero mask and expect_type==VDM, require (rx_vdos[0] & mask) == val
 * Returns 1 on match, 0 on timeout/reject. */
static int o1b_pd_tx_and_wait_rx(
    O1BATT_DEV_EXT *ext,
    uint8_t         tx_type,
    const uint32_t *tx_vdos,
    uint8_t         tx_ndo,
    uint32_t        timeout_ms,
    uint8_t         expect_type,
    uint8_t         expect_ndo_nonzero,
    uint32_t        expect_vdm_mask,
    uint32_t        expect_vdm_val,
    uint16_t       *rx_hdr_out,
    uint32_t        rx_vdos_out[7],
    uint8_t        *rx_ndo_out
) {
    uint32_t elapsed = 0U;
    int tx_ok = 0;

    /* Clear stale TX/RX alerts and transmit */
    if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
        uint16_t alert = 0U;
        uint8_t clr[2];
        /* Drain any stale RX message first */
        if (o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, &alert) == O1BATT_I2C_OK &&
            (alert & TCPC_ALERT_RX_STATUS) != 0U) {
            uint16_t dh = 0U; uint32_t dv[7]; uint8_t dn = 0U;
            (void)o1batt_pd_read_rx_msg(&ext->bus_i2c6, &dh, dv, &dn);
        }
        {
            uint16_t tx_clr = TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS;
            clr[0] = (uint8_t)(tx_clr & 0xFFU);
            clr[1] = (uint8_t)((tx_clr >> 8) & 0xFFU);
            (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
        }
        if (o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, tx_type, tx_vdos, tx_ndo) == O1BATT_I2C_OK) {
            tx_ok = 1;
        }
        o1b_unlock_sync_event(ext->ev_i2c6_sync);
    }
    if (!tx_ok) return 0;

    while (elapsed < timeout_ms) {
        o1b_sleep_ms(ext, 5U);
        elapsed += 5U;
        if (o1b_lock_sync_event(ext->ev_i2c6_sync, 500U, &ext->diag.i2c6_lock_timeouts)) {
            uint16_t alert = 0U;
            if (o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, &alert) == O1BATT_I2C_OK) {
                uint16_t tx_bits = alert & (TCPC_ALERT_TX_FAILED | TCPC_ALERT_TX_DISCARDED | TCPC_ALERT_TX_SUCCESS | TCPC_ALERT_RX_HARD_RESET);
                if (tx_bits != 0U) {
                    uint8_t clr[2] = { (uint8_t)(tx_bits & 0xFFU), (uint8_t)((tx_bits >> 8) & 0xFFU) };
                    if ((tx_bits & TCPC_ALERT_RX_HARD_RESET) != 0U) ext->pd_state.msg_id = 0U;
                    (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
                }
                if ((alert & TCPC_ALERT_RX_STATUS) != 0U) {
                    uint16_t hdr = 0U;
                    uint32_t vdos[7];
                    uint8_t  ndo = 0U;
                    uint32_t k;
                    for (k = 0U; k < 7U; k++) vdos[k] = 0U;
                    if (o1batt_pd_read_rx_msg(&ext->bus_i2c6, &hdr, vdos, &ndo) == O1BATT_I2C_OK) {
                        uint8_t mtype = (uint8_t)(hdr & 0x1FU);
                        ext->mipps.last_rx_hdr = (ndo > 0U && mtype == PD_DATA_VENDOR_DEFINED_MSG) ? vdos[0] : (uint32_t)hdr;

                        /* Reject / Not_Supported terminates wait early */
                        if (ndo == 0U && (mtype == PD_CTRL_REJECT || mtype == PD_CTRL_NOT_SUPPORTED)) {
                            o1b_unlock_sync_event(ext->ev_i2c6_sync);
                            return 0;
                        }
                        if (ndo > 0U && mtype == PD_DATA_SOURCE_CAP && expect_type != PD_DATA_SOURCE_CAP) {
                            uint32_t rdo_k = 0U, smv_k = 0U, sma_k = 0U;
                            if (o1batt_pd_select_safe_rdo_ex(
                                    vdos, ndo, ext->pd_state.max_sink_ma, ext->ovp14_verified,
                                    &rdo_k, &smv_k, &sma_k
                                ) == 0) {
                                (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_DATA_REQUEST, &rdo_k, 1U);
                            }
                            o1b_unlock_sync_event(ext->ev_i2c6_sync);
                            continue;
                        }
                        if (mtype == expect_type && ((expect_ndo_nonzero && ndo > 0U) || (!expect_ndo_nonzero && ndo == 0U))) {
                            if (expect_vdm_mask == 0U || ((vdos[0] & expect_vdm_mask) == expect_vdm_val)) {
                                if (rx_hdr_out) *rx_hdr_out = hdr;
                                if (rx_ndo_out) *rx_ndo_out = ndo;
                                if (rx_vdos_out) {
                                    for (k = 0U; k < 7U; k++) rx_vdos_out[k] = vdos[k];
                                }
                                o1b_unlock_sync_event(ext->ev_i2c6_sync);
                                return 1;
                            }
                        }
                    }
                }
            }
            o1b_unlock_sync_event(ext->ev_i2c6_sync);
        }
    }
    return 0;
}

/* Execute Xiaomi MIPPS bidirectional UVDM authentication + Get_Source_Cap APDO unlock.
 * Read-only with respect to power stage: NEVER enables SC8585 charge pumps or changes VBUS > 9V! */
static int o1b_violin_run_mipps_auth(O1BATT_DEV_EXT *ext) {
    O1BATT_MIPPS_INFO mi;
    uint16_t rx_hdr = 0U;
    uint32_t rx_vdos[7];
    uint8_t  rx_ndo = 0U;
    uint32_t tx_vdos[5];
    uint32_t rand_vdos[4];
    uint8_t  digest32[32];
    uint32_t key_idx;
    uint32_t k;

    if (!ext || ext->board_id != O1BATT_BOARD_VIOLIN || !ext->pd_active_control) return 0;

    /* Preserve pre_pdos from initial PD negotiation */
    o1b_memcpy(&mi, &ext->mipps, sizeof(mi));
    mi.abi_version     = O1BATT_ABI_VERSION;
    mi.auth_state      = MIPPS_AUTH_IDLE;
    mi.verified        = 0U;
    mi.reverse_auth_ok = 0U;
    mi.svid            = 0U;
    mi.adapter_id      = 0U;
    mi.ta_version      = 0U;
    mi.ta_voltage_uv   = 0U;
    mi.ta_temp_d10     = 0U;
    mi.post_pdo_count  = 0U;
    mi.fail_step       = 0U;
    for (k = 0U; k < 7U; k++) mi.post_pdos[k] = 0U;
    for (k = 0U; k < 4U; k++) mi.discover_id_vdos[k] = 0U;

    if ((ext->pd_state.flags & O1BATT_PD_FLAG_ATTACHED) == 0U ||
        (ext->pd_state.last_pwr_status & 0x04U) == 0U) {
        mi.auth_state = MIPPS_AUTH_NO_PD;
        o1b_memcpy(&ext->mipps, &mi, sizeof(mi));
        return 0;
    }

    /* Step 1: Ensure PD 3.0 SpecRev header & DR_Swap to DFP (Xiaomi chargers require DFP for VDM) */
    mi.fail_step = 1U;
    if (ext->pd_state.data_role == O1BATT_PD_DR_DFP) {
        if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1000U, &ext->diag.i2c6_lock_timeouts)) {
            (void)o1batt_pd_set_msg_header_rev(
                &ext->bus_i2c6, ext->pd_state.power_role, O1BATT_PD_DR_DFP, ext->pd_state.spec_rev
            );
            o1b_unlock_sync_event(ext->ev_i2c6_sync);
        }
    } else {
        if (o1b_pd_tx_and_wait_rx(
                ext, PD_CTRL_DR_SWAP, NULL, 0U, 500U,
                PD_CTRL_ACCEPT, 0U, 0U, 0U, &rx_hdr, rx_vdos, &rx_ndo
            )) {
            ext->pd_state.data_role = O1BATT_PD_DR_DFP;
            ext->pd_state.flags |= (O1BATT_PD_FLAG_PASSTHRU_ACTIVE | O1BATT_PD_FLAG_DR_SWAP_DONE);
            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1000U, &ext->diag.i2c6_lock_timeouts)) {
                (void)o1batt_pd_set_msg_header_rev(
                    &ext->bus_i2c6, ext->pd_state.power_role, O1BATT_PD_DR_DFP, ext->pd_state.spec_rev
                );
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            }
            o1b_sleep_ms(ext, 30U);
        } else {
            mi.auth_state = MIPPS_AUTH_DR_SWAP_FAIL;
            mi.last_rx_hdr = ext->mipps.last_rx_hdr;
            o1b_memcpy(&ext->mipps, &mi, sizeof(mi));
            o1b_log_mipps_result(&mi);
            return 0;
        }
    }

    /* Step 2: Structured VDM Discover Identity (SVID=0xFF00, Cmd=1) -> VID & adapter_id (Product VDO[15:0]) */
    mi.fail_step = 2U;
    tx_vdos[0] = PD_SVDM_HDR(PD_SVID_STD, PD_SVDM_CMD_DISCOVER_IDENTITY, PD_SVDM_CMD_TYPE_REQ);
    if (!o1b_pd_tx_and_wait_rx(
            ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 1U, 500U,
            PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF80DFU,
            PD_SVDM_HDR(PD_SVID_STD, PD_SVDM_CMD_DISCOVER_IDENTITY, PD_SVDM_CMD_TYPE_ACK) & 0xFFFF80DFU,
            &rx_hdr, rx_vdos, &rx_ndo
        ) || rx_ndo < 4U) {
        mi.auth_state = MIPPS_AUTH_DISCOVER_ID_FAIL;
        mi.last_rx_hdr = ext->mipps.last_rx_hdr;
        o1b_memcpy(&ext->mipps, &mi, sizeof(mi));
        o1b_log_mipps_result(&mi);
        return 0;
    }
    for (k = 0U; k < 4U && k < rx_ndo; k++) mi.discover_id_vdos[k] = rx_vdos[k];
    /* VDO1 = ID Header VDO ([15:0]=USB VID), VDO3 = Product VDO ([15:0]=bcdDevice/adapter_id in ex_pd_protocol) */
    mi.svid       = rx_vdos[1] & 0xFFFFU;
    mi.adapter_id = rx_vdos[3] & 0xFFFFU;

    /* Optional Discover SVIDs if ID Header VID wasn't 0x2717 */
    if (mi.svid != PD_SVID_XIAOMI) {
        tx_vdos[0] = PD_SVDM_HDR(PD_SVID_STD, PD_SVDM_CMD_DISCOVER_SVIDS, PD_SVDM_CMD_TYPE_REQ);
        if (o1b_pd_tx_and_wait_rx(
                ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 1U, 400U,
                PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF80DFU,
                PD_SVDM_HDR(PD_SVID_STD, PD_SVDM_CMD_DISCOVER_SVIDS, PD_SVDM_CMD_TYPE_ACK) & 0xFFFF80DFU,
                &rx_hdr, rx_vdos, &rx_ndo
            ) && rx_ndo >= 2U) {
            for (k = 1U; k < rx_ndo; k++) {
                uint16_t s_hi = (uint16_t)((rx_vdos[k] >> 16) & 0xFFFFU);
                uint16_t s_lo = (uint16_t)(rx_vdos[k] & 0xFFFFU);
                if (s_hi == PD_SVID_XIAOMI || s_lo == PD_SVID_XIAOMI) {
                    mi.svid = PD_SVID_XIAOMI;
                    break;
                }
            }
        }
    }
    if (mi.svid != PD_SVID_XIAOMI) {
        mi.auth_state = MIPPS_AUTH_NOT_XIAOMI;
        o1b_memcpy(&ext->mipps, &mi, sizeof(mi));
        o1b_log_mipps_result(&mi);
        return 0;
    }

    /* Step 3: UVDM Cmd 1 (TA version), Cmd 2 (TA voltage), Cmd 3 (TA temp) — 1 VDO each */
    mi.fail_step = 3U;
    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_GET_TA_VERSION);
    if (o1b_pd_tx_and_wait_rx(
            ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 1U, 500U,
            PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_GET_TA_VERSION,
            &rx_hdr, rx_vdos, &rx_ndo
        ) && rx_ndo >= 2U) {
        mi.ta_version = rx_vdos[1];
    }

    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_GET_TA_VOLTAGE);
    if (o1b_pd_tx_and_wait_rx(
            ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 1U, 500U,
            PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_GET_TA_VOLTAGE,
            &rx_hdr, rx_vdos, &rx_ndo
        ) && rx_ndo >= 2U) {
        mi.ta_voltage_uv = (rx_vdos[1] & 0xFFFFU) * 10000U;
    }

    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_GET_TA_TEMP);
    if (o1b_pd_tx_and_wait_rx(
            ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 1U, 500U,
            PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_GET_TA_TEMP,
            &rx_hdr, rx_vdos, &rx_ndo
        ) && rx_ndo >= 2U) {
        mi.ta_temp_d10 = (rx_vdos[1] & 0xFFFFU) * 10U;
    }

    /* Step 4: UVDM Cmd 4 (SESSION_SEED) — pick key_idx in [0..9], send 16B seed as 4 VDOs.
     * Note: Xiaomi chargers respond to Cmd 4 with GoodCRC only (no VDM reply; Linux tcpc waits
     * wait_resp=0 or short delay), OR with an ACK VDM — so do NOT fail if Cmd 4 has no VDM reply! */
    mi.fail_step = 4U;
    key_idx = o1b_mipps_prng_next(ext) % 10U;
    mi.key_idx = key_idx;
    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_SESSION_SEED);
    o1batt_mipps_bytes_to_vdos(g_mipps_session_seeds[key_idx], &tx_vdos[1]);
    (void)o1b_pd_tx_and_wait_rx(
        ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 5U, 150U,
        PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_SESSION_SEED,
        &rx_hdr, rx_vdos, &rx_ndo
    );

    /* Step 5: UVDM Cmd 5 (RANDOM -> Adapter Digest) — send 16B random, verify HMAC-SHA256[0..15] */
    mi.fail_step = 5U;
    for (k = 0U; k < 4U; k++) rand_vdos[k] = o1b_mipps_prng_next(ext);
    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_RANDOM_DIGEST);
    for (k = 0U; k < 4U; k++) tx_vdos[1U + k] = rand_vdos[k];
    if (!o1b_pd_tx_and_wait_rx(
            ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 5U, 1500U,
            PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_RANDOM_DIGEST,
            &rx_hdr, rx_vdos, &rx_ndo
        ) || rx_ndo < 5U) {
        mi.auth_state = MIPPS_AUTH_UVDM_TIMEOUT;
        mi.last_rx_hdr = ext->mipps.last_rx_hdr;
        o1b_memcpy(&ext->mipps, &mi, sizeof(mi));
        o1b_log_mipps_result(&mi);
        return 0;
    }

    o1batt_mipps_compute_digest(key_idx, rand_vdos, mi.adapter_id, digest32);
    if (!o1batt_mipps_verify_adapter_digest(&rx_vdos[1], digest32)) {
        mi.auth_state = MIPPS_AUTH_DIGEST_MISMATCH;
        mi.last_rx_hdr = rx_vdos[1]; /* capture first digest VDO for debug */
        o1b_memcpy(&ext->mipps, &mi, sizeof(mi));
        o1b_log_mipps_result(&mi);
        return 0;
    }

    /* Step 6: UVDM Cmd 6 (VERIFY_RESULT) — stock batterysecret formats "%d,0%d000000" -> "01000000" -> hex2bin -> 0x00000001. */
    mi.fail_step = 6U;
    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_VERIFY_RESULT);
    tx_vdos[1] = 0x00000001U;
    (void)o1b_pd_tx_and_wait_rx(
        ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 2U, 300U,
        PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_VERIFY_RESULT,
        &rx_hdr, rx_vdos, &rx_ndo
    );

    /* Step 7: UVDM Cmd 8 (REVERSE_AUTH) — send digest32[16..31] to charger; record rx_vdos[1] in last_rx_hdr */
    mi.fail_step = 7U;
    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_REVERSE_AUTH);
    o1batt_mipps_bytes_to_vdos(&digest32[16], &tx_vdos[1]);
    if (o1b_pd_tx_and_wait_rx(
            ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 5U, 1000U,
            PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_REVERSE_AUTH,
            &rx_hdr, rx_vdos, &rx_ndo
        )) {
        mi.reverse_auth_ok = 1U;
        mi.last_rx_hdr = (rx_ndo >= 2U) ? rx_vdos[1] : rx_vdos[0];
    }

    /* Step 8: UVDM Cmd 7 (REMOVE_CURRENT_COMPENSATION = 1, enabled on violin) */
    mi.fail_step = 8U;
    tx_vdos[0] = MIPPS_UVDM_HDR(MIPPS_CMD_REMOVE_CURR_COMP);
    tx_vdos[1] = 0x00000001U;
    (void)o1b_pd_tx_and_wait_rx(
        ext, PD_DATA_VENDOR_DEFINED_MSG, tx_vdos, 2U, 300U,
        PD_DATA_VENDOR_DEFINED_MSG, 1U, 0xFFFF00FFU, ((uint32_t)PD_SVID_XIAOMI << 16) | MIPPS_CMD_REMOVE_CURR_COMP,
        &rx_hdr, rx_vdos, &rx_ndo
    );

    /* Step 9: Send Get_Source_Cap (0x07) to retrieve unlocked Xiaomi APDOs (e.g. 20V/6A 120W).
     * IMPORTANT: Also capture any unsolicited SOURCE_CAP that may already be sitting in RX FIFO
     * immediately after Cmd 8 / Cmd 7 before sending Get_Source_Cap!
     * Keep SC6601A MSG_HDR_INFO (0x2E) at 0x02 per stock sc660x_set_msg_header (reg 0x52 carries PR/DR). */
    mi.fail_step = 9U;
    {
        uint32_t cap_try;
        for (cap_try = 0U; cap_try < 3U; cap_try++) {
            o1b_sleep_ms(ext, (cap_try == 0U) ? 200U : 300U);
            if (o1b_pd_tx_and_wait_rx(
                    ext, PD_CTRL_GET_SOURCE_CAP, NULL, 0U, 800U,
                    PD_DATA_SOURCE_CAP, 1U, 0U, 0U, &rx_hdr, rx_vdos, &rx_ndo
                ) && rx_ndo > 0U) {
                uint32_t rdo = 0U, smv = 0U, sma = 0U;
                mi.post_pdo_count = rx_ndo;
                for (k = 0U; k < 7U; k++) mi.post_pdos[k] = (k < rx_ndo) ? rx_vdos[k] : 0U;
                o1b_mipps_update_max_pps(&mi, mi.post_pdos, mi.post_pdo_count);

                /* Always re-request a safe Fixed PDO (<=9V) to keep PD contract healthy without engaging CP */
                if (o1batt_pd_select_safe_rdo_ex(
                        mi.post_pdos, mi.post_pdo_count, ext->pd_state.max_sink_ma, ext->ovp14_verified,
                        &rdo, &smv, &sma
                    ) == 0) {
                    (void)o1b_pd_tx_and_wait_rx(
                        ext, PD_DATA_REQUEST, &rdo, 1U, 500U,
                        PD_CTRL_PS_RDY, 0U, 0U, 0U, &rx_hdr, rx_vdos, &rx_ndo
                    );
                }
                if (mi.max_pps_mv > 0U || mi.post_pdo_count > mi.pre_pdo_count) {
                    break;
                }
            }
        }
    }

    mi.verified   = 1U;
    mi.auth_state = MIPPS_AUTH_OK;
    mi.fail_step  = 10U;
    ext->pd_state.flags |= O1BATT_PD_FLAG_MIPPS_VERIFIED;
    o1b_memcpy(&ext->mipps, &mi, sizeof(mi));
    o1b_log_mipps_result(&mi);
    return 1;
}

/* =========================================================================
 * Dual SC8585 Charge Pump (2:1 / 4:1) + PD 3.0 PPS Closed-Loop Engine
 * ========================================================================= */

static void o1b_log_cp_event(const char *tag, const O1BATT_CP_INFO *cp, uint32_t vbat_mv, int32_t ibat_ma) {
    char buf[340];
    size_t p = 0U;
    p += o1b_fmt_str(buf + p, "[o1batt] cp_"); p += o1b_fmt_str(buf + p, tag);
    p += o1b_fmt_str(buf + p, " st=");    p += o1b_fmt_u32(buf + p, cp->state);
    p += o1b_fmt_str(buf + p, " r=");     p += o1b_fmt_u32(buf + p, cp->active_ratio);
    p += o1b_fmt_str(buf + p, " pps=");   p += o1b_fmt_u32(buf + p, cp->pps_req_mv);
    p += o1b_fmt_str(buf + p, "/");       p += o1b_fmt_u32(buf + p, cp->pps_req_ma);
    p += o1b_fmt_str(buf + p, " vbM=");   p += o1b_fmt_u32(buf + p, cp->master_vbus_mv);
    p += o1b_fmt_str(buf + p, " M=");     p += o1b_fmt_u32(buf + p, cp->master_chg_en);
    p += o1b_fmt_str(buf + p, "(");       p += o1b_fmt_u32(buf + p, cp->master_ibus_ma);
    p += o1b_fmt_str(buf + p, "mA,");     p += o1b_fmt_u32(buf + p, cp->master_tdie_c);
    p += o1b_fmt_str(buf + p, "C) S=");   p += o1b_fmt_u32(buf + p, cp->slave_chg_en);
    p += o1b_fmt_str(buf + p, "(");       p += o1b_fmt_u32(buf + p, cp->slave_ibus_ma);
    p += o1b_fmt_str(buf + p, "mA,");     p += o1b_fmt_u32(buf + p, cp->slave_tdie_c);
    p += o1b_fmt_str(buf + p, "C) vb=");  p += o1b_fmt_u32(buf + p, vbat_mv);
    p += o1b_fmt_str(buf + p, " ib=");    p += o1b_fmt_i32(buf + p, ibat_ma);
    p += o1b_fmt_str(buf + p, " ex=");    p += o1b_fmt_u32(buf + p, cp->exit_reason);
    p += o1b_fmt_str(buf + p, " fltM=0x"); p += o1b_fmt_hex32(buf + p, cp->master_fault);
    p += o1b_fmt_str(buf + p, " fltS=0x"); p += o1b_fmt_hex32(buf + p, cp->slave_fault);
    buf[p++] = 0x0DU; buf[p++] = 0x0AU;
    o1b_log_line(buf, p);
}

/* Probe SC8585 Slave @ I2C9:0x6F (safe: NLPM GPIO_119 is already HIGH) */
static void o1b_cp_probe_slave(O1BATT_DEV_EXT *ext) {
    uint8_t id = 0U;
    if (!ext || !ext->va_i2c9 || ext->cp_slave_probed) return;
    ext->cp_slave_probed = 1U;
    if (o1batt_i2c_read_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_DEV_ID, &id) == O1BATT_I2C_OK &&
        id == SC8585_DEV_ID_EXPECTED) {
        ext->cp.slave_present = 1U;
    } else {
        ext->cp.slave_present = 0U;
    }
}

/* Configure one SC8585 (Master on I2C20:0x6E or Slave on I2C9:0x6F) for 2:1 or 4:1 mode (CHG_EN stays 0) */
static int o1b_cp_config_chip(
    O1BATT_DEV_EXT *ext, O1BATT_I2C_BUS *bus, uint8_t addr, uint32_t ratio, int ucp_dis_for_ramp
) {
    uint8_t uovp = (ratio == 4U) ? SC8585_OVP_22V_VAL : SC8585_OVP_14V_VAL;
    uint8_t wovp = (ratio == 4U) ? SC8585_WPC_OVP_22V_VAL : SC8585_WPC_OVP_21V_VAL;
    uint8_t bovp = (ratio == 4U) ? SC8585_BUS_OUT_OVP_4_1_VAL : SC8585_BUS_OUT_OVP_2_1_VAL;
    uint8_t mode = (ratio == 4U) ? SC8585_MODE_4TO1_VAL : SC8585_MODE_2TO1_VAL;
    uint8_t ucp  = ucp_dis_for_ramp ? SC8585_BUS_UCP_DIS_VAL : SC8585_BUS_UCP_EN_VAL;
    uint8_t rb_u = 0U, rb_b = 0U, rb_m = 0U;

    /* Always keep CHG_EN=0 while reconfiguring mode, protection & stock init registers */
    (void)o1batt_sc8585_set_chg_en_gated(bus, addr, 0, 0, &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_BAT_OVP,      SC8585_BAT_OVP_4700MV_VAL, &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_USB_OVP,      uovp,                      &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_WPC_OVP,      wovp,                      &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_BUS_OUT_OVP,  bovp,                      &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_BUS_OCP,      SC8585_BUS_OCP_6000MA_VAL, &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_BUS_UCP,      ucp,                       &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_PMID2OUT_OVP, SC8585_PMID2OUT_OVP_600MV, &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_PMID2OUT_UVP, SC8585_PMID2OUT_UVP_100MV, &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_CTRL2,        SC8585_CTRL2_INIT_VAL,     &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_CTRL3,        SC8585_CTRL3_INIT_VAL,     &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_TRIM42,       SC8585_TRIM42_INIT_VAL,    &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_MODE,         mode,                      &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_ADC_FN_DIS,   0x00U,                     &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc8585_safe_write_addr_u8(bus, addr, SC8585_REG_ADC_CTRL,     0x80U,                     &ext->diag.forbidden_reg_blocked);

    if (o1batt_i2c_read_u8(bus, addr, SC8585_REG_USB_OVP,     &rb_u) != O1BATT_I2C_OK) return 0;
    if (o1batt_i2c_read_u8(bus, addr, SC8585_REG_BUS_OUT_OVP, &rb_b) != O1BATT_I2C_OK) return 0;
    if (o1batt_i2c_read_u8(bus, addr, SC8585_REG_MODE,        &rb_m) != O1BATT_I2C_OK) return 0;

    return (((rb_u & 0x0FU) == uovp) && ((rb_b & 0x3FU) == bovp) && ((rb_m & 0x07U) == (mode & 0x07U))) ? 1 : 0;
}

/* Send a PD 3.0 PPS REQUEST and wait for PS_RDY (returns 1 on ACCEPT+PS_RDY, 0 on REJECT/timeout) */
static int o1b_cp_send_pps_request(O1BATT_DEV_EXT *ext, uint32_t obj_pos, uint32_t req_mv, uint32_t req_ma) {
    uint32_t rdo = o1batt_pd_encode_pps_rdo(obj_pos, req_mv, req_ma);
    uint16_t rx_hdr = 0U;
    uint32_t rx_vdos[7];
    uint8_t  rx_ndo = 0U;
    if (o1b_pd_tx_and_wait_rx(
            ext, PD_DATA_REQUEST, &rdo, 1U, 600U,
            PD_CTRL_PS_RDY, 0U, 0U, 0U, &rx_hdr, rx_vdos, &rx_ndo
        )) {
        ext->cp.pps_req_mv = req_mv;
        ext->cp.pps_req_ma = req_ma;
        ext->cp.pps_keepalive_cnt++;
        ext->pd_state.contract_mv = req_mv;
        ext->pd_state.contract_ma = req_ma;
        ext->pd_state.flags |= O1BATT_PD_FLAG_PPS_ACTIVE;
        return 1;
    }
    return 0;
}

/* Read live telemetry from Master (0x6E) and Slave (0x6F) SC8585 into ext->cp.
 * If preserve_fault != 0, keep the previously latched fault_pack when CP is OFF after a fault. */
static void o1b_cp_refresh_telemetry(O1BATT_DEV_EXT *ext, int preserve_fault) {
    O1BATT_SC8585_SAMPLE sm, ss;
    o1b_memzero(&sm, sizeof(sm));
    o1b_memzero(&ss, sizeof(ss));

    if (o1batt_sc8585_read_sample(&ext->bus_i2c20, SC8585_MASTER_ADDR, &sm) == O1BATT_I2C_OK && sm.valid) {
        ext->cp.master_present  = 1U;
        ext->cp.master_chg_en   = (sm.ctrl1 & SC8585_CTRL1_CHG_EN) ? 1U : 0U;
        ext->cp.master_mode_reg = sm.mode_reg;
        if (!preserve_fault) ext->cp.master_fault = sm.fault_pack;
        ext->cp.master_vbus_mv  = sm.vbus_mv;
        ext->cp.master_ibus_ma  = sm.ibus_ma;
        ext->cp.master_vbat_mv  = sm.vbat_mv;
        ext->cp.master_tdie_c   = sm.tdie_c;
        ext->sc8585_dev_id       = sm.dev_id;
        ext->sc8585_ctrl1        = sm.ctrl1;
        ext->sc8585_ovpgate_stat = sm.ovpgate_stat;
    }
    if (ext->cp.slave_present && ext->va_i2c9 &&
        o1batt_sc8585_read_sample(&ext->bus_i2c9, SC8585_SLAVE_ADDR, &ss) == O1BATT_I2C_OK && ss.valid) {
        ext->cp.slave_chg_en   = (ss.ctrl1 & SC8585_CTRL1_CHG_EN) ? 1U : 0U;
        ext->cp.slave_mode_reg = ss.mode_reg;
        if (!preserve_fault) ext->cp.slave_fault = ss.fault_pack;
        ext->cp.slave_vbus_mv  = ss.vbus_mv;
        ext->cp.slave_ibus_ma  = ss.ibus_ma;
        ext->cp.slave_vbat_mv  = ss.vbat_mv;
        ext->cp.slave_tdie_c   = ss.tdie_c;
    }
}

/* Safe, deterministic teardown of Dual SC8585 + PPS back to 9V/5V Fixed PDO + SC6601A Buck */
static void o1b_cp_teardown(O1BATT_DEV_EXT *ext, uint32_t exit_reason, int send_fixed_pdo) {
    uint32_t wait_i;
    uint8_t ovp_st = 0U;
    if (!ext) return;

    /* 1. Immediately disable Slave then Master CHG_EN (always allowed, writes CTRL1=0x28) */
    if (ext->cp.slave_present && ext->va_i2c9) {
        (void)o1batt_sc8585_set_chg_en_gated(&ext->bus_i2c9, SC8585_SLAVE_ADDR, 0, 0, &ext->diag.forbidden_reg_blocked);
    }
    (void)o1batt_sc8585_set_chg_en_gated(&ext->bus_i2c20, SC8585_MASTER_ADDR, 0, 0, &ext->diag.forbidden_reg_blocked);
    o1b_sleep_ms(ext, 30U);

    /* 2. Drop PPS back to safe Fixed PDO (<=9V if OVP14 ok, else 5V) when still attached */
    if (send_fixed_pdo && ext->va_i2c6) {
        const uint32_t *pdo_src = (ext->mipps.post_pdo_count > 0U) ? ext->mipps.post_pdos : ext->mipps.pre_pdos;
        uint32_t pdo_cnt = (ext->mipps.post_pdo_count > 0U) ? ext->mipps.post_pdo_count : ext->mipps.pre_pdo_count;
        uint32_t rdo = 0U, smv = 5000U, sma = 1500U;
        uint16_t rx_hdr = 0U;
        uint32_t rx_vdos[7];
        uint8_t  rx_ndo = 0U;
        if (pdo_cnt > 0U &&
            o1batt_pd_select_safe_rdo_ex(pdo_src, pdo_cnt, ext->pd_state.max_sink_ma, 1U, &rdo, &smv, &sma) == 0) {
            (void)o1b_pd_tx_and_wait_rx(
                ext, PD_DATA_REQUEST, &rdo, 1U, 500U,
                PD_CTRL_PS_RDY, 0U, 0U, 0U, &rx_hdr, rx_vdos, &rx_ndo
            );
            ext->pd_state.contract_mv = smv;
            ext->pd_state.contract_ma = sma;
        }
        /* Wait until live SC8585 VBUS actually discharges below 12.5V before lowering OVP to 14V! */
        for (wait_i = 0U; wait_i < 24U; wait_i++) {
            uint16_t raw_vb = 0U;
            o1b_sleep_ms(ext, 25U);
            if (o1batt_i2c_read_be16(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_ADC_VBUS, &raw_vb) == O1BATT_I2C_OK) {
                if (o1batt_sc8585_decode_vbus_mv(raw_vb) < 12500U) break;
            }
        }
    }

    /* 3. Restore SC8585 2:1 14V OVP + re-close OVPGATE if tripped + SC6601A 14V OVP + Buck CHG_EN=1 */
    (void)o1b_cp_config_chip(ext, &ext->bus_i2c20, SC8585_MASTER_ADDR, 2U, 0);
    if (ext->cp.slave_present && ext->va_i2c9) {
        (void)o1b_cp_config_chip(ext, &ext->bus_i2c9, SC8585_SLAVE_ADDR, 2U, 0);
    }
    if (o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_OVPGATE_STAT, &ovp_st) == O1BATT_I2C_OK &&
        (ovp_st & 0x80U) == 0U) {
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_CTRL1, SC8585_CTRL1_ACDRV_MANUAL, &ext->diag.forbidden_reg_blocked);
        o1b_sleep_ms(ext, 15U);
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_CTRL1, SC8585_CTRL1_OVPGATE_ONLY, &ext->diag.forbidden_reg_blocked);
        o1b_sleep_ms(ext, 20U);
    }
    if (ext->va_i2c6 && o1b_lock_sync_event(ext->ev_i2c6_sync, 1000U, &ext->diag.i2c6_lock_timeouts)) {
        uint8_t rb04 = 0U;
        (void)o1batt_sc6601_set_ovp14_verified(&ext->bus_i2c6, &rb04, &ext->diag.forbidden_reg_blocked);
        if (ext->cp_buck_was_paused) {
            (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_CHG_CTRL, 0x01U, 0x01U, &ext->diag.forbidden_reg_blocked);
        }
        o1b_unlock_sync_event(ext->ev_i2c6_sync);
    }

    {
        uint32_t prev_ratio = ext->cp.active_ratio;
        ext->cp_ovp22_verified  = 0U;
        ext->cp_buck_was_paused = 0U;
        ext->cp_low_ibus_ticks  = 0U;
        ext->cp_keepalive_ticks = 0U;
        ext->cp.state           = O1BATT_CP_STATE_OFF;
        ext->cp.active_ratio    = 0U;
        ext->cp.master_chg_en   = 0U;
        ext->cp.slave_chg_en    = 0U;
        ext->cp.exit_reason     = exit_reason;

        /* Apply hysteresis & bounded retry policy while preserving AUTO mode for recovery */
        if (exit_reason == O1BATT_CP_EXIT_VBAT_FULL || exit_reason == O1BATT_CP_EXIT_IBUS_LOW) {
            ext->cp_vbat_latched_full = 1U;
        } else if (exit_reason == O1BATT_CP_EXIT_JEITA || exit_reason == O1BATT_CP_EXIT_TDIE_HOT) {
            ext->cp_thermal_latched = 1U;
            ext->cp_cooldown_ticks  = O1BATT_CP_THERM_COOLDOWN_TICKS;
        } else if (exit_reason == O1BATT_CP_EXIT_CP_FAULT || exit_reason == O1BATT_CP_EXIT_PPS_REJECT ||
                   exit_reason == O1BATT_CP_EXIT_OVP_FAIL || exit_reason == O1BATT_CP_EXIT_I2C_ERR) {
            ext->cp_fault_count++;
            ext->cp_cooldown_ticks = O1BATT_CP_FAULT_COOLDOWN_TICKS;
            if (prev_ratio == 4U) ext->cp_prefer_2to1_fallback = 1U;
            if (ext->cp_fault_count >= O1BATT_CP_FAULT_MAX_RETRIES) {
                ext->cp_fault_lockout = 1U;
            }
        }
    }
    ext->pd_state.flags &= ~(O1BATT_PD_FLAG_PPS_ACTIVE | O1BATT_PD_FLAG_CP_ACTIVE);
    o1b_log_cp_event("stop", &ext->cp, ext->status.voltage_mv, ext->status.current_ma);
}

/* Single tick of the Dual SC8585 + PPS Closed-Loop State Machine (called from o1b_poll_hardware under poll_lock) */
static void o1b_cp_step(
    O1BATT_DEV_EXT *ext,
    uint32_t vbat_mv,
    int32_t  ibat_ma,
    uint32_t batt_temp_dk,
    uint32_t jeita_zone,
    int32_t  sc_tdie_c,
    int      sink_ready
) {
    uint32_t ibus_derate_pct = 100U;
    uint32_t cp_max_tdie = 0U;
    uint32_t gate_exit = O1BATT_CP_EXIT_NONE;

    if (!ext || ext->board_id != O1BATT_BOARD_VIOLIN) return;

    o1b_cp_probe_slave(ext);
    ext->cp.abi_version = O1BATT_ABI_VERSION;

    /* 0. If user requested OFF, system sleeping, or not attached -> ensure clean teardown */
    if (ext->cp.req_mode == O1BATT_CP_REQ_OFF || ext->cp_system_sleeping || !sink_ready ||
        (ext->pd_state.flags & O1BATT_PD_FLAG_CONTRACT_ACTIVE) == 0U) {
        if (ext->cp.state != O1BATT_CP_STATE_OFF) {
            o1b_cp_teardown(ext, (!sink_ready) ? O1BATT_CP_EXIT_DETACHED : O1BATT_CP_EXIT_USER_OFF, sink_ready);
        }
        return;
    }

    /* Refresh chip telemetry when OFF so entry thermal hysteresis sees live SC8585 Tdie */
    if (ext->cp.state == O1BATT_CP_STATE_OFF) {
        if (ext->cp_fault_lockout) return;
        if (ext->cp_cooldown_ticks > 0U) {
            ext->cp_cooldown_ticks--;
            return;
        }
        o1b_cp_refresh_telemetry(ext, (ext->cp.exit_reason == O1BATT_CP_EXIT_CP_FAULT) ? 1 : 0);
    } else {
        o1b_cp_refresh_telemetry(ext, 0);
        if (!ext->cp.master_chg_en) {
            o1b_cp_teardown(ext, O1BATT_CP_EXIT_CP_FAULT, 1);
            return;
        }
    }

    cp_max_tdie = ext->cp.master_tdie_c;
    if ((ext->cp.slave_chg_en || ext->cp.state == O1BATT_CP_STATE_OFF) &&
        ext->cp.slave_present && ext->cp.slave_tdie_c > cp_max_tdie) {
        cp_max_tdie = ext->cp.slave_tdie_c;
    }

    /* 1. Continuous safety & hysteresis gate (VBAT full, JEITA, SC8585/SC6601A Tdie, smooth derating) */
    gate_exit = o1batt_cp_eval_safety_gate(
        (ext->cp.state != O1BATT_CP_STATE_OFF) ? 1 : 0,
        vbat_mv, batt_temp_dk, jeita_zone, cp_max_tdie, sc_tdie_c,
        &ext->cp_vbat_latched_full, &ext->cp_thermal_latched, &ibus_derate_pct
    );
    if (gate_exit != O1BATT_CP_EXIT_NONE) {
        if (ext->cp.state != O1BATT_CP_STATE_OFF) {
            o1b_cp_teardown(ext, gate_exit, 1);
        } else {
            ext->cp.exit_reason = gate_exit;
        }
        return;
    }

    /* 2. State OFF -> PREP: Select APDO, raise OVP (14V for 2:1, 22V for 4:1), pause buck CHG_EN, pre-tune VBUS, open path */
    if (ext->cp.state == O1BATT_CP_STATE_OFF) {
        const uint32_t *pdo_src = (ext->mipps.post_pdo_count > 0U) ? ext->mipps.post_pdos : ext->mipps.pre_pdos;
        uint32_t pdo_cnt = (ext->mipps.post_pdo_count > 0U) ? ext->mipps.post_pdo_count : ext->mipps.pre_pdo_count;
        O1BATT_PPS_APDO apdo;
        uint32_t ratio = 2U;
        int found = 0;

        if (pdo_cnt == 0U || (ext->pd_state.flags & O1BATT_PD_FLAG_PD3_REV) == 0U) {
            ext->cp.exit_reason   = O1BATT_CP_EXIT_NO_APDO;
            ext->cp_fault_lockout = 1U; /* Keep AUTO for next plug-in, stop polling current non-PPS charger */
            return;
        }

        if (ext->cp.req_mode == O1BATT_CP_REQ_4TO1 ||
            (ext->cp.req_mode == O1BATT_CP_REQ_AUTO && !ext->cp_prefer_2to1_fallback)) {
            if (o1batt_pd_select_pps_apdo(pdo_src, pdo_cnt, 4U, &apdo) == 0) {
                ratio = 4U;
                found = 1;
            }
        }
        if (!found && (ext->cp.req_mode == O1BATT_CP_REQ_2TO1 || ext->cp.req_mode == O1BATT_CP_REQ_AUTO)) {
            if (o1batt_pd_select_pps_apdo(pdo_src, pdo_cnt, 2U, &apdo) == 0) {
                ratio = 2U;
                found = 1;
            }
        }
        if (!found) {
            ext->cp.exit_reason   = O1BATT_CP_EXIT_NO_APDO;
            ext->cp_fault_lockout = 1U;
            return;
        }

        /* Configure SC6601A OVP (22V for 4:1, 14V for 2:1) & disable Buck CHG_EN (0x3C[0]=0) while CP charges VBAT */
        if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
            uint8_t rb04 = 0U;
            int ovp_ok = (ratio == 4U)
                ? (o1batt_sc6601_set_ovp22_verified(&ext->bus_i2c6, &rb04, &ext->diag.forbidden_reg_blocked) == O1BATT_I2C_OK)
                : (o1batt_sc6601_set_ovp14_verified(&ext->bus_i2c6, &rb04, &ext->diag.forbidden_reg_blocked) == O1BATT_I2C_OK);
            if (ovp_ok) {
                /* Keep SC6601A online powering VSYS with low ICL (500mA) and Buck CHG_EN=0 so SC6601A runs cool! */
                (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_CHG_CTRL, 0x01U, 0x00U, &ext->diag.forbidden_reg_blocked);
                (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_IINDPM,   0x3FU, o1batt_sc6601_encode_icl(500U), &ext->diag.forbidden_reg_blocked);
                ext->cp_buck_was_paused = 1U;
            }
            o1b_unlock_sync_event(ext->ev_i2c6_sync);
            if (!ovp_ok) {
                o1b_cp_teardown(ext, O1BATT_CP_EXIT_OVP_FAIL, 0);
                return;
            }
        } else {
            o1b_cp_teardown(ext, O1BATT_CP_EXIT_I2C_ERR, 0);
            return;
        }

        /* Configure Master (and Slave if present) SC8585 OVP/OCP/PMID/WDT/MODE/ADC (BUS_UCP temporarily disabled during soft-start) */
        if (!o1b_cp_config_chip(ext, &ext->bus_i2c20, SC8585_MASTER_ADDR, ratio, 1)) {
            o1b_cp_teardown(ext, O1BATT_CP_EXIT_OVP_FAIL, 0);
            return;
        }
        if (ext->cp.slave_present && ext->va_i2c9) {
            (void)o1b_cp_config_chip(ext, &ext->bus_i2c9, SC8585_SLAVE_ADDR, ratio, 1);
        }
        if (ratio == 4U) ext->cp_ovp22_verified = 1U;

        /* Request initial PPS open-path voltage right inside SC8585 switching window & pre-tune via reg 0x0A (VBUS_ERRORHI/LO) */
        {
            uint32_t init_mv = ratio * vbat_mv + ((ratio == 4U) ? 260U : 180U);
            uint32_t init_ma = (ext->cp.max_ibus_cap_ma > 0U && ext->cp.max_ibus_cap_ma < 2500U) ? ext->cp.max_ibus_cap_ma : 2500U;
            uint32_t tune_i;
            if (init_mv < apdo.min_mv) init_mv = apdo.min_mv;
            if (init_mv > apdo.max_mv) init_mv = apdo.max_mv;
            init_mv = (init_mv / 20U) * 20U;
            if (init_ma > apdo.max_ma) init_ma = apdo.max_ma;
            if (init_ma < 1500U) init_ma = 1500U;

            ext->cp.apdo_pos     = apdo.obj_pos;
            ext->cp.apdo_min_mv  = apdo.min_mv;
            ext->cp.apdo_max_mv  = apdo.max_mv;
            ext->cp.apdo_max_ma  = apdo.max_ma;
            ext->cp.active_ratio = ratio;
            ext->cp.exit_reason  = O1BATT_CP_EXIT_NONE;

            if (!o1b_cp_send_pps_request(ext, apdo.obj_pos, init_mv, init_ma)) {
                o1b_cp_teardown(ext, O1BATT_CP_EXIT_PPS_REJECT, 1);
                return;
            }
            o1b_sleep_ms(ext, 150U);

            /* Match mca_quick_charge_tune_vbus: clear VBUS_ERRORHI(b3) / VBUS_ERRORLO(b4) in reg 0x0A before CHG_EN=1 */
            for (tune_i = 0U; tune_i < 6U; tune_i++) {
                uint8_t r0a = 0U;
                uint32_t step = (ratio == 4U) ? 200U : 100U;
                if (o1batt_i2c_read_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_CONV_STAT, &r0a) != O1BATT_I2C_OK) break;
                if ((r0a & 0x08U) != 0U) {
                    init_mv = (init_mv > apdo.min_mv + step) ? (init_mv - step) : apdo.min_mv;
                } else if ((r0a & 0x10U) != 0U) {
                    init_mv = (init_mv + step <= apdo.max_mv) ? (init_mv + step) : apdo.max_mv;
                } else {
                    break;
                }
                init_mv = (init_mv / 20U) * 20U;
                if (!o1b_cp_send_pps_request(ext, apdo.obj_pos, init_mv, init_ma)) {
                    o1b_cp_teardown(ext, O1BATT_CP_EXIT_PPS_REJECT, 1);
                    return;
                }
                o1b_sleep_ms(ext, 100U);
            }
        }

        /* Enable Master SC8585 CHG_EN=1 via gated helper */
        if (o1batt_sc8585_set_chg_en_gated(&ext->bus_i2c20, SC8585_MASTER_ADDR, 1, 1, &ext->diag.forbidden_reg_blocked) != O1BATT_I2C_OK) {
            o1b_cp_teardown(ext, O1BATT_CP_EXIT_I2C_ERR, 1);
            return;
        }
        o1b_sleep_ms(ext, 100U);
        o1b_cp_refresh_telemetry(ext, 0);
        ext->cp.state = O1BATT_CP_STATE_RAMP;
        ext->cp_low_ibus_ticks  = 0U;
        ext->cp_keepalive_ticks = 0U;
        ext->pd_state.flags |= O1BATT_PD_FLAG_CP_ACTIVE;
        o1b_log_cp_event("start", &ext->cp, vbat_mv, ibat_ma);
        return;
    }

    /* 3. Active states (RAMP / CC / CV): Re-enable hardware BUS_UCP once soft-start current >= 600mA */
    if (ext->cp.master_ibus_ma >= 600U) {
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c20, SC8585_MASTER_ADDR, SC8585_REG_BUS_UCP, SC8585_BUS_UCP_EN_VAL, &ext->diag.forbidden_reg_blocked);
    }
    if (ext->cp.slave_chg_en && ext->cp.slave_ibus_ma >= 600U) {
        (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_BUS_UCP, SC8585_BUS_UCP_EN_VAL, &ext->diag.forbidden_reg_blocked);
    }

    /* Engage Slave SC8585 @ 0x6F for dual-pump current sharing (4:1 >= 1.2A, 2:1 >= 1.8A) */
    {
        uint32_t slave_th = (ext->cp.active_ratio == 4U) ? 1200U : O1BATT_CP_SLAVE_IBUS_TH_MA;
        if (ext->cp.slave_present && ext->va_i2c9 && !ext->cp.slave_chg_en &&
            ext->cp.master_ibus_ma >= slave_th) {
            (void)o1batt_sc8585_safe_write_addr_u8(&ext->bus_i2c9, SC8585_SLAVE_ADDR, SC8585_REG_BUS_UCP, SC8585_BUS_UCP_DIS_VAL, &ext->diag.forbidden_reg_blocked);
            (void)o1batt_sc8585_set_chg_en_gated(&ext->bus_i2c9, SC8585_SLAVE_ADDR, 1, 1, &ext->diag.forbidden_reg_blocked);
            o1b_cp_refresh_telemetry(ext, 0);
        }
    }

    /* Closed-loop PPS regulation step + smooth thermal derating + mandatory PD 3.0 PPS keep-alive (< 10s) */
    {
        uint32_t total_ibus = ext->cp.master_ibus_ma + (ext->cp.slave_chg_en ? ext->cp.slave_ibus_ma : 0U);
        uint32_t ibus_cap   = ext->cp.max_ibus_cap_ma ? ext->cp.max_ibus_cap_ma
                              : ((ext->cp.active_ratio == 4U) ? O1BATT_CP_MAX_IBUS_MA : O1BATT_CP_DEFAULT_2TO1_IBUS_MA);
        uint32_t ibat_cap   = ext->cp.max_ibat_cap_ma ? ext->cp.max_ibat_cap_ma
                              : ((ext->cp.active_ratio == 4U) ? O1BATT_CP_MAX_IBAT_4TO1_MA : O1BATT_CP_MAX_IBAT_2TO1_MA);
        uint32_t next_mv = ext->cp.pps_req_mv;
        uint32_t next_ma = ext->cp.pps_req_ma;

        if (ibus_derate_pct < 100U) {
            ibus_cap = (ibus_cap * ibus_derate_pct) / 100U;
            ibat_cap = (ibat_cap * ibus_derate_pct) / 100U;
            if (ibus_cap < 1500U) ibus_cap = 1500U;
            if (ibat_cap < 4000U) ibat_cap = 4000U;
        }

        if (!o1batt_cp_compute_pps_step(
                ext->cp.active_ratio, vbat_mv, ibat_ma, total_ibus,
                ext->cp.apdo_min_mv, ext->cp.apdo_max_mv, ext->cp.apdo_max_ma,
                ibus_cap, ibat_cap, ext->cp.pps_req_mv, &next_mv, &next_ma
            )) {
            o1b_cp_teardown(ext, O1BATT_CP_EXIT_VBAT_FULL, 1);
            return;
        }

        /* Never step voltage UP if SC8585 Master reg 0x0A reports VBUS_ERRORHI (bit 3) */
        if ((ext->cp.master_fault & 0x08U) != 0U && next_mv >= ext->cp.pps_req_mv) {
            uint32_t dec = (ext->cp.active_ratio == 4U) ? 100U : 60U;
            next_mv = (ext->cp.pps_req_mv > ext->cp.apdo_min_mv + dec) ? (ext->cp.pps_req_mv - dec) : ext->cp.apdo_min_mv;
            next_mv = (next_mv / 20U) * 20U;
        }

        /* Update state label */
        if (vbat_mv >= O1BATT_CP_VBAT_CV_START_MV) {
            ext->cp.state = O1BATT_CP_STATE_CV;
        } else if (total_ibus >= 1500U) {
            ext->cp.state = O1BATT_CP_STATE_CC;
        } else {
            ext->cp.state = O1BATT_CP_STATE_RAMP;
        }

        /* Always send PPS REQUEST if setpoint changed OR every ~3s (3 ticks at 1s cadence) for keep-alive */
        ext->cp_keepalive_ticks++;
        if (next_mv != ext->cp.pps_req_mv || next_ma != ext->cp.pps_req_ma || ext->cp_keepalive_ticks >= 3U) {
            ext->cp_keepalive_ticks = 0U;
            if (!o1b_cp_send_pps_request(ext, ext->cp.apdo_pos, next_mv, next_ma)) {
                o1b_cp_teardown(ext, O1BATT_CP_EXIT_PPS_REJECT, 1);
                return;
            }
        }

        /* If total IBUS stays < 250mA for 15 consecutive ticks in CV, taper is complete -> hand back to Buck */
        if (ext->cp.state == O1BATT_CP_STATE_CV && total_ibus < 250U) {
            ext->cp_low_ibus_ticks++;
            if (ext->cp_low_ibus_ticks >= 15U) {
                o1b_cp_teardown(ext, O1BATT_CP_EXIT_IBUS_LOW, 1);
                return;
            }
        } else {
            ext->cp_low_ibus_ticks = 0U;
        }

        if ((ext->cp.pps_keepalive_cnt % 3U) == 0U) {
            o1b_log_cp_event("run", &ext->cp, vbat_mv, ibat_ma);
        }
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
    if (ext->va_gpio4)     { MmUnmapIoSpace(ext->va_gpio4,     0x80U);   ext->va_gpio4     = NULL; }
    if (ext->va_gpio3)     { MmUnmapIoSpace(ext->va_gpio3,     0x80U);   ext->va_gpio3     = NULL; }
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
    ext->va_gpio3     = MmMapIoSpace(O1_GPIO3_PA,     0x80U,   0);
    ext->va_gpio4     = MmMapIoSpace(O1_GPIO4_PA,     0x80U,   0);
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
    if (ext->board_id != O1BATT_BOARD_JINGHU && ext->va_i2c9) {
        o1b_configure_ns_pinmux_i2c9(ext);
        (void)o1batt_i2c_ensure_clocks(&ext->bus_i2c9);
    }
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
    O1BATT_DEV_EXT *ext, const O1BATT_POLICY_RESULT *pol, uint32_t vbus_mv, uint32_t *hw_rc_out
) {
    int rc = 0, rc2 = 0, rc3 = 0;
    uint32_t eff_icl = pol->icl_ma;
    /* Only raise VINDPM to 8.2V when LIVE VBUS_ADC actually measures >= 7.5V (never choke 5V!) */
    uint32_t use_9v  = (vbus_mv >= 7500U) ? 1U : 0U;
    uint8_t  vindpm_idx = o1batt_sc6601_encode_vindpm_idx(use_9v ? 8200U : 4600U);
    uint8_t  icl_code, ichg_code, en_bit;

    if (ext->pd_state.contract_ma >= 500U && ext->pd_state.contract_ma < eff_icl) {
        eff_icl = ext->pd_state.contract_ma;
    }
    icl_code  = o1batt_sc6601_encode_icl(eff_icl);
    ichg_code = o1batt_sc6601_encode_ichg(pol->ichg_ma);
    en_bit    = pol->chg_en ? 1U : 0U;

    /* Disable ICO (0x35[6]=0) & match VINDPM (0x33[4:0]) to 8.2V (9V PD) or 4.6V (5V) */
    (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_ICO_CTRL, 0x40U, 0x00U,      &ext->diag.forbidden_reg_blocked);
    (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_VINDPM,   0x1FU, vindpm_idx, &ext->diag.forbidden_reg_blocked);
    rc  = o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_IINDPM,   0x3FU, icl_code,   &ext->diag.forbidden_reg_blocked);
    rc2 = o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_ICHG,     0x7FU, ichg_code,  &ext->diag.forbidden_reg_blocked);
    rc3 = o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_CHG_CTRL, 0x01U, en_bit,     &ext->diag.forbidden_reg_blocked);
    /* Kick SC6601A 40s watchdog timer (0x07 bit3) so ICL/ICHG stays raised while charging */
    (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_WD_CTRL,  0x08U, 0x08U,      &ext->diag.forbidden_reg_blocked);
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

    (void)KeWaitForSingleObject(&ext->poll_lock, 0, 0, 0, NULL);

    uint32_t cp_was_active = (ext->cp.state != O1BATT_CP_STATE_OFF) ? 1U : 0U;

    /* 1. Read primary bq27z561 on I2C20 (1x quick retry on transient clock-stretch / bus contention) */
    if (o1batt_fg_read_sample(&ext->bus_i2c20, O1BATT_TOPO_AUTO, &fg_m) != O1BATT_I2C_OK) {
        KeStallExecutionProcessor(2000U);
        (void)o1batt_fg_read_sample(&ext->bus_i2c20, O1BATT_TOPO_AUTO, &fg_m);
    }

    /* 2. Skip unused I2C9 slave probe on jinghu (2S single bq27z561 on I2C20 only) */
    if (ext->board_id != O1BATT_BOARD_JINGHU) {
        if (!ext->i2c9_fg_probed && ext->va_i2c9) {
            ext->i2c9_fg_probed = 1U;
            if (o1batt_i2c_ensure_clocks(&ext->bus_i2c9) == O1BATT_I2C_OK &&
                o1batt_fg_read_sample(&ext->bus_i2c9, O1BATT_TOPO_DUAL_PARALLEL, &fg_s) == O1BATT_I2C_OK) {
                ext->i2c9_fg_present = 1U;
            }
        } else if (ext->i2c9_fg_present) {
            if (o1batt_fg_read_sample(&ext->bus_i2c9, O1BATT_TOPO_DUAL_PARALLEL, &fg_s) != O1BATT_I2C_OK) {
                KeStallExecutionProcessor(2000U);
                (void)o1batt_fg_read_sample(&ext->bus_i2c9, O1BATT_TOPO_DUAL_PARALLEL, &fg_s);
            }
        }
    }

    /* Hold last valid FG snapshot for up to 3 consecutive double-miss polls so a transient bus hiccup
     * (e.g. during 100W fast charge with VBAT_PMIC=4.4V) never snaps to the VBAT fallback SoC curve. */
    if (!fg_m.valid && !fg_s.valid) {
        if ((ext->fg_master.valid || ext->fg_slave.valid) && ext->fg_miss_streak < 3U) {
            ext->fg_miss_streak++;
            fg_m = ext->fg_master;
            fg_s = ext->fg_slave;
        }
    } else {
        ext->fg_miss_streak = 0U;
    }

    /* 3. Read SC6601A @ 0x61 + SC6601A_PD @ 0x62 under O1I2c6Sync */
    uint32_t otg_sourcing = 0U;
    {
        int need_reread_sc = 0;
        int need_ovpgate   = 0;

        if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
            uint32_t otg_en_bit = (ext->board_id == O1BATT_BOARD_DIJUN)
                                  ? O1_GPIO7_BIT_OTG_EN_DIJUN : O1_GPIO7_BIT_OTG_EN_JINGHU;
            uint32_t otg_gpio_pre = (o1b_gpio_get_bit(ext->va_gpio6, O1_GPIO6_BIT_OTG_BOOST_EN) ||
                                     o1b_gpio_get_bit(ext->va_gpio7, otg_en_bit)) ? 1U : 0U;
            uint32_t otg_pre = o1batt_is_otg_sourcing(&ext->pd_state, otg_gpio_pre);

            (void)o1batt_sc6601_read_sample(&ext->bus_i2c6, &sc);

            if (ext->pd_active_control) {
                uint32_t fg_soc_cur  = fg_m.valid ? fg_m.soc_pct : (fg_s.valid ? fg_s.soc_pct : 50U);
                uint32_t fg_temp_cur = (fg_m.valid && fg_s.valid)
                                       ? ((fg_m.temp_dk >= fg_s.temp_dk) ? fg_m.temp_dk : fg_s.temp_dk)
                                       : (fg_m.valid ? fg_m.temp_dk : (fg_s.valid ? fg_s.temp_dk : 2982U));
                (void)o1batt_pd_step(
                    &ext->bus_i2c6,
                    &ext->pd_state,
                    sc.valid ? sc.vbus_mv : 0U,
                    fg_soc_cur,
                    fg_temp_cur,
                    o1b_otg_gpio_cb,
                    ext
                );
            } else {
                /* Strict Read-Only TCPC telemetry: NEVER writes SC6601A_PD @ 0x62 */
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

            {
                uint32_t otg_gpio_high = (o1b_gpio_get_bit(ext->va_gpio6, O1_GPIO6_BIT_OTG_BOOST_EN) ||
                                          o1b_gpio_get_bit(ext->va_gpio7, otg_en_bit)) ? 1U : 0U;
                uint32_t otg_now = o1batt_is_otg_sourcing(&ext->pd_state, otg_gpio_high);
                int32_t  fg_pack_ma = (fg_m.valid && fg_s.valid) ? ((int32_t)fg_m.current_ma + (int32_t)fg_s.current_ma)
                                      : (fg_m.valid ? ((ext->board_id == O1BATT_BOARD_VIOLIN) ? (int32_t)fg_m.current_ma * 2 : (int32_t)fg_m.current_ma)
                                                    : (fg_s.valid ? ((ext->board_id == O1BATT_BOARD_VIOLIN) ? (int32_t)fg_s.current_ma * 2 : (int32_t)fg_s.current_ma) : 0));
                uint32_t otg_prev = (otg_pre || ext->otg_was_sourcing) ? 1U : 0U;
                uint32_t ext_rp_present = ((ext->pd_state.last_cc_status & 0x10U) != 0U) ? 1U : 0U;
                if (otg_now) {
                    /* Keep SC6601A buck isolated (CHG_EN=0, VAC_PD=0) while 5V OTG boost is active
                     * so SC6601A never sinks ~1.2A out of our own 5V VBUS rail (prevents 4.51V brownout!) */
                    if (sc.valid && (((sc.reg_chg_ctrl & 0x01U) != 0U) || ((sc.reg_hk_ctrl2 & 0x20U) != 0U))) {
                        (void)o1batt_sc6601_set_otg_buck_isolate(&ext->bus_i2c6, 1, 0, &ext->diag.forbidden_reg_blocked);
                        need_reread_sc = 1;
                    }
                } else if (otg_prev) {
                    /* OTG boost just turned off: restore SC6601A CHG_EN=1 (and VAC_PD=1 if no charger Rp) */
                    (void)o1batt_sc6601_set_otg_buck_isolate(&ext->bus_i2c6, 0, !ext_rp_present, &ext->diag.forbidden_reg_blocked);
                }
                otg_sourcing = o1batt_eval_otg_effective(
                    otg_now,
                    otg_prev,
                    ext->pd_state.last_cc_status,
                    sc.valid ? sc.vbus_mv : 0U,
                    fg_pack_ma,
                    &ext->otg_detach_cooldown
                );
                ext->otg_was_sourcing = otg_now;

                uint32_t tcpc_sink_or_vbus = (!otg_sourcing &&
                                              (((ext->pd_state.last_cc_status & 0x10U) != 0U) ||
                                               ((ext->pd_state.last_pwr_status & 0x04U) != 0U))) ? 1U : 0U;
                uint32_t charger_present   = (!otg_sourcing && sc.valid &&
                                              (((sc.hk_stat & 0x03U) == 0x03U) ||
                                               ((sc.chg_stat0 & 0x01U) != 0U) ||
                                               tcpc_sink_or_vbus)) ? 1U : 0U;

                /* One-shot UEFI OTG GPIO teardown whenever external VBUS or charger Rp is seen (never when sourcing OTG!) */
                if (tcpc_sink_or_vbus && !ext->uefi_otg_cleared) {
                    o1b_otg_gpio_cb(ext, ext->board_id, 0);
                    ext->uefi_otg_cleared   = 1U;
                    ext->pd_state.reserved0 = 1U;
                    ext->pd_state.otg_boost_on = 0U;
                    ext->pd_state.flags &= ~O1BATT_PD_FLAG_OTG_BOOST_ON;
                }

                /* If charger present and SC6601A ADC_EN (0x0F[7]) is 0, enable ADC (0x10=0x02, 0x0F=0x80) */
                if (charger_present && ((sc.reg_adc_ctrl & 0x80U) == 0U)) {
                    (void)o1batt_sc6601_safe_update_bits(
                        &ext->bus_i2c6, SC6601A_REG_ADC_FN_DIS, 0xFFU, 0x02U, &ext->diag.forbidden_reg_blocked
                    );
                    (void)o1batt_sc6601_safe_update_bits(
                        &ext->bus_i2c6, SC6601A_REG_ADC_CTRL, 0xA0U, 0x80U, &ext->diag.forbidden_reg_blocked
                    );
                    need_reread_sc = 1;
                }

                /* On violin: ONLY when CP is OFF, if TCPC sees charger/VBUS but SC6601A VBUS_GD==0 or VBUS<3800mV,
                 * clear VAC_PD (0x08[5]=0) and wake/enable SC8585 Master OVPGATE (CHG_EN=0!) */
                if (ext->board_id == O1BATT_BOARD_VIOLIN && ext->cp.state == O1BATT_CP_STATE_OFF &&
                    tcpc_sink_or_vbus && sc.valid &&
                    (((sc.chg_stat0 & 0x01U) == 0U) || (sc.vbus_mv < 3800U))) {
                    if ((sc.reg_hk_ctrl2 & 0x20U) != 0U) {
                        (void)o1batt_sc6601_safe_update_bits(
                            &ext->bus_i2c6, SC6601A_REG_HK_CTRL2, 0x20U, 0x00U, &ext->diag.forbidden_reg_blocked
                        );
                        need_reread_sc = 1;
                    }
                    need_ovpgate = 1;
                }
            }

            o1b_unlock_sync_event(ext->ev_i2c6_sync);
        }

        /* Violin SC8585 Master @ I2C20:0x6E OVPGATE recovery / 9V PD Sink negotiation (outside I2C6 lock!)
         * CRITICAL: NEVER call o1b_violin_ensure_sc8585_ovp14_and_gate() while CP is active, or it will
         * overwrite 4:1 22V OVP / MODE / CHG_EN! */
        if (ext->board_id == O1BATT_BOARD_VIOLIN) {
            uint32_t sink_ready = (((ext->pd_state.last_cc_status & 0x10U) != 0U) &&
                                   ((ext->pd_state.last_pwr_status & 0x04U) != 0U)) ? 1U : 0U;
            uint32_t detached   = (((ext->pd_state.flags & O1BATT_PD_FLAG_ATTACHED) == 0U) &&
                                   ((ext->pd_state.last_pwr_status & 0x04U) == 0U)) ? 1U : 0U;

            if (detached) {
                if (ext->cp.state != O1BATT_CP_STATE_OFF) {
                    o1b_cp_teardown(ext, O1BATT_CP_EXIT_DETACHED, 0);
                }
                /* Clear per-plug-in CP fault/hysteresis latches; restore AUTO unless user explicitly forced OFF */
                ext->cp_fault_count          = 0U;
                ext->cp_fault_lockout        = 0U;
                ext->cp_cooldown_ticks       = 0U;
                ext->cp_prefer_2to1_fallback = 0U;
                ext->cp_vbat_latched_full    = 0U;
                ext->cp_thermal_latched      = 0U;
                if (!ext->cp_user_disabled) {
                    ext->cp.req_mode        = O1BATT_CP_REQ_AUTO;
                    ext->cp.max_ibus_cap_ma = 0U;
                    ext->cp.max_ibat_cap_ma = 0U;
                }
                if (ext->pd_negotiation_attempted || ext->ovp14_verified || ext->mipps_attempted || ext->mipps_attempts) {
                    ext->pd_negotiation_attempted = 0U;
                    ext->ovp14_verified           = 0U;
                    ext->mipps_attempted          = 0U;
                    ext->mipps_attempts           = 0U;
                    ext->pd_state.msg_id          = 0U; /* Fresh attach MUST start at PD msg_id=0! */
                    ext->pd_state.data_role       = O1BATT_PD_DR_UFP;
                    ext->pd_state.power_role      = O1BATT_PD_PR_SINK;
                    ext->pd_state.spec_rev        = 2U;
                    ext->pd_state.flags &= ~(O1BATT_PD_FLAG_OVP14_VERIFIED | O1BATT_PD_FLAG_PD3_REV | O1BATT_PD_FLAG_MIPPS_VERIFIED | O1BATT_PD_FLAG_CONTRACT_ACTIVE | O1BATT_PD_FLAG_DR_SWAP_DONE);
                    o1b_memzero(&ext->mipps, sizeof(ext->mipps));
                    if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
                        (void)o1batt_sc6601_safe_update_bits(
                            &ext->bus_i2c6, SC6601A_REG_VINDPM, 0x1FU,
                            o1batt_sc6601_encode_vindpm_idx(4600U), &ext->diag.forbidden_reg_blocked
                        );
                        o1b_unlock_sync_event(ext->ev_i2c6_sync);
                    }
                }
            } else if (ext->cp.state == O1BATT_CP_STATE_OFF && ext->started && sink_ready && ext->pd_negotiation_attempted < 3U) {
                if (o1b_violin_negotiate_pd_sink(ext)) {
                    need_reread_sc = 1;
                }
            } else if (ext->cp.state == O1BATT_CP_STATE_OFF && ext->started && sink_ready &&
                       (ext->pd_state.flags & O1BATT_PD_FLAG_CONTRACT_ACTIVE) != 0U &&
                       ext->mipps_attempted == 0U) {
                /* Automatic MIPPS auth with up to 3 retries on transient DR_SWAP/DISCOVER_ID settle */
                ext->mipps_attempts++;
                if (ext->mipps_attempts == 1U) o1b_sleep_ms(ext, 250U);
                if (o1b_violin_run_mipps_auth(ext) ||
                    ext->mipps.auth_state == MIPPS_AUTH_NOT_XIAOMI ||
                    ext->mipps_attempts >= 3U) {
                    ext->mipps_attempted = 1U;
                }
            } else if (ext->cp.state == O1BATT_CP_STATE_OFF && need_ovpgate) {
                if (o1b_violin_ensure_sc8585_ovp14_and_gate(ext, 1)) {
                    need_reread_sc = 1;
                }
            } else if (ext->cp.state == O1BATT_CP_STATE_OFF &&
                       (ext->sc8585_awake || ((ext->pd_state.last_pwr_status & 0x04U) != 0U) || (sc.valid && sc.online))) {
                (void)o1b_violin_ensure_sc8585_ovp14_and_gate(ext, 0);
            }
        }

        if (need_reread_sc) {
            o1b_sleep_ms(ext, 25U);
            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
                (void)o1batt_sc6601_read_sample(&ext->bus_i2c6, &sc);
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            }
        }

        /* Evaluate JEITA thermal safety; apply allowlisted VINDPM/ICL/ICHG/CHG_EN/WD_RST while external VBUS is online */
        {
            uint32_t batt_tdk_cur = (fg_m.valid && fg_s.valid)
                                    ? ((fg_m.temp_dk >= fg_s.temp_dk) ? fg_m.temp_dk : fg_s.temp_dk)
                                    : (fg_m.valid ? fg_m.temp_dk : (fg_s.valid ? fg_s.temp_dk : 2982U));
            o1batt_compute_safe_charge_policy(
                ext->charge_profile,
                ext->custom_icl_ma,
                ext->custom_ichg_ma,
                batt_tdk_cur,
                sc.valid ? sc.die_temp_c : 30,
                &pol
            );

            /* Step Dual SC8585 Charge Pump + PPS Closed-Loop Engine on violin (when requested & MIPPS/PD3 settled) */
            if (ext->board_id == O1BATT_BOARD_VIOLIN && ext->started && ext->mipps_attempted != 0U) {
                uint32_t sink_ok = (((ext->pd_state.last_cc_status & 0x10U) != 0U) &&
                                    ((ext->pd_state.last_pwr_status & 0x04U) != 0U)) ? 1U : 0U;
                uint32_t pack_mv = (fg_m.valid && fg_s.valid) ? (((uint32_t)fg_m.voltage_mv + (uint32_t)fg_s.voltage_mv) / 2U)
                                   : (fg_m.valid ? (uint32_t)fg_m.voltage_mv : (fg_s.valid ? (uint32_t)fg_s.voltage_mv : 0U));
                int32_t  pack_ma = (fg_m.valid && fg_s.valid) ? ((int32_t)fg_m.current_ma + (int32_t)fg_s.current_ma)
                                   : (fg_m.valid ? ((int32_t)fg_m.current_ma * 2) : (fg_s.valid ? ((int32_t)fg_s.current_ma * 2) : 0));
                o1b_cp_step(ext, pack_mv, pack_ma, batt_tdk_cur, pol.jeita_zone, sc.valid ? sc.die_temp_c : 30, (int)sink_ok);
            }
        }

        if (sc.valid && sc.online && !otg_sourcing && ext->hw_policy_active) {
            if (ext->cp.state == O1BATT_CP_STATE_OFF) {
                if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
                    o1b_apply_hw_policy_locked_i2c6(ext, &pol, sc.vbus_mv, NULL);
                    o1b_unlock_sync_event(ext->ev_i2c6_sync);
                }
            } else {
                /* While CP is active, only kick SC6601A WD_RST (do NOT re-enable Buck CHG_EN!) */
                if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1500U, &ext->diag.i2c6_lock_timeouts)) {
                    (void)o1batt_sc6601_safe_update_bits(&ext->bus_i2c6, SC6601A_REG_WD_CTRL, 0x08U, 0x08U, &ext->diag.forbidden_reg_blocked);
                    o1b_unlock_sync_event(ext->ev_i2c6_sync);
                }
            }
        } else if (!ext->hw_policy_active) {
            pol.clamp_flags |= O1BATT_CLAMP_READONLY_GUARD;
        }
    }

    /* 4. SPMI Ch1 CHG_DET fallback ONLY on dijun when SC6601A unavailable (avoids boot SPMI contention) */
    if (!sc.valid && ext->board_id == O1BATT_BOARD_DIJUN) {
        (void)o1b_read_spmi_chg_det(ext, &pmic_chg);
    }

    /* 5. Combine all sources into unified status & update cached state under mutex.
     * Keep cp_active=1 while CP is running OR on the single teardown poll when returning to Buck
     * (non-detach) so PowerState stays steady ON_LINE|CHARGING with zero taskbar flicker. */
    {
        uint32_t cp_active = (!otg_sourcing &&
                              (ext->cp.state != O1BATT_CP_STATE_OFF ||
                               (cp_was_active && ext->cp.exit_reason != O1BATT_CP_EXIT_DETACHED &&
                                ((ext->pd_state.last_pwr_status & 0x04U) != 0U)))) ? 1U : 0U;
        o1batt_combine_telemetry_v3(
            ext->board_id, ext->configured_topo, &fg_m, &fg_s, &sc, pmic_chg, otg_sourcing, cp_active, &new_st
        );
    }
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
    ext->diag.sc_reg_hk_ctrl2  = sc.reg_hk_ctrl2;
    ext->diag.sc_reg_ovp       = sc.reg_ovp;
    ext->diag.sc_reg_vindpm    = sc.reg_vindpm;
    ext->diag.sc_chg_fault     = sc.chg_fault;
    ext->diag.sc8585_dev_id    = ext->sc8585_dev_id;
    ext->diag.sc8585_usb_ovp   = ext->sc8585_usb_ovp;
    ext->diag.sc8585_bus_out_ovp = ext->sc8585_bus_out_ovp;
    ext->diag.sc8585_ctrl1     = ext->sc8585_ctrl1;
    ext->diag.sc8585_ovpgate_stat = ext->sc8585_ovpgate_stat;
    ext->diag.ovp14_verified   = ext->ovp14_verified;
    {
        uint16_t gb = 0U;
        if (o1b_gpio_get_bit(ext->va_gpio6, O1_GPIO6_BIT_OTG_BOOST_EN))  gb |= (1U << 0);
        if (o1b_gpio_get_bit(ext->va_gpio6, O1_GPIO6_BIT_VBUSP))         gb |= (1U << 1);
        if (o1b_gpio_get_bit(ext->va_gpio7,
            (ext->board_id == O1BATT_BOARD_DIJUN) ? O1_GPIO7_BIT_OTG_EN_DIJUN : O1_GPIO7_BIT_OTG_EN_JINGHU)) gb |= (1U << 2);
        if (o1b_gpio_get_bit(ext->va_gpio3, O1_GPIO3_BIT_SC8585_NLPM))   gb |= (1U << 3);
        if (o1b_gpio_get_bit(ext->va_gpio4, O1_GPIO4_BIT_SC8585_SL_NLPM)) gb |= (1U << 4);
        ext->diag.gpio_raw_bits = gb;
    }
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

    (void)KeReleaseMutex(&ext->poll_lock, 0);

    /* Notify battc.sys outside state_lock & poll_lock to prevent lock inversion */
    if (notify_now && cls_data) {
        (void)BatteryClassStatusNotify(cls_data);
    }
}

static void o1b_log_pd_cp_rx(uint16_t alert, uint16_t hdr, uint8_t ndo, uint32_t v0) {
    char buf[160];
    size_t p = 0U;
    p += o1b_fmt_str(buf + p, "[o1batt] pd_cp_rx al=0x");
    p += o1b_fmt_hex8(buf + p, (uint8_t)((alert >> 8) & 0xFFU));
    p += o1b_fmt_hex8(buf + p, (uint8_t)(alert & 0xFFU));
    p += o1b_fmt_str(buf + p, " hdr=0x");
    p += o1b_fmt_hex8(buf + p, (uint8_t)((hdr >> 8) & 0xFFU));
    p += o1b_fmt_hex8(buf + p, (uint8_t)(hdr & 0xFFU));
    p += o1b_fmt_str(buf + p, " ndo="); p += o1b_fmt_u32(buf + p, ndo);
    p += o1b_fmt_str(buf + p, " v0=0x"); p += o1b_fmt_hex32(buf + p, v0);
    buf[p++] = 0x0DU; buf[p++] = 0x0AU;
    o1b_log_line(buf, p);
}

static void o1b_worker_thread(PVOID ctx) {
    O1BATT_DEV_EXT *ext = (O1BATT_DEV_EXT *)ctx;
    LARGE_INTEGER period_normal, period_cp_rx, period_fast;
    uint32_t fast_ticks = 0U;
    uint32_t cp_rx_ticks = 0U;

    period_normal.QuadPart = -30000000LL; /* 3.0s normal steady-state poll */
    period_cp_rx.QuadPart  =  -200000LL;  /* 20ms fast PD RX responder during active CP (meets 30ms tSenderResponse) */
    period_fast.QuadPart   =  -500000LL;  /* 50ms fast attach/PD-RX poll when unplugged or negotiating */

    for (;;) {
        int fast_mode = (ext->board_id == O1BATT_BOARD_VIOLIN &&
                         ext->pd_active_control &&
                         ext->started &&
                         ((ext->pd_state.flags & O1BATT_PD_FLAG_CONTRACT_ACTIVE) == 0U ||
                          ext->mipps_attempted == 0U)) ? 1 : 0;
        int cp_mode   = (!fast_mode && ext->cp.state != O1BATT_CP_STATE_OFF) ? 1 : 0;
        LARGE_INTEGER *wait_p = fast_mode ? &period_fast : (cp_mode ? &period_cp_rx : &period_normal);
        NTSTATUS st = KeWaitForSingleObject(
            &ext->stop_event, 0, 0, 0, wait_p
        );
        if (st == STATUS_SUCCESS) break; /* Stop signaled */

        if (fast_mode) {
            int trigger_now = 0;
            fast_ticks++;
            cp_rx_ticks = 0U;
            /* Lightweight 50ms TCPC check: wake full poll immediately on VBUS present or PD RX! */
            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 200U, &ext->diag.i2c6_lock_timeouts)) {
                uint8_t pwr = 0U, cc = 0U;
                uint16_t al = 0U;
                (void)o1batt_i2c_read_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_PWR_STATUS, &pwr);
                (void)o1batt_i2c_read_u8(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_CC_STATUS,  &cc);
                (void)o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT,    &al);
                if (((pwr & 0x04U) != 0U && (cc & 0x10U) != 0U) || (al & (TCPC_ALERT_RX_STATUS | TCPC_ALERT_RX_HARD_RESET)) != 0U) {
                    trigger_now = 1;
                }
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            }
            if (trigger_now || fast_ticks >= 60U) {
                fast_ticks = 0U;
                o1b_poll_hardware(ext);
            }
        } else if (cp_mode) {
            int hard_reset_seen = 0;
            fast_ticks = 0U;
            cp_rx_ticks++;
            /* Service any unsolicited PD 3.0 message from charger within 20ms (< 30ms tSenderResponse) */
            if (o1b_lock_sync_event(ext->ev_i2c6_sync, 100U, &ext->diag.i2c6_lock_timeouts)) {
                uint16_t al = 0U;
                if (o1batt_i2c_read_le16(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, &al) == O1BATT_I2C_OK) {
                    if ((al & TCPC_ALERT_RX_HARD_RESET) != 0U) {
                        uint8_t clr[2] = { (uint8_t)(TCPC_ALERT_RX_HARD_RESET & 0xFFU), 0U };
                        (void)o1batt_i2c_write_block(&ext->bus_i2c6, SC6601A_PD_ADDR, TCPC_REG_ALERT, clr, 2U);
                        ext->pd_state.msg_id = 0U;
                        ext->pd_state.data_role = O1BATT_PD_DR_UFP;
                        ext->pd_state.flags &= ~(O1BATT_PD_FLAG_CONTRACT_ACTIVE | O1BATT_PD_FLAG_PPS_ACTIVE | O1BATT_PD_FLAG_DR_SWAP_DONE);
                        ext->pd_negotiation_attempted = 0U;
                        ext->mipps_attempted = 0U;
                        ext->mipps_attempts  = 0U;
                        o1b_log_pd_cp_rx(al, 0U, 0U, 0U);
                        hard_reset_seen = 1;
                    } else if ((al & TCPC_ALERT_RX_STATUS) != 0U) {
                        uint16_t hdr = 0U;
                        uint32_t vdos[7];
                        uint8_t  ndo = 0U;
                        vdos[0] = 0U;
                        if (o1batt_pd_read_rx_msg(&ext->bus_i2c6, &hdr, vdos, &ndo) == O1BATT_I2C_OK) {
                            uint8_t mtype = (uint8_t)(hdr & 0x1FU);
                            o1b_log_pd_cp_rx(al, hdr, ndo, vdos[0]);
                            if (ndo == 0U && mtype == PD_CTRL_GET_SINK_CAP) {
                                uint32_t snk_pdo = 0x0A01912CU;
                                (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_DATA_SINK_CAP, &snk_pdo, 1U);
                            } else if (ndo == 0U && mtype == PD_CTRL_SOFT_RESET) {
                                ext->pd_state.msg_id = 0U;
                                (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_CTRL_ACCEPT, NULL, 0U);
                            } else if (ndo == 0U && mtype == PD_CTRL_DR_SWAP) {
                                (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_CTRL_REJECT, NULL, 0U);
                            } else if (ndo == 0U && mtype != PD_CTRL_GOODCRC && mtype != PD_CTRL_PING &&
                                       mtype != PD_CTRL_ACCEPT && mtype != PD_CTRL_PS_RDY &&
                                       mtype != PD_CTRL_REJECT && mtype != PD_CTRL_NOT_SUPPORTED) {
                                (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_CTRL_NOT_SUPPORTED, NULL, 0U);
                            }
                        }
                    }
                }
                o1b_unlock_sync_event(ext->ev_i2c6_sync);
            }
            if (hard_reset_seen || cp_rx_ticks >= 50U) {
                cp_rx_ticks = 0U;
                o1b_poll_hardware(ext);
            }
        } else {
            fast_ticks = 0U;
            cp_rx_ticks = 0U;
            o1b_poll_hardware(ext);
        }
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
                    o1b_apply_hw_policy_locked_i2c6(ext, &pol, ext->status.vbus_mv, &hw_rc);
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
                ext->pd_negotiation_attempted = 0U;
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

    case IOCTL_O1BATT_RUN_MIPPS_AUTH:
        if (out_len < sizeof(O1BATT_MIPPS_INFO) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            if (ext->started && ext->board_id == O1BATT_BOARD_VIOLIN) {
                (void)KeWaitForSingleObject(&ext->poll_lock, 0, 0, 0, NULL);
                ext->mipps_attempted = 1U;
                (void)o1b_violin_run_mipps_auth(ext);
                (void)KeReleaseMutex(&ext->poll_lock, 0);
            }
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            ext->mipps.abi_version = O1BATT_ABI_VERSION;
            o1b_memcpy(sys_buf, &ext->mipps, sizeof(O1BATT_MIPPS_INFO));
            (void)KeReleaseMutex(&ext->state_lock, 0);
            info = sizeof(O1BATT_MIPPS_INFO);
            st   = STATUS_SUCCESS;
        }
        break;

    case IOCTL_O1BATT_GET_MIPPS:
        if (out_len < sizeof(O1BATT_MIPPS_INFO) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            ext->mipps.abi_version = O1BATT_ABI_VERSION;
            o1b_memcpy(sys_buf, &ext->mipps, sizeof(O1BATT_MIPPS_INFO));
            (void)KeReleaseMutex(&ext->state_lock, 0);
            info = sizeof(O1BATT_MIPPS_INFO);
            st   = STATUS_SUCCESS;
        }
        break;

    case IOCTL_O1BATT_GET_CP:
        if (out_len < sizeof(O1BATT_CP_INFO) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            if (ext->started && ext->board_id == O1BATT_BOARD_VIOLIN) {
                int keep_flt = (ext->cp.state == O1BATT_CP_STATE_OFF && ext->cp.exit_reason == O1BATT_CP_EXIT_CP_FAULT);
                o1b_cp_probe_slave(ext);
                o1b_cp_refresh_telemetry(ext, keep_flt);
            }
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            ext->cp.abi_version = O1BATT_ABI_VERSION;
            o1b_memcpy(sys_buf, &ext->cp, sizeof(O1BATT_CP_INFO));
            (void)KeReleaseMutex(&ext->state_lock, 0);
            info = sizeof(O1BATT_CP_INFO);
            st   = STATUS_SUCCESS;
        }
        break;

    case IOCTL_O1BATT_SET_CP_MODE:
        if (in_len < sizeof(O1BATT_CP_MODE_REQ) ||
            out_len < sizeof(O1BATT_CP_INFO) || !sys_buf) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1BATT_CP_MODE_REQ req;
            o1b_memcpy(&req, sys_buf, sizeof(req));
            if (req.req_mode > O1BATT_CP_REQ_AUTO) {
                st = STATUS_INVALID_PARAMETER;
                break;
            }
            (void)KeWaitForSingleObject(&ext->poll_lock, 0, 0, 0, NULL);
            /* If changing ratio while active, tear down cleanly first */
            if (ext->cp.state != O1BATT_CP_STATE_OFF && req.req_mode != ext->cp.req_mode) {
                o1b_cp_teardown(ext, O1BATT_CP_EXIT_USER_OFF, 1);
            }
            ext->cp.req_mode        = req.req_mode;
            ext->cp.max_ibus_cap_ma = (req.max_ibus_ma > O1BATT_CP_MAX_IBUS_MA) ? O1BATT_CP_MAX_IBUS_MA : req.max_ibus_ma;
            ext->cp.max_ibat_cap_ma = (req.max_ibat_ma > O1BATT_CP_MAX_IBAT_4TO1_MA) ? O1BATT_CP_MAX_IBAT_4TO1_MA : req.max_ibat_ma;
            ext->cp.exit_reason     = O1BATT_CP_EXIT_NONE;
            ext->cp_user_disabled   = (req.req_mode == O1BATT_CP_REQ_OFF) ? 1U : 0U;
            if (req.req_mode != O1BATT_CP_REQ_OFF) {
                ext->cp_fault_count          = 0U;
                ext->cp_fault_lockout        = 0U;
                ext->cp_cooldown_ticks       = 0U;
                ext->cp_prefer_2to1_fallback = 0U;
                ext->cp_vbat_latched_full    = 0U;
                ext->cp_thermal_latched      = 0U;
            }
            (void)KeReleaseMutex(&ext->poll_lock, 0);
            if (ext->started) {
                o1b_poll_hardware(ext);
            }
            (void)KeWaitForSingleObject(&ext->state_lock, 0, 0, 0, NULL);
            ext->cp.abi_version = O1BATT_ABI_VERSION;
            o1b_memcpy(sys_buf, &ext->cp, sizeof(O1BATT_CP_INFO));
            (void)KeReleaseMutex(&ext->state_lock, 0);
            info = sizeof(O1BATT_CP_INFO);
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
    IO_STACK_LOCATION *sl = o1b_cur_irp_stack(irp);
    /* DO_POWER_PAGABLE guarantees PASSIVE_LEVEL: cleanly tear down CP before sleep/shutdown! */
    if (ext && ext->started && ext->board_id == O1BATT_BOARD_VIOLIN && sl->MinorFunction == 0x02U /* IRP_MN_SET_POWER */) {
        ULONG ptype  = (ULONG)(uintptr_t)sl->Parameters.Others.Arg2; /* 0=SystemPowerState, 1=DevicePowerState */
        ULONG pstate = (ULONG)(uintptr_t)sl->Parameters.Others.Arg3; /* 1=S0/D0, >1=Sleep/Off */
        if (ptype == 0U || ptype == 1U) {
            (void)KeWaitForSingleObject(&ext->poll_lock, 0, 0, 0, NULL);
            if (pstate > 1U) {
                ext->cp_system_sleeping = 1U;
                if (ext->cp.state != O1BATT_CP_STATE_OFF) {
                    o1b_cp_teardown(ext, O1BATT_CP_EXIT_USER_OFF, 1);
                }
            } else if (pstate == 1U) {
                ext->cp_system_sleeping = 0U;
                ext->cp_cooldown_ticks  = 0U;
            }
            (void)KeReleaseMutex(&ext->poll_lock, 0);
        }
    }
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

    /* Safe power-down: ALWAYS disable Dual SC8585 charge pumps before dropping VBUS! */
    if (ext->board_id == O1BATT_BOARD_VIOLIN && ext->cp.state != O1BATT_CP_STATE_OFF) {
        o1b_cp_teardown(ext, O1BATT_CP_EXIT_USER_OFF, 1);
    }

    /* Safe power-down: drop negotiated >5.5V PD back to 5V PDO#1 & restore 4.6V VINDPM */
    if (ext->board_id == O1BATT_BOARD_VIOLIN && ext->pd_state.contract_mv > 5500U && ext->va_i2c6) {
        uint32_t rdo5v = (1U << 28) | (1U << 25) | (1U << 24) | ((150U & 0x3FFU) << 10) | (150U & 0x3FFU);
        if (o1b_lock_sync_event(ext->ev_i2c6_sync, 1000U, &ext->diag.i2c6_lock_timeouts)) {
            (void)o1batt_pd_send_msg(&ext->bus_i2c6, &ext->pd_state, PD_DATA_REQUEST, &rdo5v, 1U);
            (void)o1batt_sc6601_safe_update_bits(
                &ext->bus_i2c6, SC6601A_REG_VINDPM, 0x1FU,
                o1batt_sc6601_encode_vindpm_idx(4600U), &ext->diag.forbidden_reg_blocked
            );
            o1b_unlock_sync_event(ext->ev_i2c6_sync);
        }
        {
            uint32_t k;
            for (k = 0U; k < 150U; k++) KeStallExecutionProcessor(1000U);
        }
        ext->pd_state.contract_mv = 5000U;
        ext->pd_state.contract_ma = 1500U;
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
    KeInitializeMutex(&ext->poll_lock, 0U);

    /* Default to automatic Dual SC8585 PPS/MIPPS fast charge on violin (with full thermal/detach fallback) */
    if (ext->board_id == O1BATT_BOARD_VIOLIN) {
        ext->cp.req_mode = O1BATT_CP_REQ_AUTO;
    }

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
