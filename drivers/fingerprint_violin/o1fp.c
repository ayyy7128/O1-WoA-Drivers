/*
 * o1fp.c - Minimal Freestanding ARM64 WBDI (Windows Biometric Device Interface)
 *          Kernel Driver for Xiaomi Pad 7S Pro (violin, Goodix Milan Dubai 0x2E)
 *
 * Exposes GUID_DEVINTERFACE_BIOMETRIC_READER on ROOT\O1FP so Windows Biometric
 * Service (WbioSrvc) discovers our Biometric Unit and loads o1fp_adapter.dll
 * (Sensor + Engine adapters) paired with Microsoft's inbox WinBioStorageAdapter.dll.
 *
 * All actual TEE / SPI / SPMI / GPIO hardware operations run through \\.\O1Tee
 * (o1tee.sys) from o1fp_adapter.dll, keeping kernel attack surface minimal and
 * avoiding any destabilization of o1tee.sys.
 *
 * Build gates: freestanding C11, -mgeneral-regs-only, 0 SIMD/FP instructions,
 *              Build 26200 ntoskrnl allowlist, valid .reloc, Authenticode signed.
 */

#include <stddef.h>
#include <stdint.h>

/* ---------- Minimal WDM / NT Kernel Types (ARM64) ---------- */

typedef int32_t   NTSTATUS;
typedef uint8_t   BOOLEAN;
typedef uint8_t   UCHAR;
typedef uint16_t  USHORT;
typedef uint16_t  WCHAR;
typedef uint32_t  ULONG;
typedef uint32_t  DWORD;
typedef int32_t   LONG;
typedef int32_t   HRESULT;
typedef uint64_t  ULONG_PTR;
typedef int64_t   LONG_PTR;
typedef uint64_t  ULONGLONG;
typedef int64_t   LONGLONG;
typedef void     *PVOID;

#define NTAPI
#define STATUS_SUCCESS                  ((NTSTATUS)0x00000000L)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000DL)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)

#define S_OK                            ((HRESULT)0x00000000L)
#define WINBIO_E_UNSUPPORTED_PURPOSE    ((HRESULT)0x8009800EL)

#define FILE_DEVICE_BIOMETRIC           0x00000044u
#define FILE_DEVICE_SECURE_OPEN         0x00000100u
#define DO_BUFFERED_IO                  0x00000004u
#define DO_POWER_PAGABLE                0x00002000u
#define DO_DEVICE_INITIALIZING          0x00000080u

#define IRP_MJ_CREATE                   0x00u
#define IRP_MJ_CLOSE                    0x02u
#define IRP_MJ_DEVICE_CONTROL           0x0Eu
#define IRP_MJ_CLEANUP                  0x12u
#define IRP_MJ_POWER                    0x16u
#define IRP_MJ_PNP                      0x1Bu
#define IRP_MJ_MAXIMUM_FUNCTION         0x1Bu

#define IRP_MN_START_DEVICE             0x00u
#define IRP_MN_QUERY_REMOVE_DEVICE      0x01u
#define IRP_MN_REMOVE_DEVICE            0x02u
#define IRP_MN_CANCEL_REMOVE_DEVICE     0x03u
#define IRP_MN_STOP_DEVICE              0x04u
#define IRP_MN_QUERY_STOP_DEVICE        0x05u
#define IRP_MN_CANCEL_STOP_DEVICE       0x06u
#define IRP_MN_QUERY_CAPABILITIES       0x09u
#define IRP_MN_QUERY_PNP_DEVICE_STATE   0x14u
#define IRP_MN_SURPRISE_REMOVAL         0x17u

#define IO_NO_INCREMENT                 0

#define CTL_CODE(dev, func, meth, acc)  (((dev) << 16) | ((acc) << 14) | ((func) << 2) | (meth))
#define BIO_CTL_CODE(code)              CTL_CODE(FILE_DEVICE_BIOMETRIC, (code), 0u, 0u)

#define IOCTL_BIOMETRIC_GET_ATTRIBUTES       BIO_CTL_CODE(0x001u)
#define IOCTL_BIOMETRIC_RESET                BIO_CTL_CODE(0x002u)
#define IOCTL_BIOMETRIC_CALIBRATE            BIO_CTL_CODE(0x003u)
#define IOCTL_BIOMETRIC_GET_SENSOR_STATUS    BIO_CTL_CODE(0x004u)
#define IOCTL_BIOMETRIC_CAPTURE_DATA         BIO_CTL_CODE(0x005u)
#define IOCTL_BIOMETRIC_GET_SUPPORTED_ALGORITHMS BIO_CTL_CODE(0x007u)

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID;

/* GUID_DEVINTERFACE_BIOMETRIC_READER: {E2B5183A-99EA-4CC3-AD6B-80CA8D715B80} */
static const GUID g_GuidBiometricReader = {
    0xE2B5183Au, 0x99EAu, 0x4CC3u,
    { 0xADu, 0x6Bu, 0x80u, 0xCAu, 0x8Du, 0x71u, 0x5Bu, 0x80u }
};

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _LIST_ENTRY {
    struct _LIST_ENTRY *Flink;
    struct _LIST_ENTRY *Blink;
} LIST_ENTRY;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID Pointer;
    };
    ULONG_PTR Information;
} IO_STATUS_BLOCK;

typedef struct _DEVICE_OBJECT  DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct _DRIVER_OBJECT  DRIVER_OBJECT, *PDRIVER_OBJECT;
typedef struct _IRP            IRP, *PIRP;

/* ARM64 WDM IO_STACK_LOCATION (72 bytes, Parameters at +8) */
typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR Flags;
    UCHAR Control;
    ULONG Pad0;
    union {
        struct {
            ULONG OutputBufferLength;
            ULONG Pad1;
            ULONG InputBufferLength;
            ULONG Pad2;
            ULONG IoControlCode;
            ULONG Pad3;
            PVOID Type3InputBuffer;
        } DeviceIoControl;
        struct {
            PVOID Arg1;
            PVOID Arg2;
            PVOID Arg3;
            PVOID Arg4;
        } Others;
    } Parameters;
    PDEVICE_OBJECT DeviceObject;
    PVOID FileObject;
    PVOID CompletionRoutine;
    PVOID Context;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;

/* ARM64 WDM IRP (subset matching Build 26100/26200 offsets) */
struct _IRP {
    short Type;
    USHORT Size;
    ULONG Pad0;
    PVOID MdlAddress;
    ULONG Flags;
    ULONG Pad1;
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
    PVOID UserIosb;
    PVOID UserEvent;
    uint8_t Overlay[16];
    PVOID CancelRoutine;
    PVOID UserBuffer;
    union {
        struct {
            uint8_t DeviceQueueEntry[32];
            PVOID Thread;
            PVOID AuxiliaryBuffer;
            LIST_ENTRY ListEntry;
            PIO_STACK_LOCATION CurrentStackLocation;
            PVOID OriginalFileObject;
        } Overlay;
    } Tail;
};

struct _DEVICE_OBJECT {
    short Type;
    USHORT Size;
    LONG ReferenceCount;
    PDRIVER_OBJECT DriverObject;
    PDEVICE_OBJECT NextDevice;
    PDEVICE_OBJECT AttachedDevice;
    PIRP CurrentIrp;
    PVOID Timer;
    ULONG Flags;
    ULONG Characteristics;
    PVOID Vpb;
    PVOID DeviceExtension;
    ULONG DeviceType;
    char StackSize;
    uint8_t Pad[256];
};

typedef NTSTATUS (NTAPI *PDRIVER_DISPATCH)(PDEVICE_OBJECT, PIRP);
typedef NTSTATUS (NTAPI *PDRIVER_ADD_DEVICE)(PDRIVER_OBJECT, PDEVICE_OBJECT);
typedef void     (NTAPI *PDRIVER_UNLOAD)(PDRIVER_OBJECT);

typedef struct _DRIVER_EXTENSION {
    PDRIVER_OBJECT DriverObject;
    PDRIVER_ADD_DEVICE AddDevice;
    ULONG Count;
    UNICODE_STRING ServiceKeyName;
} DRIVER_EXTENSION, *PDRIVER_EXTENSION;

struct _DRIVER_OBJECT {
    short Type;
    USHORT Size;
    ULONG Pad0;
    PDEVICE_OBJECT DeviceObject;
    ULONG Flags;
    ULONG Pad1;
    PVOID DriverStart;
    ULONG DriverSize;
    ULONG Pad2;
    PVOID DriverSection;
    PDRIVER_EXTENSION DriverExtension;
    UNICODE_STRING DriverName;
    PUNICODE_STRING HardwareDatabase;
    PVOID FastIoDispatch;
    PVOID DriverInit;
    PVOID DriverStartIo;
    PDRIVER_UNLOAD DriverUnload;
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
};

/* ---------- ntoskrnl Imports ---------- */

__declspec(dllimport) NTSTATUS NTAPI IoCreateDevice(
    PDRIVER_OBJECT DriverObject, ULONG DeviceExtensionSize, PUNICODE_STRING DeviceName,
    ULONG DeviceType, ULONG DeviceCharacteristics, BOOLEAN Exclusive, PDEVICE_OBJECT *DeviceObject);
__declspec(dllimport) void NTAPI IoDeleteDevice(PDEVICE_OBJECT DeviceObject);
__declspec(dllimport) PDEVICE_OBJECT NTAPI IoAttachDeviceToDeviceStack(
    PDEVICE_OBJECT SourceDevice, PDEVICE_OBJECT TargetDevice);
__declspec(dllimport) void NTAPI IoDetachDevice(PDEVICE_OBJECT TargetDevice);
__declspec(dllimport) NTSTATUS NTAPI IoRegisterDeviceInterface(
    PDEVICE_OBJECT PhysicalDeviceObject, const GUID *InterfaceClassGuid,
    PUNICODE_STRING ReferenceString, PUNICODE_STRING SymbolicLinkName);
__declspec(dllimport) NTSTATUS NTAPI IoSetDeviceInterfaceState(
    PUNICODE_STRING SymbolicLinkName, BOOLEAN Enable);
__declspec(dllimport) void NTAPI RtlFreeUnicodeString(PUNICODE_STRING UnicodeString);
__declspec(dllimport) void NTAPI IofCompleteRequest(PIRP Irp, char PriorityBoost);
__declspec(dllimport) NTSTATUS NTAPI IofCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);
__declspec(dllimport) void NTAPI PoStartNextPowerIrp(PIRP Irp);
__declspec(dllimport) NTSTATUS NTAPI PoCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp);

/* ---------- WBDI Payload Structures (matching winbio_ioctl.h / winbio_types.h) ---------- */

#define WINBIO_MAX_STRING_LEN        256u
#define WINBIO_TYPE_FINGERPRINT      0x00000008u
#define WINBIO_FP_SENSOR_SUBTYPE_TOUCH 0x00000002u
#define WINBIO_CAPABILITY_SENSOR     0x00000001u
#define WINBIO_SENSOR_STATUS_READY   0x00000003u
#define WINBIO_ANSI_381_FORMAT_OWNER 0x001Bu
#define WINBIO_ANSI_381_FORMAT_TYPE  0x0401u

typedef struct _WINBIO_VERSION {
    DWORD MajorVersion;
    DWORD MinorVersion;
} WINBIO_VERSION;

typedef struct _WINBIO_REGISTERED_FORMAT {
    USHORT Owner;
    USHORT Type;
} WINBIO_REGISTERED_FORMAT;

typedef struct _WINBIO_SENSOR_ATTRIBUTES {
    DWORD PayloadSize;
    HRESULT WinBioHresult;
    WINBIO_VERSION WinBioVersion;
    ULONG SensorType;
    ULONG SensorSubType;
    ULONG Capabilities;
    WCHAR ManufacturerName[WINBIO_MAX_STRING_LEN];
    WCHAR ModelName[WINBIO_MAX_STRING_LEN];
    WCHAR SerialNumber[WINBIO_MAX_STRING_LEN];
    WINBIO_VERSION FirmwareVersion;
    DWORD SupportedFormatEntries;
    WINBIO_REGISTERED_FORMAT SupportedFormat[1];
} WINBIO_SENSOR_ATTRIBUTES;

typedef struct _WINBIO_BLANK_PAYLOAD {
    DWORD PayloadSize;
    HRESULT WinBioHresult;
} WINBIO_BLANK_PAYLOAD;

typedef struct _WINBIO_DIAGNOSTICS {
    DWORD PayloadSize;
    HRESULT WinBioHresult;
    ULONG SensorStatus;
    DWORD VendorDataSize;
    UCHAR VendorData[1];
} WINBIO_DIAGNOSTICS;

typedef struct _WINBIO_CALIBRATION_INFO {
    DWORD PayloadSize;
    HRESULT WinBioHresult;
    DWORD CalibrationDataSize;
    UCHAR CalibrationData[1];
} WINBIO_CALIBRATION_INFO;

/* ---------- Device Extension ---------- */

typedef struct _O1FP_EXT {
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT LowerDevice;
    UNICODE_STRING InterfaceName;
    BOOLEAN InterfaceRegistered;
    BOOLEAN Started;
} O1FP_EXT;

/* ---------- Helpers (0 SIMD/FP) ---------- */

static void k_memzero(void *p, size_t n) {
    volatile uint8_t *b = (volatile uint8_t *)p;
    for (size_t i = 0; i < n; ++i) b[i] = 0;
}

static void k_copy_wstr(WCHAR *dst, size_t max_chars, const char *ascii) {
    size_t i = 0;
    while (ascii[i] && i + 1u < max_chars) {
        dst[i] = (WCHAR)(uint8_t)ascii[i];
        i++;
    }
    dst[i] = 0;
}

static PIO_STACK_LOCATION irp_cur_sp(PIRP irp) {
    return irp->Tail.Overlay.CurrentStackLocation;
}

static void irp_skip_stack(PIRP irp) {
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS complete_irp(PIRP irp, NTSTATUS st, ULONG_PTR info) {
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

/* ---------- Dispatch Routines ---------- */

static NTSTATUS NTAPI O1FpCreateCloseCleanup(PDEVICE_OBJECT dev, PIRP irp) {
    (void)dev;
    return complete_irp(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI O1FpDeviceControl(PDEVICE_OBJECT dev, PIRP irp) {
    (void)dev;
    PIO_STACK_LOCATION sp = irp_cur_sp(irp);
    ULONG code    = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf     = irp->AssociatedIrp.SystemBuffer;

    switch (code) {
    case IOCTL_BIOMETRIC_GET_ATTRIBUTES: {
        DWORD needed = (DWORD)sizeof(WINBIO_SENSOR_ATTRIBUTES);
        if (!buf || out_len < sizeof(DWORD)) {
            return complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        if (out_len < needed) {
            *(DWORD *)buf = needed;
            return complete_irp(irp, STATUS_SUCCESS, sizeof(DWORD));
        }
        WINBIO_SENSOR_ATTRIBUTES *a = (WINBIO_SENSOR_ATTRIBUTES *)buf;
        k_memzero(a, sizeof(*a));
        a->PayloadSize                 = needed;
        a->WinBioHresult               = S_OK;
        a->WinBioVersion.MajorVersion  = 1u;
        a->WinBioVersion.MinorVersion  = 0u;
        a->SensorType                  = WINBIO_TYPE_FINGERPRINT;
        a->SensorSubType               = WINBIO_FP_SENSOR_SUBTYPE_TOUCH;
        a->Capabilities                = WINBIO_CAPABILITY_SENSOR;
        k_copy_wstr(a->ManufacturerName, WINBIO_MAX_STRING_LEN, "Goodix / XRING O1");
        k_copy_wstr(a->ModelName,        WINBIO_MAX_STRING_LEN, "Goodix Milan Dubai (0x2E)");
        k_copy_wstr(a->SerialNumber,     WINBIO_MAX_STRING_LEN, "VIOLIN-GF-02010502");
        a->FirmwareVersion.MajorVersion = 1u;
        a->FirmwareVersion.MinorVersion = 0u;
        a->SupportedFormatEntries      = 1u;
        a->SupportedFormat[0].Owner    = WINBIO_ANSI_381_FORMAT_OWNER;
        a->SupportedFormat[0].Type     = WINBIO_ANSI_381_FORMAT_TYPE;
        return complete_irp(irp, STATUS_SUCCESS, needed);
    }

    case IOCTL_BIOMETRIC_GET_SENSOR_STATUS: {
        DWORD needed = (DWORD)sizeof(WINBIO_DIAGNOSTICS);
        if (!buf || out_len < sizeof(DWORD)) {
            return complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        if (out_len < needed) {
            *(DWORD *)buf = needed;
            return complete_irp(irp, STATUS_SUCCESS, sizeof(DWORD));
        }
        WINBIO_DIAGNOSTICS *d = (WINBIO_DIAGNOSTICS *)buf;
        k_memzero(d, sizeof(*d));
        d->PayloadSize    = needed;
        d->WinBioHresult  = S_OK;
        d->SensorStatus   = WINBIO_SENSOR_STATUS_READY;
        d->VendorDataSize = 0u;
        return complete_irp(irp, STATUS_SUCCESS, needed);
    }

    case IOCTL_BIOMETRIC_RESET: {
        DWORD needed = (DWORD)sizeof(WINBIO_BLANK_PAYLOAD);
        if (!buf || out_len < sizeof(DWORD)) {
            return complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        if (out_len < needed) {
            *(DWORD *)buf = needed;
            return complete_irp(irp, STATUS_SUCCESS, sizeof(DWORD));
        }
        WINBIO_BLANK_PAYLOAD *p = (WINBIO_BLANK_PAYLOAD *)buf;
        p->PayloadSize   = needed;
        p->WinBioHresult = S_OK;
        return complete_irp(irp, STATUS_SUCCESS, needed);
    }

    case IOCTL_BIOMETRIC_CALIBRATE: {
        DWORD needed = (DWORD)sizeof(WINBIO_CALIBRATION_INFO);
        if (!buf || out_len < sizeof(DWORD)) {
            return complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        if (out_len < needed) {
            *(DWORD *)buf = needed;
            return complete_irp(irp, STATUS_SUCCESS, sizeof(DWORD));
        }
        WINBIO_CALIBRATION_INFO *c = (WINBIO_CALIBRATION_INFO *)buf;
        k_memzero(c, sizeof(*c));
        c->PayloadSize         = needed;
        c->WinBioHresult       = S_OK;
        c->CalibrationDataSize = 0u;
        return complete_irp(irp, STATUS_SUCCESS, needed);
    }

    case IOCTL_BIOMETRIC_CAPTURE_DATA: {
        /* Custom Sensor Adapter (o1fp_adapter.dll) performs capture directly via \\.\O1Tee */
        if (buf && out_len >= 8u) {
            DWORD *p = (DWORD *)buf;
            p[0] = 8u;
            p[1] = (DWORD)WINBIO_E_UNSUPPORTED_PURPOSE;
            return complete_irp(irp, STATUS_SUCCESS, 8u);
        }
        return complete_irp(irp, STATUS_NOT_SUPPORTED, 0);
    }

    default:
        return complete_irp(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

static NTSTATUS NTAPI O1FpPower(PDEVICE_OBJECT dev, PIRP irp) {
    O1FP_EXT *ext = (O1FP_EXT *)dev->DeviceExtension;
    PoStartNextPowerIrp(irp);
    irp_skip_stack(irp);
    return PoCallDriver(ext->LowerDevice, irp);
}

static NTSTATUS NTAPI O1FpPnp(PDEVICE_OBJECT dev, PIRP irp) {
    O1FP_EXT *ext = (O1FP_EXT *)dev->DeviceExtension;
    PIO_STACK_LOCATION sp = irp_cur_sp(irp);
    UCHAR mn = sp->MinorFunction;

    switch (mn) {
    case IRP_MN_START_DEVICE:
        ext->Started = 1u;
        if (ext->InterfaceRegistered) {
            IoSetDeviceInterfaceState(&ext->InterfaceName, 1u);
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp_skip_stack(irp);
        return IofCallDriver(ext->LowerDevice, irp);

    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_STOP_DEVICE:
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp_skip_stack(irp);
        return IofCallDriver(ext->LowerDevice, irp);

    case IRP_MN_SURPRISE_REMOVAL:
        if (ext->InterfaceRegistered) {
            IoSetDeviceInterfaceState(&ext->InterfaceName, 0u);
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp_skip_stack(irp);
        return IofCallDriver(ext->LowerDevice, irp);

    case IRP_MN_REMOVE_DEVICE: {
        PDEVICE_OBJECT lower = ext->LowerDevice;
        if (ext->InterfaceRegistered) {
            IoSetDeviceInterfaceState(&ext->InterfaceName, 0u);
            RtlFreeUnicodeString(&ext->InterfaceName);
            ext->InterfaceRegistered = 0u;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp_skip_stack(irp);
        NTSTATUS st = IofCallDriver(lower, irp);
        IoDetachDevice(lower);
        IoDeleteDevice(dev);
        return st;
    }

    default:
        irp_skip_stack(irp);
        return IofCallDriver(ext->LowerDevice, irp);
    }
}

static NTSTATUS NTAPI O1FpAddDevice(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo) {
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS st = IoCreateDevice(drv, sizeof(O1FP_EXT), NULL,
                                 FILE_DEVICE_BIOMETRIC, FILE_DEVICE_SECURE_OPEN, 0u, &fdo);
    if (st < 0 || !fdo) return st;

    O1FP_EXT *ext = (O1FP_EXT *)fdo->DeviceExtension;
    k_memzero(ext, sizeof(*ext));
    ext->Self = fdo;
    ext->Pdo  = pdo;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!ext->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_UNSUCCESSFUL;
    }

    st = IoRegisterDeviceInterface(pdo, &g_GuidBiometricReader, NULL, &ext->InterfaceName);
    if (st >= 0) {
        ext->InterfaceRegistered = 1u;
    }

    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void NTAPI O1FpUnload(PDRIVER_OBJECT drv) {
    (void)drv;
}

/* Guarantee a non-empty .reloc section for ARM64 MmLoadSystemImage */
static PDRIVER_UNLOAD volatile g_RelocAnchor = O1FpUnload;

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg_path) {
    (void)reg_path;
    drv->DriverUnload = g_RelocAnchor;
    drv->DriverExtension->AddDevice = O1FpAddDevice;
    drv->MajorFunction[IRP_MJ_CREATE]         = O1FpCreateCloseCleanup;
    drv->MajorFunction[IRP_MJ_CLOSE]          = O1FpCreateCloseCleanup;
    drv->MajorFunction[IRP_MJ_CLEANUP]        = O1FpCreateCloseCleanup;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = O1FpDeviceControl;
    drv->MajorFunction[IRP_MJ_POWER]          = O1FpPower;
    drv->MajorFunction[IRP_MJ_PNP]            = O1FpPnp;
    return STATUS_SUCCESS;
}
