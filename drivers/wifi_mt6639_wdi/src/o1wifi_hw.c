/*
 * o1wifi.c 鈥?Xiaomi Pad 7 Ultra (jinghu / XRING O1) MediaTek MT6639 Wi-Fi 7 (v1.0.0.24)
 * Pure NDIS 6.x Ethernet-emulated Miniport Driver for Windows 11 ARM64 (Build 26100/26200)
 *
 * Architecture:
 *   - Connsys v3 power (GPIO113/115 + SPMI clk32k_o2 0x1001, synchronized via
 *     \BaseNamedObjects\O1SpmiFfaSync) + PCIe PLL FF-A (0xC3002802 on CPU 0)
 *   - DesignWare PCIe RC1 bring-up (PHY 80 KiB SRAM FW, LTSSM, BAR0 2 MiB, SMMU bypass,
 *     32-bit inbound iATU 0x10000000 -> 256 KiB MmNonCached contiguous DMA pool)
 *   - MT6639 Connac3 WFDMA (TX15/TX16/TX0/RX4/RX6/RX7), PATCH + RAM firmware upload from
 *     \SystemRoot\System32\drivers\mt6639_patch.bin & mt6639_ram.bin
 *   - Single serialized worker thread handles all WFDMA TX0/RX4/RX6 + scan/join/WPA2 4-way
 *   - Control device \Device\O1Wifi / \DosDevices\O1Wifi via NdisRegisterDeviceEx
 */

#include <stddef.h>
#include <stdint.h>
#include "o1wifi_ioctl.h"
#include "o1wifi_crypto.h"

#ifndef O1WIFI_HOST_TEST
#include "o1wifi_phy_fw.h"
#endif

#ifdef O1WIFI_WDI_MODE
#include "o1wifi_wdi_shim.h"
#endif

/* ---------- Minimal ARM64 Windows Kernel + NDIS 6.x ABI ---------- */

typedef int32_t NTSTATUS;
typedef int32_t NDIS_STATUS;
typedef uint8_t BOOLEAN;
typedef uint8_t UCHAR;
typedef uint16_t USHORT;
typedef uint16_t WCHAR;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef uint64_t ULONG_PTR;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef uint64_t KAFFINITY;
typedef void *PVOID;
typedef void *HANDLE;
typedef void *NDIS_HANDLE;
typedef UCHAR KIRQL;
typedef ULONG_PTR KSPIN_LOCK;

#define STATUS_SUCCESS              ((NTSTATUS)0x00000000)
#define STATUS_PENDING              ((NTSTATUS)0x00000103)
#define STATUS_UNSUCCESSFUL         ((NTSTATUS)0xC0000001)
#define STATUS_INVALID_PARAMETER    ((NTSTATUS)0xC000000D)
#define STATUS_INVALID_DEVICE_REQUEST ((NTSTATUS)0xC0000010)
#define STATUS_BUFFER_TOO_SMALL     ((NTSTATUS)0xC0000023)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_NOT_SUPPORTED        ((NTSTATUS)0xC00000BB)
#define NDIS_STATUS_SUCCESS         ((NDIS_STATUS)0x00000000)
#define NDIS_STATUS_FAILURE         ((NDIS_STATUS)0xC0000001)
#define NDIS_STATUS_RESOURCES       ((NDIS_STATUS)0xC000009A)
#define NDIS_STATUS_NOT_SUPPORTED   ((NDIS_STATUS)0xC00000BB)
#define NDIS_STATUS_BUFFER_TOO_SHORT ((NDIS_STATUS)0xC0010016)
#define NDIS_STATUS_INVALID_LENGTH  ((NDIS_STATUS)0xC0010014)
#define NDIS_STATUS_LINK_STATE      ((NDIS_STATUS)0x40010017)
#define NT_SUCCESS(s)               ((NTSTATUS)(s) >= 0)

#define POOL_FLAG_NON_PAGED         0x0000000000000040ULL
#define IO_NO_INCREMENT             0
#define IRP_MJ_CREATE               0x00
#define IRP_MJ_CLOSE                0x02
#define IRP_MJ_DEVICE_CONTROL       0x0E
#define IRP_MJ_CLEANUP              0x12

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length;
    HANDLE RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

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

typedef struct _GROUP_AFFINITY {
    KAFFINITY Mask;
    USHORT Group;
    USHORT Reserved[3];
} GROUP_AFFINITY;

typedef struct __attribute__((aligned(8))) _KEVENT {
    ULONGLONG Opaque[3];
} KEVENT;

typedef struct _MDL {
    struct _MDL *Next;
    short Size;
    short MdlFlags;
    PVOID Process;
    PVOID MappedSystemVa;
    PVOID StartVa;
    ULONG ByteCount;
    ULONG ByteOffset;
} MDL;

typedef struct _DEVICE_OBJECT DEVICE_OBJECT;
typedef struct _DRIVER_OBJECT DRIVER_OBJECT;
typedef struct _IRP IRP;

typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR Flags;
    UCHAR Control;
    ULONG Pad0;
    struct {
        ULONG OutputBufferLength;
        ULONG Pad1;
        ULONG InputBufferLength;
        ULONG Pad2;
        ULONG IoControlCode;
        ULONG Pad3;
        PVOID Type3InputBuffer;
    } DeviceIoControl;
    DEVICE_OBJECT *DeviceObject;
    PVOID FileObject;
    PVOID CompletionRoutine;
    PVOID Context;
} IO_STACK_LOCATION;

struct _IRP {
    short Type;
    USHORT Size;
    ULONG Pad0;
    MDL *MdlAddress;
    ULONG Flags;
    ULONG Pad1;
    PVOID SystemBuffer;
    LIST_ENTRY ThreadListEntry;
    IO_STATUS_BLOCK IoStatus;
    char RequestorMode;
    BOOLEAN PendingReturned;
    char StackCount;
    char CurrentLocation;
    BOOLEAN Cancel;
    KIRQL CancelIrql;
    UCHAR ApcEnvironment;
    UCHAR AllocationFlags;
    PVOID UserIosb;
    PVOID UserEvent;
    ULONG_PTR Overlay[2];
    PVOID CancelRoutine;
    PVOID UserBuffer;
    ULONG_PTR DriverContext[4];
    PVOID Thread;
    PVOID AuxiliaryBuffer;
    LIST_ENTRY ListEntry;
    IO_STACK_LOCATION *CurrentStackLocation;
};

typedef struct _NDIS_OBJECT_HEADER {
    UCHAR Type;
    UCHAR Revision;
    USHORT Size;
} NDIS_OBJECT_HEADER;

/* Verified against kdnic.sys Build 26100 ARM64 */
typedef struct _NDIS_MINIPORT_DRIVER_CHARACTERISTICS {
    NDIS_OBJECT_HEADER Header;      /* Type=0x8A, Rev=3, Size=0xA0 */
    UCHAR MajorNdisVersion;         /* 6 */
    UCHAR MinorNdisVersion;         /* 0x56 (86) or 0x1E (30) -> 6.30 */
    UCHAR MajorDriverVersion;       /* 1 */
    UCHAR MinorDriverVersion;       /* 0 */
    ULONG Flags;                    /* +0x08 */
    ULONG Pad0;                     /* +0x0C */
    PVOID SetOptionsHandler;        /* +0x10 */
    PVOID InitializeHandlerEx;      /* +0x18 */
    PVOID HaltHandlerEx;            /* +0x20 */
    PVOID UnloadHandler;            /* +0x28 */
    PVOID PauseHandler;             /* +0x30 */
    PVOID RestartHandler;           /* +0x38 */
    PVOID OidRequestHandler;        /* +0x40 */
    PVOID SendNetBufferListsHandler;/* +0x48 */
    PVOID ReturnNetBufferListsHandler;/* +0x50 */
    PVOID CancelSendHandler;        /* +0x58 */
    PVOID CheckForHangHandlerEx;    /* +0x60 */
    PVOID ResetHandlerEx;           /* +0x68 */
    PVOID DevicePnPEventNotifyHandler;/* +0x70 */
    PVOID ShutdownHandlerEx;        /* +0x78 */
    PVOID CancelOidRequestHandler;  /* +0x80 */
    PVOID DirectOidRequestHandler;  /* +0x88 */
    PVOID CancelDirectOidRequestHandler;/* +0x90 */
    PVOID SynchronousOidRequestHandler;/* +0x98 */
} NDIS_MINIPORT_DRIVER_CHARACTERISTICS;

typedef struct _NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES {
    NDIS_OBJECT_HEADER Header;      /* Type=0x9E, Rev=1, Size=0x20 */
    ULONG Pad0;
    NDIS_HANDLE MiniportAdapterContext; /* +0x08 */
    ULONG AttributeFlags;           /* +0x10 */
    ULONG CheckForHangTimeInSeconds;/* +0x14 */
    ULONG InterfaceType;            /* +0x18 (NdisInterfaceInternal=0) */
    ULONG Pad1;
} NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;

typedef struct _NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES {
    NDIS_OBJECT_HEADER Header;      /* Type=0x9F, Rev=2, Size=0xE0 */
    ULONG Flags;                    /* +0x04 */
    ULONG MediaType;                /* +0x08 (0 = NdisMedium802_3) */
    ULONG PhysicalMediumType;       /* +0x0C (14 = NdisPhysicalMedium802_3) */
    ULONG MtuSize;                  /* +0x10 (1500) */
    ULONG Pad0;
    ULONGLONG MaxXmitLinkSpeed;     /* +0x18 */
    ULONGLONG XmitLinkSpeed;        /* +0x20 */
    ULONGLONG MaxRcvLinkSpeed;      /* +0x28 */
    ULONGLONG RcvLinkSpeed;         /* +0x30 */
    ULONG MediaConnectState;        /* +0x38 (1=Connected, 2=Disconnected) */
    ULONG MediaDuplexState;         /* +0x3C (2=Full) */
    ULONG LookaheadSize;            /* +0x40 (1500) */
    ULONG Pad1;
    PVOID PowerManagementCapabilities;/* +0x48 */
    ULONG MacOptions;               /* +0x50 */
    ULONG SupportedPacketFilters;   /* +0x54 */
    ULONG MaxMulticastListSize;     /* +0x58 (32) */
    USHORT MacAddressLength;        /* +0x5C (6) */
    UCHAR PermanentMacAddress[32];  /* +0x5E */
    UCHAR CurrentMacAddress[32];    /* +0x7E */
    UCHAR Pad2[2];
    PVOID RecvScaleCapabilities;    /* +0xA0 */
    ULONG AccessType;               /* +0xA8 (2 = NET_IF_ACCESS_BROADCAST) */
    ULONG DirectionType;            /* +0xAC (0 = NET_IF_DIRECTION_SENDRECEIVE) */
    ULONG ConnectionType;           /* +0xB0 (1 = NET_IF_CONNECTION_DEDICATED) */
    USHORT IfType;                  /* +0xB4 (6 = IF_TYPE_ETHERNET_CSMACD) */
    BOOLEAN IfConnectorPresent;     /* +0xB6 (1) */
    UCHAR Pad3;
    ULONG SupportedStatistics;      /* +0xB8 */
    ULONG SupportedPauseFunctions;  /* +0xBC */
    ULONG DataBackFillSize;         /* +0xC0 */
    ULONG ContextBackFillSize;      /* +0xC4 */
    ULONG *SupportedOidList;        /* +0xC8 */
    ULONG SupportedOidListLength;   /* +0xD0 */
    ULONG AutoNegotiationFlags;     /* +0xD4 */
    PVOID PowerManagementCapabilitiesEx; /* +0xD8 */
} NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;

typedef struct _NDIS_LINK_STATE {
    NDIS_OBJECT_HEADER Header;      /* Type=0x80, Rev=1, Size=0x28 */
    ULONG MediaConnectState;        /* +0x04 */
    ULONG MediaDuplexState;         /* +0x08 */
    ULONG Pad0;
    ULONGLONG XmitLinkSpeed;        /* +0x10 */
    ULONGLONG RcvLinkSpeed;         /* +0x18 */
    ULONG PauseFunctions;           /* +0x20 */
    ULONG AutoNegotiationFlags;     /* +0x24 */
} NDIS_LINK_STATE;

typedef struct _NDIS_STATUS_INDICATION {
    NDIS_OBJECT_HEADER Header;      /* Type=0x98, Rev=1, Size=0x70 */
    ULONG Pad0;
    NDIS_HANDLE SourceHandle;       /* +0x08 */
    ULONG PortNumber;               /* +0x10 */
    NDIS_STATUS StatusCode;         /* +0x14 */
    ULONG Flags;                    /* +0x18 */
    ULONG Pad1;
    NDIS_HANDLE DestinationHandle;  /* +0x20 */
    PVOID RequestId;                /* +0x28 */
    PVOID StatusBuffer;             /* +0x30 */
    ULONG StatusBufferSize;         /* +0x38 */
    ULONG Pad2;
    UCHAR Guid[16];                 /* +0x40 */
    PVOID NdisReserved[4];          /* +0x50 */
} NDIS_STATUS_INDICATION;

typedef struct _NDIS_OID_REQUEST {
    NDIS_OBJECT_HEADER Header;      /* +0x00 */
    ULONG RequestType;              /* +0x04 (0=Query, 1=Set) */
    ULONG PortNumber;               /* +0x08 */
    ULONG Timeout;                  /* +0x0C */
    PVOID RequestId;                /* +0x10 */
    NDIS_HANDLE RequestHandle;      /* +0x18 */
    union {
        struct {
            ULONG Oid;              /* +0x20 */
            ULONG Pad;
            PVOID InformationBuffer;/* +0x28 */
            ULONG InformationBufferLength;/* +0x30 */
            ULONG BytesWritten;     /* +0x34 */
            ULONG BytesNeeded;      /* +0x38 */
        } QUERY_INFORMATION;
        struct {
            ULONG Oid;              /* +0x20 */
            ULONG Pad;
            PVOID InformationBuffer;/* +0x28 */
            ULONG InformationBufferLength;/* +0x30 */
            ULONG BytesRead;        /* +0x34 */
            ULONG BytesNeeded;      /* +0x38 */
        } SET_INFORMATION;
    } DATA;
} NDIS_OID_REQUEST;

typedef struct _NET_BUFFER {
    struct _NET_BUFFER *Next;       /* +0x00 */
    MDL *CurrentMdl;                /* +0x08 */
    ULONG CurrentMdlOffset;         /* +0x10 */
    ULONG Pad0;
    ULONG DataLength;               /* +0x18 */
    ULONG Pad1;
    MDL *MdlChain;                  /* +0x20 */
    ULONG DataOffset;               /* +0x28 */
} NET_BUFFER;

typedef struct _NET_BUFFER_LIST {
    struct _NET_BUFFER_LIST *Next;  /* +0x00 */
    NET_BUFFER *FirstNetBuffer;     /* +0x08 */
    UCHAR Opaque1[0x50];            /* +0x10..0x5F */
    PVOID MiniportReserved[2];      /* +0x60 */
    UCHAR Opaque2[0x1C];            /* +0x70..0x8B */
    NDIS_STATUS Status;             /* +0x8C (140) */
} NET_BUFFER_LIST;

typedef struct _NET_BUFFER_LIST_POOL_PARAMETERS {
    NDIS_OBJECT_HEADER Header;      /* Type=0x80, Rev=1, Size=0x18 */
    UCHAR ProtocolId;               /* +0x04 */
    BOOLEAN fAllocateNetBuffer;     /* +0x05 */
    USHORT ContextSize;             /* +0x06 */
    ULONG PoolTag;                  /* +0x08 */
    ULONG DataSize;                 /* +0x0C */
    ULONG Flags;                    /* +0x10 */
    ULONG Pad0;
} NET_BUFFER_LIST_POOL_PARAMETERS;

typedef struct _NDIS_DEVICE_OBJECT_ATTRIBUTES {
    NDIS_OBJECT_HEADER Header;      /* Type=0xA5, Rev=1, Size=0x38 */
    ULONG Pad0;
    PUNICODE_STRING DeviceName;     /* +0x08 */
    PUNICODE_STRING SymbolicName;   /* +0x10 */
    PVOID *MajorFunctions;          /* +0x18 */
    ULONG ExtensionSize;            /* +0x20 */
    ULONG Pad1;
    PVOID DefaultSDDLString;        /* +0x28 */
    PVOID DeviceClassGuid;          /* +0x30 */
} NDIS_DEVICE_OBJECT_ATTRIBUTES;

typedef struct _NDIS_STATISTICS_INFO {
    NDIS_OBJECT_HEADER Header;      /* Type=0x80, Rev=1, Size=0x98 */
    ULONG SupportedStatistics;
    ULONGLONG ifInDiscards;
    ULONGLONG ifInErrors;
    ULONGLONG ifHCInOctets;
    ULONGLONG ifHCInUcastPkts;
    ULONGLONG ifHCInMulticastPkts;
    ULONGLONG ifHCInBroadcastPkts;
    ULONGLONG ifHCOutOctets;
    ULONGLONG ifHCOutUcastPkts;
    ULONGLONG ifHCOutMulticastPkts;
    ULONGLONG ifHCOutBroadcastPkts;
    ULONGLONG ifOutErrors;
    ULONGLONG ifOutDiscards;
    ULONGLONG ifHCInUcastOctets;
    ULONGLONG ifHCInMulticastOctets;
    ULONGLONG ifHCInBroadcastOctets;
    ULONGLONG ifHCOutUcastOctets;
    ULONGLONG ifHCOutMulticastOctets;
    ULONGLONG ifHCOutBroadcastOctets;
} NDIS_STATISTICS_INFO;

_Static_assert(sizeof(NDIS_MINIPORT_DRIVER_CHARACTERISTICS) == 0xA0, "DriverChars size");
_Static_assert(offsetof(NDIS_MINIPORT_DRIVER_CHARACTERISTICS, InitializeHandlerEx) == 0x18, "InitEx off");
_Static_assert(offsetof(NDIS_MINIPORT_DRIVER_CHARACTERISTICS, SendNetBufferListsHandler) == 0x48, "SendNBL off");
_Static_assert(sizeof(NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES) == 0x20, "RegAttr size");
_Static_assert(sizeof(NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES) == 0xE0, "GenAttr size");
_Static_assert(offsetof(NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES, PermanentMacAddress) == 0x5E, "PermMac off");
_Static_assert(offsetof(NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES, SupportedOidList) == 0xC8, "OidList off");
_Static_assert(sizeof(NDIS_LINK_STATE) == 0x28, "LinkState size");
_Static_assert(sizeof(NDIS_STATUS_INDICATION) == 0x70, "StatusInd size");
_Static_assert(offsetof(NDIS_STATUS_INDICATION, StatusBuffer) == 0x30, "StatusBuf off");
_Static_assert(offsetof(NET_BUFFER_LIST, Status) == 0x8C, "NBL Status off");
_Static_assert(sizeof(NDIS_DEVICE_OBJECT_ATTRIBUTES) == 0x38, "DevObjAttr size");
_Static_assert(sizeof(NDIS_STATISTICS_INFO) == 0x98, "StatInfo size");

/* ---------- IEEE 802.11 Per-TID 64-Slot RX Block Ack Reorder Engine ----------
 * MT6639 (Connac3) offloads ADDBA negotiation in FW (UNI_CMD_STAREC_BA_OFFLOAD),
 * while RX A-MPDU sequence-number reordering is performed on the host (matching
 * stock wlan_drv_gen4m_eap_6639.ko qmProcessPktWithReordering / qmInsertReorderPkt).
 * Without host RX reorder, any 1-MPDU air retry delivers 30-60 out-of-order TCP
 * segments to Windows -> DUP-ACK storm -> TCP cwnd collapse.
 */
#define O1_RX_BA_TIDS  8u
#define O1_RX_BA_WIN   64u
#define O1_RX_BA_MASK  (O1_RX_BA_WIN - 1u)

typedef struct _O1_RX_BA_TID {
    int active;
    int bar_ssn_valid;                   /* CFG_SUPPORT_RX_OOR_BAR: RX6 BAR arrived ahead of RX4 data */
    int last_rcvd_valid;
    uint16_t win_start;                  /* Next expected 12-bit SN (0..4095) */
    uint16_t win_size;                   /* Negotiated window size (1..64) */
    uint16_t buffered_slots;             /* Number of non-empty slots in slots[] */
    uint16_t bar_ssn;                    /* Last BAR SSN for OOR-BAR grace delivery */
    uint16_t last_rcvd_sn;               /* Last delivered/accepted SN before/after BAR */
    uint16_t pad0;
    LONGLONG oldest_qpc;                 /* QPC timestamp of waiting hole */
    NET_BUFFER_LIST *slots[O1_RX_BA_WIN];
    NET_BUFFER_LIST *tails[O1_RX_BA_WIN];
    uint16_t slot_cnt[O1_RX_BA_WIN];
} O1_RX_BA_TID;

typedef struct _O1_RX_BA_STATS {
    uint32_t ooo;
    uint32_t dup;
    uint32_t to;
    uint32_t bar;
    uint32_t oor_bar;
} O1_RX_BA_STATS;

static inline int o1_sn_smaller(uint16_t a, uint16_t b)
{
    uint16_t d = (uint16_t)((b - a) & 0x0FFFu);
    return (d > 0u && d < 2048u) ? 1 : 0;
}

typedef void (*O1_NBL_DROP_FN)(NET_BUFFER_LIST *nbl);

static void o1_ba_append_chain(NET_BUFFER_LIST *chain_head, NET_BUFFER_LIST *chain_tail, uint32_t chain_cnt,
                               NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt)
{
    if (!chain_head || chain_cnt == 0u) return;
    chain_tail->Next = NULL;
    if (*out_tail) (*out_tail)->Next = chain_head;
    else *out_head = chain_head;
    *out_tail = chain_tail;
    *out_cnt += chain_cnt;
}

static void o1_ba_emit_slot(O1_RX_BA_TID *ba, uint32_t idx,
                            NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt)
{
    if (!ba->slots[idx]) return;
    o1_ba_append_chain(ba->slots[idx], ba->tails[idx], ba->slot_cnt[idx], out_head, out_tail, out_cnt);
    ba->slots[idx] = NULL;
    ba->tails[idx] = NULL;
    ba->slot_cnt[idx] = 0u;
    if (ba->buffered_slots > 0u) ba->buffered_slots--;
}

static void o1_ba_drain_consecutive(O1_RX_BA_TID *ba,
                                    NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt)
{
    for (uint32_t guard = 0u; guard < O1_RX_BA_WIN; ++guard) {
        uint32_t idx = ba->win_start & O1_RX_BA_MASK;
        if (!ba->slots[idx]) break;
        o1_ba_emit_slot(ba, idx, out_head, out_tail, out_cnt);
        ba->win_start = (uint16_t)((ba->win_start + 1u) & 0x0FFFu);
    }
    if (ba->buffered_slots == 0u) ba->oldest_qpc = 0;
}

static void o1_ba_advance_to(O1_RX_BA_TID *ba, uint16_t target_sn, LONGLONG now_qpc,
                             NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt)
{
    uint16_t diff = (uint16_t)((target_sn - ba->win_start) & 0x0FFFu);
    if (diff == 0u || diff >= 2048u) return;
    uint32_t steps = (diff > O1_RX_BA_WIN) ? O1_RX_BA_WIN : (uint32_t)diff;
    for (uint32_t i = 0u; i < steps; ++i) {
        uint32_t idx = ba->win_start & O1_RX_BA_MASK;
        if (ba->slots[idx]) o1_ba_emit_slot(ba, idx, out_head, out_tail, out_cnt);
        ba->win_start = (uint16_t)((ba->win_start + 1u) & 0x0FFFu);
    }
    ba->win_start = (uint16_t)(target_sn & 0x0FFFu);
    o1_ba_drain_consecutive(ba, out_head, out_tail, out_cnt);
    if (ba->buffered_slots > 0u) ba->oldest_qpc = now_qpc;
}

static void o1_ba_flush_all(O1_RX_BA_TID *ba,
                            NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt)
{
    if (!ba->active && ba->buffered_slots == 0u) return;
    for (uint32_t i = 0u; i < O1_RX_BA_WIN; ++i) {
        uint32_t idx = (ba->win_start + i) & O1_RX_BA_MASK;
        if (ba->slots[idx]) o1_ba_emit_slot(ba, idx, out_head, out_tail, out_cnt);
    }
    ba->buffered_slots = 0u;
    ba->oldest_qpc = 0;
}

static void o1_ba_drop_all(O1_RX_BA_TID *ba, O1_NBL_DROP_FN drop_fn)
{
    for (uint32_t i = 0u; i < O1_RX_BA_WIN; ++i) {
        if (ba->slots[i]) {
            if (drop_fn) drop_fn(ba->slots[i]);
            ba->slots[i] = NULL;
            ba->tails[i] = NULL;
            ba->slot_cnt[i] = 0u;
        }
    }
    ba->active = 0;
    ba->bar_ssn_valid = 0;
    ba->last_rcvd_valid = 0;
    ba->win_start = 0u;
    ba->win_size = O1_RX_BA_WIN;
    ba->buffered_slots = 0u;
    ba->bar_ssn = 0u;
    ba->last_rcvd_sn = 0u;
    ba->oldest_qpc = 0;
}

static void o1_ba_init(O1_RX_BA_TID *ba, uint16_t ssn, uint16_t win_size,
                       NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt)
{
    if (out_head && out_tail && out_cnt) o1_ba_flush_all(ba, out_head, out_tail, out_cnt);
    ba->active = 1;
    ba->bar_ssn_valid = 0;
    ba->last_rcvd_valid = 0;
    ba->win_start = (uint16_t)(ssn & 0x0FFFu);
    ba->win_size = (win_size >= 1u && win_size <= O1_RX_BA_WIN) ? win_size : O1_RX_BA_WIN;
    ba->buffered_slots = 0u;
    ba->bar_ssn = 0u;
    ba->last_rcvd_sn = 0u;
    ba->oldest_qpc = 0;
}

/* pf: Connac3 RXD DW4[1:0] verified from stock gen4m nic_rx.h:
 *   0 = RX_PAYLOAD_FORMAT_MSDU
 *   3 = RX_PAYLOAD_FORMAT_FIRST_SUB_AMSDU
 *   2 = RX_PAYLOAD_FORMAT_MIDDLE_SUB_AMSDU
 *   1 = RX_PAYLOAD_FORMAT_LAST_SUB_AMSDU
 */
#define O1_RX_PF_MSDU           0u
#define O1_RX_PF_LAST_AMSDU     1u
#define O1_RX_PF_MID_AMSDU      2u
#define O1_RX_PF_FIRST_AMSDU    3u

static void o1_ba_feed(O1_RX_BA_TID *ba, uint16_t ssn, uint8_t pf, NET_BUFFER_LIST *nbl, LONGLONG now_qpc,
                       NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt,
                       O1_NBL_DROP_FN drop_fn, O1_RX_BA_STATS *st)
{
    ssn &= 0x0FFFu;
    nbl->Next = NULL;
    if (!ba->active) {
        ba->active = 1;
        ba->bar_ssn_valid = 0;
        ba->last_rcvd_valid = 0;
        ba->win_start = ssn;
        ba->win_size = O1_RX_BA_WIN;
        ba->buffered_slots = 0u;
        ba->bar_ssn = 0u;
        ba->last_rcvd_sn = 0u;
        ba->oldest_qpc = 0;
    }

    uint16_t diff = (uint16_t)((ssn - ba->win_start) & 0x0FFFu);
    if (diff >= 2048u) {
        /* Stock gen4m CFG_SUPPORT_RX_OOR_BAR: RX6 BAR can arrive before data still queued in RX4.
         * Deliver in-order/A-MSDU frames behind bar_ssn instead of dropping them as duplicates! */
        if (ba->bar_ssn_valid && o1_sn_smaller(ssn, ba->bar_ssn) &&
            (!ba->last_rcvd_valid || ssn == ba->last_rcvd_sn || o1_sn_smaller(ba->last_rcvd_sn, ssn))) {
            ba->last_rcvd_sn = ssn;
            ba->last_rcvd_valid = 1;
            o1_ba_append_chain(nbl, nbl, 1u, out_head, out_tail, out_cnt);
            if (st) st->oor_bar++;
            return;
        }
        if (drop_fn) drop_fn(nbl);
        if (st) st->dup++;
        return;
    }
    if (ba->bar_ssn_valid && (ssn == ba->bar_ssn || o1_sn_smaller(ba->bar_ssn, ssn))) {
        ba->bar_ssn_valid = 0;
        ba->bar_ssn = 0u;
    }
    ba->last_rcvd_sn = ssn;
    ba->last_rcvd_valid = 1;
    if (diff >= ba->win_size) {
        uint16_t target = (uint16_t)((ssn - (ba->win_size - 1u)) & 0x0FFFu);
        o1_ba_advance_to(ba, target, now_qpc, out_head, out_tail, out_cnt);
        diff = (uint16_t)((ssn - ba->win_start) & 0x0FFFu);
    }

    if (diff == 0u) {
        uint32_t idx = ssn & O1_RX_BA_MASK;
        if (ba->slots[idx]) o1_ba_emit_slot(ba, idx, out_head, out_tail, out_cnt);
        o1_ba_append_chain(nbl, nbl, 1u, out_head, out_tail, out_cnt);
        if (pf == O1_RX_PF_MSDU || pf == O1_RX_PF_LAST_AMSDU) {
            ba->win_start = (uint16_t)((ba->win_start + 1u) & 0x0FFFu);
            o1_ba_drain_consecutive(ba, out_head, out_tail, out_cnt);
            if (ba->buffered_slots > 0u) ba->oldest_qpc = now_qpc;
        }
        return;
    }

    /* Out-of-order inside reorder window [1 .. win_size - 1] */
    uint32_t idx = ssn & O1_RX_BA_MASK;
    if (!ba->slots[idx]) {
        ba->slots[idx] = nbl;
        ba->tails[idx] = nbl;
        ba->slot_cnt[idx] = 1u;
        ba->buffered_slots++;
        if (ba->oldest_qpc == 0) ba->oldest_qpc = now_qpc;
        if (st) st->ooo++;
    } else if (pf == O1_RX_PF_MID_AMSDU || pf == O1_RX_PF_LAST_AMSDU) {
        /* Additional A-MSDU middle (pf=2) or last (pf=1) subframe sharing the same SN */
        ba->tails[idx]->Next = nbl;
        ba->tails[idx] = nbl;
        ba->slot_cnt[idx]++;
    } else {
        if (drop_fn) drop_fn(nbl);
        if (st) st->dup++;
    }
}

static void o1_ba_bar(O1_RX_BA_TID *ba, uint16_t bar_ssn, LONGLONG now_qpc,
                      NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt,
                      O1_RX_BA_STATS *st)
{
    if (!ba->active) return;
    uint16_t target = (uint16_t)(bar_ssn & 0x0FFFu);
    if (st) st->bar++;
    if (o1_sn_smaller(ba->win_start, target)) {
        ba->bar_ssn = target;
        ba->bar_ssn_valid = 1;
    }
    o1_ba_advance_to(ba, target, now_qpc, out_head, out_tail, out_cnt);
}

static int o1_ba_flush_expired(O1_RX_BA_TID *ba, LONGLONG now_qpc, LONGLONG timeout_ticks,
                               NET_BUFFER_LIST **out_head, NET_BUFFER_LIST **out_tail, uint32_t *out_cnt,
                               O1_RX_BA_STATS *st)
{
    if (!ba->active || ba->buffered_slots == 0u || ba->oldest_qpc == 0 || timeout_ticks <= 0) return 0;
    if ((now_qpc - ba->oldest_qpc) < timeout_ticks) return 0;
    for (uint32_t i = 0u; i < O1_RX_BA_WIN; ++i) {
        uint32_t idx = ba->win_start & O1_RX_BA_MASK;
        if (ba->slots[idx]) break;
        ba->win_start = (uint16_t)((ba->win_start + 1u) & 0x0FFFu);
    }
    o1_ba_drain_consecutive(ba, out_head, out_tail, out_cnt);
    if (ba->buffered_slots > 0u) ba->oldest_qpc = now_qpc;
    if (st) st->to++;
    return 1;
}

/* ---------- Little-Endian + Protocol Encoding & Reliability Helpers (Host-Testable) ---------- */

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t get_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* MT6639 Connac3 UNI_CMD_STAREC_STATE (tag=7) uses 0-indexed STA_STATE_* values
 * (verified from stock wlan_drv_gen4m_eap_6639.ko cnmStaRecChangeState / nicUniCmdStaRecTagState):
 *   0 = STA_STATE_1 (Unauthenticated / Unassociated)
 *   1 = STA_STATE_2 (Authenticated / Unassociated)
 *   2 = STA_STATE_3 (Authenticated & Associated 鈥?full HT/VHT/RA/BA_OFFLOAD active)
 */
#define O1_STA_STATE_1          0u
#define O1_STA_STATE_2          1u
#define O1_STA_STATE_3          2u
#define O1_AMSDU_MAX_LEN_VHT    11454u /* 0x2CBE, verified in wlanInitFeatureOptionImpl */
#define O1_AMSDU_MAX_LEN_HT     3839u

typedef struct _O1_STAREC_ENC_PARAMS {
    uint8_t  bssid[6];
    uint8_t  ch;
    int8_t   rssi;
    uint8_t  st_val;   /* Strictly 0 (STA_STATE_1), 1 (STA_STATE_2), or 2 (STA_STATE_3) */
    uint8_t  has_ht;
    uint8_t  ht_bw40;
    uint8_t  has_vht;
    uint8_t  has_wmm;
    uint16_t aid;
    uint16_t ht_cap;
    uint16_t extra;
    uint32_t ctype;
    uint32_t vht_cap;
} O1_STAREC_ENC_PARAMS;

static uint32_t o1_encode_starec_payload(uint8_t *p, size_t cap, uint8_t widx, const O1_STAREC_ENC_PARAMS *sp)
{
    if (!p || !sp || cap < 160u || sp->st_val > O1_STA_STATE_3) return 0u;
    for (size_t i = 0; i < 160u; ++i) p[i] = 0u;

    int is5g = (sp->ch > 14u);
    p[1] = widx;

    /* TLV: UNI_CMD_STAREC_BASIC (tag=0, len=20) verified from nicUniCmdStaRecTagBasic (0x222ec4):
     *   p[16]=ucConnectionState(1), p[17]=ucIsQoSSta, p[18..19]=u2AssocId, p[26..27]=u2ExtraInfo
     */
    put_le16(p + 8u, 0u);
    put_le16(p + 10u, 20u);
    put_le32(p + 12u, sp->ctype);
    p[16] = 1u;
    p[17] = ((sp->has_ht || sp->has_vht || sp->has_wmm) && sp->st_val >= O1_STA_STATE_2) ? 1u : 0u;
    put_le16(p + 18u, (sp->st_val == O1_STA_STATE_3) ? sp->aid : 0u);
    for (unsigned i = 0; i < 6u; ++i) p[20u + i] = sp->bssid[i];
    put_le16(p + 26u, sp->extra);

    /* TLV: UNI_CMD_STAREC_STATE (tag=7, len=16): 0-indexed STA_STATE_1/2/3 = 0/1/2 */
    put_le16(p + 28u, 7u);
    put_le16(p + 30u, 16u);
    p[32] = sp->st_val;

    /* TLV: UNI_CMD_STAREC_PHY_INFO (tag=0x15, len=12) verified from nicUniCmdStaRecTagPhyInfo (0x22301c):
     *   p[50]=ucDesiredPhyTypeSet, p[51]=ucAmpduParam, p[52]=ucRtsPolicy, p[53]=ucRCPI
     */
    put_le16(p + 44u, 0x15u);
    put_le16(p + 46u, 12u);
    put_le16(p + 48u, is5g ? 0x0FF0u : 0x0FFFu);
    uint8_t phy_set = is5g ? ((sp->has_vht ? 0x20u : 0u) | (sp->has_ht ? 0x10u : 0u) | 0x08u)
                           : ((sp->has_ht ? 0x10u : 0u) | 0x03u);
    p[50] = phy_set;
    p[51] = (sp->st_val == O1_STA_STATE_3 && sp->has_ht) ? 0x1Bu : 0u; /* 64KB max A-MPDU, 8us spacing */
    p[52] = (sp->st_val == O1_STA_STATE_3) ? 1u : 0u;                  /* ucRtsPolicy = 1 at STA_STATE_3 */
    int rcpi = ((int)sp->rssi + 110) * 2;
    if (rcpi < 40) rcpi = 40;
    if (rcpi > 200) rcpi = 200;
    p[53] = (uint8_t)rcpi;
    uint32_t off = 56u;

    if (sp->st_val == O1_STA_STATE_3) {
        if (sp->has_ht) {
            /* TLV: UNI_CMD_STAREC_HT_INFO (tag=9, len=8) */
            uint16_t htc = (uint16_t)((sp->ht_cap ? sp->ht_cap : 0x01EFu) & 0x01EFu);
            if (!sp->ht_bw40) htc &= (uint16_t)~0x0002u;
            put_le16(p + off, 9u);
            put_le16(p + off + 2u, 8u);
            put_le16(p + off + 4u, htc);
            off += 8u;
        }
        if (is5g && sp->has_vht) {
            /* TLV: UNI_CMD_STAREC_VHT_INFO (tag=10, len=16) */
            uint32_t vhtc = (sp->vht_cap ? sp->vht_cap : 0x338001B2u) & 0x338001B2u;
            if (!vhtc) vhtc = 0x000000B2u;
            put_le16(p + off, 10u);
            put_le16(p + off + 2u, 16u);
            put_le32(p + off + 4u, vhtc);
            put_le16(p + off + 8u,  0xFFFAu); /* 2x2 VHT MCS 0-9 RX */
            put_le16(p + off + 10u, 0xFFFAu); /* 2x2 VHT MCS 0-9 TX */
            off += 16u;
        }
        /* TLV: UNI_CMD_STAREC_RA (tag=1, len=16) verified from nicUniCmdStaRecTagRA */
        put_le16(p + off, 1u);
        put_le16(p + off + 2u, 16u);
        put_le16(p + off + 4u, is5g ? 0x0FF0u : 0x0FFFu);
        if (sp->has_ht) { p[off + 6u] = 0xFFu; p[off + 7u] = 0xFFu; } /* 2x2 HT MCS 0-15 */
        off += 16u;
        if (sp->has_ht || sp->has_vht) {
            /* TLV: UNI_CMD_STAREC_BA_OFFLOAD (tag=0x0016, len=16) verified from nicUniCmdStaRecTagBAOffload */
            put_le16(p + off,      0x0016u);
            put_le16(p + off + 2u, 16u);
            p[off + 4u] = 1u;  /* ucTxAmpdu = 1 */
            p[off + 5u] = 1u;  /* ucRxAmpdu = 1 */
            p[off + 6u] = 1u;  /* ucTxAmsduInAmpdu = 1 */
            p[off + 7u] = 1u;  /* ucRxAmsduInAmpdu = 1 */
            put_le32(p + off + 8u, (is5g && sp->has_vht) ? O1_AMSDU_MAX_LEN_VHT : O1_AMSDU_MAX_LEN_HT);
            put_le16(p + off + 12u, 64u); /* u2TxBaSize = 64 */
            put_le16(p + off + 14u, 64u); /* u2RxBaSize = 64 */
            off += 16u;
        }
    }
    return off;
}

/* Matches stock nicUniCmdBssInfoTagBasic (0x220c3c..0x220c80) ucPhyMode bitmask:
 *   5G OFDM+HT+VHT = 0x01 | 0x18 | 0x20 = 0x39; 5G HT = 0x19; 5G legacy = 0x01
 *   2.4G B+G+HT    = 0x06 | 0x18 = 0x1E;        2.4G legacy = 0x06
 */
static uint8_t o1_compute_bss_phymode(int is5g, int has_ht, int has_vht)
{
    uint8_t mode = is5g ? 0x01u : 0x06u;
    if (has_ht) mode |= 0x18u;
    if (is5g && has_vht) mode |= 0x20u;
    return mode;
}

/* Matches stock nic_txd_v3_compose (0x237008): set DW6 bit 28 (AMSDU_CAP_UTX) on QoS data frames */
static uint32_t o1_txd_dw6_for_data(int is_qos_data)
{
    return is_qos_data ? 0x1000001Cu : 0x0000001Cu;
}

/* Strict SPMI / FF-A bus lock gate: NEVER proceed lockless when event is NULL or wait failed */
static int o1_spmi_lock_should_proceed(const void *sync_event, NTSTATUS wait_status)
{
    return (sync_event != NULL && wait_status == STATUS_SUCCESS) ? 1 : 0;
}

/* Pre-allocated 512-slot page-aligned RX buffer + MDL slab (0 ExAllocatePool2 & 0 NdisAllocateMdl on hot path) */
#define O1_RX_SLAB_CNT      512u
#define O1_RX_SLAB_STRIDE   2048u
#define O1_RX_SLAB_MASK     0xFFFFFFFFFFFF0000ULL
#define O1_RX_SLAB_TAG      0x534C414200000000ULL /* 'SLAB' << 32 (disjoint from ARM64 kernel VA 0xFFFF...) */

typedef struct _O1_RX_SLAB_STACK {
    uint16_t free_idx[O1_RX_SLAB_CNT];
    uint8_t  in_use[O1_RX_SLAB_CNT];
    uint32_t top;
    uint32_t cap;
} O1_RX_SLAB_STACK;

static inline void o1_rx_slab_init(O1_RX_SLAB_STACK *s, uint32_t cnt)
{
    if (!s) return;
    if (cnt > O1_RX_SLAB_CNT) cnt = O1_RX_SLAB_CNT;
    s->cap = cnt;
    s->top = cnt;
    for (uint32_t i = 0u; i < cnt; ++i) {
        s->free_idx[i] = (uint16_t)(cnt - 1u - i);
        s->in_use[i] = 0u;
    }
}

static inline int o1_rx_slab_pop(O1_RX_SLAB_STACK *s)
{
    if (!s || s->top == 0u) return -1;
    uint16_t idx = s->free_idx[--s->top];
    if (idx >= s->cap) return -1;
    s->in_use[idx] = 1u;
    return (int)idx;
}

static inline int o1_rx_slab_push(O1_RX_SLAB_STACK *s, uint32_t idx)
{
    if (!s || idx >= s->cap || !s->in_use[idx] || s->top >= s->cap) return 0;
    s->in_use[idx] = 0u;
    s->free_idx[s->top++] = (uint16_t)idx;
    return 1;
}

/* PRJ-060 hard fence: PERI_CRG / PERI_IOM / PERI_IOC strictly restricted to [0x000, 0x800) */
#define O1WIFI_PRJ060_SAFE_LIMIT    0x800u

static int o1wifi_is_prj060_safe(uint32_t offset, uint32_t width)
{
    return (width > 0u && width <= O1WIFI_PRJ060_SAFE_LIMIT &&
            offset <= O1WIFI_PRJ060_SAFE_LIMIT - width) ? 1 : 0;
}

static int o1_wifi_needs_cold_reset(int fw_ready, int pcie_up, int dma_started)
{
    return (!fw_ready && (pcie_up || dma_started)) ? 1 : 0;
}

/* Verified against stock jinghu/dijun wlan_drv_gen4m_eap_6639.ko:
 *   halToggleWfsysRst (0x1cdfac) -> mt6639HalCbInfraRguWfRst (0x245128) -> mt6639GetSemaphore (0x2452d8)
 *   -> mt6639HalPollWfsysSwInitDone (0x245464)
 *   CB_INFRA_RGU_WF_SUBSYS_RST = 0x70028600 -> BAR0 + 0x001F8600 (bit 4 = 0x10 WF_SUBSYS_SW_RST)
 *   CONN_INFRA_PCIE2AP_REMAP   = 0x7C021008 -> BAR0 + 0x000D1008 (map 0x1807 -> read BAR0 + 0x00040000)
 *   WF_TOP_CFG_ON_ROMCODE_IDX  = 0x81021604 -> BAR0 + 0x000C1604 (0x1D1E = ROM ready, 0xDEAD1234 = RAM running)
 */
#define O1_ROMCODE_READY            0x1D1Eu
#define O1_ROMCODE_RAM_RUNNING      0xDEAD1234u
#define O1_REG_CB_RGU_WF_RST        0x001F8600u
#define O1_CB_RGU_WF_RST_BIT        0x00000010u
#define O1_REG_CONN_PCIE2AP_SEMA    0x000D1008u
#define O1_REG_ROMCODE_IDX          0x000C1604u
#define O1_GLO_BUSY_MASK            ((1u << 1) | (1u << 3))
#define O1_HSS2_PCIE1_NEED_MASK     (0x0200C003u | 0x01002B00u | 0x00000080u)
#define O1_MT6639_VID_DID           0x663914C3u
#define O1_MT6639_CONN_HIF_ID       0x03010002u

static int o1_wifi_needs_wfsys_reset(uint32_t rom_idx, uint32_t glo_cfg)
{
    if (rom_idx != O1_ROMCODE_READY) return 1;
    if ((glo_cfg & O1_GLO_BUSY_MASK) != 0u) return 1;
    return 0;
}

/* Verified hot-reload safety gate (v1.0.0.24):
 * After mp_halt() performs WFSYS_SW_RST -> rom=0x1D1E, PCIe RC1 remains in L0 with PHY SRAM
 * already loaded (phy+0x20 bit0=1). Writing 80 KiB to phyApb+0x20000 or pulsing WF_RST_N/PERST#
 * while LTSSM is active causes a hard SoC bus hang during pnputil hot-upgrade / disable-enable.
 * Reuse the live RC1 link when clocks, PLL, resets, PHY SRAM done, and LTSSM L0 are all intact.
 */
static int o1_pcie1_can_reuse_live_link(uint32_t gpio4_ext, uint32_t pll_stat,
                                        uint32_t hss2_rst_ro, uint32_t phy_ext_done,
                                        uint32_t ctrl_1b0, uint32_t ctrl_1b4)
{
    if ((gpio4_ext & 5u) != 5u) return 0; /* WF_RST_N (bit0) + CONNV3_PMIC_EN (bit2) must be HIGH */
    if ((pll_stat & 1u) == 0u || pll_stat == 0xFFFFFFFFu) return 0;
    if (hss2_rst_ro == 0xFFFFFFFFu || (hss2_rst_ro & O1_HSS2_PCIE1_NEED_MASK) != O1_HSS2_PCIE1_NEED_MASK) return 0;
    if ((phy_ext_done & 1u) == 0u || phy_ext_done == 0xFFFFFFFFu) return 0;
    if ((ctrl_1b0 & 0x20u) == 0u || (ctrl_1b4 & 1u) == 0u) return 0;
    return 1;
}

static int o1_pcie1_should_load_phy_sram(uint32_t phy_ext_done)
{
    return ((phy_ext_done & 1u) == 0u) ? 1 : 0;
}

typedef enum _O1_HALT_STEP {
    O1_HALT_STEP_DEAUTH_BSS = 1,
    O1_HALT_STEP_STOP_WFDMA = 2,
    O1_HALT_STEP_CLEAR_BME  = 3,
    O1_HALT_STEP_WFSYS_RST  = 4,
    O1_HALT_STEP_UNMAP_MMIO = 5,
    O1_HALT_STEP_FREE_DMA   = 6
} O1_HALT_STEP;

/* Strict halt teardown ordering: never free DMA pool/EMI before WFDMA stop + BME clear + WFSYS_SW_RST */
static uint32_t o1_build_halt_plan(int fw_ready, int bss_active, int pcie_up, int has_bar0,
                                   int has_mmio, int has_dma, uint8_t out_steps[8])
{
    uint32_t n = 0u;
    if (!out_steps) return 0u;
    if (fw_ready && bss_active && pcie_up && has_bar0 && has_dma)
        out_steps[n++] = (uint8_t)O1_HALT_STEP_DEAUTH_BSS;
    if (pcie_up && has_bar0) {
        out_steps[n++] = (uint8_t)O1_HALT_STEP_STOP_WFDMA;
        out_steps[n++] = (uint8_t)O1_HALT_STEP_CLEAR_BME;
        out_steps[n++] = (uint8_t)O1_HALT_STEP_WFSYS_RST;
    }
    if (has_mmio)
        out_steps[n++] = (uint8_t)O1_HALT_STEP_UNMAP_MMIO;
    if (has_dma)
        out_steps[n++] = (uint8_t)O1_HALT_STEP_FREE_DMA;
    return n;
}

/* Verified against stock jinghu/dijun wlan_drv_gen4m_eap_6639.ko:
 *   wlanSetRxBaSize (0x027e38) -> wlanoidSetAddbaReject (0x037058, CMD 0x20, fgReject=0)
 *   -> nicUniCmdSetRxAmpdu (0x2275c8): `cmp w8,#0; cset w8,eq`
 *   writes byte[8] = !fgReject = 1 (ENABLE RX AMPDU / ACCEPT ADDBA) into cid=0x001F tag=1!
 *   v20/v21 wrongly sent byte[8]=0 on tag=1, which caused FW to reject all AP ADDBA Requests (ba_rx=0)!
 */
#define O1_BA_OFFLOAD_TAG_TX_AMPDU  0u
#define O1_BA_OFFLOAD_TAG_RX_AMPDU  1u

static void o1_build_ampdu_global_cmd(uint8_t out[12], uint16_t tag, int enable)
{
    for (uint32_t i = 0u; i < 12u; ++i) out[i] = 0u;
    out[4] = (uint8_t)(tag & 0xFFu);
    out[5] = (uint8_t)((tag >> 8) & 0xFFu);
    out[6] = 8u;
    out[7] = 0u;
    out[8] = enable ? 1u : 0u;
}

static uint16_t o1_ba_next_sn(uint16_t ssn)
{
    return (uint16_t)((ssn + 1u) & 0x0FFFu);
}

#ifndef O1WIFI_HOST_TEST

/* ---------- Imports ---------- */
__declspec(dllimport) PVOID ExAllocatePool2(ULONGLONG Flags, size_t NumberOfBytes, ULONG Tag);
__declspec(dllimport) void ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) ULONG ExSetTimerResolution(ULONG DesiredTime, BOOLEAN SetResolution);
__declspec(dllimport) void KeInitializeSpinLock(KSPIN_LOCK *Lock);
__declspec(dllimport) KIRQL KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *Lock);
__declspec(dllimport) void KeReleaseSpinLock(KSPIN_LOCK *Lock, KIRQL NewIrql);
__declspec(dllimport) void KeInitializeEvent(KEVENT *Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, char WaitMode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) void KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) void KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *PreviousAffinity);
__declspec(dllimport) LONGLONG KeQueryPerformanceCounter(LONGLONG *PerformanceFrequency);
__declspec(dllimport) void KeQuerySystemTimePrecise(LONGLONG *CurrentTime);
__declspec(dllimport) PVOID MmMapIoSpace(LONGLONG PhysicalAddress, size_t NumberOfBytes, ULONG CacheType);
__declspec(dllimport) void MmUnmapIoSpace(PVOID BaseAddress, size_t NumberOfBytes);
__declspec(dllimport) PVOID MmAllocateContiguousMemorySpecifyCache(size_t NumberOfBytes, LONGLONG Lowest, LONGLONG Highest, LONGLONG Boundary, ULONG CacheType);
__declspec(dllimport) void MmFreeContiguousMemorySpecifyCache(PVOID BaseAddress, size_t NumberOfBytes, ULONG CacheType);
__declspec(dllimport) LONGLONG MmGetPhysicalAddress(PVOID BaseAddress);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInformation);
__declspec(dllimport) void ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LONGLONG *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwReadFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LONGLONG *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LONGLONG *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwFlushBuffersFile(HANDLE FileHandle, IO_STATUS_BLOCK *IoStatusBlock);
__declspec(dllimport) NTSTATUS ZwQueryInformationFile(HANDLE FileHandle, IO_STATUS_BLOCK *IoStatusBlock, PVOID FileInformation, ULONG Length, ULONG FileInformationClass);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) void RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) KEVENT *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) void IofCompleteRequest(IRP *Irp, char PriorityBoost);

__declspec(dllimport) NDIS_STATUS NdisMRegisterMiniportDriver(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath, NDIS_HANDLE MiniportDriverContext, NDIS_MINIPORT_DRIVER_CHARACTERISTICS *Chars, NDIS_HANDLE *NdisMiniportDriverHandle);
__declspec(dllimport) void NdisMDeregisterMiniportDriver(NDIS_HANDLE NdisMiniportDriverHandle);
__declspec(dllimport) NDIS_STATUS NdisMSetMiniportAttributes(NDIS_HANDLE MiniportAdapterHandle, PVOID Attributes);
__declspec(dllimport) void NdisMIndicateStatusEx(NDIS_HANDLE MiniportAdapterHandle, NDIS_STATUS_INDICATION *StatusIndication);
__declspec(dllimport) void NdisMIndicateReceiveNetBufferLists(NDIS_HANDLE MiniportAdapterHandle, NET_BUFFER_LIST *NetBufferLists, ULONG PortNumber, ULONG NumberOfNetBufferLists, ULONG ReceiveFlags);
__declspec(dllimport) void NdisMSendNetBufferListsComplete(NDIS_HANDLE MiniportAdapterHandle, NET_BUFFER_LIST *NetBufferLists, ULONG SendCompleteFlags);
__declspec(dllimport) NDIS_HANDLE NdisAllocateNetBufferListPool(NDIS_HANDLE NdisHandle, NET_BUFFER_LIST_POOL_PARAMETERS *Parameters);
__declspec(dllimport) void NdisFreeNetBufferListPool(NDIS_HANDLE PoolHandle);
__declspec(dllimport) NET_BUFFER_LIST *NdisAllocateNetBufferAndNetBufferList(NDIS_HANDLE PoolHandle, USHORT ContextSize, USHORT ContextBackFill, MDL *MdlChain, ULONG DataOffset, size_t DataLength);
__declspec(dllimport) void NdisFreeNetBufferList(NET_BUFFER_LIST *NetBufferList);
__declspec(dllimport) MDL *NdisAllocateMdl(NDIS_HANDLE NdisHandle, PVOID VirtualAddress, ULONG Length);
__declspec(dllimport) void NdisFreeMdl(MDL *Mdl);
__declspec(dllimport) PVOID NdisGetDataBuffer(NET_BUFFER *NetBuffer, ULONG BytesNeeded, PVOID Storage, ULONG AlignMultiple, ULONG AlignOffset);
__declspec(dllimport) NDIS_STATUS NdisRegisterDeviceEx(NDIS_HANDLE NdisHandle, NDIS_DEVICE_OBJECT_ATTRIBUTES *DeviceObjectAttributes, DEVICE_OBJECT **pDeviceObject, NDIS_HANDLE *NdisDeviceHandle);
__declspec(dllimport) void NdisDeregisterDeviceEx(NDIS_HANDLE NdisDeviceHandle);
#ifdef O1WIFI_WDI_MODE
typedef void (*NDIS_IO_WORKITEM_FUNCTION)(PVOID WorkItemContext, NDIS_HANDLE NdisIoWorkItemHandle);
__declspec(dllimport) O1W_NDIS_STATUS NdisMRegisterWdiMiniportDriver(
    DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath, NDIS_HANDLE NdisDriverContext,
    O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS *MiniportDriverCharacteristics,
    O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS *MiniportWdiCharacteristics,
    NDIS_HANDLE *NdisMiniportDriverHandle);
__declspec(dllimport) void NdisMDeregisterWdiMiniportDriver(NDIS_HANDLE NdisMiniportDriverHandle);
__declspec(dllimport) void NdisMOidRequestComplete(NDIS_HANDLE MiniportAdapterHandle,
    O1W_NDIS_OID_REQUEST *OidRequest, O1W_NDIS_STATUS Status);
__declspec(dllimport) NDIS_HANDLE NdisAllocateIoWorkItem(NDIS_HANDLE NdisObjectHandle);
__declspec(dllimport) void NdisQueueIoWorkItem(NDIS_HANDLE NdisIoWorkItemHandle,
    NDIS_IO_WORKITEM_FUNCTION Routine, PVOID WorkItemContext);
__declspec(dllimport) void NdisFreeIoWorkItem(NDIS_HANDLE NdisIoWorkItemHandle);
#endif

/* ---------- Alignment-safe fast memory & DMA helpers ---------- */

typedef uint64_t __attribute__((aligned(1))) o1_u64_ua;

/* Strictly 8-byte aligned on MmNonCached DMA src; unaligned-safe on Normal WB cached dst */
static void o1_dma_read(void *cached_dst, const void *dma_src, size_t n)
{
    uint8_t *d = (uint8_t *)cached_dst;
    const volatile uint8_t *s = (const volatile uint8_t *)dma_src;
    while (n > 0 && (((uintptr_t)s & 7u) != 0u)) { *d++ = *s++; --n; }
    while (n >= 32u) {
        uint64_t w0 = *(const volatile uint64_t *)(s + 0u);
        uint64_t w1 = *(const volatile uint64_t *)(s + 8u);
        uint64_t w2 = *(const volatile uint64_t *)(s + 16u);
        uint64_t w3 = *(const volatile uint64_t *)(s + 24u);
        *(o1_u64_ua *)(d + 0u)  = w0;
        *(o1_u64_ua *)(d + 8u)  = w1;
        *(o1_u64_ua *)(d + 16u) = w2;
        *(o1_u64_ua *)(d + 24u) = w3;
        s += 32u; d += 32u; n -= 32u;
    }
    while (n >= 8u) {
        *(o1_u64_ua *)d = *(const volatile uint64_t *)s;
        s += 8u; d += 8u; n -= 8u;
    }
    while (n > 0) { *d++ = *s++; --n; }
}

/* Strictly 8-byte aligned on MmNonCached DMA dst; unaligned-safe on Normal WB cached src */
static void o1_dma_write(void *dma_dst, const void *cached_src, size_t n)
{
    volatile uint8_t *d = (volatile uint8_t *)dma_dst;
    const uint8_t *s = (const uint8_t *)cached_src;
    while (n > 0 && (((uintptr_t)d & 7u) != 0u)) { *d++ = *s++; --n; }
    while (n >= 32u) {
        uint64_t w0 = *(const o1_u64_ua *)(s + 0u);
        uint64_t w1 = *(const o1_u64_ua *)(s + 8u);
        uint64_t w2 = *(const o1_u64_ua *)(s + 16u);
        uint64_t w3 = *(const o1_u64_ua *)(s + 24u);
        *(volatile uint64_t *)(d + 0u)  = w0;
        *(volatile uint64_t *)(d + 8u)  = w1;
        *(volatile uint64_t *)(d + 16u) = w2;
        *(volatile uint64_t *)(d + 24u) = w3;
        s += 32u; d += 32u; n -= 32u;
    }
    while (n >= 8u) {
        *(volatile uint64_t *)d = *(const o1_u64_ua *)s;
        s += 8u; d += 8u; n -= 8u;
    }
    while (n > 0) { *d++ = *s++; --n; }
}

/* Safe even if either or both pointers are MmNonCached (never emits unaligned multi-byte access) */
void *memcpy(void *dst, const void *src, size_t n)
{
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const volatile uint8_t *s = (const volatile uint8_t *)src;
    if (n >= 16u && ((((uintptr_t)d ^ (uintptr_t)s) & 7u) == 0u)) {
        while (n > 0 && (((uintptr_t)d & 7u) != 0u)) { *d++ = *s++; --n; }
        while (n >= 32u) {
            uint64_t w0 = *(const volatile uint64_t *)(s + 0u);
            uint64_t w1 = *(const volatile uint64_t *)(s + 8u);
            uint64_t w2 = *(const volatile uint64_t *)(s + 16u);
            uint64_t w3 = *(const volatile uint64_t *)(s + 24u);
            *(volatile uint64_t *)(d + 0u)  = w0;
            *(volatile uint64_t *)(d + 8u)  = w1;
            *(volatile uint64_t *)(d + 16u) = w2;
            *(volatile uint64_t *)(d + 24u) = w3;
            s += 32u; d += 32u; n -= 32u;
        }
        while (n >= 8u) {
            *(volatile uint64_t *)d = *(const volatile uint64_t *)s;
            s += 8u; d += 8u; n -= 8u;
        }
    } else if (n >= 8u && ((((uintptr_t)d ^ (uintptr_t)s) & 3u) == 0u)) {
        while (n > 0 && (((uintptr_t)d & 3u) != 0u)) { *d++ = *s++; --n; }
        while (n >= 4u) {
            *(volatile uint32_t *)d = *(const volatile uint32_t *)s;
            s += 4u; d += 4u; n -= 4u;
        }
    }
    while (n > 0) { *d++ = *s++; --n; }
    return dst;
}

void *memset(void *dst, int v, size_t n)
{
    volatile uint8_t *d = (volatile uint8_t *)dst;
    uint8_t b = (uint8_t)v;
    if (n >= 16u) {
        while (n > 0 && (((uintptr_t)d & 7u) != 0u)) { *d++ = b; --n; }
        uint64_t w = (uint64_t)b * 0x0101010101010101ULL;
        while (n >= 32u) {
            *(volatile uint64_t *)(d + 0u)  = w;
            *(volatile uint64_t *)(d + 8u)  = w;
            *(volatile uint64_t *)(d + 16u) = w;
            *(volatile uint64_t *)(d + 24u) = w;
            d += 32u; n -= 32u;
        }
        while (n >= 8u) {
            *(volatile uint64_t *)d = w;
            d += 8u; n -= 8u;
        }
    }
    while (n > 0) { *d++ = b; --n; }
    return dst;
}

static void o1_strcpy_n(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    while (i + 1u < cap && src[i]) { dst[i] = src[i]; ++i; }
    if (cap > 0) dst[i] = '\0';
}

static void o1_fmt_append_str(char *dst, size_t cap, size_t *pos, const char *s)
{
    while (*s && *pos + 1u < cap) dst[(*pos)++] = *s++;
    if (cap > 0) dst[*pos] = '\0';
}

static void o1_fmt_append_hex(char *dst, size_t cap, size_t *pos, uint32_t v)
{
    static const char hx[] = "0123456789abcdef";
    char tmp[8]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    else { while (v && n < 8) { tmp[n++] = hx[v & 0xFu]; v >>= 4; } }
    while (n > 0 && *pos + 1u < cap) dst[(*pos)++] = tmp[--n];
    if (cap > 0) dst[*pos] = '\0';
}

static char g_wlog[65536];
static size_t g_wlog_len = 0;
static volatile LONG g_wlog_flushing = 0;
static volatile LONG g_shutting_down = 0;

static void wlog_str(const char *s)
{
    while (*s && g_wlog_len + 1u < sizeof(g_wlog)) g_wlog[g_wlog_len++] = *s++;
    g_wlog[g_wlog_len] = '\0';
}
static void wlog_hex(uint32_t v)
{
    static const char hx[] = "0123456789abcdef";
    char tmp[8]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    else { while (v && n < 8) { tmp[n++] = hx[v & 0xFu]; v >>= 4; } }
    while (n > 0 && g_wlog_len + 1u < sizeof(g_wlog)) g_wlog[g_wlog_len++] = tmp[--n];
    g_wlog[g_wlog_len] = '\0';
}
static void wlog_hex_bytes(const uint8_t *p, uint32_t n)
{
    static const char hx[] = "0123456789abcdef";
    for (uint32_t i = 0; i < n && g_wlog_len + 3u < sizeof(g_wlog); ++i) {
        g_wlog[g_wlog_len++] = hx[(p[i] >> 4) & 0xFu];
        g_wlog[g_wlog_len++] = hx[p[i] & 0xFu];
    }
    g_wlog[g_wlog_len] = '\0';
}
static void wlog_ascii_sanitized(const uint8_t *p, uint32_t n)
{
    for (uint32_t i = 0; i < n && g_wlog_len + 2u < sizeof(g_wlog); ++i) {
        uint8_t c = p[i];
        if (c == 0u) break;
        g_wlog[g_wlog_len++] = (c >= 0x20u && c < 0x7Fu) ? (char)c : '.';
    }
    g_wlog[g_wlog_len] = '\0';
}
static void wlog_flush(void)
{
    if (!g_wlog_len) return;
    if (__atomic_load_n(&g_shutting_down, __ATOMIC_ACQUIRE)) return;
    if (__atomic_exchange_n(&g_wlog_flushing, 1, __ATOMIC_ACQ_REL)) return;
    UNICODE_STRING us;
#ifdef O1WIFI_WDI_MODE
    RtlInitUnicodeString(&us, L"\\SystemRoot\\O1Drivers\\o1wifi_wdi.log");
#else
    RtlInitUnicodeString(&us, L"\\SystemRoot\\O1Drivers\\o1wifi.log");
#endif
    OBJECT_ATTRIBUTES oa;
    memset(&oa, 0, sizeof(oa));
    oa.Length = sizeof(oa); oa.ObjectName = &us; oa.Attributes = 0x00000240u;
    HANDLE hf = NULL;
    IO_STATUS_BLOCK iosb;
    memset(&iosb, 0, sizeof(iosb));
    /* FILE_WRITE_THROUGH (0x02) | FILE_SYNCHRONOUS_IO_NONALERT (0x20) = 0x22: survives hard reset/BSOD */
    if (NT_SUCCESS(ZwCreateFile(&hf, 0x40100080u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x22u, NULL, 0))) {
        LONGLONG off = 0;
        ULONG cur_len = (ULONG)g_wlog_len;
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, g_wlog, cur_len, &off, NULL);
        (void)ZwFlushBuffersFile(hf, &iosb);
        ZwClose(hf);
    }
    __atomic_store_n(&g_wlog_flushing, 0, __ATOMIC_RELEASE);
}

static uint32_t rd32(uintptr_t b, uint32_t o)
{
    uint32_t v = *(volatile uint32_t *)(b + o);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}
static void wr32(uintptr_t b, uint32_t o, uint32_t v)
{
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(b + o) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}
static void rmw32(uintptr_t b, uint32_t o, uint32_t clr, uint32_t set)
{
    wr32(b, o, (rd32(b, o) & ~clr) | set);
}
static void o1_sleep_ms(uint32_t ms)
{
    LONGLONG iv = -((LONGLONG)ms * 10000LL);
    KeDelayExecutionThread(0, 0, &iv);
}
static int wait_bit(uintptr_t b, uint32_t o, uint32_t mask, uint32_t exp, uint32_t polls, uint32_t delay_us)
{
    for (uint32_t i = 0; i < polls; ++i) {
        if ((rd32(b, o) & mask) == exp) return 1;
        if (delay_us >= 1000u) o1_sleep_ms(delay_us / 1000u);
        else KeStallExecutionProcessor(delay_us);
    }
    return (rd32(b, o) & mask) == exp;
}
static void gpio_out(uintptr_t bank, uint32_t pin, int high)
{
    uint32_t reg = (pin > 15u) ? 0x0Cu : 0x08u;
    uint32_t bit = (pin > 15u) ? (pin - 16u) : pin;
    wr32(bank, reg, (1u << (bit + 16u)) | ((high ? 1u : 0u) << bit));
    rmw32(bank, 0x04u, 0u, 1u << pin);
}
static void gpio_in(uintptr_t bank, uint32_t pin) { rmw32(bank, 0x04u, 1u << pin, 0u); }
static uint16_t dbi_rd16(uintptr_t dbi, uint32_t o) { return (uint16_t)((rd32(dbi, o & ~3u) >> ((o & 3u) * 8u)) & 0xFFFFu); }
static void dbi_wr16(uintptr_t dbi, uint32_t o, uint16_t v)
{
    uint32_t sh = (o & 3u) * 8u;
    rmw32(dbi, o & ~3u, 0xFFFFu << sh, (uint32_t)v << sh);
}

/* ---------- Constants & Driver State ---------- */

#define O1WIFI_POOL_TAG         0x69665731u /* '1Wfi' */
#define DMA_POOL_BYTES          (4u * 1024u * 1024u)
#define O1_IATU_ALIGN           (1024u * 1024u) /* 1 MiB alignment guarantees DWC PCIe 4.90a iATU target LSBs are 0 */
#define INBOUND_BUS_BASE        0x10000000u
#define MCU_EMI_BUS_BASE        0xBE000000u
#define MCU_EMI_PREF_SZ         (12u * 1024u * 1024u)
#define GLO_CFG_STOCK_VAL       0x5030B875u
#define TX_Q_SLOTS              512u
#define RX_NBL_POOL_CNT         256u

#define DMA_BASE                0x000D4000u
#define DMA_EXT_BASE            0x000D7000u
#define REG_INT_STA             (DMA_BASE + 0x200u)
#define REG_INT_ENA             (DMA_BASE + 0x204u)
#define REG_GLO_CFG             (DMA_BASE + 0x208u)
#define REG_RST_DTX             (DMA_BASE + 0x20Cu)
#define REG_PAUSE_BASE          (DMA_BASE + 0x260u)
#define REG_RST_DRX             (DMA_BASE + 0x280u)
#define REG_RX_PRIO             (DMA_BASE + 0x298u)
#define REG_TX_PRIO             (DMA_BASE + 0x29Cu)
#define REG_GLO_EXT1            (DMA_BASE + 0x2B4u)
#define REG_GLO_EXT2            (DMA_BASE + 0x2B8u)
#define REG_TX_BASE             (DMA_BASE + 0x300u)
#define REG_RX_BASE             (DMA_BASE + 0x500u)
#define REG_TX_EXT              (DMA_BASE + 0x600u)
#define REG_RX_EXT              (DMA_BASE + 0x680u)
#define OFF_FW_READY            0x000E00F0u

#define GLO_TX_EN               (1u << 0)
#define GLO_TX_BUSY             (1u << 1)
#define GLO_RX_EN               (1u << 2)
#define GLO_RX_BUSY             (1u << 3)
#define GLO_TX_WB_DDONE         (1u << 6)
#define GLO_FW_BYPASS_DMA       (1u << 9)
#define GLO_ADDR_EXT_EN         (1u << 26)

#define TX_DATA_CNT             256u
#define RX_DATA_CNT             512u
#define RX_EVT_CNT              256u
#define RX_EVT_SLOT_SZ          3072u

/* Verified against stock MT6639 gen4m on dijun (secPrivacyDumpWTBL: #0 BSS4, #1 BSS0, #2 BSS1) */
#define O1_WTBL_SIZE            32u     /* MT6639 ucWtblEntryNum = 32 (WTBL_SIZE) */
#define O1_WTBL_BMC_IDX         1u      /* Matches stock dijun BssInfo0 BcIdx=1 */
#define O1_WTBL_AP_IDX          2u
#define O1_STA_REC_NOT_FOUND    0x00FEu /* STA_REC_INDEX_NOT_FOUND */
#define O1_OWN_MLD_ID_BSS0      32u     /* MAT_OWN_MLD_ID_BASE (32) + bss_idx (0) */

typedef struct __attribute__((packed, aligned(16))) _WFDMA_DESC {
    uint32_t buf0;
    uint32_t ctrl;
    uint32_t buf1;
    uint32_t info;
} WFDMA_DESC;

typedef struct _DMA_RING {
    uint32_t hw_idx, cnt, slot_sz, cidx, didx_sw;
    uint32_t desc_off, buf_off;
    WFDMA_DESC *descs;
    uint8_t *bufs;
    uint64_t desc_pa, buf_pa;
} DMA_RING;

typedef struct _SCAN_ENTRY {
    uint8_t ssid[32];
    uint8_t ssid_len;
    uint8_t bssid[6];
    uint8_t ch;
    int8_t  rssi;
    uint16_t bcn_int;
    uint16_t cap_info;
    uint8_t has_rsn;
    uint8_t has_ht;
    uint8_t ht_sco;
    uint8_t ht_bw40;
    uint8_t has_vht;
    uint8_t vht_bw;
    uint8_t vht_seg0;
    uint8_t has_wmm;
    uint8_t edca_aifsn[4];
    uint8_t edca_ecw_min[4];
    uint8_t edca_ecw_max[4];
    uint16_t edca_txop[4];
    uint16_t ht_cap;
    uint32_t vht_cap;
    O1_RSN_CAPS rsn;
#ifdef O1WIFI_WDI_MODE
    uint8_t is_probe_resp;
    uint8_t rsn_ie_len;
    uint8_t wpa_ie_len;
    uint8_t rsnxe_ie_len;
    uint8_t rsn_ie_raw[128];
    uint8_t wpa_ie_raw[64];
    uint8_t rsnxe_ie_raw[32];
#endif
} SCAN_ENTRY;

typedef struct _TX_QUEUED_PKT {
    uint32_t len;
    uint8_t exempt;
    uint8_t data[1536];
} TX_QUEUED_PKT;

typedef struct _O1_WIFI_ADAPTER {
    NDIS_HANDLE MiniportHandle;
    NDIS_HANDLE RxNblPool;
    KSPIN_LOCK Lock;
    KEVENT WakeEvent;
    HANDLE SharedSyncHandle;
    KEVENT *SharedSyncEvent;

    HANDLE ThreadHandle;
    PVOID ThreadObj;
    volatile LONG StopFlag;
    volatile LONG Paused;
    volatile LONG PendingOp; /* 1=scan, 2=connect, 3=disconnect */

    /* MMIO */
    uintptr_t spmi, periCrg, pctrl, gpio, periIom, periIoc;
    uintptr_t lpisGpio, lpisIoc, lpisIom;
    uintptr_t hss2Ioc, hss2Iom, hss2Crg, hss2Top;
    uintptr_t dbi, atu, cfg, ctrl, phy, phyApb, bar0;
    uint32_t dbi_ver, last_rom;
    int pcie_up, connv3_up, clk32k_on, force_hard_reset;
    uint8_t orig_clk32k;

    /* DMA pool (MmNonCached contiguous, 1 MiB aligned) + MCU EMI buffer (12 MiB @ bus 0xBE000000) */
    uint8_t *pool_alloc_va;
    uint32_t pool_alloc_sz;
    uint8_t *pool_va;
    uint64_t pool_pa;
    uint64_t dev_base;
    uint8_t *emi_alloc_va;
    uint32_t emi_alloc_sz;
    uint8_t *emi_va;
    uint64_t emi_pa;
    uint32_t emi_sz;
    DMA_RING tx_cmd, tx_fwdl, tx_data, rx_evt, rx_ics, rx_dat;
    DMA_RING rx_dat1;
    int fw_ready, mac_valid, mac_frozen, cap_queried, tx0_active, bme_on, dma_started;
    int domain_sent, bss_active, need_tx0_reset;
    uint8_t *nvram_buf;
    size_t nvram_len;
    uint8_t *rx_tmp_va; /* 4 KiB cached NonPagedPool bounce buffer for control/mgmt RX */
    uint32_t dbg_5g_drop_logged;
    uint8_t mcu_seq, scan_seq;
    uint64_t tx_tok_busy[4];
    uint32_t tx_tok_cursor;
    LONGLONG qpc_freq;

    /* Connection / scan state */
    volatile uint32_t state;
    uint8_t mac[6];
    uint8_t cur_bssid[6];
    uint8_t cur_ssid[33];
    uint8_t cur_ssid_len;
    uint8_t cur_ch, cur_hw_band, ch_tok, cur_bw;
    int8_t  cur_rssi;
    uint16_t cur_aid, mgmt_seq;
    int use_enc, use_qos, keys_ready, ch_granted, post_4way_done, link_up, timer_res_set;
    int deauth_seen, has_saved_pmk, auto_rejoin_left, rekey_in_prog;
    SCAN_ENTRY cur_ap;
    uint32_t link_speed_mbps;
    uint8_t cur_ptk[48];
    uint8_t rekey_ptk[48];
    uint8_t saved_pmk[32];
    uint8_t cur_rsn_ie[22];
    char detail[96];

    uint8_t req_ssid[32], req_ssid_len;
    uint8_t req_psk[64], req_psk_len;

    SCAN_ENTRY scans[O1WIFI_MAX_SCAN_ITEMS];
    uint32_t scan_cnt;

    /* Lock-protected TX ring from NDIS SendNBL -> single worker thread */
    TX_QUEUED_PKT *tx_q;
    uint32_t tx_head, tx_tail, tx_count;

    /* Pre-allocated 512 x 2048 B page-aligned RX buffer + MDL slab */
    KSPIN_LOCK RxSlabLock;
    uint8_t *rx_slab_va;
    MDL *rx_slab_mdls[O1_RX_SLAB_CNT];
    O1_RX_SLAB_STACK rx_slab;
    uint32_t rx_slab_ready;
    uint32_t rx_slab_hits, rx_slab_fallback;

    /* Stats, BA offload & PHY rate telemetry */
    ULONG packet_filter;
    ULONGLONG rx_pkts, tx_pkts, rx_octets, tx_octets;
    ULONGLONG stat_prev_rx_oct, stat_prev_tx_oct;
    uint32_t tx_tok_freed, tx_tok_busy_hits, tx_q_drops, addba_logged;
    uint32_t ba_rx_cnt, ba_tx_cnt, ba_del_cnt, addba_acc_cnt, fw_drop_ssn_cnt;
    uint32_t last_rxv0, last_rxv3;
    uint32_t last_coex_b30;
    int coex_degraded, coex_recovered_pending, coex_bss_refresh_done, cold_reassoc_tried;
    LONGLONG keys_ready_qpc;
    ULONGLONG keys_ready_tx_pkts, keys_ready_rx_pkts;
    uint32_t stat_next_log, rx_rr_toggle, fw_ev_logged, sleep_ev_logged, ba_ev_logged, eapol_conn_logged, wd_last_tf;
    uint32_t stat_max_rx_burst, stat_slp_cnt;
    LONGLONG last_stat_qpc, wd_stall_qpc, stat_slp_qpc, last_scan_qpc, connect_qpc;

    /* Per-TID 64-slot RX Block Ack reorder buffers */
    O1_RX_BA_TID rx_ba[O1_RX_BA_TIDS];
    O1_RX_BA_STATS rx_ba_st;
#ifdef O1WIFI_WDI_MODE
    /* Native Windows 11 WDI 1.1.12 state */
    O1W_SHIM wdi_shim;
    KSPIN_LOCK WdiRxqLock;
    KSPIN_LOCK WdiTaskLock;
    KSPIN_LOCK WdiIndDpcLock;
    NDIS_HANDLE wdi_task_workitem;
    O1W_NDIS_OID_REQUEST *wdi_pending_oid_q[8];
    O1W_PENDING_TASK wdi_pending_task_q[8];
    uint32_t wdi_tq_head, wdi_tq_tail, wdi_tq_cnt;
    int wdi_tq_running;
    O1W_PENDING_TASK wdi_m4_q[8];
    uint32_t wdi_m4_head, wdi_m4_tail, wdi_m4_cnt;
    volatile LONG wdi_in_worker_task;
    uint32_t wdi_bss_log_cnt;
    uint16_t wdi_rx_seq;
    uint16_t wdi_rx_seq_pad;
    KEVENT WdiCmdDoneEvent;
    volatile LONG wdi_cmd_type; /* 1=open, 2=close, 3=scan, 4=connect, 5=disconnect, 6=set_key, 7=del_key */
    volatile LONG wdi_abort_scan;
    volatile uint32_t wdi_abort_scan_tx; /* 0 = wildcard (radio off/halt), else specific scan tx_id */
    volatile LONG wdi_radio_ind_pending;
    O1W_NDIS_STATUS wdi_cmd_status;
    O1W_WDI_PORT_ID wdi_cmd_port_id;
    O1W_U32 wdi_cmd_tx_id;
    O1W_WDI_PORT_ID wdi_active_port_id;
    O1W_PARSED_SCAN wdi_cmd_scan;
    O1W_PARSED_CONNECT wdi_cmd_connect;
    O1W_PARSED_CIPHER_KEY wdi_cmd_key;
    uint8_t wdi_cmd_bssid[6];
    uint16_t wdi_cmd_reason;
    uint8_t wdi_last_assoc_req[512];
    uint32_t wdi_last_assoc_req_len;
    uint8_t wdi_last_assoc_resp[512];
    uint32_t wdi_last_assoc_resp_len;
#endif
} O1_WIFI_ADAPTER;

_Static_assert(sizeof(KEVENT) == 24u && _Alignof(KEVENT) >= 8u, "KEVENT must be 24B and 8B-aligned for ARM64 ldclrl");
_Static_assert((offsetof(O1_WIFI_ADAPTER, Lock) & 7u) == 0u, "Lock misaligned");
_Static_assert((offsetof(O1_WIFI_ADAPTER, WakeEvent) & 7u) == 0u, "WakeEvent misaligned");
_Static_assert((offsetof(O1_WIFI_ADAPTER, RxSlabLock) & 7u) == 0u, "RxSlabLock misaligned");
#ifdef O1WIFI_WDI_MODE
_Static_assert((offsetof(O1_WIFI_ADAPTER, WdiRxqLock) & 7u) == 0u, "WdiRxqLock misaligned");
_Static_assert((offsetof(O1_WIFI_ADAPTER, WdiTaskLock) & 7u) == 0u, "WdiTaskLock misaligned");
_Static_assert((offsetof(O1_WIFI_ADAPTER, WdiIndDpcLock) & 7u) == 0u, "WdiIndDpcLock misaligned");
_Static_assert((offsetof(O1_WIFI_ADAPTER, WdiCmdDoneEvent) & 7u) == 0u, "WdiCmdDoneEvent misaligned");
#endif

static uint32_t count_tx_tok_busy(const O1_WIFI_ADAPTER *a)
{
    uint32_t tb = 0u;
    for (unsigned w = 0u; w < 4u; ++w) {
        uint64_t m = a->tx_tok_busy[w];
        while (m) { m &= (m - 1ULL); tb++; }
    }
    return tb;
}

static int any_tx_tok_busy(const O1_WIFI_ADAPTER *a)
{
    return (a->tx_tok_busy[0] | a->tx_tok_busy[1] | a->tx_tok_busy[2] | a->tx_tok_busy[3]) != 0ULL;
}

static uint8_t *get_rx_tmp(O1_WIFI_ADAPTER *a)
{
    return a->rx_tmp_va ? a->rx_tmp_va : (a->pool_va + (DMA_POOL_BYTES - 4096u));
}

static NDIS_HANDLE g_miniport_driver_handle = NULL;
#ifndef O1WIFI_WDI_MODE
static NDIS_HANDLE g_ctrl_dev_handle = NULL;
static DEVICE_OBJECT *g_ctrl_dev_obj = NULL;
#endif
static O1_WIFI_ADAPTER *g_adapter = NULL;

/* ---------- CPU0-pinned SMC + SPMI ---------- */

static void o1_smc_cpu0(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7, uint64_t out[8])
{
    GROUP_AFFINITY aff, prev;
    memset(&aff, 0, sizeof(aff));
    memset(&prev, 0, sizeof(prev));
    aff.Mask = 1ULL;
    KeSetSystemGroupAffinityThread(&aff, &prev);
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
                         :
                         : "memory");
        out[0] = x0; out[1] = x1; out[2] = x2; out[3] = x3;
        out[4] = x4; out[5] = x5; out[6] = x6; out[7] = x7;
    }
    KeRevertToUserGroupAffinityThread(&prev);
}

static int lock_shared_bus_strict(O1_WIFI_ADAPTER *a, const char *who)
{
    if (!a->SharedSyncEvent) {
        UNICODE_STRING ev_name;
        RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
        for (unsigned att = 0u; att < 100u && !a->SharedSyncEvent; ++att) {
            if (__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE)) break;
            a->SharedSyncEvent = IoCreateSynchronizationEvent(&ev_name, &a->SharedSyncHandle);
            if (!a->SharedSyncEvent) o1_sleep_ms(100);
        }
    }
    if (!a->SharedSyncEvent) {
        wlog_str("spmi_lock null "); wlog_str(who); wlog_str("\r\n");
        wlog_flush();
        return 0;
    }
    LONGLONG to = -50000000LL; /* 5 s timeout */
    NTSTATUS ws = KeWaitForSingleObject(a->SharedSyncEvent, 0, 0, 0, &to);
    if (!o1_spmi_lock_should_proceed(a->SharedSyncEvent, ws)) {
        wlog_str("spmi_lock fail "); wlog_str(who);
        wlog_str(" st="); wlog_hex((uint32_t)ws); wlog_str("\r\n");
        wlog_flush();
        return 0;
    }
    return 1;
}
static void unlock_shared_bus(O1_WIFI_ADAPTER *a)
{
    if (a->SharedSyncEvent) KeSetEvent(a->SharedSyncEvent, 0, 0);
}

static void peri_wr32(uintptr_t b, uint32_t o, uint32_t v)
{
    if (!b || !o1wifi_is_prj060_safe(o, 4u)) return;
    wr32(b, o, v);
}
static void peri_rmw32(uintptr_t b, uint32_t o, uint32_t clr, uint32_t set)
{
    if (!b || !o1wifi_is_prj060_safe(o, 4u)) return;
    rmw32(b, o, clr, set);
}

static int spmi_ch1_xfer(uintptr_t spmi, uint16_t reg, uint8_t *val, int write)
{
    if (!spmi) return -1;
    uint32_t cmd = 0x80000000u | (15u << 24) | ((uint32_t)reg << 8) | (write ? 0x30u : 0x38u);
    if (write) wr32(spmi, 0x1A0u, *val);
    wr32(spmi, 0x1B0u, cmd);
    for (unsigned i = 0; i < 400u; ++i) {
        uint32_t st = rd32(spmi, 0x1B0u) & ((1u << 29) | (1u << 30));
        if (!st) { KeStallExecutionProcessor(5); continue; }
        if (st == (1u << 29)) {
            if (!write) *val = (uint8_t)rd32(spmi, 0x1A0u);
            return 0;
        }
        return -2;
    }
    return -3;
}

/* ---------- Connsys v3 + PCIe RC1 Bring-up ---------- */

static int pcie_map_all(O1_WIFI_ADAPTER *a)
{
    if (a->spmi && a->phyApb) return 1;
    a->spmi    = (uintptr_t)MmMapIoSpace(0xE0001000LL, 0x1000u, 0);
    /* PRJ-060 hard fence: PERI_CRG / PERI_IOM / PERI_IOC strictly mapped to [0x000, 0x800) */
    a->periCrg = (uintptr_t)MmMapIoSpace(0xEC001000LL, O1WIFI_PRJ060_SAFE_LIMIT, 0);
    a->pctrl   = (uintptr_t)MmMapIoSpace(0xEC002000LL, 0x2000u, 0);
    a->gpio    = (uintptr_t)MmMapIoSpace(0xEC128000LL, 0x1000u, 0);
    a->periIom  = (uintptr_t)MmMapIoSpace(0xEC130000LL, O1WIFI_PRJ060_SAFE_LIMIT, 0);
    a->periIoc  = (uintptr_t)MmMapIoSpace(0xEC139000LL, O1WIFI_PRJ060_SAFE_LIMIT, 0);
    a->lpisGpio = (uintptr_t)MmMapIoSpace(0xE000C000LL, 0x1000u, 0);
    a->lpisIoc  = (uintptr_t)MmMapIoSpace(0xE000D000LL, O1WIFI_PRJ060_SAFE_LIMIT, 0);
    a->lpisIom  = (uintptr_t)MmMapIoSpace(0xE1506000LL, O1WIFI_PRJ060_SAFE_LIMIT, 0);
    a->hss2Ioc = (uintptr_t)MmMapIoSpace(0xCF000000LL, 0x1000u, 0);
    a->hss2Iom = (uintptr_t)MmMapIoSpace(0xCF001000LL, 0x1000u, 0);
    a->hss2Crg = (uintptr_t)MmMapIoSpace(0xCF401000LL, 0x1000u, 0);
    a->hss2Top = (uintptr_t)MmMapIoSpace(0xCF402000LL, 0x8000u, 0);
    a->dbi     = (uintptr_t)MmMapIoSpace(0xCE400000LL, 0x20000u, 0);
    a->atu     = (uintptr_t)MmMapIoSpace(0xCE460000LL, 0x20000u, 0);
    a->cfg     = (uintptr_t)MmMapIoSpace(0xD7A00000LL, 0x20000u, 0);
    a->ctrl    = (uintptr_t)MmMapIoSpace(0xCEC00000LL, 0x20000u, 0);
    a->phy     = (uintptr_t)MmMapIoSpace(0xCED00000LL, 0x1000u, 0);
    a->phyApb  = (uintptr_t)MmMapIoSpace(0xCEE00000LL, 0x40000u, 0);
    return a->spmi && a->periCrg && a->pctrl && a->gpio && a->periIom && a->periIoc &&
           a->hss2Ioc && a->hss2Iom && a->hss2Crg && a->hss2Top &&
           a->dbi && a->atu && a->cfg && a->ctrl && a->phy && a->phyApb;
}

static void pcie_unmap_all(O1_WIFI_ADAPTER *a)
{
    if (a->bar0)    { MmUnmapIoSpace((PVOID)a->bar0,    0x00200000u);              a->bar0    = 0; }
    if (a->phyApb)  { MmUnmapIoSpace((PVOID)a->phyApb,  0x40000u);                 a->phyApb  = 0; }
    if (a->phy)     { MmUnmapIoSpace((PVOID)a->phy,     0x1000u);                  a->phy     = 0; }
    if (a->ctrl)    { MmUnmapIoSpace((PVOID)a->ctrl,    0x20000u);                 a->ctrl    = 0; }
    if (a->cfg)     { MmUnmapIoSpace((PVOID)a->cfg,     0x20000u);                 a->cfg     = 0; }
    if (a->atu)     { MmUnmapIoSpace((PVOID)a->atu,     0x20000u);                 a->atu     = 0; }
    if (a->dbi)     { MmUnmapIoSpace((PVOID)a->dbi,     0x20000u);                 a->dbi     = 0; }
    if (a->hss2Top) { MmUnmapIoSpace((PVOID)a->hss2Top, 0x8000u);                  a->hss2Top = 0; }
    if (a->hss2Crg) { MmUnmapIoSpace((PVOID)a->hss2Crg, 0x1000u);                  a->hss2Crg = 0; }
    if (a->hss2Iom) { MmUnmapIoSpace((PVOID)a->hss2Iom, 0x1000u);                  a->hss2Iom = 0; }
    if (a->hss2Ioc) { MmUnmapIoSpace((PVOID)a->hss2Ioc, 0x1000u);                  a->hss2Ioc = 0; }
    if (a->lpisIom)  { MmUnmapIoSpace((PVOID)a->lpisIom,  O1WIFI_PRJ060_SAFE_LIMIT); a->lpisIom  = 0; }
    if (a->lpisIoc)  { MmUnmapIoSpace((PVOID)a->lpisIoc,  O1WIFI_PRJ060_SAFE_LIMIT); a->lpisIoc  = 0; }
    if (a->lpisGpio) { MmUnmapIoSpace((PVOID)a->lpisGpio, 0x1000u);                  a->lpisGpio = 0; }
    if (a->periIoc) { MmUnmapIoSpace((PVOID)a->periIoc, O1WIFI_PRJ060_SAFE_LIMIT); a->periIoc = 0; }
    if (a->periIom) { MmUnmapIoSpace((PVOID)a->periIom, O1WIFI_PRJ060_SAFE_LIMIT); a->periIom = 0; }
    if (a->gpio)    { MmUnmapIoSpace((PVOID)a->gpio,    0x1000u);                  a->gpio    = 0; }
    if (a->pctrl)   { MmUnmapIoSpace((PVOID)a->pctrl,   0x2000u);                  a->pctrl   = 0; }
    if (a->periCrg) { MmUnmapIoSpace((PVOID)a->periCrg, O1WIFI_PRJ060_SAFE_LIMIT); a->periCrg = 0; }
    if (a->spmi)    { MmUnmapIoSpace((PVOID)a->spmi,    0x1000u);                  a->spmi    = 0; }
    a->pcie_up = 0;
}

static uint32_t dbi_find_cap(uintptr_t dbi, uint8_t target)
{
    uint32_t ptr = rd32(dbi, 0x34u) & 0xFCu;
    for (unsigned s = 0; s < 32u && ptr >= 0x40u && ptr < 0x100u; ++s) {
        uint32_t h = rd32(dbi, ptr);
        if ((h & 0xFFu) == target) return ptr;
        ptr = (h >> 8) & 0xFCu;
    }
    return 0;
}

static int atu_outbound(uintptr_t atu, uint32_t reg, uint32_t type,
                        uint32_t base_lo, uint32_t lim_lo, uint32_t tgt_lo, uint32_t dbi_ver)
{
    uintptr_t r = atu + reg * 0x200u;
    wr32(r, 0x08u, base_lo); wr32(r, 0x0Cu, 0u); wr32(r, 0x10u, lim_lo);
    if (dbi_ver > 0x34363029u) wr32(r, 0x20u, 0u);
    wr32(r, 0x14u, tgt_lo); wr32(r, 0x18u, 0u);
    wr32(r, 0x00u, (dbi_ver == 0x3439302Au) ? (type | 0x100u) : type);
    wr32(r, 0x04u, 0x80000000u);
    for (unsigned i = 0; i < 5u; ++i) {
        if (rd32(r, 0x04u) & 0x80000000u) return 1;
        o1_sleep_ms(9);
    }
    return (rd32(r, 0x04u) & 0x80000000u) != 0;
}

static int atu_inbound_reg(O1_WIFI_ADAPTER *a, uint32_t reg, uint32_t bus_base, uint64_t cpu_pa, uint32_t sz)
{
    uintptr_t r = a->atu + reg * 0x200u + 0x100u;
    wr32(r, 0x04u, 0u);
    wr32(r, 0x08u, bus_base); wr32(r, 0x0Cu, 0u);
    wr32(r, 0x10u, bus_base + sz - 1u);
    if (a->dbi_ver > 0x34363029u) wr32(r, 0x20u, 0u);
    wr32(r, 0x14u, (uint32_t)(cpu_pa & 0xFFFFFFFFULL));
    wr32(r, 0x18u, (uint32_t)(cpu_pa >> 32));
    wr32(r, 0x00u, 0u);
    wr32(r, 0x04u, 0x80000000u);
    for (unsigned i = 0; i < 10u; ++i) {
        if (rd32(r, 0x04u) & 0x80000000u) return 1;
        KeStallExecutionProcessor(200);
    }
    return 0;
}

static void mt6639_pcie2ap_wr32(O1_WIFI_ADAPTER *a, uint32_t chip_addr, uint32_t val)
{
    uint32_t orig = rd32(a->bar0, 0x000D100Cu);
    wr32(a->bar0, 0x000D100Cu, (orig & 0xFFFF0000u) | ((chip_addr >> 16) & 0xFFFFu));
    wr32(a->bar0, 0x00060000u + (chip_addr & 0xFFFFu), val);
    wr32(a->bar0, 0x000D100Cu, orig);
}

static uint32_t mt6639_pcie2ap_rd32(O1_WIFI_ADAPTER *a, uint32_t chip_addr)
{
    uint32_t orig = rd32(a->bar0, 0x000D100Cu);
    wr32(a->bar0, 0x000D100Cu, (orig & 0xFFFF0000u) | ((chip_addr >> 16) & 0xFFFFu));
    uint32_t val = rd32(a->bar0, 0x00060000u + (chip_addr & 0xFFFFu));
    wr32(a->bar0, 0x000D100Cu, orig);
    return val;
}

static int wait_dma_idle(uintptr_t bar0, uint32_t ms);

static int mt6639_wfdma_stop(O1_WIFI_ADAPTER *a)
{
    if (!a->bar0) return 0;
    uint32_t glo = rd32(a->bar0, REG_GLO_CFG);
    if (glo == 0xFFFFFFFFu) return 0;
    wr32(a->bar0, REG_INT_ENA, 0u);
    wr32(a->bar0, REG_GLO_CFG, glo & ~(GLO_TX_EN | GLO_RX_EN));
    int idle = wait_dma_idle(a->bar0, 50u);
    wr32(a->bar0, REG_RST_DTX, 0xFFFFFFFFu);
    wr32(a->bar0, REG_RST_DRX, 0xFFFFFFFFu);
    wr32(a->bar0, REG_INT_STA, 0xFFFFFFFFu);
    return idle;
}

static uint32_t mt6639_get_conn_semaphore(O1_WIFI_ADAPTER *a)
{
    /* Exact stock jinghu/dijun mt6639GetSemaphore (0x2452d8): remap 0x7C021008 -> 0x1807, read 0x40000, restore */
    uint32_t orig = rd32(a->bar0, O1_REG_CONN_PCIE2AP_SEMA);
    wr32(a->bar0, O1_REG_CONN_PCIE2AP_SEMA, (orig & 0xFFFF0000u) | 0x1807u);
    KeStallExecutionProcessor(10);
    uint32_t sem = rd32(a->bar0, 0x00040000u);
    wr32(a->bar0, O1_REG_CONN_PCIE2AP_SEMA, orig);
    KeStallExecutionProcessor(10);
    return sem;
}

static int mt6639_wfsys_sw_rst(O1_WIFI_ADAPTER *a)
{
    /* Exact stock jinghu/dijun halToggleWfsysRst (0x1cdfac) -> mt6639HalCbInfraRguWfRst (0x245128)
     * -> mt6639HalPollWfsysSwInitDone (0x245464): resets Wi-Fi MCU + WFDMA cleanly back to ROM 0x1D1E
     * WITHOUT dropping shared PMIC_EN or clk32k_o2! */
    if (!a->bar0) return 0;
    if (rd32(a->bar0, 0x00101000u) == 0xFFFFFFFFu) return 0;

    (void)mt6639_wfdma_stop(a);
    wr32(a->bar0, 0x001F6554u, 0x74037001u); /* CB_INFRA_MISC0_CBTOP_PCIE_REMAP_WF */
    wr32(a->bar0, 0x001F6558u, 0x70007000u); /* CB_INFRA_MISC0_CBTOP_PCIE_REMAP_WF_BT */

    uint32_t sem = mt6639_get_conn_semaphore(a);
    uint32_t pre = rd32(a->bar0, O1_REG_CB_RGU_WF_RST);
    wr32(a->bar0, O1_REG_CB_RGU_WF_RST, pre | O1_CB_RGU_WF_RST_BIT);
    o1_sleep_ms(20);
    uint32_t mid = rd32(a->bar0, O1_REG_CB_RGU_WF_RST);
    wr32(a->bar0, O1_REG_CB_RGU_WF_RST, mid & ~O1_CB_RGU_WF_RST_BIT);

    /* Re-program CB_INFRA remaps & driver-own, then poll WF_TOP_CFG_ON_ROMCODE_INDEX == 0x1D1E */
    wr32(a->bar0, 0x001F6554u, 0x74037001u);
    wr32(a->bar0, 0x001F6558u, 0x70007000u);
    wr32(a->bar0, 0x001F5034u, 0x00000001u);
    uint32_t lp = rd32(a->bar0, 0x000E0010u);
    if (lp != 0xFFFFFFFFu && (lp & 4u) != 0u) {
        wr32(a->bar0, 0x000E0010u, 2u);
        for (unsigned i = 0; i < 50u; ++i) {
            lp = rd32(a->bar0, 0x000E0010u);
            if (lp != 0xFFFFFFFFu && (lp & 4u) == 0u) break;
            o1_sleep_ms(1);
        }
    }

    uint32_t rom = 0u;
    for (unsigned i = 0; i < 300u; ++i) {
        rom = rd32(a->bar0, O1_REG_ROMCODE_IDX);
        if (rom == O1_ROMCODE_READY) break;
        o1_sleep_ms(1);
    }
    wr32(a->bar0, 0x000D1034u, 0x18051803u); /* CONN_INFRA_PCIE2AP_REMAP_WF_1_BA */
    uint32_t glo = rd32(a->bar0, REG_GLO_CFG);
    int ok = (rom == O1_ROMCODE_READY && (glo & O1_GLO_BUSY_MASK) == 0u);

    a->last_rom = rom;
    a->fw_ready = 0;
    a->tx0_active = 0;
    a->dma_started = 0;
    a->domain_sent = 0;
    a->cap_queried = 0;
    a->coex_degraded = 0;
    a->coex_recovered_pending = 0;
    a->last_coex_b30 = 0u;
    a->bss_active = 0;
    a->ch_granted = 0;
    a->keys_ready = 0;
    a->need_tx0_reset = 0;
    memset(a->tx_tok_busy, 0, sizeof(a->tx_tok_busy));
    a->tx_tok_cursor = 0u;

    wlog_str("wfsys_rst sem="); wlog_hex(sem);
    wlog_str(" rgu="); wlog_hex(pre); wlog_str("/"); wlog_hex(mid);
    wlog_str(" rom="); wlog_hex(rom);
    wlog_str(" glo="); wlog_hex(glo);
    wlog_str(" lp="); wlog_hex(lp);
    wlog_str(" ok="); wlog_hex((uint32_t)ok); wlog_str("\r\n");
    wlog_flush();
    return ok;
}

static uint32_t mt6639_mcu_init_crs(O1_WIFI_ADAPTER *a)
{
    /* Matches stock mt6639_mcu_init() + set_cbinfra_remap() on jinghu/dijun */
    wlog_str("o1wifi v1.0.0.24\r\n");
    wr32(a->bar0, 0x001F6554u, 0x74037001u); /* CB_INFRA_MISC0_CBTOP_PCIE_REMAP_WF */
    wr32(a->bar0, 0x001F6558u, 0x70007000u); /* CB_INFRA_MISC0_CBTOP_PCIE_REMAP_WF_BT */
    wr32(a->bar0, 0x001F5034u, 0x00000001u); /* CB_INFRA_CRYPTO_TOP_MCU_OWN_SET */
    uint32_t rom = 0;
    for (unsigned i = 0; i < 200u; ++i) {
        rom = rd32(a->bar0, O1_REG_ROMCODE_IDX); /* WF_TOP_CFG_ON_ROMCODE_INDEX */
        if (rom == O1_ROMCODE_READY || rom == O1_ROMCODE_RAM_RUNNING) break;
        o1_sleep_ms(1);
    }
    wr32(a->bar0, 0x000D1034u, 0x18051803u); /* CONN_INFRA_PCIE2AP_REMAP_WF_1_BA */
    a->last_rom = rom;
    wlog_str("mcu_init rom="); wlog_hex(rom);
    wlog_str(" r1ba="); wlog_hex(rd32(a->bar0, 0x000D1034u)); wlog_str("\r\n");
    return rom;
}

static int mt6639_setup_mcu_emi(O1_WIFI_ADAPTER *a)
{
    /* Matches stock mt6639SetupMcuEmiAddr(): 12 MiB EMI at bus 0xBE000000 via RC1 iATU Region 1 (1 MiB aligned) */
    if (!a->emi_va) {
        static const uint32_t try_sz[3] = { MCU_EMI_PREF_SZ, 8u * 1024u * 1024u, 4u * 1024u * 1024u };
        for (unsigned i = 0; i < 3u && !a->emi_va; ++i) {
            uint32_t alloc_sz = try_sz[i] + O1_IATU_ALIGN;
            uint8_t *raw = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
                alloc_sz, 0LL, 0x0000000FFFFFFFFFULL, 0LL, 0 /* MmNonCached */);
            if (!raw) {
                raw = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
                    alloc_sz, 0LL, -1LL, 0LL, 0 /* MmNonCached */);
            }
            if (raw) {
                uint64_t raw_pa = (uint64_t)MmGetPhysicalAddress(raw);
                uint64_t pad = ((uint64_t)O1_IATU_ALIGN - (raw_pa & ((uint64_t)O1_IATU_ALIGN - 1ULL))) & ((uint64_t)O1_IATU_ALIGN - 1ULL);
                a->emi_alloc_va = raw;
                a->emi_alloc_sz = alloc_sz;
                a->emi_va = raw + pad;
                a->emi_pa = raw_pa + pad;
                a->emi_sz = try_sz[i];
                memset(a->emi_va, 0, a->emi_sz);
                __asm__ volatile("dsb sy" ::: "memory");
            }
        }
    }
    if (!a->emi_va || !a->emi_sz) {
        wlog_str("emi alloc_fail\r\n");
        return 0;
    }
    int iatu_ok = atu_inbound_reg(a, 1u, MCU_EMI_BUS_BASE, a->emi_pa, a->emi_sz);
    uint32_t rb_tgt = rd32(a->atu + 1u * 0x200u + 0x100u, 0x14u);
    wr32(a->bar0, 0x000E0D0Cu, MCU_EMI_BUS_BASE >> 16); /* CONNAC3X_CONN_CFG_ON_CONN_ON_EMI_ADDR */
    mt6639_pcie2ap_wr32(a, 0x7C05B2E0u, a->emi_sz);     /* MT6639_EMI_SIZE_ADDR */
    uint32_t rb_base = rd32(a->bar0, 0x000E0D0Cu);
    uint32_t rb_sz   = mt6639_pcie2ap_rd32(a, 0x7C05B2E0u);
    wlog_str("emi iatu="); wlog_hex((uint32_t)iatu_ok);
    wlog_str(" pa="); wlog_hex((uint32_t)(a->emi_pa >> 32)); wlog_str(":"); wlog_hex((uint32_t)a->emi_pa);
    wlog_str(" rb="); wlog_hex(rb_tgt);
    wlog_str(" sz="); wlog_hex(a->emi_sz);
    wlog_str(" cr="); wlog_hex(rb_base); wlog_str("/"); wlog_hex(rb_sz); wlog_str("\r\n");
    return iatu_ok ? 1 : 0;
}

static int ensure_pcie_pll(O1_WIFI_ADAPTER *a)
{
    wr32(a->hss2Crg, 0x80u, 0x00200000u);
    KeStallExecutionProcessor(10);
    if (rd32(a->hss2Crg, 0x330u) & 1u) return 1;
    if (!lock_shared_bus_strict(a, "pll")) return 0;
    uint64_t out[8];
    memset(out, 0, sizeof(out));
    o1_smc_cpu0(0x84000063ULL, 0x00010000ULL, 0, 0, 0, 0, 0, 0, out);
    memset(out, 0, sizeof(out));
    o1_smc_cpu0(0x84000069ULL, 0, 0, 0, 0, 0, 0, 0, out);
    uint16_t sender = (uint16_t)(out[2] & 0xFFFFu);
    uint64_t ep = ((uint64_t)sender << 16) | 0x8001ULL;
    memset(out, 0, sizeof(out));
    o1_smc_cpu0(0xC400006FULL, ep, 0, 0xC3002802ULL, 0ULL, 1ULL, 1ULL, 1ULL, out);
    for (unsigned r = 0; r < 64u && (uint32_t)out[0] == 0x84000062u; ++r) {
        uint64_t t = out[1];
        memset(out, 0, sizeof(out));
        o1_smc_cpu0(0x8400006DULL, t, 0, 0, 0, 0, 0, 0, out);
    }
    unlock_shared_bus(a);
    return wait_bit(a->hss2Crg, 0x330u, 1u, 1u, 100u, 100u);
}

static void pcie1_hard_reset_chip(O1_WIFI_ADAPTER *a, const char *reason)
{
    wlog_str("wf_hard_reset why="); wlog_str(reason ? reason : "?");
    wlog_str(" pcie="); wlog_hex((uint32_t)a->pcie_up);
    wlog_str(" dma="); wlog_hex((uint32_t)a->dma_started);
    wlog_str(" fw="); wlog_hex((uint32_t)a->fw_ready); wlog_str("\r\n");

    /* 1. Stop WFDMA, clear BME, and soft-reset WFSYS BEFORE disabling LTSSM & pulling PERST# LOW */
    if (a->bar0 && a->pcie_up) {
        (void)mt6639_wfdma_stop(a);
        if (a->cfg && a->bme_on) {
            rmw32(a->cfg, 0x04u, 4u, 0u);
            a->bme_on = 0;
        }
        (void)mt6639_wfsys_sw_rst(a);
    } else if (a->cfg && a->bme_on) {
        rmw32(a->cfg, 0x04u, 4u, 0u);
        a->bme_on = 0;
    }

    /* 2. Disable RC1 LTSSM, pull PERST# LOW, and pulse WF_RST_N (GPIO4 bit 0) LOW->HIGH without dropping shared PMIC.
     *    CRITICAL: NEVER touch a->ctrl or a->hss2Iom when HSS2/PCIe1 is unpowered (causes instant ARM64 SError 0x124)! */
    int hss2_live = (a->pcie_up != 0);
    if (!hss2_live && a->hss2Crg) {
        uint32_t pll_st = rd32(a->hss2Crg, 0x330u);
        uint32_t rst_ro = rd32(a->hss2Crg, 0xA8u);
        if ((pll_st & 1u) != 0u && pll_st != 0xFFFFFFFFu &&
            rst_ro != 0xFFFFFFFFu && (rst_ro & O1_HSS2_PCIE1_NEED_MASK) == O1_HSS2_PCIE1_NEED_MASK) {
            hss2_live = 1;
        }
    }
    if (hss2_live) {
        if (a->ctrl) rmw32(a->ctrl, 0x18u, 1u, 0u);
        if (pcie_map_all(a)) {
            uintptr_t gpio7 = a->gpio + 0x200u;
            rmw32(a->hss2Iom, 0x10u, 7u, 0u);
            gpio_out(gpio7, 8u, 0);
            o1_sleep_ms(20);
        }
    }
    if (a->SharedSyncEvent && pcie_map_all(a)) {
        uintptr_t gpio4 = a->gpio + 0x80u;
        int locked_rst = lock_shared_bus_strict(a, "wf_rst");
        if (locked_rst) {
            /* Only pulse WF_RST_N if Connsys v3 PMIC_EN is already HIGH; never leave WF_RST_N=1 while PMIC_EN=0
             * and hold O1SpmiFfaSync across the pulse so o1bt cannot observe WF_RST_N=0 and drop PMIC_EN! */
            if ((rd32(gpio4, 0x50u) & (1u << 2)) != 0u) {
                peri_rmw32(a->periIom, 0xCCu, 7u, 0u); peri_rmw32(a->periIoc, 0x60u, 0xFFu, 0x10u);
                gpio_out(gpio4, 0u, 0);
                o1_sleep_ms(50);
                gpio_out(gpio4, 0u, 1);
                o1_sleep_ms(50);
            }
            unlock_shared_bus(a);
        }
    }

    /* 3. Clear all cached link/DMA/FW state so next bring-up MUST re-train PCIe & reload FW */
    a->pcie_up = 0;
    a->last_rom = 0u;
    a->fw_ready = 0;
    a->tx0_active = 0;
    a->dma_started = 0;
    a->domain_sent = 0;
    a->cap_queried = 0;
    a->coex_degraded = 0;
    a->coex_recovered_pending = 0;
    a->last_coex_b30 = 0u;
    a->bss_active = 0;
    a->need_tx0_reset = 0;
    a->ch_granted = 0;
    a->keys_ready = 0;
    a->force_hard_reset = 0;
    memset(a->tx_tok_busy, 0, sizeof(a->tx_tok_busy));
    a->tx_tok_cursor = 0;
    wlog_str("wf_hard_reset done\r\n");
    wlog_flush();
}

static int pcie1_bringup(O1_WIFI_ADAPTER *a)
{
    if (a->pcie_up && !a->force_hard_reset) return 1;
    if (a->pcie_up || a->force_hard_reset) {
        pcie1_hard_reset_chip(a, "bringup_forced");
    }
    if (!pcie_map_all(a)) { o1_strcpy_n(a->detail, sizeof(a->detail), "mmio_map_fail"); return 0; }

    /* 0. Hot-reload fast path: if PCIe RC1 link + PHY SRAM are already live (e.g. pnputil upgrade
     *    after mp_halt WFSYS_SW_RST), reuse the active link directly without touching PHY SRAM or PERST#.
     */
    uintptr_t gpio4 = a->gpio + 0x80u;
    uint32_t g4_ext = rd32(gpio4, 0x50u);
    uint32_t pll_st = rd32(a->hss2Crg, 0x330u);
    uint32_t rst_ro = rd32(a->hss2Crg, 0xA8u);
    if ((g4_ext & 5u) == 5u && (pll_st & 1u) != 0u && pll_st != 0xFFFFFFFFu &&
        rst_ro != 0xFFFFFFFFu && (rst_ro & O1_HSS2_PCIE1_NEED_MASK) == O1_HSS2_PCIE1_NEED_MASK) {
        uint32_t phy_done = rd32(a->phy, 0x20u);
        uint32_t c1b0 = rd32(a->ctrl, 0x1B0u);
        uint32_t c1b4 = rd32(a->ctrl, 0x1B4u);
        if (o1_pcie1_can_reuse_live_link(g4_ext, pll_st, rst_ro, phy_done, c1b0, c1b4)) {
            a->dbi_ver = rd32(a->dbi, 0x8F8u);
            if (atu_outbound(a->atu, 0u, 4u, 0xD7A00000u, 0xD7A1FFFFu, 0x01000000u, a->dbi_ver) &&
                atu_outbound(a->atu, 2u, 0u, 0xDC000000u, 0xDDFFFFFFu, 0xDC000000u, a->dbi_ver) &&
                rd32(a->cfg, 0x00u) == O1_MT6639_VID_DID) {
                rmw32(a->dbi, 0x004u, 0x0000FFFFu, 0x00000107u);
                wr32(a->cfg, 0x10u, 0xDC000000u); wr32(a->cfg, 0x14u, 0u);
                wr32(a->cfg, 0x18u, 0xDC200000u); wr32(a->cfg, 0x1Cu, 0u);
                rmw32(a->cfg, 0x04u, 4u, 2u);
                if ((rd32(a->hss2Top, 0x5014u) & 4u) == 0) {
                    wr32(a->hss2Top, 0x5008u, 0x00010100u);
                    wait_bit(a->hss2Top, 0x500Cu, 0x80u, 0x80u, 2000u, 20u);
                    wr32(a->hss2Top, 0x5010u, 1u);
                    wait_bit(a->hss2Top, 0x5014u, 4u, 4u, 2000u, 20u);
                }
                if ((rd32(a->hss2Top, 0x7818u) & 4u) == 0) {
                    wr32(a->hss2Top, 0x780Cu, 0x00010100u);
                    wait_bit(a->hss2Top, 0x7810u, 0x80u, 0x80u, 2000u, 20u);
                    wr32(a->hss2Top, 0x7814u, 1u);
                    wait_bit(a->hss2Top, 0x7818u, 4u, 4u, 2000u, 20u);
                }
                rmw32(a->ctrl, 0x3D0u, 0u, 1u); rmw32(a->ctrl, 0x3D8u, 0u, 1u);
                rmw32(a->ctrl, 0x3D4u, 0xFu, 2u); rmw32(a->ctrl, 0x3DCu, 0xFu, 2u);
                if (!a->bar0) a->bar0 = (uintptr_t)MmMapIoSpace(0xDC000000LL, 0x00200000u, 0);
                if (a->bar0) {
                    uint32_t lp0 = rd32(a->bar0, 0x000E0010u);
                    if (lp0 != 0xFFFFFFFFu && (lp0 & 4u) != 0) {
                        wr32(a->bar0, 0x000E0010u, 2u);
                        for (unsigned i = 0; i < 50u; ++i) {
                            lp0 = rd32(a->bar0, 0x000E0010u);
                            if (lp0 != 0xFFFFFFFFu && (lp0 & 4u) == 0) break;
                            o1_sleep_ms(1);
                        }
                    }
                    if (lp0 != 0xFFFFFFFFu && (lp0 & 4u) == 0 &&
                        rd32(a->bar0, 0x00101000u) == O1_MT6639_CONN_HIF_ID) {
                        a->connv3_up = 1;
                        a->clk32k_on = 1;
                        wlog_str("pcie1_reuse live_link=1\r\n");
                        uint32_t r0 = mt6639_mcu_init_crs(a);
                        if (r0 != O1_ROMCODE_READY) {
                            (void)mt6639_wfsys_sw_rst(a);
                            (void)mt6639_mcu_init_crs(a);
                        }
                        a->pcie_up = 1;
                        wlog_flush();
                        return 1;
                    }
                }
            }
        }
        /* Before falling back to cold re-train, quiesce RC1 LTSSM first */
        rmw32(a->ctrl, 0x18u, 1u, 0u);
        o1_sleep_ms(5);
    }

    /* 1. Connsys v3 cold power-on matching Android connv3_core.c L360-391 + f1_pmic.c L275-307
     *    + btmtk_proj_sp.c L522-525 & L1626:
     *    Serialized with o1bt via O1SpmiFfaSync!
     *    If o1bt (Stage-2 BTHX auto-boot) ALREADY brought up PMIC_EN=1 & BT_RST_N=1 before Wi-Fi's
     *    first scan, NEVER toggle BT_RST_N, GPIO_084, GPIO_035/036, UART3_4, or PMIC_EN 鈥?ONLY pulse
     *    WF_RST_N (GPIO_113) 0->1 (exact Android second-radio power-on sequence)! */
    int locked_c3 = lock_shared_bus_strict(a, "connv3");
    if (!locked_c3) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "connv3_lock_fail");
        wlog_flush();
        return 0;
    }
    uint32_t g4_pre = rd32(gpio4, 0x50u);
    int pmic_already_up = ((g4_pre & (1u << 2)) != 0u);

    if (pmic_already_up) {
        peri_rmw32(a->periIom, 0xCCu, 7u, 0u); peri_rmw32(a->periIoc, 0x60u, 0xFFu, 0x10u);
        gpio_out(gpio4, 0u, 0);
        o1_sleep_ms(20);
        gpio_out(gpio4, 0u, 1);
        o1_sleep_ms(50);
        wlog_str("connv3_pmic_already_up=1 g4="); wlog_hex(g4_pre); wlog_str("\r\n");
    } else {
        /* 1a. bt-find-my-phone (GPIO_084 = GPIO3 bit 3): pulse HIGH 5ms -> LOW (leave PowerOffBLE) */
        peri_rmw32(a->periIom, 0x74u, 7u, 0u); peri_rmw32(a->periIoc, 0x08u, 0xFFu, 0x10u);
        gpio_out(a->gpio, 3u, 1);
        o1_sleep_ms(5);
        gpio_out(a->gpio, 3u, 0);

        /* 1b. connv3_uart_pre(): LPIS SCP UART1_4 (GPIO_035/036 = GPIO1 bits 3/4) output HIGH */
        if (a->lpisGpio && a->lpisIom && a->lpisIoc) {
            uintptr_t gpio1 = a->lpisGpio + 0x80u;
            peri_rmw32(a->lpisIom, 0xA4u, 7u, 0u); peri_rmw32(a->lpisIoc, 0xA4u, 0xFFu, 0x10u);
            peri_rmw32(a->lpisIom, 0xA8u, 7u, 0u); peri_rmw32(a->lpisIoc, 0xA8u, 0xFFu, 0x10u);
            gpio_out(gpio1, 3u, 1);
            gpio_out(gpio1, 4u, 1);
        }

        /* 1c. Unreset DWUART3 so UART3_TXD idles HIGH (1.8V MARK), set UART3_4 pre-on pins (RXD=GPIO PD strap) */
        peri_wr32(a->periCrg, 0x20Cu, 0x10001000u); /* SC_GT_CLK_UART */
        peri_wr32(a->periCrg, 0x010u, 0x00140000u); /* pclk_uart3_abrg (bit18) + clk_uart3 (bit20) */
        peri_wr32(a->periCrg, 0x120u, 0x00200000u); /* deassert ip_rst_uart3_n (bit21) */
        peri_rmw32(a->periIom, 0x108u, 7u, 1u); peri_rmw32(a->periIoc, 0x9Cu, 0xFFu, 0x10u); /* TXD */
        peri_rmw32(a->periIom, 0x10Cu, 7u, 0u); peri_rmw32(a->periIoc, 0xA0u, 0xFFu, 0x14u); /* RXD strap PD */
        gpio_in(gpio4, 16u);
        peri_rmw32(a->periIom, 0x110u, 7u, 1u); peri_rmw32(a->periIoc, 0xA4u, 0xFFu, 0x14u); /* CTS */
        peri_rmw32(a->periIom, 0x114u, 7u, 1u); peri_rmw32(a->periIoc, 0xA8u, 0xFFu, 0x10u); /* RTS */

        /* 1d. WF_RST_N (GPIO_113, bit 0) + BT_RST_N (GPIO_114, bit 1) LOW -> HIGH BEFORE PMIC_EN rises */
        peri_rmw32(a->periIom, 0xCCu, 7u, 0u); peri_rmw32(a->periIoc, 0x60u, 0xFFu, 0x10u);
        peri_rmw32(a->periIom, 0xD0u, 7u, 0u); peri_rmw32(a->periIoc, 0x64u, 0xFFu, 0x10u);
        gpio_out(gpio4, 0u, 0);
        gpio_out(gpio4, 1u, 0);
        o1_sleep_ms(20);
        gpio_out(gpio4, 0u, 1);
        gpio_out(gpio4, 1u, 1);
        o1_sleep_ms(30);

        /* 1e. Raise CONNV3_PMIC_EN (GPIO_115, bit 2) -> 20ms settle -> connv3_uart_default() (UART1_4) */
        peri_rmw32(a->periIom, 0xD4u, 7u, 0u); peri_rmw32(a->periIoc, 0x68u, 0xFFu, 0x10u);
        gpio_out(gpio4, 2u, 1);
        o1_sleep_ms(20);
        if (a->lpisIom && a->lpisIoc) {
            peri_rmw32(a->lpisIom, 0xA4u, 7u, 1u); peri_rmw32(a->lpisIoc, 0xA4u, 0xFFu, 0x10u);
            peri_rmw32(a->lpisIom, 0xA8u, 7u, 1u); peri_rmw32(a->lpisIoc, 0xA8u, 0xFFu, 0x18u);
        }
        wlog_str("connv3_cold_bt_ready=1\r\n");
    }
    if (locked_c3) unlock_shared_bus(a);

    /* Strict SPMI clk32k_o2 enable (0x1001 |= 1) under O1SpmiFfaSync + readback verification & retries */
    int clk_ok = 0;
    uint8_t old32k = 0, wr32k = 0, rb32k = 0;
    for (unsigned clk_try = 1u; clk_try <= 5u; ++clk_try) {
        if (!lock_shared_bus_strict(a, "clk32k")) {
            o1_strcpy_n(a->detail, sizeof(a->detail), "spmi_lock_fail");
            wlog_flush();
            return 0;
        }
        int r1 = spmi_ch1_xfer(a->spmi, 0x1001u, &old32k, 0);
        int r2 = -1, r3 = -1;
        if (r1 == 0) {
            if (clk_try == 1u) a->orig_clk32k = old32k;
            wr32k = (uint8_t)(old32k | 1u);
            r2 = spmi_ch1_xfer(a->spmi, 0x1001u, &wr32k, 1);
            if (r2 == 0) {
                KeStallExecutionProcessor(200);
                r3 = spmi_ch1_xfer(a->spmi, 0x1001u, &rb32k, 0);
            }
        }
        unlock_shared_bus(a);
        wlog_str("clk32k_o2 try="); wlog_hex(clk_try);
        wlog_str(" r="); wlog_hex((uint32_t)(r1 == 0 ? 0 : 1));
        wlog_str("/"); wlog_hex((uint32_t)(r2 == 0 ? 0 : 1));
        wlog_str("/"); wlog_hex((uint32_t)(r3 == 0 ? 0 : 1));
        wlog_str(" old="); wlog_hex(old32k);
        wlog_str(" wr="); wlog_hex(wr32k);
        wlog_str(" rb="); wlog_hex(rb32k); wlog_str("\r\n");
        if (r1 == 0 && r2 == 0 && r3 == 0 && (rb32k & 1u) != 0u) {
            a->clk32k_on = 1;
            clk_ok = 1;
            break;
        }
        o1_sleep_ms(15);
    }
    if (!clk_ok) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "clk32k_verify_fail");
        wlog_flush();
        return 0;
    }
    o1_sleep_ms(10);
    if ((rd32(gpio4, 0x50u) & 4u) == 0) { o1_strcpy_n(a->detail, sizeof(a->detail), "connv3_pmic_low"); return 0; }
    a->connv3_up = 1;

    /* 2. Clocks, resets, PLL */
    peri_wr32(a->periCrg, 0x21Cu, 0x10001000u);
    peri_wr32(a->periCrg, 0x000u, 0x8u);
    peri_wr32(a->periCrg, 0x21Cu, 0x003F0018u);
    KeStallExecutionProcessor(5);
    wr32(a->hss2Crg, 0x20u, 0x00010001u);
    wr32(a->hss2Crg, 0x30u, 0x00010001u);
    wr32(a->hss2Crg, 0x30u, 0x007E0002u);
    KeStallExecutionProcessor(5);
    static const uint32_t clks[10] = {
        0x00000008u, 0x00000080u, 0x01000000u, 0x00000002u, 0x00000020u,
        0x00000200u, 0x00000800u, 0x00020000u, 0x00800000u, 0x20000000u
    };
    for (unsigned i = 0; i < 10u; ++i) wr32(a->hss2Crg, 0x80u, clks[i]);
    KeStallExecutionProcessor(10);
    uint32_t rp = rd32(a->hss2Crg, 0xA8u);
    if (0x0200C003u & ~rp) wr32(a->hss2Crg, 0xA0u, 0x0200C003u & ~rp);
    rp = rd32(a->hss2Crg, 0xA8u);
    if (0x01002B00u & ~rp) wr32(a->hss2Crg, 0xA0u, 0x01002B00u & ~rp);
    KeStallExecutionProcessor(20);
    rmw32(a->phy, 0x90u, 0x10u, 0u);
    if (!ensure_pcie_pll(a)) { o1_strcpy_n(a->detail, sizeof(a->detail), "pll_unlock"); return 0; }

    /* 3. CLKREQ# & PERST# */
    uintptr_t gpio7 = a->gpio + 0x200u;
    rmw32(a->hss2Iom, 0x0Cu, 7u, 1u); rmw32(a->hss2Ioc, 0x0Cu, 0xFFu, 0x10u);
    gpio_in(gpio7, 7u);
    rmw32(a->hss2Iom, 0x10u, 7u, 0u);
    gpio_out(gpio7, 8u, 0);
    o1_sleep_ms(100);
    gpio_out(gpio7, 8u, 1);

    /* 4. Load 80 KiB PHY SRAM firmware (ONLY if PHY SRAM is not already loaded; writing running PHY SRAM hangs bus!) */
    if (o1_pcie1_should_load_phy_sram(rd32(a->phy, 0x20u))) {
        rmw32(a->phy, 0x04u, 0u, 0x20u);
        rmw32(a->phy, 0x08u, 0u, 0x20u);
        rmw32(a->phy, 0x90u, 0xE000u, 0u);
        wr32(a->ctrl, 0x3E4u, 0u);
        rmw32(a->phy, 0x00u, 0u, 0x400u);
        rmw32(a->ctrl, 0x1Cu, 4u, 0u);
        rmw32(a->phy, 0x00u, 0xFu, 0xCu);
        wr32(a->pctrl, 0x88u, 0x00010000u);
        if (rd32(a->pctrl, 0x8Cu) & 1u) { o1_strcpy_n(a->detail, sizeof(a->detail), "phy_mem_shutdown"); return 0; }
        KeStallExecutionProcessor(100);
        wr32(a->hss2Crg, 0xA0u, 0x80u);
        if (!wait_bit(a->phy, 0x18u, 0x00100000u, 0x00100000u, 100u, 150u)) {
            o1_strcpy_n(a->detail, sizeof(a->detail), "phy_sram_timeout"); return 0;
        }
        volatile uint32_t *sram = (volatile uint32_t *)(a->phyApb + 0x20000u);
        for (uint32_t i = 0; i < 0x5000u; ++i) sram[i] = g_o1_pcie_phy_fw[i];
        __asm__ volatile("dsb st" ::: "memory");
        wr32(a->phy, 0x20u, 1u);
    } else {
        wlog_str("pcie1_phy_sram already_loaded=1\r\n");
    }

    /* 5. Train RC1 LTSSM */
    wr32(a->ctrl, 0x1000u, 0xFFFFFFFFu); wr32(a->ctrl, 0x1010u, 0xFFFFFFFFu);
    wr32(a->ctrl, 0x1020u, 0xFFFFFFFFu); wr32(a->ctrl, 0x1030u, 0xFFFFFFFFu);
    rmw32(a->ctrl, 0x314u, 2u, 0u); o1_sleep_ms(100); rmw32(a->ctrl, 0x314u, 0u, 2u);
    rmw32(a->dbi, 0x714u, 0x04000000u, 0u);
    rmw32(a->dbi, 0x8BCu, 0u, 1u);
    wr32(a->dbi, 0x000u, 0x30021D72u);
    rmw32(a->dbi, 0x8E8u, 0u, 0x7800u);
    uint32_t pm = dbi_find_cap(a->dbi, 1u);
    if (pm) dbi_wr16(a->dbi, pm + 2u, (uint16_t)(dbi_rd16(a->dbi, pm + 2u) & 0x07FFu));
    rmw32(a->dbi, 0xB40u, 0x3FFu, 0x14u);
    rmw32(a->dbi, 0x8D0u, 0x18u, 0x10u);
    uint32_t pcap = dbi_find_cap(a->dbi, 0x10u);
    a->dbi_ver = rd32(a->dbi, 0x8F8u);
    if (pcap) {
        rmw32(a->dbi, pcap + 0x30u, 0xFu, 3u);
        rmw32(a->dbi, pcap + 0x0Cu, 0x3FFu, (1u << 4) | 3u);
    }
    rmw32(a->dbi, 0x710u, 0x80u, 0x20u);
    rmw32(a->dbi, 0x710u, 0x003F0080u, 1u << 16);
    rmw32(a->dbi, 0x80Cu, 0x1F00u, 1u << 8);
    rmw32(a->dbi, 0x018u, 0x00FFFFFFu, 0x00FF0100u);
    rmw32(a->dbi, 0x004u, 0x0000FFFFu, 0x00000107u);
    wr32(a->dbi, 0x020u, 0xDC20DC00u);
    rmw32(a->dbi, 0x80Cu, 0u, 1u << 17);
    rmw32(a->dbi, 0x8BCu, 1u, 0u);
    wr32(a->ctrl, 0x1008u, 0u); wr32(a->ctrl, 0x1018u, 1u);
    wr32(a->ctrl, 0x1028u, 0xC01u); wr32(a->ctrl, 0x1038u, 0u);
    if (!wait_bit(a->ctrl, 0x1B8u, 1u, 1u, 1000u, 1000u)) { a->force_hard_reset = 1; o1_strcpy_n(a->detail, sizeof(a->detail), "phy_not_ready"); return 0; }
    rmw32(a->ctrl, 0x18u, 0u, 1u);
    int linked = 0;
    for (uint32_t i = 0; i < 1500u; ++i) {
        if ((rd32(a->ctrl, 0x1B0u) & 0x20u) && (rd32(a->ctrl, 0x1B4u) & 1u)) { linked = 1; break; }
        KeStallExecutionProcessor(200);
    }
    if (!linked) { a->force_hard_reset = 1; o1_strcpy_n(a->detail, sizeof(a->detail), "pcie_link_timeout"); return 0; }

    if (!atu_outbound(a->atu, 0u, 4u, 0xD7A00000u, 0xD7A1FFFFu, 0x01000000u, a->dbi_ver) ||
        !atu_outbound(a->atu, 2u, 0u, 0xDC000000u, 0xDDFFFFFFu, 0xDC000000u, a->dbi_ver)) {
        a->force_hard_reset = 1;
        o1_strcpy_n(a->detail, sizeof(a->detail), "atu_outbound_fail"); return 0;
    }
    if (rd32(a->cfg, 0x00u) != 0x663914C3u) { a->force_hard_reset = 1; o1_strcpy_n(a->detail, sizeof(a->detail), "vid_did_mismatch"); return 0; }
    wr32(a->cfg, 0x10u, 0xDC000000u); wr32(a->cfg, 0x14u, 0u);
    wr32(a->cfg, 0x18u, 0xDC200000u); wr32(a->cfg, 0x1Cu, 0u);
    rmw32(a->cfg, 0x04u, 4u, 2u);

    /* Bypass HSS2 SMMU common + RC1 port */
    if ((rd32(a->hss2Top, 0x5014u) & 4u) == 0) {
        wr32(a->hss2Top, 0x5008u, 0x00010100u);
        wait_bit(a->hss2Top, 0x500Cu, 0x80u, 0x80u, 2000u, 20u);
        wr32(a->hss2Top, 0x5010u, 1u);
        wait_bit(a->hss2Top, 0x5014u, 4u, 4u, 2000u, 20u);
    }
    if ((rd32(a->hss2Top, 0x7818u) & 4u) == 0) {
        wr32(a->hss2Top, 0x780Cu, 0x00010100u);
        wait_bit(a->hss2Top, 0x7810u, 0x80u, 0x80u, 2000u, 20u);
        wr32(a->hss2Top, 0x7814u, 1u);
        wait_bit(a->hss2Top, 0x7818u, 4u, 4u, 2000u, 20u);
    }
    rmw32(a->ctrl, 0x3D0u, 0u, 1u); rmw32(a->ctrl, 0x3D8u, 0u, 1u);
    rmw32(a->ctrl, 0x3D4u, 0xFu, 2u); rmw32(a->ctrl, 0x3DCu, 0xFu, 2u);

    if (!a->bar0) a->bar0 = (uintptr_t)MmMapIoSpace(0xDC000000LL, 0x00200000u, 0);
    if (!a->bar0) { o1_strcpy_n(a->detail, sizeof(a->detail), "bar0_map_fail"); return 0; }

    /* LPCTL driver-own handshake */
    uint32_t lp0 = rd32(a->bar0, 0x000E0010u);
    if ((lp0 & 4u) != 0) {
        wr32(a->bar0, 0x000E0010u, 2u);
        for (unsigned i = 0; i < 50u; ++i) {
            lp0 = rd32(a->bar0, 0x000E0010u);
            if (lp0 != 0xFFFFFFFFu && (lp0 & 4u) == 0) break;
            o1_sleep_ms(1);
        }
    }
    uint32_t hif_id = 0u;
    if ((lp0 & 4u) == 0u) {
        for (unsigned i = 0; i < 20u; ++i) {
            hif_id = rd32(a->bar0, 0x00101000u);
            if (hif_id == 0x03010002u) break;
            KeStallExecutionProcessor(1000);
        }
    }
    if ((lp0 & 4u) != 0 || hif_id != 0x03010002u) {
        a->force_hard_reset = 1;
        o1_strcpy_n(a->detail, sizeof(a->detail), "mt6639_own_fail"); return 0;
    }
    mt6639_mcu_init_crs(a);
    a->pcie_up = 1;
    wlog_flush();
    return 1;
}

/* ---------- WFDMA Ring + Firmware Loader ---------- */

static void write_rx_desc_nodsb(DMA_RING *r, uint32_t idx)
{
    uint64_t pa = r->buf_pa + (uint64_t)idx * r->slot_sz;
    r->descs[idx].buf0 = (uint32_t)(pa & 0xFFFFFFFFu);
    r->descs[idx].ctrl = (r->slot_sz & 0x3FFFu) << 16;
    r->descs[idx].buf1 = (uint32_t)((pa >> 32) & 0xFu);
    r->descs[idx].info = 0;
}

static void write_rx_desc(DMA_RING *r, uint32_t idx)
{
    write_rx_desc_nodsb(r, idx);
    __asm__ volatile("dsb sy" ::: "memory");
}

static int slice_ring(O1_WIFI_ADAPTER *a, DMA_RING *r, uint32_t *cur, uint32_t hw_idx, uint32_t cnt, uint32_t slot_sz, int is_rx)
{
    uint32_t dsz  = (cnt * (uint32_t)sizeof(WFDMA_DESC) + 0xFFFu) & ~0xFFFu;
    uint32_t doff = (*cur + 0xFFFu) & ~0xFFFu;
    uint32_t boff = doff + dsz;
    uint32_t end  = (boff + cnt * slot_sz + 0xFFFu) & ~0xFFFu;
    if (end > DMA_POOL_BYTES - 4096u) return 0;
    *cur = end;
    memset(r, 0, sizeof(*r));
    r->hw_idx = hw_idx; r->cnt = cnt; r->slot_sz = slot_sz;
    r->desc_off = doff; r->buf_off = boff;
    r->descs = (WFDMA_DESC *)(a->pool_va + doff);
    r->bufs  = a->pool_va + boff;
    r->cidx  = is_rx ? (cnt - 1u) : 0u;
    return 1;
}

static void rebase_ring(DMA_RING *r, uint64_t dev_base, int is_rx)
{
    r->desc_pa = dev_base + r->desc_off;
    r->buf_pa  = dev_base + r->buf_off;
    r->cidx    = is_rx ? (r->cnt - 1u) : 0u;
    r->didx_sw = 0;
    for (uint32_t i = 0; i < r->cnt; ++i) {
        if (is_rx) write_rx_desc(r, i);
        else {
            uint64_t pa = r->buf_pa + (uint64_t)i * r->slot_sz;
            r->descs[i].buf0 = (uint32_t)(pa & 0xFFFFFFFFu);
            r->descs[i].ctrl = (1u << 31);
            r->descs[i].buf1 = 0;
            r->descs[i].info = (uint32_t)((pa >> 32) & 0xFu);
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void prog_ring(uintptr_t bar0, const DMA_RING *r, int is_rx, uint32_t ext_ctrl)
{
    uint32_t reg = (is_rx ? REG_RX_BASE : REG_TX_BASE) + r->hw_idx * 0x10u;
    uint32_t ext = (is_rx ? REG_RX_EXT  : REG_TX_EXT)  + r->hw_idx * 4u;
    uint32_t hi4 = (uint32_t)((r->desc_pa >> 32) & 0xFu);
    wr32(bar0, reg + 0x00u, (uint32_t)(r->desc_pa & 0xFFFFFFFFu));
    wr32(bar0, reg + 0x04u, (r->cnt & 0xFFFu) | (hi4 << 16));
    wr32(bar0, reg + 0x08u, r->cidx);
    wr32(bar0, ext, ext_ctrl);
}

static int wait_dma_idle(uintptr_t bar0, uint32_t ms)
{
    for (uint32_t i = 0; i < ms * 20u; ++i) {
        if ((rd32(bar0, REG_GLO_CFG) & (GLO_TX_BUSY | GLO_RX_BUSY)) == 0) return 1;
        KeStallExecutionProcessor(50);
    }
    return 0;
}

static int submit_tx(O1_WIFI_ADAPTER *a, DMA_RING *r, uint32_t len, uint32_t timeout_ms)
{
    if (!len || len > r->slot_sz) return 0;
    uint32_t idx = r->cidx;
    uint64_t pa = r->buf_pa + (uint64_t)idx * r->slot_sz;
    r->descs[idx].buf0 = (uint32_t)(pa & 0xFFFFFFFFu);
    r->descs[idx].buf1 = 0;
    r->descs[idx].info = (uint32_t)((pa >> 32) & 0xFu);
    r->descs[idx].ctrl = ((len & 0x3FFFu) << 16) | (1u << 30);
    __asm__ volatile("dsb sy" ::: "memory");
    r->cidx = (idx + 1u) % r->cnt;
    uint32_t ring_reg = REG_TX_BASE + r->hw_idx * 0x10u;
    wr32(a->bar0, ring_reg + 0x08u, r->cidx);
    for (uint32_t i = 0; i < timeout_ms * 50u; ++i) {
        __asm__ volatile("dsb ld" ::: "memory");
        if (r->descs[idx].ctrl & (1u << 31)) return 1;
        if (rd32(a->bar0, ring_reg + 0x0Cu) == r->cidx) return 1;
        KeStallExecutionProcessor(20);
    }
    return 0;
}

static int poll_rx(O1_WIFI_ADAPTER *a, DMA_RING *r, uint8_t *out, uint32_t cap, uint32_t *out_len, uint32_t timeout_ms)
{
    uint32_t reg = REG_RX_BASE + r->hw_idx * 0x10u;
    uint32_t loops = timeout_ms ? (timeout_ms * 25u) : 1u;
    for (uint32_t t = 0; t < loops; ++t) {
        uint32_t idx = r->didx_sw;
        __asm__ volatile("dsb ld" ::: "memory");
        uint32_t ctrl = r->descs[idx].ctrl;
        if (ctrl & (1u << 31)) {
            uint32_t n = (ctrl >> 16) & 0x3FFFu;
            if (n > r->slot_sz) n = r->slot_sz;
            uint32_t cp = (n < cap) ? n : cap;
            if (out && cp) o1_dma_read(out, r->bufs + (size_t)idx * r->slot_sz, cp);
            if (out_len) *out_len = cp;
            write_rx_desc(r, idx);
            r->cidx = idx;
            r->didx_sw = (idx + 1u) % r->cnt;
            wr32(a->bar0, reg + 0x08u, r->cidx);
            return 1;
        }
        if (timeout_ms) KeStallExecutionProcessor(40);
    }
    return 0;
}

static uint8_t *read_kernel_file(const WCHAR *nt_path, size_t *out_len, size_t max_bytes);

static int send_init_cmd_ex(O1_WIFI_ADAPTER *a, uint8_t cid, const void *pay, uint32_t plen,
                            uint8_t expect_eid, uint8_t *out_st, uint8_t *rx_out, uint32_t rx_cap,
                            uint32_t *out_rl, uint32_t timeout_ms)
{
    uint32_t total = 0x40u + plen;
    if (total > a->tx_cmd.slot_sz) return 0;
    uint8_t *buf = a->tx_cmd.bufs + (size_t)a->tx_cmd.cidx * a->tx_cmd.slot_sz;
    memset(buf, 0, total);
    uint8_t seq = ++a->mcu_seq;
    put_le32(buf + 0x00u, 0x01000000u | (total & 0xFFFFu));
    put_le32(buf + 0x04u, 0x00004000u);
    put_le16(buf + 0x20u, (uint16_t)(total - 0x20u));
    buf[0x24u] = cid; buf[0x25u] = 0xA0u; buf[0x27u] = seq;
    if (pay && plen) memcpy(buf + 0x40u, pay, plen);
    if (!submit_tx(a, &a->tx_cmd, total, 250u)) {
        if (cid == 0x08u) { wlog_str("init_txfail cid=8\r\n"); }
        return 0;
    }
    uint8_t rx[192];
    for (unsigned t = 0; t < 16u; ++t) {
        uint32_t rl = 0;
        if (!poll_rx(a, &a->rx_evt, rx, sizeof(rx), &rl, timeout_ms)) break;
        if (rl >= 0x29u && rx[0x24u] == expect_eid && rx[0x25u] == seq) {
            if (out_st) *out_st = rx[0x28u];
            if (out_rl) *out_rl = rl;
            if (rx_out && rx_cap) {
                uint32_t cp = (rl < rx_cap) ? rl : rx_cap;
                memcpy(rx_out, rx, cp);
            }
            return 1;
        }
        if (cid == 0x08u) {
            wlog_str("init_rx8 rl="); wlog_hex(rl);
            if (rl >= 4u) { wlog_str(" dw0="); wlog_hex(get_le32(rx)); }
            if (rl >= 0x2Cu) {
                wlog_str(" eid="); wlog_hex(rx[0x24u]);
                wlog_str(" sq="); wlog_hex(rx[0x25u]); wlog_str("/"); wlog_hex(seq);
                wlog_str(" d28="); wlog_hex(get_le32(rx + 0x28u));
            }
            wlog_str("\r\n");
        }
    }
    return 0;
}

static int send_init_cmd(O1_WIFI_ADAPTER *a, uint8_t cid, const void *pay, uint32_t plen,
                         uint8_t expect_eid, uint8_t *out_st, uint32_t timeout_ms)
{
    return send_init_cmd_ex(a, cid, pay, plen, expect_eid, out_st, NULL, 0u, NULL, timeout_ms);
}

static void load_nvram_file(O1_WIFI_ADAPTER *a)
{
    if (a->nvram_buf) return;
    size_t nlen = 0;
    uint8_t *nbuf = read_kernel_file(L"\\SystemRoot\\System32\\drivers\\mt6639_nvram.bin", &nlen, 16384u);
    if (!nbuf || nlen < 264u) {
        if (nbuf) ExFreePoolWithTag(nbuf, O1WIFI_POOL_TAG);
        return;
    }
    a->nvram_buf = nbuf;
    a->nvram_len = nlen;
    const uint8_t *m = nbuf + 4u;
    if (!a->mac_frozen && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) != 0 && (m[0] & 1u) == 0) {
        memcpy(a->mac, m, 6u);
        a->mac_valid = 1;
    }
}

/*
 * Matches stock pre_cal.c wlanGetEpaElnaFromNvram(): extracts NVRAM_TAG_2G4_COMMON (7),
 * NVRAM_TAG_5G_COMMON (8), NVRAM_TAG_SYSTEM (9), NVRAM_TAG_6G_COMMON (21), and any
 * tag with bit 7 set from WIFI_CFG_PARAM_STRUCT (starting at ucTypeID0 offset 256),
 * aligned up to 4 bytes (0x13f -> 0x140 = 320 B on dijun).
 */
static uint32_t extract_precal_nvram(const uint8_t *nv, size_t nv_len, uint8_t *out, uint32_t cap)
{
    if (!nv || nv_len < 264u || !out || cap < 4u) return 0u;
    uint32_t total = (uint32_t)nv_len;
    if (nv[256] == 0u) {
        uint32_t t = 256u + ((uint32_t)nv[260] | ((uint32_t)nv[261] << 8));
        if (t > 256u && t <= total) total = t;
    }
    uint32_t off = 256u, out_len = 0u;
    while (off + 3u <= total) {
        uint8_t tid = nv[off];
        uint32_t tlen = (uint32_t)nv[off + 1u] | ((uint32_t)nv[off + 2u] << 8);
        if (tid == 0u && tlen == 0u) break;
        uint32_t rsz = 3u + tlen;
        if (rsz > total - off) break;
        if (tid == 7u || tid == 8u || tid == 9u || tid == 21u || (tid & 0x80u) != 0u) {
            if (out_len + rsz <= cap) {
                memcpy(out + out_len, nv + off, rsz);
                out_len += rsz;
            }
        }
        off += rsz;
    }
    uint32_t aligned = (out_len + 3u) & ~3u;
    if (aligned > cap) aligned = cap & ~3u;
    while (out_len < aligned) out[out_len++] = 0u;
    return aligned;
}

static void fill_connfem_com_and_laa(uint8_t *dst)
{
    /* TLV: HAL_PHY_ACTION_TAG_COM_FEM (2), len=116 (COM_FEM_TAG_FORMAT) */
    put_le16(dst + 0u, 2u);
    put_le16(dst + 2u, 116u);
    /* FemNo: [23:20]=G_VID(3), [19:16]=A_VID(3), [15:8]=G_PID(1), [7:0]=A_PID(2) */
    put_le32(dst + 4u, 0x00330102u);
    /* connfem_epaelna_pin_info: count=12, pin[32] (3B each: antsel, fem, polarity) */
    put_le32(dst + 8u, 12u);
    static const uint8_t qm_pins[12][3] = {
        { 0x00u, 0x03u, 0x00u }, { 0x01u, 0x02u, 0x00u }, { 0x02u, 0x04u, 0x00u },
        { 0x04u, 0x83u, 0x00u }, { 0x05u, 0x82u, 0x00u }, { 0x06u, 0x84u, 0x00u },
        { 0x12u, 0x4Au, 0x00u }, { 0x0Cu, 0x4Bu, 0x00u }, { 0x14u, 0x4Cu, 0x00u },
        { 0x0Eu, 0xCAu, 0x00u }, { 0x0Fu, 0xCBu, 0x00u }, { 0x10u, 0xCCu, 0x00u },
    };
    for (unsigned i = 0; i < 12u; ++i) {
        dst[12u + i * 3u + 0u] = qm_pins[i][0];
        dst[12u + i * 3u + 1u] = qm_pins[i][1];
        dst[12u + i * 3u + 2u] = qm_pins[i][2];
    }
    /* connfem_epaelna_flags_common (offset 4 + 104 = 108, 9B) */
    dst[108u] = 0x00u; /* rx-mode */
    dst[109u] = 0x81u; /* fe-ant-cnt */
    dst[110u] = 0x80u; /* fe-main-bt-share-lp2g */
    dst[111u] = 0x80u; /* fe-conn-spdt */
    dst[112u] = 0x80u; /* fe-reserved */
    /* TLV: HAL_PHY_ACTION_TAG_LAA (3), len=40 (chip_id=0x6985 matching stock dijun connfem) */
    put_le16(dst + 120u, 3u);
    put_le16(dst + 122u, 40u);
    put_le32(dst + 124u, 0x00006985u);
}

/*
 * Matches stock MT6639 wlanPhyAction() (pre_cal.c + live dijun kernel log):
 *   1) INIT_CMD_ID_PHY_ACTION (0x08) tag=COM_FEM: [NVRAM(0x140 B) + COM_FEM(116 B) + LAA(40 B)] -> LEN 560
 *   2) INIT_CMD_ID_PHY_ACTION (0x08) tag=CAL (FORCE_CAL_REQ): [CAL(4 B) + NVRAM + COM_FEM + LAA] -> LEN 568 (~1.9s)
 */
static int send_phy_action_connfem(O1_WIFI_ADAPTER *a)
{
    load_nvram_file(a);
    uint8_t nv_precal[512];
    memset(nv_precal, 0, sizeof(nv_precal));
    uint32_t nv_len = extract_precal_nvram(a->nvram_buf, a->nvram_len, nv_precal, sizeof(nv_precal));
    wlog_str("nvram len="); wlog_hex((uint32_t)a->nvram_len);
    wlog_str(" precal="); wlog_hex(nv_len); wlog_str("\r\n");

    uint8_t pay[768];
    uint8_t rx[128];
    uint32_t rl = 0;

    /* Pass 1: HAL_PHY_ACTION_TAG_COM_FEM (3 TLVs: NVRAM + COM_FEM + LAA) */
    memset(pay, 0, sizeof(pay));
    uint32_t buf_len1 = (4u + nv_len) + 120u + 44u;
    put_le32(pay + 0u, 0x556789AAu);
    pay[4] = 3u;
    pay[5] = 1u;
    put_le16(pay + 6u, (uint16_t)buf_len1);
    uint32_t pos = 8u;
    put_le16(pay + pos, 0u); put_le16(pay + pos + 2u, (uint16_t)nv_len);
    if (nv_len) memcpy(pay + pos + 4u, nv_precal, nv_len);
    pos += 4u + nv_len;
    fill_connfem_com_and_laa(pay + pos);
    pos += 164u;
    memset(rx, 0, sizeof(rx));
    int ok1 = send_init_cmd_ex(a, 0x08u, pay, pos, 0x05u, NULL, rx, sizeof(rx), &rl, 1500u);
    wlog_str("fem1 ok="); wlog_hex((uint32_t)ok1); wlog_str(" len="); wlog_hex(0x40u + pos);
    wlog_str(" rl="); wlog_hex(rl);
    if (ok1 && rl >= 0x36u) {
        wlog_str(" m="); wlog_hex(get_le32(rx + 0x28u));
        wlog_str(" t="); wlog_hex(get_le16(rx + 0x30u));
        wlog_str(" st="); wlog_hex(rx[0x35u]);
    }
    wlog_str("\r\n");

    /* Pass 2: HAL_PHY_ACTION_TAG_CAL FORCE_CAL_REQ (4 TLVs: CAL + NVRAM + COM_FEM + LAA) */
    memset(pay, 0, sizeof(pay));
    uint32_t buf_len2 = 8u + (4u + nv_len) + 120u + 44u;
    put_le32(pay + 0u, 0x556789AAu);
    pay[4] = 4u;
    pay[5] = 1u;
    put_le16(pay + 6u, (uint16_t)buf_len2);
    pos = 8u;
    put_le16(pay + pos, 1u); put_le16(pay + pos + 2u, 4u);
    pay[pos + 4u] = 1u; /* HAL_PHY_ACTION_CAL_FORCE_CAL_REQ */
    pay[pos + 5u] = 0u; /* ucCalSaveResult */
    pay[pos + 6u] = 0u; /* ucSkipCal = 0 (run full 2.4G+5G RF cal!) */
    pos += 8u;
    put_le16(pay + pos, 0u); put_le16(pay + pos + 2u, (uint16_t)nv_len);
    if (nv_len) memcpy(pay + pos + 4u, nv_precal, nv_len);
    pos += 4u + nv_len;
    fill_connfem_com_and_laa(pay + pos);
    pos += 164u;
    memset(rx, 0, sizeof(rx)); rl = 0;
    int ok2 = send_init_cmd_ex(a, 0x08u, pay, pos, 0x05u, NULL, rx, sizeof(rx), &rl, 6000u);
    wlog_str("fem2 ok="); wlog_hex((uint32_t)ok2); wlog_str(" len="); wlog_hex(0x40u + pos);
    wlog_str(" rl="); wlog_hex(rl);
    if (ok2 && rl >= 0x40u) {
        wlog_str(" ev="); wlog_hex(rx[0x34u]);
        wlog_str(" st="); wlog_hex(rx[0x35u]);
        wlog_str(" emi="); wlog_hex(get_le32(rx + 0x38u));
        wlog_str("/"); wlog_hex(get_le32(rx + 0x3Cu));
    }
    wlog_str("\r\n");
    return (ok1 && ok2) ? 1 : 0;
}

static uint8_t *read_kernel_file(const WCHAR *nt_path, size_t *out_len, size_t max_bytes)
{
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, nt_path);
    OBJECT_ATTRIBUTES oa;
    memset(&oa, 0, sizeof(oa));
    oa.Length = sizeof(oa); oa.ObjectName = &us; oa.Attributes = 0x00000240u;
    HANDLE hf = NULL;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st = (NTSTATUS)0xC0000001L;
    for (unsigned att = 0u; att < 15u; ++att) {
        memset(&iosb, 0, sizeof(iosb));
        hf = NULL;
        /* ShareAccess = 7 (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE) */
        st = ZwCreateFile(&hf, 0x80100080u, &oa, &iosb, NULL, 0x80u, 7u, 1u, 0x20u, NULL, 0);
        if (NT_SUCCESS(st) && hf) break;
        o1_sleep_ms(100);
    }
    if (!NT_SUCCESS(st) || !hf) {
        wlog_str("kfile_open fail st="); wlog_hex((uint32_t)st); wlog_str("\r\n");
        return NULL;
    }
    struct { LONGLONG alloc; LONGLONG eof; ULONG links; BOOLEAN del; BOOLEAN dir; } fsi;
    memset(&fsi, 0, sizeof(fsi));
    st = ZwQueryInformationFile(hf, &iosb, &fsi, sizeof(fsi), 5u);
    if (!NT_SUCCESS(st) || fsi.eof <= 0 || (size_t)fsi.eof > max_bytes) { ZwClose(hf); return NULL; }
    size_t sz = (size_t)fsi.eof;
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, O1WIFI_POOL_TAG);
    if (!buf) { ZwClose(hf); return NULL; }
    LONGLONG off = 0;
    st = ZwReadFile(hf, NULL, NULL, NULL, &iosb, buf, (ULONG)sz, &off, NULL);
    ZwClose(hf);
    if (!NT_SUCCESS(st) || iosb.Information != sz) { ExFreePoolWithTag(buf, O1WIFI_POOL_TAG); return NULL; }
    *out_len = sz;
    return buf;
}

static int upload_raw_fwdl(O1_WIFI_ADAPTER *a, const uint8_t *data, uint32_t len)
{
    uint32_t off = 0;
    while (off < len) {
        uint32_t n = (len - off > 0x800u) ? 0x800u : (len - off);
        uint32_t idx = a->tx_fwdl.cidx;
        memcpy(a->tx_fwdl.bufs + (size_t)idx * a->tx_fwdl.slot_sz, data + off, n);
        if (!submit_tx(a, &a->tx_fwdl, n, 200u)) {
            uint32_t ext0 = rd32(a->bar0, DMA_BASE + 0x2B0u);
            uint32_t dsh04 = rd32(a->bar0, 0x000D6004u);
            if (off == 0 && ((dsh04 & (1u << 28)) == 0 || (ext0 & (1u << 6)) != 0)) {
                wr32(a->bar0, DMA_BASE + 0x2B0u, ext0 & ~(1u << 6));
                wr32(a->bar0, 0x000D6004u, dsh04 | (1u << 28));
                int drained = 0;
                uint32_t reg = REG_TX_BASE + 16u * 0x10u;
                for (unsigned w = 0; w < 200u; ++w) {
                    __asm__ volatile("dsb ld" ::: "memory");
                    if ((a->tx_fwdl.descs[idx].ctrl & (1u << 31)) || rd32(a->bar0, reg + 12u) == a->tx_fwdl.cidx) {
                        drained = 1; break;
                    }
                    KeStallExecutionProcessor(200);
                }
                if (drained) { off += n; continue; }
            }
            return 0;
        }
        off += n;
    }
    return 1;
}

static int switch_to_tx0_dmashdl(O1_WIFI_ADAPTER *a);
static void dump_hw_state(O1_WIFI_ADAPTER *a, const char *tag);
static void query_nic_mac(O1_WIFI_ADAPTER *a);
static int send_domain_info_cn(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp);

static int wfdma_bringup_and_load_fw(O1_WIFI_ADAPTER *a)
{
    if (a->fw_ready) return 1;
    if (o1_wifi_needs_cold_reset(a->fw_ready, a->pcie_up, a->dma_started)) {
        pcie1_hard_reset_chip(a, "stale_bringup");
    }
    if (!pcie1_bringup(a)) {
        wlog_str("pcie_fail detail="); wlog_str(a->detail); wlog_str("\r\n");
        wlog_flush();
        return 0;
    }

    uint32_t glo_pre = rd32(a->bar0, REG_GLO_CFG);
    wr32(a->bar0, REG_INT_ENA, 0u);
    wr32(a->bar0, REG_GLO_CFG, glo_pre & ~(GLO_TX_EN | GLO_RX_EN));
    int dma_idle = wait_dma_idle(a->bar0, 50u);
    uint32_t glo_now = rd32(a->bar0, REG_GLO_CFG);
    if (!dma_idle || o1_wifi_needs_wfsys_reset(a->last_rom, glo_now)) {
        /* Hot-reload or stale RAM FW (e.g. rom=0xDEAD1234 / dma_busy): reset WFSYS back to ROM 0x1D1E */
        wlog_str("wfsys_auto_rst rom="); wlog_hex(a->last_rom);
        wlog_str(" glo="); wlog_hex(glo_now); wlog_str("\r\n");
        (void)mt6639_wfsys_sw_rst(a);
        glo_pre = rd32(a->bar0, REG_GLO_CFG);
        wr32(a->bar0, REG_INT_ENA, 0u);
        wr32(a->bar0, REG_GLO_CFG, glo_pre & ~(GLO_TX_EN | GLO_RX_EN));
        dma_idle = wait_dma_idle(a->bar0, 50u);
    }
    if (!dma_idle) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "dma_busy");
        dump_hw_state(a, "dma_busy");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "dma_busy");
        return 0;
    }

    if (!a->pool_va) {
        uint32_t alloc_sz = DMA_POOL_BYTES + O1_IATU_ALIGN;
        uint8_t *raw = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
            alloc_sz, 0LL, 0x0000000FFFFFFFFFULL, 0LL, 0 /* MmNonCached */);
        if (!raw) {
            raw = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(
                alloc_sz, 0LL, -1LL, 0LL, 0 /* MmNonCached */);
        }
        if (!raw) { o1_strcpy_n(a->detail, sizeof(a->detail), "dma_alloc_fail"); return 0; }
        uint64_t raw_pa = (uint64_t)MmGetPhysicalAddress(raw);
        uint64_t pad = ((uint64_t)O1_IATU_ALIGN - (raw_pa & ((uint64_t)O1_IATU_ALIGN - 1ULL))) & ((uint64_t)O1_IATU_ALIGN - 1ULL);
        a->pool_alloc_va = raw;
        a->pool_alloc_sz = alloc_sz;
        a->pool_va = raw + pad;
        a->pool_pa = raw_pa + pad;
        memset(a->pool_va, 0, DMA_POOL_BYTES);
        uint32_t cur = 0;
        if (!slice_ring(a, &a->tx_cmd,  &cur, 15u, 16u, 2048u, 0) ||
            !slice_ring(a, &a->tx_fwdl, &cur, 16u, 8u,  2048u, 0) ||
            !slice_ring(a, &a->tx_data, &cur, 0u,  TX_DATA_CNT, 2048u, 0) ||
            !slice_ring(a, &a->rx_evt,  &cur, 6u,  RX_EVT_CNT, RX_EVT_SLOT_SZ, 1) ||
            !slice_ring(a, &a->rx_ics,  &cur, 7u,  16u, 2048u, 1) ||
            !slice_ring(a, &a->rx_dat,  &cur, 4u,  RX_DATA_CNT, 2048u, 1) ||
            !slice_ring(a, &a->rx_dat1, &cur, 5u,  RX_DATA_CNT, 2048u, 1)) {
            o1_strcpy_n(a->detail, sizeof(a->detail), "dma_slice_fail"); return 0;
        }
    }
    wr32(a->cfg, 0x04u, rd32(a->cfg, 0x04u) | 6u);
    a->bme_on = 1;

    if (!atu_inbound_reg(a, 0u, INBOUND_BUS_BASE, a->pool_pa, DMA_POOL_BYTES)) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "iatu_in_fail"); return 0;
    }
    {
        uint32_t rb_tgt = rd32(a->atu + 0x100u, 0x14u);
        wlog_str("pool iatu=1 pa="); wlog_hex((uint32_t)(a->pool_pa >> 32));
        wlog_str(":"); wlog_hex((uint32_t)a->pool_pa);
        wlog_str(" rb="); wlog_hex(rb_tgt); wlog_str("\r\n");
    }
    a->dev_base = INBOUND_BUS_BASE;
    if (!mt6639_setup_mcu_emi(a)) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "emi_setup_fail");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "emi_setup_fail");
        return 0;
    }

    wr32(a->bar0, REG_RST_DTX, 0xFFFFFFFFu);
    wr32(a->bar0, REG_RST_DRX, 0xFFFFFFFFu);
    rebase_ring(&a->tx_cmd,  a->dev_base, 0);
    rebase_ring(&a->tx_fwdl, a->dev_base, 0);
    rebase_ring(&a->rx_evt,  a->dev_base, 1);
    rebase_ring(&a->rx_ics,  a->dev_base, 1);
    rebase_ring(&a->rx_dat,  a->dev_base, 1);
    rebase_ring(&a->rx_dat1, a->dev_base, 1);
    prog_ring(a->bar0, &a->rx_dat,  1, 0x00000008u);
    prog_ring(a->bar0, &a->rx_dat1, 1, 0x00800008u);
    prog_ring(a->bar0, &a->rx_evt,  1, 0x01000008u);
    prog_ring(a->bar0, &a->rx_ics,  1, 0x01800004u);
    prog_ring(a->bar0, &a->tx_fwdl, 0, 0x01C00004u);
    prog_ring(a->bar0, &a->tx_cmd,  0, 0x04400004u);
    for (uint32_t o = 0; o <= 0x14u; o += 4u) wr32(a->bar0, REG_PAUSE_BASE + o, 0x00020002u);
    wr32(a->bar0, REG_RX_PRIO, 0x000000F0u);
    wr32(a->bar0, REG_TX_PRIO, 0x000180FFu);
    wr32(a->bar0, REG_GLO_EXT1, 0x9C800404u);
    wr32(a->bar0, REG_GLO_EXT2, 0x00000044u);
    wr32(a->bar0, REG_RST_DTX, 0xFFFFFFFFu);
    wr32(a->bar0, DMA_EXT_BASE + 0x0C0u, 0x36u);
    wr32(a->bar0, DMA_EXT_BASE + 0x0E8u, 0x67666564u);
    wr32(a->bar0, REG_INT_STA, 0xFFFFFFFFu);
    uint32_t gb = (glo_pre & ~(GLO_TX_EN | GLO_RX_EN | GLO_ADDR_EXT_EN | (1u << 20))) | GLO_TX_WB_DDONE | GLO_FW_BYPASS_DMA;
    wr32(a->bar0, REG_GLO_CFG, gb | GLO_RX_EN);
    KeStallExecutionProcessor(80);
    wr32(a->bar0, REG_GLO_CFG, gb | GLO_TX_EN | GLO_RX_EN);
    a->dma_started = 1;
    KeStallExecutionProcessor(100);

    /* Stock MediaTek wlanDownloadPatch(): retry when sem_st == 0 (held concurrently by o1bt at cold boot!) */
    uint8_t sem_req[4]; put_le32(sem_req, 1u);
    uint8_t sem_st = 0xFFu;
    int sem_ok = 0;
    unsigned sem_tries = 0u;
    for (sem_tries = 1u; sem_tries <= 40u; ++sem_tries) {
        if (__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE)) break;
        sem_st = 0xFFu;
        sem_ok = send_init_cmd(a, 0x10u, sem_req, 4u, 0x04u, &sem_st, 250u);
        if (!sem_ok || sem_st == 1u || sem_st == 2u) break;
        if (sem_st == 0u) {
            o1_sleep_ms(100);
            continue;
        }
        break;
    }
    wlog_str("fwdl sem ok="); wlog_hex((uint32_t)sem_ok);
    wlog_str(" st="); wlog_hex(sem_st);
    wlog_str(" try="); wlog_hex(sem_tries); wlog_str("\r\n");
    if (!sem_ok || (sem_st != 1u && sem_st != 2u)) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "fw_sem_fail");
        dump_hw_state(a, "sem_fail");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "fw_sem_fail");
        return 0;
    }

    int patch_ok = (sem_st == 1u);
    uint32_t p_nsec = 0, p_done = 0;
    if (sem_st == 2u) {
        size_t plen = 0;
        uint8_t *pbuf = read_kernel_file(L"\\SystemRoot\\System32\\drivers\\mt6639_patch.bin", &plen, 512u * 1024u);
        if (pbuf && plen >= 0xE0u) {
            uint32_t nsec = get_be32(pbuf + 0x2Cu), done_sec = 0;
            p_nsec = nsec;
            for (uint32_t i = 0; i < nsec && i < 4u; ++i) {
                size_t so = 0x60u + i * 0x40u;
                if (so + 0x40u > plen) break;
                uint32_t soff = get_be32(pbuf + so + 4u), ssz = get_be32(pbuf + so + 8u), addr = get_be32(pbuf + so + 12u);
                if (!ssz || ssz > plen || soff > plen - ssz) break;
                static const uint32_t modes[3] = { 0x80000009u, 1u, 0u };
                int cfg_ok = 0;
                for (unsigned m = 0; m < 3u; ++m) {
                    uint8_t req[12]; put_le32(req, addr); put_le32(req + 4, ssz); put_le32(req + 8, modes[m]);
                    uint8_t st = 0xFFu;
                    if (send_init_cmd(a, 0x05u, req, 12u, 0x01u, &st, 300u) && st == 0) { cfg_ok = 1; break; }
                    if (i > 0 || st == 0xFFu) break;
                }
                if (!cfg_ok || !upload_raw_fwdl(a, pbuf + soff, ssz)) break;
                done_sec++;
            }
            p_done = done_sec;
            if (done_sec == nsec && nsec > 0) {
                uint8_t fin[4] = {0}; uint8_t fst = 0xFFu;
                patch_ok = send_init_cmd(a, 0x07u, fin, 4u, 0x01u, &fst, 600u) && (fst == 0);
            }
            ExFreePoolWithTag(pbuf, O1WIFI_POOL_TAG);
        }
        /* NOTE: INIT_CMD_ID_PATCH_FINISH (0x07) already releases the patch semaphore in ROM;
         * only release explicitly on failure (matching fw_dl.c wlanDownloadPatch). */
        if (!patch_ok) {
            uint8_t rel[4] = {0}; uint8_t rst = 0xFFu;
            (void)send_init_cmd(a, 0x10u, rel, 4u, 0x04u, &rst, 250u);
        }
    }
    wlog_str("fwdl patch ok="); wlog_hex((uint32_t)patch_ok);
    wlog_str(" sec="); wlog_hex(p_done); wlog_str("/"); wlog_hex(p_nsec); wlog_str("\r\n");
    if (!patch_ok) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "fw_patch_fail");
        dump_hw_state(a, "patch_fail");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "fw_patch_fail");
        return 0;
    }

    if (!send_phy_action_connfem(a)) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "fw_connfem_fail");
        dump_hw_state(a, "connfem_fail");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "fw_connfem_fail");
        return 0;
    }

    size_t rlen = 0;
    uint8_t *rbuf = read_kernel_file(L"\\SystemRoot\\System32\\drivers\\mt6639_ram.bin", &rlen, 2u * 1024u * 1024u);
    if (!rbuf || rlen <= 512u) {
        wlog_str("ram_dl missing len="); wlog_hex((uint32_t)rlen); wlog_str("\r\n");
        if (rbuf) ExFreePoolWithTag(rbuf, O1WIFI_POOL_TAG);
        o1_strcpy_n(a->detail, sizeof(a->detail), "fw_ram_missing");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "fw_ram_missing");
        return 0;
    }
    size_t tr = rlen - 36u;
    uint8_t nreg = rbuf[tr + 2u];
    wlog_str("ram_dl len="); wlog_hex((uint32_t)rlen); wlog_str(" nreg="); wlog_hex(nreg); wlog_str("\r\n");
    int ram_ok = 0;
    if (nreg > 0 && nreg <= 8u && (size_t)nreg * 40u <= tr) {
        size_t lim = tr - (size_t)nreg * 40u, doff = 0;
        uint32_t ovr = 0, done_r = 0;
        for (uint32_t i = 0; i < nreg; ++i) {
            size_t ro = tr - (size_t)(nreg - i) * 40u;
            uint32_t addr = get_le32(rbuf + ro + 16u), rsz = get_le32(rbuf + ro + 20u);
            if (rbuf[ro + 24u] & 0x20u) ovr = addr;
            if (rsz > lim - doff) {
                wlog_str("ram_reg oob i="); wlog_hex(i); wlog_str(" sz="); wlog_hex(rsz); wlog_str("\r\n");
                break;
            }
            uint8_t req[12]; put_le32(req, addr); put_le32(req + 4, rsz); put_le32(req + 8, 0x80000009u);
            uint8_t st = 0xFFu;
            int cok = send_init_cmd(a, 0x01u, req, 12u, 0x01u, &st, 350u);
            int dok = (cok && st == 0) ? upload_raw_fwdl(a, rbuf + doff, rsz) : 0;
            wlog_str("ram_reg i="); wlog_hex(i); wlog_str(" a="); wlog_hex(addr);
            wlog_str(" sz="); wlog_hex(rsz); wlog_str(" c="); wlog_hex((uint32_t)cok);
            wlog_str("/"); wlog_hex(st); wlog_str(" dl="); wlog_hex((uint32_t)dok); wlog_str("\r\n");
            if (!dok) break;
            doff += rsz; done_r++;
        }
        if (done_r == nreg) {
            uint8_t sreq[8]; put_le32(sreq, ovr ? 1u : 0u); put_le32(sreq + 4, ovr);
            uint8_t srsp = 0xFFu;
            int sok = send_init_cmd(a, 0x02u, sreq, 8u, 0x01u, &srsp, 2000u);
            uint32_t fwr = 0, polls = 0;
            for (unsigned w = 0; w < 150u; ++w) {
                polls = w + 1u;
                fwr = rd32(a->bar0, OFF_FW_READY);
                if ((fwr & 3u) == 3u) { ram_ok = 1; break; }
                o1_sleep_ms(10);
            }
            wlog_str("ram_start ovr="); wlog_hex(ovr);
            wlog_str(" cmd="); wlog_hex((uint32_t)sok); wlog_str("/"); wlog_hex(srsp);
            wlog_str(" fwr="); wlog_hex(fwr);
            wlog_str(" p="); wlog_hex(polls);
            wlog_str(" ok="); wlog_hex((uint32_t)ram_ok); wlog_str("\r\n");
        }
    }
    ExFreePoolWithTag(rbuf, O1WIFI_POOL_TAG);
    if (!ram_ok) {
        o1_strcpy_n(a->detail, sizeof(a->detail), "fw_ram_start_fail");
        dump_hw_state(a, "ram_fail");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "fw_ram_start_fail");
        return 0;
    }
    /* Match stock halHifSwInfoInit + mt6639WpdmaConfig: enable DMASHDL + stock WPDMA_GLO_CFG BEFORE marking fw_ready */
    if (!switch_to_tx0_dmashdl(a)) {
        wlog_str("post_fw tx0_sw_fail\r\n");
        o1_strcpy_n(a->detail, sizeof(a->detail), "post_fw_tx0_fail");
        dump_hw_state(a, "tx0_sw_fail");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "post_fw_tx0_fail");
        return 0;
    }
    a->fw_ready = 1;
    /* Complete cold-boot FW init (capability, basic config, CN domain, NVRAM frags, DBDC/MBMC)
     * immediately so an early WDI scan abort never leaves FW half-initialized before first connect. */
    query_nic_mac(a);
    if (!send_domain_info_cn(a, get_rx_tmp(a))) {
        wlog_str("post_fw domain_fail\r\n");
        a->fw_ready = 0;
        o1_strcpy_n(a->detail, sizeof(a->detail), "post_fw_dom_fail");
        dump_hw_state(a, "dom_fail");
        a->force_hard_reset = 1;
        pcie1_hard_reset_chip(a, "post_fw_dom_fail");
        return 0;
    }
    return 1;
}

/* ---------- UNI-CMD, Scan, TX0/DMASHDL, Join, WPA2 ---------- */

static uint32_t process_rx6_tok_free(O1_WIFI_ADAPTER *a, const uint8_t *rx, uint32_t rl)
{
    if (rl < 12u) return 0u;
    uint32_t rx_bytes = get_le32(rx) & 0xFFFFu;
    if (rx_bytes > rl) rx_bytes = rl;
    uint32_t ver = (get_le32(rx + 4u) >> 16) & 7u;
    if (ver != 5u && ver != 6u) return 0u;
    uint32_t freed = 0u;
    for (uint32_t off = 8u; off + 4u <= rx_bytes; off += 4u) {
        uint32_t w = get_le32(rx + off);
        if (w >> 30) continue;
        uint32_t t0 = w & 0x7FFFu, t1 = (w >> 15) & 0x7FFFu;
        if (t0 < TX_DATA_CNT) {
            uint64_t m = 1ULL << (t0 & 63u);
            if (a->tx_tok_busy[t0 >> 6] & m) { a->tx_tok_busy[t0 >> 6] &= ~m; freed++; }
        }
        if (t1 < TX_DATA_CNT) {
            uint64_t m = 1ULL << (t1 & 63u);
            if (a->tx_tok_busy[t1 >> 6] & m) { a->tx_tok_busy[t1 >> 6] &= ~m; freed++; }
        }
    }
    a->tx_tok_freed += freed;
    return freed;
}

static void drain_rx_ics(O1_WIFI_ADAPTER *a)
{
    uint32_t rl = 0;
    for (unsigned i = 0; i < 8u; ++i) {
        if (!poll_rx(a, &a->rx_ics, NULL, 0u, &rl, 0u)) break;
    }
}

static void dump_hw_state(O1_WIFI_ADAPTER *a, const char *tag)
{
    uint32_t lp  = rd32(a->bar0, 0x000E0010u);
    uint32_t fwr = rd32(a->bar0, OFF_FW_READY);
    uint32_t glo = rd32(a->bar0, REG_GLO_CFG);
    uint32_t sta = rd32(a->bar0, REG_INT_STA);
    uint32_t t15c = rd32(a->bar0, REG_TX_BASE + 15u * 0x10u + 0x08u);
    uint32_t t15d = rd32(a->bar0, REG_TX_BASE + 15u * 0x10u + 0x0Cu);
    uint32_t r6c  = rd32(a->bar0, REG_RX_BASE + 6u * 0x10u + 0x08u);
    uint32_t r6d  = rd32(a->bar0, REG_RX_BASE + 6u * 0x10u + 0x0Cu);
    uint32_t r4d  = rd32(a->bar0, REG_RX_BASE + 4u * 0x10u + 0x0Cu);
    uint32_t r5d  = rd32(a->bar0, REG_RX_BASE + 5u * 0x10u + 0x0Cu);
    uint32_t r7d  = rd32(a->bar0, REG_RX_BASE + 7u * 0x10u + 0x0Cu);
    /* Stock MT6639 CONN_DBG_CTL live MCU PC + bus timeout + PC log ring (dbg_mt6639.c:2084-2116) */
    uint32_t emic = rd32(a->bar0, 0x000E0D0Cu);
    uint32_t bto1 = rd32(a->bar0, 0x000D3400u);
    uint32_t bto2 = rd32(a->bar0, 0x000D362Cu);
    wr32(a->bar0, 0x000D360Cu, 0x3Fu);
    wr32(a->bar0, 0x000D3604u, 0x0u);
    uint32_t mcupc = rd32(a->bar0, 0x000D3610u);
    uint32_t mculp = rd32(a->bar0, 0x000D3608u);
    wlog_str("hw "); wlog_str(tag);
    wlog_str(" lp="); wlog_hex(lp); wlog_str(" fwr="); wlog_hex(fwr);
    wlog_str(" glo="); wlog_hex(glo); wlog_str(" sta="); wlog_hex(sta);
    wlog_str(" t15="); wlog_hex(t15c); wlog_str("/"); wlog_hex(t15d);
    wlog_str(" r6="); wlog_hex(r6c); wlog_str("/"); wlog_hex(r6d);
    wlog_str(" sw="); wlog_hex(a->rx_evt.didx_sw);
    wlog_str(" r457="); wlog_hex(r4d); wlog_str("/"); wlog_hex(r5d); wlog_str("/"); wlog_hex(r7d);
    wlog_str(" pc="); wlog_hex(mcupc); wlog_str("/"); wlog_hex(mculp);
    wlog_str(" emi="); wlog_hex(emic);
    wlog_str(" bto="); wlog_hex(bto1); wlog_str("/"); wlog_hex(bto2); wlog_str("\r\n");
    wlog_str("pclog:");
    for (uint32_t i = 0; i < 8u; ++i) {
        wr32(a->bar0, 0x000D360Cu, i);
        wlog_str(" "); wlog_hex(rd32(a->bar0, 0x000D3610u));
    }
    wr32(a->bar0, 0x000D360Cu, 0x3Fu);
    wlog_str("\r\n");
}

static int send_domain_info_cn(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp);
static void handle_ba_offload_event(O1_WIFI_ADAPTER *a, const uint8_t *rx_tmp, uint32_t rl);

static int submit_uni_cmd(O1_WIFI_ADAPTER *a, uint16_t cid, uint8_t opt,
                          const uint8_t *pay, uint32_t plen, uint8_t expect_eid,
                          uint32_t *out_st, uint8_t *rx_buf, uint32_t rx_cap,
                          uint32_t *out_rl, uint32_t timeout_ms, uint8_t want_tok)
{
    drain_rx_ics(a);
    uint32_t total = 0x30u + plen;
    if (total > a->tx_cmd.slot_sz) return 0;
    uint8_t *buf = a->tx_cmd.bufs + (size_t)a->tx_cmd.cidx * a->tx_cmd.slot_sz;
    memset(buf, 0, total);
    uint8_t seq = ++a->mcu_seq;
    put_le32(buf + 0x00u, 0x01000000u | (total & 0xFFFFu));
    put_le32(buf + 0x04u, 0x00004000u);
    put_le16(buf + 0x20u, (uint16_t)(total - 0x20u));
    put_le16(buf + 0x22u, cid);
    buf[0x25u] = 0xA0u; buf[0x27u] = seq; buf[0x2Bu] = opt;
    if (pay && plen) memcpy(buf + 0x30u, pay, plen);
    if (!submit_tx(a, &a->tx_cmd, total, 200u)) {
        wlog_str("uni txfail cid="); wlog_hex(cid); wlog_str("\r\n");
        return 0;
    }
    if (expect_eid == 0xFFu) return 1;
    for (unsigned t = 0; t < 40u; ++t) {
        uint32_t rl = 0;
        if (!poll_rx(a, &a->rx_evt, rx_buf, rx_cap, &rl, timeout_ms)) break;
        if (rl < 0x2Cu) continue;
        uint32_t dw0 = get_le32(rx_buf), pt = dw0 >> 27;
        if (pt == 6u) { process_rx6_tok_free(a, rx_buf, rl); continue; }
        if (pt != 7u || ((dw0 >> 16) & 0x380Fu) != 0x3800u) {
            wlog_str("rx6 raw cid="); wlog_hex(cid); wlog_str(" dw0="); wlog_hex(dw0);
            wlog_str(" rl="); wlog_hex(rl);
            if (rl >= 0x40u) {
                uint32_t dw1 = get_le32(rx_buf + 4u), dw2 = get_le32(rx_buf + 8u);
                uint32_t grps = (dw1 >> 16) & 0x1Fu, off = 32u;
                if (grps & 0x08u) off += 16u;
                if (grps & 0x01u) off += 16u;
                if (grps & 0x02u) off += 16u;
                if (grps & 0x04u) off += 16u;
                if (grps & 0x10u) off += 96u;
                off += (dw2 >> 12) & 0x0Eu;
                if (off + 28u <= rl) {
                    wlog_str(" fc="); wlog_hex(rx_buf[off]);
                    wlog_str(" c="); wlog_hex(rx_buf[off + 24u]);
                    wlog_str("/"); wlog_hex(rx_buf[off + 25u]);
                }
            }
            wlog_str("\r\n");
            continue;
        }
        uint8_t eid = rx_buf[0x24u], eseq = rx_buf[0x25u];
        if (eid == 0x2Cu && expect_eid != 0x2Cu) {
            handle_ba_offload_event(a, rx_buf, rl);
            continue;
        }
#ifdef O1WIFI_WDI_MODE
        if (eid == 0x91u && rl >= 0x34u) {
            uint32_t cb30 = get_le32(rx_buf + 0x30u);
            int was_deg = a->coex_degraded;
            a->last_coex_b30 = cb30;
            if (o1w_coex_b30_is_degraded(cb30)) {
                a->coex_degraded = 1;
            } else if (o1w_coex_b30_is_normal(cb30)) {
                a->coex_degraded = 0;
                if (was_deg && a->state == O1WIFI_STATE_CONNECTED) a->coex_recovered_pending = 1;
            }
        }
#endif
        wlog_str("rx6 cid="); wlog_hex(cid); wlog_str(" eid="); wlog_hex(eid);
        wlog_str(" seq="); wlog_hex(eseq); wlog_str("/"); wlog_hex(seq);
        wlog_str(" rl="); wlog_hex(rl);
        if (rl >= 0x34u) {
            wlog_str(" b30="); wlog_hex(get_le32(rx_buf + 0x30u));
        }
        if (rl >= 0x38u) {
            wlog_str(" b34="); wlog_hex(get_le32(rx_buf + 0x34u));
        }
        if (eid == 4u && rl > 0x38u) {
            uint32_t mlen = rl - 0x38u;
            if (mlen > 72u) mlen = 72u;
            wlog_str(" msg=["); wlog_ascii_sanitized(rx_buf + 0x38u, mlen); wlog_str("] hx=");
            wlog_hex_bytes(rx_buf + 0x38u, (mlen > 24u) ? 24u : mlen);
        } else if (eid == 0x27u && rl >= 0x40u) {
            wlog_str(" b38="); wlog_hex(get_le32(rx_buf + 0x38u));
            wlog_str(" b3c="); wlog_hex(get_le32(rx_buf + 0x3Cu));
        }
        wlog_str("\r\n");
        if (expect_eid == 0x28u && eid == 0x28u) {
            if (out_rl) *out_rl = rl;
            if (out_st) *out_st = (rl >= 0x34u) ? get_le32(rx_buf + 0x30u) : 0u;
            return 1;
        }
        if (expect_eid == 0x27u && eid == 0x27u) {
            if (want_tok == 0xFEu && eseq == seq) {
                if (out_rl) *out_rl = rl;
                if (out_st) *out_st = 0u;
                return 1;
            }
            if (want_tok != 0xFEu && rl >= 0x38u) {
                uint16_t etag = get_le16(rx_buf + 0x30u);
                if ((etag == 0u || etag == 4u) && rx_buf[0x34u] == 0 && (!want_tok || rx_buf[0x35u] == want_tok)) {
                    if (out_rl) *out_rl = rl;
                    if (out_st) *out_st = rx_buf[0x36u];
                    return 1;
                }
            }
            continue;
        }
        if (eid == expect_eid && eseq == seq) {
            if (out_rl) *out_rl = rl;
            uint32_t st = (eid == 1u && rl >= 0x34u) ? get_le32(rx_buf + 0x30u) : ((rl > 0x2Cu) ? rx_buf[0x2Cu] : 0u);
            if (out_st) *out_st = st;
            return 1;
        }
    }
    wlog_str("uni to cid="); wlog_hex(cid); wlog_str(" exp="); wlog_hex(expect_eid); wlog_str("\r\n");
    dump_hw_state(a, "uni_to");
    return 0;
}

static int send_domain_info_cn(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp)
{
    if (a->domain_sent) return 1;
    /*
     * First send stock UNI_CMD_ID_WSYS_CONFIG (0x0B) TAG_FW_BASIC_CONFIG (tag=3),
     * matching wlanUpdateBasicConfig() (rx/tx checksum offload=0, assert_path=0).
     */
    uint8_t bcfg[16];
    memset(bcfg, 0, sizeof(bcfg));
    put_le16(bcfg + 4u, 3u);  /* UNI_CMD_WSYS_CONFIG_TAG_FW_BASIC_CONFIG */
    put_le16(bcfg + 6u, 12u); /* sizeof(UNI_CMD_WSYS_CONFIG_FW_BASIC_CONFIG) */
    uint32_t bst = 0xFFu, brl = 0;
    int bok = submit_uni_cmd(a, 0x000Bu, 0x07u, bcfg, sizeof(bcfg), 1u, &bst, rx_tmp, RX_EVT_SLOT_SZ, &brl, 250u, 0);
    wlog_str("bcfg ok="); wlog_hex((uint32_t)bok); wlog_str(" st="); wlog_hex(bst); wlog_str("\r\n");

    /*
     * UNI_CMD_ID_SET_DOMAIN_INFO (0x15), V1 subband TLV (tag=1):
     * Fixed header (8B): u4CountryCode='CN' (0x434E), uc2G4Bw=1 (20/40M), uc5GBw=1, uc6GBw=1, rsv=0
     * TLV (8B + 7*8B = 64B): tag=1, len=64, passive=0, rsv=0, subBandNum=7
     * Subbands (matching CN 2.4G + 5G UNII-1/2A/2C/3):
     *   0: 2.4G ch 1..13 (band=1, span=1, first=1, cnt=13, dfs=0)
     *   1: 5G   ch 36..48 (band=2, span=4, first=36, cnt=4, dfs=0)
     *   2: 5G   ch 52..64 (band=2, span=4, first=52, cnt=4, dfs=1)
     *   3: 5G   ch 100..144 (band=2, span=4, first=100, cnt=12, dfs=1)
     *   4: 5G   ch 149..165 (band=2, span=4, first=149, cnt=5, dfs=0)
     */
    uint8_t dom[72];
    memset(dom, 0, sizeof(dom));
    put_le32(dom + 0u, 0x0000434Eu); /* COUNTRY_CODE_CN */
    dom[4] = 1u; dom[5] = 1u; dom[6] = 1u;
    put_le16(dom + 8u, 1u);   /* UNI_CMD_DOMAIN_TAG_SUBBAND */
    put_le16(dom + 10u, 64u); /* 8 + 7 * 8 */
    dom[15] = 7u;             /* MAX_SUBBAND_NUM = 7 */
    static const uint8_t sb[5][6] = {
        { 81u,  1u, 1u,   1u, 13u, 0u },
        { 115u, 2u, 4u,  36u,  4u, 0u },
        { 118u, 2u, 4u,  52u,  4u, 1u },
        { 121u, 2u, 4u, 100u, 12u, 1u },
        { 125u, 2u, 4u, 149u,  5u, 0u },
    };
    for (unsigned i = 0; i < 5u; ++i) {
        uint8_t *d = dom + 16u + i * 8u;
        d[0] = sb[i][0]; d[1] = sb[i][1]; d[2] = sb[i][2];
        d[3] = sb[i][3]; d[4] = sb[i][4]; d[5] = sb[i][5];
    }
    uint32_t st = 0xFFu, rl = 0;
    int ok = submit_uni_cmd(a, 0x0015u, 0x07u, dom, sizeof(dom), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 300u, 0);
    wlog_str("dom_cn ok="); wlog_hex((uint32_t)ok); wlog_str(" st="); wlog_hex(st); wlog_str("\r\n");

    /*
     * Send full factory NVRAM fragments via UNI_CMD_ID_NVRAM_SETTINGS (0x002E),
     * matching wlan_lib.c wlanLoadManufactureData() (23 fragments on dijun).
     */
    load_nvram_file(a);
    if (a->nvram_buf && a->nvram_len >= 264u) {
        uint8_t *frag_pay = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 1508u, O1WIFI_POOL_TAG);
        if (frag_pay) {
            const uint8_t *nv = a->nvram_buf;
            uint32_t nv_len = (uint32_t)a->nvram_len;
            uint32_t start_off = 0u, off = 256u, sent_cnt = 0u;
            while (off + 3u <= nv_len && sent_cnt < 64u) {
                uint8_t tid = nv[off];
                uint32_t tlen = (uint32_t)nv[off + 1u] | ((uint32_t)nv[off + 2u] << 8);
                if (tid == 0u && tlen == 0u) break;
                off += 3u + tlen;
                if (off > nv_len) break;
                uint32_t fsz = off - start_off;
                if (fsz > 1500u) break;
                memset(frag_pay, 0, 1508u);
                put_le16(frag_pay + 4u, 0u);     /* UNI_CMD_NVRAM_SETTINGS_FRAGMENT */
                put_le16(frag_pay + 6u, 1504u);  /* 4B TLV hdr + 1500B CMD_NVRAM_FRAGMENT */
                memcpy(frag_pay + 8u, nv + start_off, fsz);
                if (!submit_uni_cmd(a, 0x002Eu, 0x06u, frag_pay, 1508u, 0xFFu, NULL, rx_tmp, RX_EVT_SLOT_SZ, NULL, 100u, 0))
                    break;
                KeStallExecutionProcessor(300);
                start_off = off;
                sent_cnt++;
            }
            ExFreePoolWithTag(frag_pay, O1WIFI_POOL_TAG);
            wlog_str("nvram_frags cnt="); wlog_hex(sent_cnt); wlog_str("\r\n");
        }
    }

    /*
     * Enable DBDC via UNI_CMD_ID_MBMC (0x0028), matching stock cnmUpdateDbdcSetting(TRUE)
     * (fgDbdcEn=1, ucDBDCAAMode=0), so both Band 0 (2.4G) and Band 1 (5G) are active.
     */
    uint8_t mbmc[12];
    memset(mbmc, 0, sizeof(mbmc));
    put_le16(mbmc + 4u, 0u); /* UNI_CMD_MBMC_TAG_SETTING */
    put_le16(mbmc + 6u, 8u);
    mbmc[8] = 1u; /* ucMbmcEn = 1 */
    mbmc[9] = 0u; /* ucAAModeEn = 0 */
    uint32_t mst = 0xFFu, mrl = 0;
    int mok = submit_uni_cmd(a, 0x0028u, 0x06u, mbmc, sizeof(mbmc), 0x28u, &mst, rx_tmp, RX_EVT_SLOT_SZ, &mrl, 400u, 0);
    wlog_str("mbmc ok="); wlog_hex((uint32_t)mok); wlog_str(" rl="); wlog_hex(mrl); wlog_str("\r\n");

    if (bok && ok && mok) {
        a->domain_sent = 1;
        return 1;
    }
    return 0;
}

static void query_nic_mac(O1_WIFI_ADAPTER *a)
{
    if (a->cap_queried) return;
    uint8_t *rx_tmp = get_rx_tmp(a);
    uint8_t *buf = a->tx_cmd.bufs + (size_t)a->tx_cmd.cidx * a->tx_cmd.slot_sz;
    memset(buf, 0, 0x38u);
    uint8_t seq = ++a->mcu_seq;
    put_le32(buf + 0x00u, 0x01000038u); put_le32(buf + 0x04u, 0x00004000u);
    put_le16(buf + 0x20u, 0x18u); put_le16(buf + 0x22u, 0x000Eu);
    buf[0x25u] = 0xA0u; buf[0x27u] = seq; buf[0x2Bu] = 0x02u;
    put_le16(buf + 0x34u, 3u); put_le16(buf + 0x36u, 4u);
    if (!submit_tx(a, &a->tx_cmd, 0x38u, 200u)) return;
    for (unsigned t = 0; t < 16u; ++t) {
        uint32_t rl = 0;
        if (!poll_rx(a, &a->rx_evt, rx_tmp, RX_EVT_SLOT_SZ, &rl, 180u)) break;
        uint32_t dw0 = (rl >= 4u) ? get_le32(rx_tmp) : 0u;
        wlog_str("cap rx rl="); wlog_hex(rl); wlog_str(" dw0="); wlog_hex(dw0);
        uint8_t ceid = (rl > 0x24u) ? rx_tmp[0x24u] : 0u;
        wlog_str(" eid="); wlog_hex(ceid);
        if (ceid == 4u && rl >= 0x40u) {
            wlog_str(" fw="); wlog_hex(get_le32(rx_tmp + 0x30u));
            wlog_str("/"); wlog_hex(get_le32(rx_tmp + 0x34u));
            wlog_str("/"); wlog_hex(get_le32(rx_tmp + 0x38u));
            wlog_str("/"); wlog_hex(get_le32(rx_tmp + 0x3Cu));
        }
        wlog_str("\r\n");
        if (rl < 0x34u || (dw0 >> 27) != 7u || ((dw0 >> 16) & 0x380Fu) != 0x3800u || rx_tmp[0x24u] != 0x43u) continue;
        a->cap_queried = 1;
        uint32_t end = 0x20u + get_le16(rx_tmp + 0x20u);
        if (end > rl) end = rl;
        int saw_tag8 = 0;
        for (uint32_t p = 0x30u; p + 4u <= end;) {
            uint16_t tag = get_le16(rx_tmp + p), tlen = get_le16(rx_tmp + p + 2u);
            if (tlen < 4u || p + tlen > end) break;
            if (tag == 7u && tlen >= 10u) {
                uint8_t m[6]; memcpy(m, rx_tmp + p + 4u, 6u);
                if (!a->mac_frozen && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) != 0 && (m[0] & 1u) == 0) {
                    memcpy(a->mac, m, 6u);
                    a->mac_valid = 1;
                }
                wlog_str("cap tag7 valid="); wlog_hex((uint32_t)a->mac_valid);
                wlog_str(" b0="); wlog_hex(get_le32(rx_tmp + p + 4u));
                wlog_str(" b4="); wlog_hex(get_le16(rx_tmp + p + 8u)); wlog_str("\r\n");
            } else if (tag == 8u && tlen >= 16u && !saw_tag8) {
                saw_tag8 = 1;
                wlog_str("cap tag8 len="); wlog_hex(tlen);
                wlog_str(" d0="); wlog_hex(get_le32(rx_tmp + p + 4u));
                wlog_str(" d4="); wlog_hex(get_le32(rx_tmp + p + 8u));
                wlog_str(" d8="); wlog_hex(get_le32(rx_tmp + p + 12u)); wlog_str("\r\n");
            }
            p += tlen;
        }
        return;
    }
}

static int o1_parse_wmm_param_ie(const uint8_t *ie, uint32_t elen,
                                 uint8_t aifsn[4], uint8_t ecw_min[4], uint8_t ecw_max[4], uint16_t txop[4])
{
    if (!ie || elen < 24u) return 0;
    if (ie[0] != 0x00u || ie[1] != 0x50u || ie[2] != 0xF2u || ie[3] != 0x02u || ie[4] != 0x01u) return 0;
    for (unsigned i = 0; i < 4u; ++i) {
        const uint8_t *rec = ie + 8u + i * 4u;
        uint8_t aci = (uint8_t)((rec[0] >> 5) & 3u);
        uint8_t aif = (uint8_t)(rec[0] & 0x0Fu);
        if (aif < 2u) aif = 2u;
        aifsn[aci]   = aif;
        ecw_min[aci] = (uint8_t)(rec[1] & 0x0Fu);
        ecw_max[aci] = (uint8_t)((rec[1] >> 4) & 0x0Fu);
        txop[aci]    = get_le16(rec + 2u);
    }
    return 1;
}

static void record_scan_entry(O1_WIFI_ADAPTER *a, const uint8_t *bssid, uint8_t ch, int8_t rssi,
                              uint16_t bcn_int, uint16_t cap_info, const uint8_t *ssid, uint8_t slen,
                              int has_rsn, const O1_RSN_CAPS *rsn,
                              int has_ht, uint16_t ht_cap, uint8_t ht_sco, uint8_t ht_bw40,
                              int has_vht, uint32_t vht_cap, uint8_t vht_bw, uint8_t vht_seg0,
                              int has_wmm, const uint8_t aifsn[4], const uint8_t ecw_min[4],
                              const uint8_t ecw_max[4], const uint16_t txop[4]
#ifdef O1WIFI_WDI_MODE
                              , uint8_t is_probe_resp,
                              const uint8_t *rsn_ie_raw, uint8_t rsn_ie_len,
                              const uint8_t *wpa_ie_raw, uint8_t wpa_ie_len,
                              const uint8_t *rsnxe_ie_raw, uint8_t rsnxe_ie_len
#endif
                              )
{
    if (!bssid || ch == 0) return;
    if (slen > 32u) slen = 32u;
#ifdef O1WIFI_WDI_MODE
    if (rsn_ie_len > sizeof(a->scans[0].rsn_ie_raw)) rsn_ie_len = 0u;
    if (wpa_ie_len > sizeof(a->scans[0].wpa_ie_raw)) wpa_ie_len = 0u;
    if (rsnxe_ie_len > sizeof(a->scans[0].rsnxe_ie_raw)) rsnxe_ie_len = 0u;
#endif
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
    for (uint32_t i = 0; i < a->scan_cnt; ++i) {
        if (o1_memcmp_c(a->scans[i].bssid, bssid, 6u) == 0 && a->scans[i].ch == ch) {
            if (slen > 0 && a->scans[i].ssid_len == 0) { memcpy(a->scans[i].ssid, ssid, slen); a->scans[i].ssid_len = slen; }
            if (rssi > a->scans[i].rssi) a->scans[i].rssi = rssi;
            if (cap_info & 0x0010u) a->scans[i].cap_info |= 0x0010u;
            if (has_rsn && rsn) { a->scans[i].has_rsn = 1; a->scans[i].rsn = *rsn; }
            if (has_ht) {
                a->scans[i].has_ht = 1;
                if (ht_cap) a->scans[i].ht_cap = ht_cap;
                if (ht_bw40) { a->scans[i].ht_bw40 = ht_bw40; a->scans[i].ht_sco = ht_sco; }
            }
            if (has_vht) {
                a->scans[i].has_vht = 1;
                if (vht_cap) a->scans[i].vht_cap = vht_cap;
                if (vht_bw) { a->scans[i].vht_bw = vht_bw; a->scans[i].vht_seg0 = vht_seg0; }
            }
            if (has_wmm) {
                a->scans[i].has_wmm = 1;
                memcpy(a->scans[i].edca_aifsn, aifsn, 4u);
                memcpy(a->scans[i].edca_ecw_min, ecw_min, 4u);
                memcpy(a->scans[i].edca_ecw_max, ecw_max, 4u);
                memcpy(a->scans[i].edca_txop, txop, 8u);
            }
#ifdef O1WIFI_WDI_MODE
            if (rsn_ie_raw && rsn_ie_len >= 10u) {
                memcpy(a->scans[i].rsn_ie_raw, rsn_ie_raw, rsn_ie_len);
                a->scans[i].rsn_ie_len = rsn_ie_len;
            }
            if (wpa_ie_raw && wpa_ie_len >= 8u) {
                memcpy(a->scans[i].wpa_ie_raw, wpa_ie_raw, wpa_ie_len);
                a->scans[i].wpa_ie_len = wpa_ie_len;
            }
            if (rsnxe_ie_raw && rsnxe_ie_len >= 3u) {
                memcpy(a->scans[i].rsnxe_ie_raw, rsnxe_ie_raw, rsnxe_ie_len);
                a->scans[i].rsnxe_ie_len = rsnxe_ie_len;
            }
            if (is_probe_resp) a->scans[i].is_probe_resp = 1u;
#endif
            KeReleaseSpinLock(&a->Lock, irql);
            return;
        }
    }
    if (a->scan_cnt < O1WIFI_MAX_SCAN_ITEMS) {
        SCAN_ENTRY *e = &a->scans[a->scan_cnt++];
        memset(e, 0, sizeof(*e));
        memcpy(e->bssid, bssid, 6u);
        e->ch = ch; e->rssi = rssi; e->bcn_int = bcn_int ? bcn_int : 100u; e->cap_info = cap_info;
        e->ssid_len = slen;
        if (ssid && slen) memcpy(e->ssid, ssid, slen);
        if (has_rsn && rsn) { e->has_rsn = 1; e->rsn = *rsn; }
        if (has_ht) { e->has_ht = 1; e->ht_cap = ht_cap; e->ht_sco = ht_sco; e->ht_bw40 = ht_bw40; }
        if (has_vht) { e->has_vht = 1; e->vht_cap = vht_cap; e->vht_bw = vht_bw; e->vht_seg0 = vht_seg0; }
        if (has_wmm) {
            e->has_wmm = 1;
            memcpy(e->edca_aifsn, aifsn, 4u);
            memcpy(e->edca_ecw_min, ecw_min, 4u);
            memcpy(e->edca_ecw_max, ecw_max, 4u);
            memcpy(e->edca_txop, txop, 8u);
        }
#ifdef O1WIFI_WDI_MODE
        e->is_probe_resp = is_probe_resp;
        if (rsn_ie_raw && rsn_ie_len >= 10u) {
            memcpy(e->rsn_ie_raw, rsn_ie_raw, rsn_ie_len);
            e->rsn_ie_len = rsn_ie_len;
        }
        if (wpa_ie_raw && wpa_ie_len >= 8u) {
            memcpy(e->wpa_ie_raw, wpa_ie_raw, wpa_ie_len);
            e->wpa_ie_len = wpa_ie_len;
        }
        if (rsnxe_ie_raw && rsnxe_ie_len >= 3u) {
            memcpy(e->rsnxe_ie_raw, rsnxe_ie_raw, rsnxe_ie_len);
            e->rsnxe_ie_len = rsnxe_ie_len;
        }
#endif
    }
    KeReleaseSpinLock(&a->Lock, irql);
}

static void parse_rx_mgmt_scan_ex(O1_WIFI_ADAPTER *a, const uint8_t *pkt, uint32_t len, uint8_t scan_band)
{
    if (len < 68u) {
        if (scan_band == 2u && a->dbg_5g_drop_logged < 6u) {
            a->dbg_5g_drop_logged++;
            wlog_str("b5d short len="); wlog_hex(len); wlog_str("\r\n");
        }
        return;
    }
    uint32_t rxb = get_le32(pkt) & 0xFFFFu;
    if (rxb < 68u || rxb > len) {
        if (scan_band == 2u && a->dbg_5g_drop_logged < 6u) {
            a->dbg_5g_drop_logged++;
            wlog_str("b5d rxb="); wlog_hex(rxb); wlog_str(" len="); wlog_hex(len); wlog_str("\r\n");
        }
        return;
    }
    len = rxb;
    uint32_t dw1 = get_le32(pkt + 4u), dw2 = get_le32(pkt + 8u), dw3 = get_le32(pkt + 12u);
    uint32_t grps = (dw1 >> 16) & 0x1Fu;
    uint32_t off = 32u;
    int rssi = -128;
    if (grps & 0x08u) off += 16u;
    if (grps & 0x01u) off += 16u;
    if (grps & 0x02u) off += 16u;
    if (grps & 0x04u) {
        if (off + 16u <= len) {
            uint8_t rcpi = pkt[off + 12u];
            if (rcpi > 0 && rcpi < 220u) rssi = (int)(rcpi / 2u) - 110;
        }
        off += 16u;
    }
    if (grps & 0x10u) off += 96u;
    off += (dw2 >> 12) & 0x0Eu;
    if (off + 36u >= len || (pkt[off] != 0x80u && pkt[off] != 0x50u)) {
        if (scan_band == 2u && a->dbg_5g_drop_logged < 6u) {
            a->dbg_5g_drop_logged++;
            wlog_str("b5d fc="); wlog_hex((off < len) ? pkt[off] : 0xFFu);
            wlog_str(" off="); wlog_hex(off); wlog_str(" len="); wlog_hex(len);
            wlog_str(" g="); wlog_hex(grps); wlog_str(" dw3="); wlog_hex(dw3); wlog_str("\r\n");
        }
        return;
    }
    uint32_t ch = (dw3 >> 8) & 0xFFu;
    uint8_t ie_ds_ch = 0, ie_ht_ch = 0;
    uint16_t bcn_int = get_le16(pkt + off + 32u), cap = get_le16(pkt + off + 34u);
    uint8_t ssid[32] = {0}, slen = 0;
    int got_ssid = 0, has_rsn = 0, has_ht = 0, has_vht = 0, has_wmm = 0;
    uint16_t ht_cap = 0;
    uint8_t ht_sco = 0, ht_bw40 = 0, vht_bw = 0, vht_seg0 = 0;
    uint8_t wmm_aifsn[4] = { 3u, 7u, 2u, 2u };
    uint8_t wmm_ecw_min[4] = { 4u, 4u, 3u, 2u };
    uint8_t wmm_ecw_max[4] = { 10u, 10u, 4u, 3u };
    uint16_t wmm_txop[4] = { 0u, 0u, 94u, 47u };
    uint32_t vht_cap = 0;
    O1_RSN_CAPS rsn; memset(&rsn, 0, sizeof(rsn));
#ifdef O1WIFI_WDI_MODE
    const uint8_t *rsn_ie_raw = NULL, *wpa_ie_raw = NULL, *rsnxe_ie_raw = NULL;
    uint8_t rsn_ie_len = 0u, wpa_ie_len = 0u, rsnxe_ie_len = 0u;
#endif
    uint32_t p = off + 36u;
    while (p + 2u <= len) {
        uint8_t id = pkt[p], el = pkt[p + 1u];
        if (p + 2u + el > len) break;
        if (id == 0 && !got_ssid) { got_ssid = 1; slen = (el < 32u) ? el : 32u; if (slen) memcpy(ssid, pkt + p + 2u, slen); }
        else if (id == 0x03u && el >= 1u) { ie_ds_ch = pkt[p + 2u]; }
        else if (id == 0x2Du && el >= 26u) { has_ht = 1; ht_cap = get_le16(pkt + p + 2u); }
        else if (id == 0x3Du && el >= 2u) {
            ie_ht_ch = pkt[p + 2u];
            has_ht = 1;
            ht_sco  = (uint8_t)(pkt[p + 3u] & 3u);
            ht_bw40 = (uint8_t)((pkt[p + 3u] >> 2) & 1u);
        }
        else if (id == 0xBFu && el >= 12u) { has_vht = 1; vht_cap = get_le32(pkt + p + 2u); }
        else if (id == 0xC0u && el >= 3u) {
            has_vht = 1;
            vht_bw   = pkt[p + 2u];
            vht_seg0 = pkt[p + 3u];
        }
        else if (id == 0x30u && !has_rsn) {
            has_rsn = o1_wpa2_parse_rsn_ie(pkt + p + 2u, el, &rsn);
#ifdef O1WIFI_WDI_MODE
            if (has_rsn && (uint32_t)el + 2u <= 128u) {
                rsn_ie_raw = pkt + p;
                rsn_ie_len = (uint8_t)(el + 2u);
            }
#endif
        }
#ifdef O1WIFI_WDI_MODE
        else if (id == 0xF4u && rsnxe_ie_len == 0u && el >= 1u && (uint32_t)el + 2u <= 32u) {
            rsnxe_ie_raw = pkt + p;
            rsnxe_ie_len = (uint8_t)(el + 2u);
        }
#endif
        else if (id == 0xDDu) {
            if (!has_wmm) {
                has_wmm = o1_parse_wmm_param_ie(pkt + p + 2u, el, wmm_aifsn, wmm_ecw_min, wmm_ecw_max, wmm_txop);
            }
#ifdef O1WIFI_WDI_MODE
            if (wpa_ie_len == 0u && el >= 8u && (uint32_t)el + 2u <= 64u &&
                pkt[p + 2u] == 0x00u && pkt[p + 3u] == 0x50u && pkt[p + 4u] == 0xF2u && pkt[p + 5u] == 0x01u) {
                wpa_ie_raw = pkt + p;
                wpa_ie_len = (uint8_t)(el + 2u);
            }
#endif
        }
        p += 2u + el;
    }
    if (ie_ht_ch > 0 && ie_ht_ch <= 177u) ch = ie_ht_ch;
    else if (ie_ds_ch > 0 && ie_ds_ch <= 177u) ch = ie_ds_ch;
    if (got_ssid && ch > 0 && ch <= 177u) {
        int8_t r8 = (int8_t)((rssi < -127) ? -127 : ((rssi > 0) ? 0 : rssi));
        uint32_t prev = a->scan_cnt;
        record_scan_entry(a, pkt + off + 16u, (uint8_t)ch, r8, bcn_int, cap, ssid, slen,
                          has_rsn, &rsn, has_ht, ht_cap, ht_sco, ht_bw40, has_vht, vht_cap, vht_bw, vht_seg0,
                          has_wmm, wmm_aifsn, wmm_ecw_min, wmm_ecw_max, wmm_txop
#ifdef O1WIFI_WDI_MODE
                          , (uint8_t)((pkt[off] == 0x50u) ? 1u : 0u),
                          rsn_ie_raw, rsn_ie_len, wpa_ie_raw, wpa_ie_len, rsnxe_ie_raw, rsnxe_ie_len
#endif
                          );
        if (scan_band == 2u && a->scan_cnt == prev && a->dbg_5g_drop_logged < 6u) {
            a->dbg_5g_drop_logged++;
            wlog_str("b5d dup ch="); wlog_hex(ch); wlog_str(" dw3="); wlog_hex(dw3);
            wlog_str(" ht="); wlog_hex(ie_ht_ch); wlog_str(" ds="); wlog_hex(ie_ds_ch);
            wlog_str(" sl="); wlog_hex(slen); wlog_str("\r\n");
        }
    } else if (scan_band == 2u && a->dbg_5g_drop_logged < 6u) {
        a->dbg_5g_drop_logged++;
        wlog_str("b5d rej got="); wlog_hex((uint32_t)got_ssid); wlog_str(" ch="); wlog_hex(ch);
        wlog_str(" ht="); wlog_hex(ie_ht_ch); wlog_str(" ds="); wlog_hex(ie_ds_ch);
        wlog_str(" dw3="); wlog_hex(dw3); wlog_str("\r\n");
    }
}

static int run_scan_batch(O1_WIFI_ADAPTER *a, const uint8_t *chs, uint8_t ch_cnt,
                           const uint8_t *dir_ssid, uint8_t dir_len, uint16_t dwell)
{
    uint8_t *rx_tmp = get_rx_tmp(a);
    uint8_t *buf = a->tx_cmd.bufs + (size_t)a->tx_cmd.cidx * a->tx_cmd.slot_sz;
    uint32_t ch_tlv = 8u + (((uint32_t)ch_cnt * 2u + 3u) & ~3u);
    int has_dir = (dir_ssid && dir_len > 0 && dir_len <= 32u);
    uint32_t total = 0x58u + ch_tlv + (has_dir ? 44u : 0u);
    if (total > a->tx_cmd.slot_sz) return 0;
    memset(buf, 0, total);
    uint8_t seq = ++a->mcu_seq;
    uint8_t sseq = (uint8_t)((a->scan_seq % 240u) + 1u);
    a->scan_seq = sseq;
    put_le32(buf + 0x00u, 0x01000000u | total); put_le32(buf + 0x04u, 0x00004000u);
    put_le16(buf + 0x20u, (uint16_t)(total - 0x20u)); put_le16(buf + 0x22u, 0x0016u);
    buf[0x25u] = 0xA0u; buf[0x27u] = seq; buf[0x2Bu] = 0x06u; buf[0x30u] = sseq;
    /* TLV: UNI_CMD_SCAN_REQ (tag=1, len=20) with active scan + 2 probe requests per channel */
    put_le16(buf + 0x34u, 1u); put_le16(buf + 0x36u, 20u);
    buf[0x38u] = 1u; buf[0x39u] = 2u;
    put_le16(buf + 0x3Cu, (uint16_t)(dwell / 2u)); put_le16(buf + 0x3Eu, dwell);
    /* TLV: UNI_CMD_SCAN_BSSID (tag=0x0B, len=16, broadcast BSSID matching nicUniCmdScanTagBssid) */
    put_le16(buf + 0x48u, 0x000Bu); put_le16(buf + 0x4Au, 16u);
    memset(buf + 0x4Cu, 0xFFu, 6u);
    buf[0x53u] = 4u; buf[0x55u] = 4u;
    /* TLV: UNI_CMD_SCAN_CHANNEL_INFO (tag=0x0C) */
    put_le16(buf + 0x58u, 0x000Cu); put_le16(buf + 0x5Au, (uint16_t)ch_tlv);
    buf[0x5Cu] = 4u; buf[0x5Du] = ch_cnt;
    memcpy(buf + 0x60u, chs, (size_t)ch_cnt * 2u);
    if (has_dir) {
        uint8_t *st = buf + 0x58u + ch_tlv;
        put_le16(st, 0x000Au); put_le16(st + 2, 44u);
        st[4] = 4u; st[5] = 1u; put_le32(st + 8, dir_len); memcpy(st + 12, dir_ssid, dir_len);
    }
    if (!submit_tx(a, &a->tx_cmd, total, 200u)) return 0;
    int done = 0;
    uint32_t c_r4 = 0, c_r5 = 0, c_r6m = 0;
    uint32_t max_r = 120u + (uint32_t)ch_cnt * 18u;
    for (uint32_t r = 0; r < max_r && !done && !__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE); ++r) {
        uint32_t rl = 0; int got = 0;
        drain_rx_ics(a);
        while (poll_rx(a, &a->rx_dat,  rx_tmp, RX_EVT_SLOT_SZ, &rl, 1u)) { got = 1; c_r4++; parse_rx_mgmt_scan_ex(a, rx_tmp, rl, chs[0]); }
        while (poll_rx(a, &a->rx_dat1, rx_tmp, RX_EVT_SLOT_SZ, &rl, 0u)) { got = 1; c_r5++; parse_rx_mgmt_scan_ex(a, rx_tmp, rl, chs[0]); }
        while (poll_rx(a, &a->rx_evt, rx_tmp, RX_EVT_SLOT_SZ, &rl, got ? 1u : 15u)) {
            got = 1;
            uint32_t dw0 = (rl >= 4u) ? get_le32(rx_tmp) : 0u;
            uint32_t pt = dw0 >> 27, sub = (dw0 >> 16) & 0x380Fu;
            if (pt == 6u) { (void)process_rx6_tok_free(a, rx_tmp, rl); }
            else if (pt == 2u || (pt == 7u && sub == 0x3801u)) { c_r6m++; parse_rx_mgmt_scan_ex(a, rx_tmp, rl, chs[0]); }
            else if (pt == 7u && sub == 0x3800u && rl > 0x2Cu && rx_tmp[0x24u] == 0x0Eu && rx_tmp[0x2Cu] == sseq) { done = 1; break; }
        }
    }
    wlog_str("scan b="); wlog_hex(chs[0]); wlog_str(" ch0="); wlog_hex(chs[1]);
    wlog_str(" n="); wlog_hex(ch_cnt); wlog_str(" done="); wlog_hex((uint32_t)done);
    wlog_str(" r456="); wlog_hex(c_r4); wlog_str("/"); wlog_hex(c_r5); wlog_str("/"); wlog_hex(c_r6m);
    wlog_str(" tot="); wlog_hex(a->scan_cnt); wlog_str("\r\n");
    return done;
}

static void write_diag_log(O1_WIFI_ADAPTER *a, const char *tag, uint32_t v1, uint32_t v2, uint32_t v3, uint32_t v4)
{
    /* Keep compact last diagnostic snapshot in a->detail for UI inspection */
    size_t dp = 0;
    a->detail[0] = '\0';
    o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, tag);
    o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, " ");
    o1_fmt_append_hex(a->detail, sizeof(a->detail), &dp, v1);
    o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, ":");
    o1_fmt_append_hex(a->detail, sizeof(a->detail), &dp, v2);
    o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, ":");
    o1_fmt_append_hex(a->detail, sizeof(a->detail), &dp, v3);
    o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, ":");
    o1_fmt_append_hex(a->detail, sizeof(a->detail), &dp, v4);
}

#ifdef O1WIFI_WDI_MODE
static int wdi_scan_should_abort(O1_WIFI_ADAPTER *a);
#endif

static int run_full_scan(O1_WIFI_ADAPTER *a, const uint8_t *dir_ssid, uint8_t dir_len)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
    a->scan_cnt = 0;
    KeReleaseSpinLock(&a->Lock, irql);
    a->dbg_5g_drop_logged = 0;
    query_nic_mac(a);
    send_domain_info_cn(a, get_rx_tmp(a));
    /*
     * MT6639 5G RF calibration/band activation requires 2.4G or initial scan / regulatory
     * readiness; scanning 2.4G first then 5G high (149..165, primary CN 5G band) & 5G low (36..48)
     * also catches 5G hotspots reliably.
     */
    static const uint8_t ch24[26] = { 1,1,1,6,1,11,1,2,1,3,1,4,1,5,1,7,1,8,1,9,1,10,1,12,1,13 };
    static const uint8_t ch5h[10] = { 2,149, 2,153, 2,157, 2,161, 2,165 };
    static const uint8_t ch5l[8]  = { 2,36, 2,40, 2,44, 2,48 };
    static const uint8_t ch5m[8]  = { 2,52, 2,56, 2,60, 2,64 };
    static const uint8_t ch5u[22] = { 2,100, 2,104, 2,108, 2,112, 2,116, 2,120, 2,124, 2,128, 2,132, 2,136, 2,140 };
    uint16_t dw = (dir_ssid && dir_len) ? 160u : 140u;
    int d0 = 0, d1 = 0, d2 = 0, d3 = 0, d4 = 0;
    d0 = run_scan_batch(a, ch24, 13u, dir_ssid, dir_len, 100u);
#ifdef O1WIFI_WDI_MODE
    if (wdi_scan_should_abort(a)) return d0;
#endif
    d1 = run_scan_batch(a, ch5h, 5u, dir_ssid, dir_len, dw);
#ifdef O1WIFI_WDI_MODE
    if (wdi_scan_should_abort(a)) return (d0 || d1);
#endif
    d2 = run_scan_batch(a, ch5l, 4u, dir_ssid, dir_len, dw);
#ifdef O1WIFI_WDI_MODE
    if (wdi_scan_should_abort(a)) return (d0 || d1 || d2);
#endif
    d3 = run_scan_batch(a, ch5m, 4u, dir_ssid, dir_len, 110u);
#ifdef O1WIFI_WDI_MODE
    if (wdi_scan_should_abort(a)) return (d0 || d1 || d2 || d3);
#endif
    d4 = run_scan_batch(a, ch5u, 11u, dir_ssid, dir_len, 100u);
    return (d0 || d1 || d2 || d3 || d4);
}

static void dump_tx0_dsh(O1_WIFI_ADAPTER *a, const char *tag)
{
    uint32_t t0c = rd32(a->bar0, REG_TX_BASE + 0x08u);
    uint32_t t0d = rd32(a->bar0, REG_TX_BASE + 0x0Cu);
    uint32_t r4d = rd32(a->bar0, REG_RX_BASE + 4u * 0x10u + 0x0Cu);
    uint32_t r5d = rd32(a->bar0, REG_RX_BASE + 5u * 0x10u + 0x0Cu);
    uint32_t r6d = rd32(a->bar0, REG_RX_BASE + 6u * 0x10u + 0x0Cu);
    uint32_t pg  = rd32(a->bar0, 0x000D60DCu); /* DMASHDL HIF_PG_INFO (FFA_CNT|SRC_CNT) */
    uint32_t g0  = rd32(a->bar0, 0x000D6140u); /* Group 0 RSV_CNT[27:16]|SRC_CNT[11:0] */
    uint32_t g1  = rd32(a->bar0, 0x000D6144u); /* Group 1 RSV_CNT[27:16]|SRC_CNT[11:0] */
    uint32_t dst = rd32(a->bar0, 0x000D6180u); /* G1_OUT|G1_IN|G0_OUT|G0_IN */
    uint32_t tb = count_tx_tok_busy(a);
    wlog_str("dsh "); wlog_str(tag);
    wlog_str(" t0="); wlog_hex(t0c); wlog_str("/"); wlog_hex(t0d);
    wlog_str(" r456="); wlog_hex(r4d); wlog_str("/"); wlog_hex(r5d); wlog_str("/"); wlog_hex(r6d);
    wlog_str(" pg="); wlog_hex(pg); wlog_str(" g0="); wlog_hex(g0);
    wlog_str(" g1="); wlog_hex(g1); wlog_str(" st="); wlog_hex(dst);
    wlog_str(" glo="); wlog_hex(rd32(a->bar0, REG_GLO_CFG));
    wlog_str(" lp="); wlog_hex(rd32(a->bar0, 0x000E0010u));
    wlog_str(" tb="); wlog_hex(tb); wlog_str(" tf="); wlog_hex(a->tx_tok_freed);
    wlog_str("\r\n");
}

static int switch_to_tx0_dmashdl(O1_WIFI_ADAPTER *a)
{
    if (a->tx0_active) return 1;
    uint32_t glo = rd32(a->bar0, REG_GLO_CFG);
    wr32(a->bar0, REG_INT_ENA, 0u);
    wr32(a->bar0, REG_GLO_CFG, glo & ~(GLO_TX_EN | GLO_RX_EN));
    if (!wait_dma_idle(a->bar0, 50u)) return 0;
    wr32(a->bar0, REG_TX_BASE + 16u * 0x10u + 4u, 0u);
    wr32(a->bar0, REG_RST_DTX, 0xFFFFFFFFu);
    wr32(a->bar0, REG_RST_DRX, 0xFFFFFFFFu);
    rebase_ring(&a->tx_data, a->dev_base, 0);
    rebase_ring(&a->tx_cmd,  a->dev_base, 0);
    rebase_ring(&a->rx_evt,  a->dev_base, 1);
    rebase_ring(&a->rx_ics,  a->dev_base, 1);
    rebase_ring(&a->rx_dat,  a->dev_base, 1);
    rebase_ring(&a->rx_dat1, a->dev_base, 1);
    memset(a->tx_tok_busy, 0, sizeof(a->tx_tok_busy));
    a->tx_tok_cursor = 0;
    prog_ring(a->bar0, &a->rx_dat,  1, 0x00000008u);
    prog_ring(a->bar0, &a->rx_dat1, 1, 0x00800008u);
    prog_ring(a->bar0, &a->rx_evt,  1, 0x01000008u);
    prog_ring(a->bar0, &a->rx_ics,  1, 0x01800004u);
    prog_ring(a->bar0, &a->tx_data, 0, 0x01C00010u);
    prog_ring(a->bar0, &a->tx_cmd,  0, 0x04400004u);
    /* Exact stock dijun mt6639WfdmaManualPrefetch() priority & ptr reset (0x2462a0..0x2462e4) */
    wr32(a->bar0, REG_RX_PRIO, 0x000000F0u);
    wr32(a->bar0, REG_TX_PRIO, 0x000180FFu);
    wr32(a->bar0, REG_RST_DTX, 0xFFFFFFFFu);
    wr32(a->bar0, REG_RST_DRX, 0xFFFFFFFFu);

    /* Exact stock dijun mt6639DmashdlInit() register values (verified from wlan_drv_gen4m_eap_6639.ko) */
    uint32_t dsh = 0x000D6000u;
    wr32(a->bar0, dsh + 0x1Cu, 0x00180001u); /* PLE_MAX_PAGE=0x1, PSE_MAX_PAGE=0x18 */
    wr32(a->bar0, dsh + 0x10u, 0xFFF00000u); /* Groups 0..3 refill enabled, 4..15 disabled */
    for (uint32_t g = 0; g < 4u; ++g) wr32(a->bar0, dsh + 0x20u + g * 4u, 0x05E00010u);
    for (uint32_t g = 4u; g < 15u; ++g) wr32(a->bar0, dsh + 0x20u + g * 4u, 0u);
    wr32(a->bar0, dsh + 0x5Cu, 0x00300000u);
    wr32(a->bar0, dsh + 0x60u, 0x21112000u);
    wr32(a->bar0, dsh + 0x64u, 0x21112000u);
    wr32(a->bar0, dsh + 0x68u, 0x00030003u);
    wr32(a->bar0, dsh + 0x6Cu, 0u);
    wr32(a->bar0, dsh + 0x70u, 0x76543210u);
    wr32(a->bar0, dsh + 0x74u, 0xFEDCBA98u);
    wr32(a->bar0, dsh + 0x0Cu, 0x003E1000u);
    wr32(a->bar0, dsh + 0x08u, 0x7005800Fu);
    wr32(a->bar0, dsh + 0x04u, rd32(a->bar0, dsh + 0x04u) & ~(1u << 28));

    /* Exact stock dijun mt6639WpdmaConfig() WFDMA/DMA_EXT registers (0x245980..0x245e40) */
    wr32(a->bar0, DMA_EXT_BASE + 0x2Cu, 0x4080003Cu);
    wr32(a->bar0, DMA_EXT_BASE + 0x30u, 0x0000000Cu);
    wr32(a->bar0, DMA_EXT_BASE + 0xF0u, 0x00660077u);
    wr32(a->bar0, DMA_EXT_BASE + 0xF4u, 0x00001100u);
    wr32(a->bar0, DMA_EXT_BASE + 0xF8u, 0x0030004Fu);
    wr32(a->bar0, DMA_EXT_BASE + 0xFCu, 0x00542200u);
    /*
     * Program exact stock dijun WPDMA_GLO_CFG (0x5030B875: CLK_GATE_DIS=1, OMIT_TX_INFO=1,
     * OMIT_RX_INFO_PFET2=1, CSR_LBK_RX_Q_SEL_EN=1, FW_BYPASS_DMA=0), enabling RX first then TX+RX.
     */
    wr32(a->bar0, REG_INT_STA, 0xFFFFFFFFu);
    wr32(a->bar0, REG_GLO_CFG, GLO_CFG_STOCK_VAL & ~GLO_TX_EN);
    KeStallExecutionProcessor(80);
    wr32(a->bar0, REG_GLO_CFG, GLO_CFG_STOCK_VAL);
    for (uint32_t off = 0u; off <= 0x14u; off += 4u) wr32(a->bar0, REG_PAUSE_BASE + off, 0x00020002u);
    wr32(a->bar0, REG_GLO_EXT1, 0x9C800404u);
    wr32(a->bar0, REG_GLO_EXT2, 0x00000044u);
    wr32(a->bar0, DMA_EXT_BASE + 0xC0u, 0x00000036u);
    wr32(a->bar0, DMA_EXT_BASE + 0xE8u, 0x67666564u);
    KeStallExecutionProcessor(100);
    a->tx0_active = (rd32(a->bar0, REG_TX_BASE) == (uint32_t)(a->tx_data.desc_pa & 0xFFFFFFFFu)) &&
                    (rd32(a->bar0, REG_TX_EXT) == 0x01C00010u);
    wlog_str("tx0_sw ok="); wlog_hex((uint32_t)a->tx0_active);
    wlog_str(" glo="); wlog_hex(rd32(a->bar0, REG_GLO_CFG));
    wlog_str(" t15="); wlog_hex(rd32(a->bar0, REG_TX_BASE + 15u * 0x10u + 0x0Cu));
    wlog_str(" r6="); wlog_hex(rd32(a->bar0, REG_RX_BASE + 6u * 0x10u + 0x0Cu));
    wlog_str("\r\n");
    return a->tx0_active;
}

static int tx15_send_mgmt(O1_WIFI_ADAPTER *a, uint16_t widx, uint8_t sub, uint16_t sn, const uint8_t *frm, uint32_t flen)
{
    /*
     * Verified bit-for-bit against stock dijun wlan_drv_gen4m_eap_6639.ko
     * (authComposeAuthFrame + nic_txd_v3_compose + nic_txd_v3_set_pkt_fixed_rate_option):
     *   DW0: Q_IDX = 0x10 (MAC_TXQ_ALTX_0_INDEX | MCU_Q0_INDEX for FORCE_TX|MGNT_2_CMD_QUE), PKT_FMT=2, ETH_OFF=28
     *   DW1: WLAN_IDX | TGID=(cur_hw_band<<12) | HF=2 (0x8000) | HDR_LEN=12 (0x000C0000) | FIXED_RATE_EN (bit31)
     *   DW6: DIS_MAT (0x08) | DA_SRC (0x04) | MSDU_CNT=1 (0x10) | FR_BW=0x8 (0x02000000) | RATE_IDX (0=1M CCK, 4=6M OFDM)
     */
    uint32_t total = 32u + flen;
    if (!frm || flen < 24u || total > a->tx_cmd.slot_sz) return 0;
    int is5g = (a->cur_ch > 14u);
    uint32_t tgid = ((uint32_t)(a->cur_hw_band & 3u)) << 12;
    uint32_t rate_idx = is5g ? 4u : 0u;
    uint8_t *buf = a->tx_cmd.bufs + (size_t)a->tx_cmd.cidx * a->tx_cmd.slot_sz;
    memset(buf, 0, 32u);
    put_le32(buf + 0x00u, (total & 0xFFFFu) | (28u << 16) | (2u << 23) | (16u << 25));
    put_le32(buf + 0x04u, (widx & 0xFFFu) | tgid | 0x800C8000u);
    put_le32(buf + 0x08u, (sub & 0xFu) | (15u << 16));
    put_le32(buf + 0x0Cu, (7u << 11) | (((uint32_t)sn & 0xFFFu) << 16) | 0x80000000u);
    put_le32(buf + 0x14u, ((uint32_t)sn & 0xFFu) | 0x200u);
    put_le32(buf + 0x18u, 0x0200001Cu | (rate_idx << 16));
    memcpy(buf + 32u, frm, flen);
    return submit_tx(a, &a->tx_cmd, total, 200u);
}

/*
 * Submit one Ethernet frame on WFDMA TX0 with Connac3 Cut-Through token tracking.
 * Returns:  1 = sent, -1 = ring full or all 128 tokens busy (caller drains RX6 and retries), 0 = error.
 * Asynchronous & lockstep-safe: NEVER overwrites an unfetched descriptor or an in-flight token,
 * and NEVER clears a busy token without a matching HW RX6 TX-free report!
 */
static int tx0_send_eth_ex(O1_WIFI_ADAPTER *a, uint16_t widx, int enc, const uint8_t *eth, uint32_t elen, int ring_db)
{
    if (!a->tx0_active || !eth || elen < 14u || elen > 1536u) return 0;

    uint32_t idx = a->tx_data.cidx;
    uint32_t next_idx = (idx + 1u) % a->tx_data.cnt;
    uint32_t didx = rd32(a->bar0, REG_TX_BASE + 0x0Cu) % a->tx_data.cnt;
    if (next_idx == didx) {
        a->tx_tok_busy_hits++;
        return -1;
    }

    uint32_t tok = TX_DATA_CNT;
    for (uint32_t i = 0; i < TX_DATA_CNT; ++i) {
        uint32_t c = (a->tx_tok_cursor + i) % TX_DATA_CNT;
        if ((a->tx_tok_busy[c >> 6] & (1ULL << (c & 63u))) == 0ULL) { tok = c; break; }
    }
    if (tok >= TX_DATA_CNT) {
        a->tx_tok_busy_hits++;
        return -1;
    }
    a->tx_tok_cursor = (tok + 1u) % TX_DATA_CNT;
    a->tx_tok_busy[tok >> 6] |= (1ULL << (tok & 63u));
    a->need_tx0_reset = 1;

    uint32_t tgid = ((uint32_t)(a->cur_hw_band & 3u)) << 12;
    uint8_t *slot = a->tx_data.bufs + (size_t)tok * a->tx_data.slot_sz;
    uint64_t slot_pa = a->tx_data.buf_pa + (uint64_t)tok * a->tx_data.slot_sz;
    uint64_t pay_pa = slot_pa + 0x40u;
    uint8_t txd[0x40u];
    memset(txd, 0, sizeof(txd));
    /*
     * Verified against stock dijun halRingDataSelectByWmmIndex + rMt6639DmashdlCfg:
     *   WFDMA TX0 charges DMASHDL Group 0 (IN); Q_IDX = 0 (WMM_IDX 0 * 4 + AC0) releases
     *   DMASHDL Group 0 (OUT via dsh+0x60[3:0]=0), preventing Group 0 quota leak / Group 1 underflow!
     *   DW0: Q_IDX = 0, ETH_OFF = 14
     *   DW1: WLAN_IDX | TGID=(cur_hw_band<<12) | HDR_FORMAT=802.3 (0x00100000)
     *   DW2: FT=Data(0x20) | QoS(0x08 when HT/VHT WMM data) | TX_TIME=30 (2000ms)
     *   DW3: REM_TX_CNT=7 | PF=enc
     *   DW6: MSDU_CNT=1(0x10) | DIS_MAT(0x08) | DA_SRC(0x04)
     */
    int is_eapol = (eth[12] == 0x88u && eth[13] == 0x8Eu);
    int is_arp   = (eth[12] == 0x08u && eth[13] == 0x06u);
    int is_bcast = (eth[0] & 1u) != 0u;
    int is_qos_data = (((enc || a->state == O1WIFI_STATE_CONNECTED) && a->use_qos) &&
                       !is_eapol && !is_arp && !is_bcast) ? 1 : 0;
    uint32_t dw1 = (widx & 0xFFFu) | tgid | 0x00100000u;
    uint32_t dw3 = ((is_eapol ? 15u : 7u) << 11) | (enc ? 2u : 0u);
    uint32_t dw6 = o1_txd_dw6_for_data(is_qos_data);
    if (is_eapol) {
        /* Force robust legacy base rate (6M OFDM on 5G, 1M CCK on 2.4G) for 4-way/802.1X EAPOL,
         * matching tx15_send_mgmt Connac3 TXD v3 FIXED_RATE_EN + FR_BW=0x8 + RATE_IDX! */
        uint32_t fr_idx = (a->cur_ch > 14u) ? 4u : 0u;
        dw1 |= 0x80000000u;
        dw6 = 0x0200001Cu | (fr_idx << 16);
    }
    put_le32(txd + 0x00u, ((elen + 32u) & 0xFFFFu) | (14u << 16) | (0u << 25));
    put_le32(txd + 0x04u, dw1);
    put_le32(txd + 0x08u, (is_qos_data ? 0x28u : 0x20u) | (30u << 16));
    put_le32(txd + 0x0Cu, dw3);
    /* Enable AMSDU_CAP_UTX (DW6 bit 28 = 0x10000000) only on unicast QoS data frames */
    put_le32(txd + 0x18u, dw6);
    put_le16(txd + 0x20u, (uint16_t)(tok | 0x8000u));
    put_le32(txd + 0x28u, (uint32_t)(pay_pa & 0xFFFFFFFFULL));
    put_le16(txd + 0x2Cu, (uint16_t)(0x8000u | (((pay_pa >> 32) & 7u) << 12) | (elen & 0x0FFFu)));
    o1_dma_write(slot, txd, 0x40u);
    o1_dma_write(slot + 0x40u, eth, elen);
    __asm__ volatile("dsb st" ::: "memory");

    a->tx_data.descs[idx].buf0 = (uint32_t)(slot_pa & 0xFFFFFFFFULL);
    a->tx_data.descs[idx].buf1 = 0;
    a->tx_data.descs[idx].info = (uint32_t)((slot_pa >> 32) & 0xFu);
    a->tx_data.descs[idx].ctrl = (0x40u << 16) | (1u << 30);
    a->tx_data.cidx = next_idx;
    if (ring_db) {
        __asm__ volatile("dsb sy" ::: "memory");
        wr32(a->bar0, REG_TX_BASE + 0x08u, a->tx_data.cidx);
    }
    a->tx_pkts++; a->tx_octets += elen;
    return 1;
}

static int tx0_send_eth(O1_WIFI_ADAPTER *a, uint16_t widx, int enc, const uint8_t *eth, uint32_t elen)
{
    return tx0_send_eth_ex(a, widx, enc, eth, elen, 1);
}

static void flush_tx_q(O1_WIFI_ADAPTER *a)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
    a->tx_head = 0u;
    a->tx_tail = 0u;
    a->tx_count = 0u;
    KeReleaseSpinLock(&a->Lock, irql);
}

static void send_deauth_polite(O1_WIFI_ADAPTER *a)
{
    if (!a->bss_active || !a->fw_ready) return;
    uint8_t df[26];
    memset(df, 0, sizeof(df));
    uint16_t sn = ++a->mgmt_seq;
    df[0] = 0xC0u;
    memcpy(df + 4,  a->cur_bssid, 6u);
    memcpy(df + 10, a->mac,       6u);
    memcpy(df + 16, a->cur_bssid, 6u);
    put_le16(df + 22, (uint16_t)(sn << 4));
    put_le16(df + 24, 3u); /* WLAN_REASON_DEAUTH_LEAVING */
    (void)tx15_send_mgmt(a, O1_WTBL_AP_IDX, 0x0Cu, sn, df, sizeof(df));
    o1_sleep_ms(10);
}

static void flush_rx_nbl_batch(O1_WIFI_ADAPTER *a, NET_BUFFER_LIST **head, NET_BUFFER_LIST **tail, uint32_t *cnt);
static void free_rx_nbl_chain(NET_BUFFER_LIST *nbls);

static void handle_addba_request_host(O1_WIFI_ADAPTER *a, const uint8_t *frm, uint32_t flen)
{
    if (!frm || flen < 33u) return;
    if (frm[0] != 0xD0u || frm[24] != 3u || frm[25] != 0u) return;
    if (o1_memcmp_c(frm + 16, a->cur_bssid, 6u) != 0) return;

    uint16_t param = get_le16(frm + 27);
    uint8_t  tid   = (uint8_t)((param >> 2) & 0x0Fu);
    uint16_t rbuf  = (uint16_t)((param >> 6) & 0x03FFu);
    uint16_t ws    = (rbuf >= 1u && rbuf <= O1_RX_BA_WIN) ? rbuf : O1_RX_BA_WIN;
    uint16_t ssn   = (uint16_t)((get_le16(frm + 31) >> 4) & 0x0FFFu);

    /* Never decline ADDBA: accept with Immediate BA (bit1=1) + A-MSDU Supported (bit0=1) and 64-slot window! */
    uint16_t rsp_param = (uint16_t)((ws << 6) | ((uint16_t)tid << 2) | 0x0003u);
    uint8_t rsp[33];
    memset(rsp, 0, sizeof(rsp));
    uint16_t sn = ++a->mgmt_seq;
    rsp[0] = 0xD0u;
    memcpy(rsp + 4,  a->cur_bssid, 6u);
    memcpy(rsp + 10, a->mac,       6u);
    memcpy(rsp + 16, a->cur_bssid, 6u);
    put_le16(rsp + 22, (uint16_t)(sn << 4));
    rsp[24] = 3u;      /* Category: Block Ack */
    rsp[25] = 1u;      /* Action: ADDBA Response */
    rsp[26] = frm[26]; /* Dialog Token */
    put_le16(rsp + 27, 0u); /* Status: WLAN_STATUS_SUCCESS */
    put_le16(rsp + 29, rsp_param);
    put_le16(rsp + 31, get_le16(frm + 29)); /* Echo BA Timeout */
    int ok = tx15_send_mgmt(a, O1_WTBL_AP_IDX, 0x0Du, sn, rsp, sizeof(rsp));
    a->addba_acc_cnt++;
    if (tid < O1_RX_BA_TIDS) {
        NET_BUFFER_LIST *fh = NULL, *ft = NULL; uint32_t fc = 0u;
        o1_ba_init(&a->rx_ba[tid], ssn, ws, &fh, &ft, &fc);
        if (fh && fc > 0u) {
            if (a->MiniportHandle && a->RxNblPool && !__atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE))
                flush_rx_nbl_batch(a, &fh, &ft, &fc);
            else
                free_rx_nbl_chain(fh);
        }
    }
    if (a->addba_logged < 16u) {
        a->addba_logged++;
        wlog_str("addba_acc tok="); wlog_hex(frm[26]);
        wlog_str(" tid="); wlog_hex(tid);
        wlog_str(" ws="); wlog_hex(ws);
        wlog_str(" ssn="); wlog_hex(ssn);
        wlog_str(" ok="); wlog_hex((uint32_t)ok); wlog_str("\r\n");
    }
}

static int decode_rx_payload(const uint8_t *pkt, uint32_t rl, const uint8_t **ptr, uint32_t *len, int *ht)
{
    if (rl < 40u) return 0;
    uint32_t dw0 = get_le32(pkt), pt = dw0 >> 27, sub = (dw0 >> 16) & 0x380Fu;
    if (pt != 2u && !(pt == 7u && sub == 0x3801u)) return 0;
    uint32_t rxb = dw0 & 0xFFFFu;
    if (rxb < 40u || rxb > rl) return 0;
    uint32_t dw1 = get_le32(pkt + 4u), dw2 = get_le32(pkt + 8u), grps = (dw1 >> 16) & 0x1Fu;
    uint32_t off = 32u;
    if (grps & 0x08u) off += 16u;
    if (grps & 0x01u) off += 16u;
    if (grps & 0x02u) off += 16u;
    if (grps & 0x04u) off += 16u;
    if (grps & 0x10u) off += 96u;
    off += (dw2 >> 12) & 0x0Eu;
    if (off + 14u > rxb) return 0;
    /* Connac3 RXD v3: HDR_T (802.3 header translation) is DW2 bit 7 (verified from nic_rxd_v3_get_HdrTrans) */
    *ptr = pkt + off; *len = rxb - off; *ht = (dw2 & (1u << 7)) != 0;
    return 1;
}

static int rx_to_eth(const uint8_t *frm, uint32_t len, int ht, uint8_t *out, uint32_t cap, uint32_t *olen)
{
    if (ht) {
        if (len < 14u || len > cap) return 0;
        memcpy(out, frm, len); *olen = len; return 1;
    }
    if (len < 32u) return 0;
    uint8_t fc0 = frm[0], fc1 = frm[1];
    if ((fc0 & 0x0Cu) != 0x08u || (fc0 & 0x40u)) return 0;
    uint32_t hlen = 24u;
    if ((fc1 & 3u) == 3u) hlen += 6u;
    if (fc0 & 0x80u) hlen += 2u;
    if (fc1 & 0x80u) hlen += 4u;
    static const uint8_t snap[6] = { 0xAA,0xAA,0x03,0x00,0x00,0x00 };
    if (hlen + 8u <= len && o1_memcmp_c(frm + hlen, snap, 6u) != 0 &&
        hlen + 16u <= len && o1_memcmp_c(frm + hlen + 8u, snap, 6u) == 0) hlen += 8u;
    if (hlen + 8u > len || o1_memcmp_c(frm + hlen, snap, 6u) != 0) return 0;
    uint32_t plen = len - (hlen + 8u);
    if (14u + plen > cap) return 0;
    memcpy(out, frm + 4u, 6u);
    memcpy(out + 6u, (fc1 & 2u) ? (frm + 16u) : (frm + 10u), 6u);
    out[12] = frm[hlen + 6u]; out[13] = frm[hlen + 7u];
    if (plen) memcpy(out + 14u, frm + hlen + 8u, plen);
    *olen = 14u + plen;
    return 1;
}

static int poll_any_rx_ex(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp, const uint8_t **frm, uint32_t *flen, int *ht, uint32_t wait_ms, int log_evt)
{
    uint32_t rl = 0;
    drain_rx_ics(a);
    if (poll_rx(a, &a->rx_dat, rx_tmp, RX_EVT_SLOT_SZ, &rl, 0u)) {
        if (decode_rx_payload(rx_tmp, rl, frm, flen, ht)) return 1;
    }
    if (poll_rx(a, &a->rx_dat1, rx_tmp, RX_EVT_SLOT_SZ, &rl, 0u)) {
        if (decode_rx_payload(rx_tmp, rl, frm, flen, ht)) return 1;
    }
    if (poll_rx(a, &a->rx_evt, rx_tmp, RX_EVT_SLOT_SZ, &rl, wait_ms)) {
        uint32_t dw0 = (rl >= 4u) ? get_le32(rx_tmp) : 0u;
        uint32_t pt = dw0 >> 27;
        if (pt == 6u) { (void)process_rx6_tok_free(a, rx_tmp, rl); return 0; }
        if (decode_rx_payload(rx_tmp, rl, frm, flen, ht)) return 1;
        if (rl >= 0x2Cu && pt == 7u && rx_tmp[0x24u] == 0x2Cu) {
            handle_ba_offload_event(a, rx_tmp, rl);
            return 0;
        }
        if (log_evt && rl >= 0x2Cu && pt == 7u) {
            wlog_str("join_ev eid="); wlog_hex(rx_tmp[0x24u]);
            wlog_str(" rl="); wlog_hex(rl);
            if (rl >= 0x34u) { wlog_str(" b30="); wlog_hex(get_le32(rx_tmp + 0x30u)); }
            if (rl >= 0x38u) { wlog_str(" b34="); wlog_hex(get_le32(rx_tmp + 0x34u)); }
            wlog_str("\r\n");
        }
    }
    return 0;
}

static int poll_any_rx(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp, const uint8_t **frm, uint32_t *flen, int *ht, uint32_t wait_ms)
{
    return poll_any_rx_ex(a, rx_tmp, frm, flen, ht, wait_ms, 0);
}

static void indicate_link_state(O1_WIFI_ADAPTER *a, int connected, uint32_t mbps)
{
    a->link_up = connected;
    a->link_speed_mbps = connected ? mbps : 0u;
    if (!a->MiniportHandle) return;
    NDIS_LINK_STATE ls;
    memset(&ls, 0, sizeof(ls));
    ls.Header.Type = 0x80u; ls.Header.Revision = 1u; ls.Header.Size = sizeof(ls);
    ls.MediaConnectState = connected ? 1u : 2u;
    ls.MediaDuplexState  = connected ? 2u : 0u;
    ULONGLONG bps = (ULONGLONG)mbps * 1000000ULL;
    ls.XmitLinkSpeed = connected ? bps : 0ULL;
    ls.RcvLinkSpeed  = connected ? bps : 0ULL;
    NDIS_STATUS_INDICATION ind;
    memset(&ind, 0, sizeof(ind));
    ind.Header.Type = 0x98u; ind.Header.Revision = 1u; ind.Header.Size = sizeof(ind);
    ind.SourceHandle = a->MiniportHandle;
    ind.StatusCode = NDIS_STATUS_LINK_STATE;
    ind.StatusBuffer = &ls;
    ind.StatusBufferSize = sizeof(ls);
    NdisMIndicateStatusEx(a->MiniportHandle, &ind);
}

static NET_BUFFER_LIST *alloc_rx_nbl_from_slab_or_heap(O1_WIFI_ADAPTER *a, const void *src, uint32_t elen, int from_dma);

#ifdef O1WIFI_WDI_MODE
/* WDI datapath (wdiwifi.sys!CPort::IndicateFrames & CTxMgr::AddFrame) ALWAYS uses
 * 802.11 Data frames + 8-byte RFC1042 LLC/SNAP (never raw 802.3 Ethernet).
 * RX: wrap MT6639 802.3 Ethernet frame -> 24B 802.11 Data (FromDS=1) + 8B LLC/SNAP.
 * TX: unwrap 802.11 Data (24/26/30/+4B) + 8B LLC/SNAP -> 14B 802.3 Ethernet for MT6639. */
static uint32_t wdi_eth_to_80211(const uint8_t bssid[6], const uint8_t *eth, uint32_t elen,
                                 uint8_t *out, uint32_t out_cap, uint16_t seq)
{
    if (!eth || !out || elen < 14u) return 0u;
    uint32_t plen = elen - 14u;
    uint32_t total = 24u + 8u + plen;
    if (total > out_cap) return 0u;
    /* 802.11 Data header: FC=0x0208 (Type=Data, Subtype=0, FromDS=1, ToDS=0, Protected=0) */
    out[0] = 0x08u;
    out[1] = 0x02u;
    out[2] = 0x00u;
    out[3] = 0x00u;
    memcpy(out + 4u,  eth,       6u); /* Addr1 = RA / DA */
    memcpy(out + 10u, bssid,     6u); /* Addr2 = TA / BSSID */
    memcpy(out + 16u, eth + 6u,  6u); /* Addr3 = SA */
    uint16_t sc = (uint16_t)((seq & 0x0FFFu) << 4);
    out[22] = (uint8_t)(sc & 0xFFu);
    out[23] = (uint8_t)((sc >> 8) & 0xFFu);
    /* 8-byte RFC1042 LLC/SNAP header + EtherType */
    out[24] = 0xAAu; out[25] = 0xAAu; out[26] = 0x03u;
    out[27] = 0x00u; out[28] = 0x00u; out[29] = 0x00u;
    out[30] = eth[12];
    out[31] = eth[13];
    if (plen > 0u) memcpy(out + 32u, eth + 14u, plen);
    return total;
}

static uint32_t wdi_80211_to_eth(const uint8_t *frm, uint32_t flen,
                                 uint8_t *eth, uint32_t eth_cap, uint16_t *out_et, int *out_was_80211)
{
    if (out_et) *out_et = 0u;
    if (out_was_80211) *out_was_80211 = 0;
    if (!frm || !eth || flen < 14u || eth_cap < 14u) return 0u;

    uint8_t fc0 = frm[0], fc1 = frm[1];
    if ((fc0 & 0x0Cu) == 0x08u && flen >= 32u) {
        uint32_t hdr_len = 24u;
        if (fc0 & 0x80u) hdr_len += 2u;                 /* QoS Control */
        if ((fc1 & 0x03u) == 0x03u) hdr_len += 6u;      /* 4-address WDS */
        if ((fc0 & 0x80u) && (fc1 & 0x80u)) hdr_len += 4u; /* HT Control */
        if (flen >= hdr_len + 8u &&
            frm[hdr_len] == 0xAAu && frm[hdr_len + 1u] == 0xAAu && frm[hdr_len + 2u] == 0x03u) {
            uint32_t plen = flen - (hdr_len + 8u);
            uint32_t elen = 14u + plen;
            if (elen > eth_cap) return 0u;
            const uint8_t *da = (fc1 & 0x01u) ? (frm + 16u) : (frm + 4u); /* ToDS=1 -> A3=DA; else A1=DA */
            const uint8_t *sa = frm + 10u; /* A2 = SA for STA TX */
            memcpy(eth,      da, 6u);
            memcpy(eth + 6u, sa, 6u);
            eth[12] = frm[hdr_len + 6u];
            eth[13] = frm[hdr_len + 7u];
            if (plen > 0u) memcpy(eth + 14u, frm + hdr_len + 8u, plen);
            if (out_et) *out_et = (uint16_t)(((uint16_t)eth[12] << 8) | eth[13]);
            if (out_was_80211) *out_was_80211 = 1;
            return elen;
        }
    }
    /* Fallback: already 802.3 Ethernet */
    if (flen > eth_cap) return 0u;
    memcpy(eth, frm, flen);
    if (out_et) *out_et = (uint16_t)(((uint16_t)eth[12] << 8) | eth[13]);
    return flen;
}
#endif

static void indicate_rx_eth(O1_WIFI_ADAPTER *a, const uint8_t *eth, uint32_t elen)
{
    if (!a->MiniportHandle || !a->RxNblPool || __atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE) || elen < 14u || elen > 1536u)
        return;
#ifdef O1WIFI_WDI_MODE
    uint8_t f80211[1600];
    uint32_t flen = wdi_eth_to_80211(a->cur_bssid, eth, elen, f80211, sizeof(f80211), a->wdi_rx_seq++);
    if (flen == 0u) return;
    NET_BUFFER_LIST *nbl = alloc_rx_nbl_from_slab_or_heap(a, f80211, flen, 0);
    if (!nbl) return;
    a->rx_pkts++; a->rx_octets += elen;
    O1W_NDIS_STATUS rst = o1w_shim_rx_deliver_nbl(&a->wdi_shim, 1U, O1W_WDI_EXT_TID_NON_QOS, (O1W_NET_BUFFER_LIST *)nbl, (O1W_S32)a->cur_rssi);
    {
        static uint32_t s_wrx_log = 0u;
        int is_eap = (elen >= 14u && eth[12] == 0x88u && eth[13] == 0x8Eu);
        if (is_eap || rst != O1W_NDIS_STATUS_SUCCESS || s_wrx_log < 8u) {
            if (!is_eap && rst == O1W_NDIS_STATUS_SUCCESS) s_wrx_log++;
            if (g_wlog_len < sizeof(g_wlog) - 4096u) {
                wlog_str("wdi_rx_ind l="); wlog_hex(flen);
                wlog_str(" et="); wlog_hex(((uint32_t)eth[12] << 8) | eth[13]);
                wlog_str(" st="); wlog_hex(rst); wlog_str("\r\n"); wlog_flush();
            }
        }
    }
    if (rst != O1W_NDIS_STATUS_SUCCESS) {
        free_rx_nbl_chain(nbl);
    }
#else
    NET_BUFFER_LIST *nbl = alloc_rx_nbl_from_slab_or_heap(a, eth, elen, 0);
    if (!nbl) return;
    a->rx_pkts++; a->rx_octets += elen;
    NdisMIndicateReceiveNetBufferLists(a->MiniportHandle, nbl, 0, 1, 0);
#endif
}

static void gen_snonce(uint8_t snonce[32])
{
    uint64_t seed = (uint64_t)KeQueryPerformanceCounter(NULL) ^ 0xA5C35A3C91827364ULL;
    for (unsigned i = 0; i < 4u; ++i) {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        seed += (uint64_t)KeQueryPerformanceCounter(NULL);
        memcpy(snonce + i * 8u, &seed, 8u);
    }
}

static uint8_t compute_ap_bw(const SCAN_ENTRY *ap, uint8_t *out_seg0, uint8_t *out_sco)
{
    int is5g = (ap->ch > 14u);
    *out_seg0 = ap->ch;
    *out_sco  = 0u;
    if (is5g && ap->has_vht && ap->vht_bw == 1u && ap->vht_seg0 > 0u) {
        *out_seg0 = ap->vht_seg0;
        *out_sco  = ap->ht_sco;
        return 2u; /* 80 MHz */
    }
    if (ap->has_ht && ap->ht_bw40 && (ap->ht_sco == 1u || ap->ht_sco == 3u)) {
        *out_seg0 = (uint8_t)((ap->ht_sco == 1u) ? (ap->ch + 2u) : (ap->ch - 2u));
        *out_sco  = ap->ht_sco;
        return 1u; /* 40 MHz */
    }
    return 0u; /* 20 MHz */
}

static int cmd_starec(O1_WIFI_ADAPTER *a, uint8_t widx, const SCAN_ENTRY *ap, uint8_t st_val,
                      uint16_t aid, uint32_t ctype, uint16_t extra, uint8_t *rx_tmp)
{
    O1_STAREC_ENC_PARAMS sp;
    memset(&sp, 0, sizeof(sp));
    memcpy(sp.bssid, ap->bssid, 6u);
    sp.ch      = ap->ch;
    sp.rssi    = ap->rssi;
    sp.st_val  = st_val;
    sp.has_ht  = ap->has_ht;
    sp.ht_bw40 = ap->ht_bw40;
    sp.has_vht = ap->has_vht;
    sp.has_wmm = ap->has_wmm;
    sp.aid     = aid;
    sp.ht_cap  = ap->ht_cap;
    sp.extra   = extra;
    sp.ctype   = ctype;
    sp.vht_cap = ap->vht_cap;

    uint8_t p[160];
    uint32_t off = o1_encode_starec_payload(p, sizeof(p), widx, &sp);
    if (!off) return 0;

    uint32_t st = 0xFFu, rl = 0;
    return submit_uni_cmd(a, 0x0003u, 0x07u, p, off, 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0) && st == 0;
}

static void cmd_remove_starec(O1_WIFI_ADAPTER *a, uint8_t widx, uint8_t *rx_tmp)
{
    /* Verified from stock dijun nicUniCmdRemoveStaRec (cid=0x0003, tag=0x0025, len=8, action=0) */
    uint8_t p[16];
    memset(p, 0, sizeof(p));
    p[0] = 0u;
    p[1] = widx;
    put_le16(p + 8,  0x0025u);
    put_le16(p + 10, 8u);
    p[12] = 0u; /* STA_REC_CMD_ACTION_STA */
    uint32_t st = 0xFFu, rl = 0;
    (void)submit_uni_cmd(a, 0x0003u, 0x07u, p, sizeof(p), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0);
}

static void cmd_bss_deactivate(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp)
{
    if (!a->bss_active) return;
    /* Remove AP WTBL StaRec BEFORE deactivating BSS/DEV so reconnect never inherits stale WTBL/PTK/BA state */
    cmd_remove_starec(a, O1_WTBL_AP_IDX, rx_tmp);
    /* Stock nicUniCmdBssActivateCtrl deactivate order: BSSINFO (active=0) first, then DEVINFO (active=0) */
    uint8_t bss[56]; memset(bss, 0, sizeof(bss));
    put_le16(bss + 4, 0u); put_le16(bss + 6, 32u);
    bss[8] = 0u; bss[11] = 0xFFu;
    put_le32(bss + 12, 0x00010001u);
    bss[16] = 1u; /* MEDIA_STATE_DISCONNECTED */
    bss[17] = 0u; /* ucWmmIdx = 0 -> WFDMA TX0 / DMASHDL Group 0 */
    put_le16(bss + 24, O1_WTBL_BMC_IDX);
    put_le16(bss + 30, O1_STA_REC_NOT_FOUND);
    put_le16(bss + 36, 0x001Au); put_le16(bss + 38, 20u);
    bss[40] = 0xFFu; bss[41] = O1_OWN_MLD_ID_BSS0;
    memcpy(bss + 42, a->mac, 6u); put_le16(bss + 48, 0xFFFFu);
    uint32_t st = 0xFFu, rl = 0;
    (void)submit_uni_cmd(a, 0x0002u, 0x07u, bss, sizeof(bss), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0);

    uint8_t devp[16]; memset(devp, 0, sizeof(devp));
    devp[0] = 0u; devp[1] = 0xFFu;
    put_le16(devp + 4, 0u); put_le16(devp + 6, 12u);
    devp[8] = 0u; memcpy(devp + 10, a->mac, 6u);
    (void)submit_uni_cmd(a, 0x0001u, 0x07u, devp, sizeof(devp), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0);
    a->bss_active = 0;
}

static int cmd_bss_update(O1_WIFI_ADAPTER *a, const SCAN_ENTRY *ap, int post_assoc, int with_sec, uint8_t *rx_tmp)
{
    /*
     * Matches stock nicUpdateBssEx() + nicUniCmdSetBssInfo() (nic.c:2646, nic_uni_cmd_event.c:2415-2785):
     *   - ucDbdcIdx = 0xFF (ENUM_BAND_AUTO 鈥?stock always passes AUTO here!)
     *   - u2StaRecIdxOfAP = post_assoc ? O1_WTBL_AP_IDX : O1_WTBL_SIZE (32, matching secGetWlanIdxByStaIdx)
     *   - Includes BASIC + RLM + PROTECT + IFS_TIME + RATE + optional SEC + MLD
     */
    uint8_t p[144]; memset(p, 0, sizeof(p));
    int is5g = (ap->ch > 14u);
    uint8_t rf_band = is5g ? 2u : 1u;
    /* TLV: UNI_CMD_BSSINFO_BASIC (tag=0, len=32) */
    put_le16(p + 4, 0u); put_le16(p + 6, 32u);
    p[8] = 1u; p[11] = 0xFFu; put_le32(p + 12, 0x00010001u);
    p[16] = post_assoc ? 0u : 1u; /* 0=MEDIA_STATE_CONNECTED, 1=MEDIA_STATE_DISCONNECTED */
    p[17] = 0u; /* ucWmmIdx = 0 -> WFDMA TX0 / DMASHDL Group 0 */
    memcpy(p + 18, ap->bssid, 6u);
    put_le16(p + 24, O1_WTBL_BMC_IDX); put_le16(p + 26, ap->bcn_int);
    /* ucPhyMode: 5G OFDM+HT+VHT=0x39, 5G HT=0x19, 2.4G B+G+HT=0x1E (verified from nicUniCmdBssInfoTagBasic) */
    p[28] = 1u; p[29] = o1_compute_bss_phymode(is5g, ap->has_ht, ap->has_vht);
    put_le16(p + 30, post_assoc ? O1_WTBL_AP_IDX : O1_WTBL_SIZE);
    put_le16(p + 32, is5g ? 3u : 0u);
    uint32_t off = 36u;
    /* TLV: UNI_CMD_BSSINFO_RLM (tag=2, len=16) verified from nicUniCmdSetBssRlmImpl */
    uint8_t seg0 = ap->ch, sco = 0u, bw = 0u;
    if (post_assoc) bw = compute_ap_bw(ap, &seg0, &sco);
    put_le16(p + off, 2u); put_le16(p + off + 2, 16u);
    p[off + 4]  = ap->ch;
    p[off + 5]  = seg0;
    p[off + 6]  = 0u;
    p[off + 7]  = bw;
    p[off + 8]  = post_assoc ? 2u : 1u; /* ucTxStreams (2x2) */
    p[off + 9]  = post_assoc ? 2u : 1u; /* ucRxStreams (2x2) */
    p[off + 11] = sco;
    p[off + 12] = rf_band;
    off += 16u;
    /* TLV: UNI_CMD_BSSINFO_PROTECT (tag=3, len=8) */
    put_le16(p + off, 3u); put_le16(p + off + 2, 8u);
    off += 8u;
    /* TLV: UNI_CMD_BSSINFO_IFS_TIME (tag=0x17, len=20) */
    put_le16(p + off, 0x0017u); put_le16(p + off + 2, 20u);
    p[off + 4] = 1u; /* fgSlotValid = TRUE */
    put_le16(p + off + 8, is5g ? 9u : 20u);
    off += 20u;
    /* TLV: UNI_CMD_BSSINFO_RATE (tag=0x0B, len=16) */
    put_le16(p + off, 0x000Bu); put_le16(p + off + 2, 16u);
    put_le16(p + off + 4, is5g ? 0x0FF0u : 0x0FFFu);
    put_le16(p + off + 6, is5g ? 0x0150u : 0x000Fu);
    off += 16u;
    if (with_sec) {
        put_le16(p + off, 0x0010u); put_le16(p + off + 2, 8u); p[off + 4] = 6u; p[off + 5] = 6u; off += 8u;
    }
    /* TLV: UNI_CMD_BSSINFO_MLD (tag=0x1A, len=20) */
    put_le16(p + off, 0x001Au); put_le16(p + off + 2, 20u);
    p[off + 4] = 0xFFu; p[off + 5] = O1_OWN_MLD_ID_BSS0;
    memcpy(p + off + 6, a->mac, 6u); put_le16(p + off + 12, 0xFFFFu);
    off += 20u;

    uint32_t st = 0xFFu, rl = 0;
    return submit_uni_cmd(a, 0x0002u, 0x07u, p, off, 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 300u, 0) && st == 0;
}

static int cmd_install_key_ex(O1_WIFI_ADAPTER *a, uint8_t widx, const uint8_t peer[6], int pw,
                              uint8_t kid, uint8_t cipher, const uint8_t *key, uint8_t key_len, uint8_t *rx_tmp)
{
    uint8_t p[0x4C]; memset(p, 0, sizeof(p));
    if (key_len > 32u) key_len = 32u;
    p[1] = widx; put_le16(p + 8, 0x27u); put_le16(p + 10, 0x44u);
    p[12] = 1u; p[13] = pw ? 1u : 0u; p[14] = pw ? 1u : 0u;
    memcpy(p + 16, peer, 6u); p[23] = cipher; p[24] = kid; p[25] = key_len; p[26] = widx;
    memcpy(p + 28, key, key_len);
    uint32_t st = 0xFFu, rl = 0;
    int ok = submit_uni_cmd(a, 0x0003u, 0x07u, p, sizeof(p), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 300u, 0) && st == 0;
    o1_sec_zero(p, sizeof(p));
    return ok;
}

static int cmd_install_key(O1_WIFI_ADAPTER *a, uint8_t widx, const uint8_t peer[6], int pw, uint8_t kid, const uint8_t key16[16], uint8_t *rx_tmp)
{
    return cmd_install_key_ex(a, widx, peer, pw, kid, 4u, key16, 16u, rx_tmp);
}

#ifdef O1WIFI_WDI_MODE
static int cmd_delete_key(O1_WIFI_ADAPTER *a, uint8_t widx, const uint8_t peer[6], int pw, uint8_t kid, uint8_t *rx_tmp)
{
    uint8_t p[0x4C]; memset(p, 0, sizeof(p));
    p[1] = widx; put_le16(p + 8, 0x27u); put_le16(p + 10, 0x44u);
    p[12] = 0u; p[13] = pw ? 1u : 0u; p[14] = pw ? 1u : 0u;
    memcpy(p + 16, peer, 6u); p[23] = 4u; p[24] = kid; p[25] = 0u; p[26] = widx;
    uint32_t st = 0xFFu, rl = 0;
    return submit_uni_cmd(a, 0x0003u, 0x07u, p, sizeof(p), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 300u, 0) && st == 0;
}
#endif

static void cmd_set_ps_cam(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp)
{
    /* Verified from stock dijun nicUniCmdPowerSaveMode (cid=0x0002, tag=0x0015, len=8, ucPowerMode=0=CAM) */
    uint8_t p[12];
    memset(p, 0, sizeof(p));
    p[0] = 0u; /* ucBssIndex = 0 */
    put_le16(p + 4u, 0x0015u); /* UNI_CMD_BSSINFO_PM */
    put_le16(p + 6u, 8u);
    p[8] = 0u; /* PARAM_POWER_MODE_CAM = 0 (Constantly Awake, disable 802.11 PS sleep) */
    uint32_t st = 0xFFu, rl = 0u;
    int ok = submit_uni_cmd(a, 0x0002u, 0x07u, p, sizeof(p), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0) && st == 0;
    wlog_str("ps_cam ok="); wlog_hex((uint32_t)ok); wlog_str(" st="); wlog_hex(st); wlog_str("\r\n");
}

static void cmd_update_edca(O1_WIFI_ADAPTER *a, const SCAN_ENTRY *ap, uint8_t *rx_tmp)
{
    /* Verified byte-for-byte from stock dijun nicUniCmdUpdateEdcaSet (0x224d40..0x224ef0):
     *   cid = 0x0004 (UNI_CMD_ID_EDCA_SET), total = 0x34 (52 bytes)
     *   p[0] = ucBssIndex (0), then 4x 12B AC TLVs (tag=0, len=12, ac=0..3, valid=0x0F, ecw_min, ecw_max, txop, aifsn)
     */
    static const uint8_t  def_aifsn[4]   = { 3u, 7u, 2u, 2u };
    static const uint8_t  def_ecw_min[4] = { 4u, 4u, 3u, 2u };
    static const uint8_t  def_ecw_max[4] = { 10u, 10u, 4u, 3u };
    static const uint16_t def_txop[4]    = { 0u, 0u, 94u, 47u };
    uint8_t p[52];
    memset(p, 0, sizeof(p));
    p[0] = 0u; /* ucBssIndex = 0 */
    for (unsigned ac = 0u; ac < 4u; ++ac) {
        uint8_t *t = p + 4u + ac * 12u;
        put_le16(t + 0u, 0u);  /* UNI_CMD_EDCA_AC_PARM */
        put_le16(t + 2u, 12u);
        t[4] = (uint8_t)ac;
        t[5] = 0x0Fu; /* ucValidBitmap: CWmin | CWmax | TXOP | AIFSN */
        t[6] = ap->has_wmm ? ap->edca_ecw_min[ac] : def_ecw_min[ac];
        t[7] = ap->has_wmm ? ap->edca_ecw_max[ac] : def_ecw_max[ac];
        put_le16(t + 8u, ap->has_wmm ? ap->edca_txop[ac] : def_txop[ac]);
        t[10] = ap->has_wmm ? ap->edca_aifsn[ac] : def_aifsn[ac];
    }
    uint32_t st = 0xFFu, rl = 0u;
    int ok = submit_uni_cmd(a, 0x0004u, 0x07u, p, sizeof(p), 1u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0) && st == 0;
    wlog_str("edca ok="); wlog_hex((uint32_t)ok); wlog_str(" st="); wlog_hex(st);
    wlog_str(" wmm="); wlog_hex(ap->has_wmm); wlog_str("\r\n");
}

static void cmd_set_ampdu_global(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp)
{
    /* Verified against stock jinghu/dijun wlan_drv_gen4m_eap_6639.ko:
     *   wlanSetRxBaSize (0x027e38) -> wlanoidSetAddbaReject (0x037058, CMD 0x20, fgReject=0)
     *   -> nicUniCmdSetRxAmpdu (0x2275c8): `cmp w8,#0; cset w8,eq`
     *   writes byte[8] = !fgReject = 1 (ENABLE RX AMPDU / ACCEPT ADDBA) into cid=0x001F tag=1!
     *   v21 wrongly sent byte[8]=0 on tag=1, which commanded FW to reject all AP ADDBA Requests (ba_rx=0)!
     */
    uint8_t p[12];
    uint32_t st1 = 0xFFu, st2 = 0xFFu, rl = 0u;
    o1_build_ampdu_global_cmd(p, O1_BA_OFFLOAD_TAG_TX_AMPDU, 1);
    int ok1 = submit_uni_cmd(a, 0x001Fu, 0x07u, p, sizeof(p), 1u, &st1, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0) && st1 == 0;
    o1_build_ampdu_global_cmd(p, O1_BA_OFFLOAD_TAG_RX_AMPDU, 1);
    int ok2 = submit_uni_cmd(a, 0x001Fu, 0x07u, p, sizeof(p), 1u, &st2, rx_tmp, RX_EVT_SLOT_SZ, &rl, 250u, 0) && st2 == 0;
    wlog_str("ampdu tx="); wlog_hex((uint32_t)ok1); wlog_str("/"); wlog_hex(st1);
    wlog_str(" rx="); wlog_hex((uint32_t)ok2); wlog_str("/"); wlog_hex(st2);
    wlog_str(" en=1/1\r\n");
}

static void abort_ch_priv(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp)
{
    if (!a->ch_granted) return;
    uint8_t abt[16]; memset(abt, 0, sizeof(abt));
    put_le16(abt + 4, 1u); put_le16(abt + 6, 12u);
    abt[9] = a->ch_tok; abt[10] = a->cur_hw_band;
    (void)submit_uni_cmd(a, 0x0027u, 0x06u, abt, sizeof(abt), 0xFFu, NULL, rx_tmp, RX_EVT_SLOT_SZ, NULL, 50u, 0);
    a->ch_granted = 0;
}

static int run_wpa2_4way(O1_WIFI_ADAPTER *a, const uint8_t pmk[32], const uint8_t rsn_ie[22], uint8_t *rx_tmp)
{
    uint8_t eth[1600], snonce[32], ptk[48], gtk[16], m1_rep[8];
    memset(ptk, 0, sizeof(ptk)); memset(gtk, 0, sizeof(gtk)); memset(m1_rep, 0, sizeof(m1_rep));
    gen_snonce(snonce);
    uint8_t gtk_id = 1u;
    int got_m1 = 0, got_m3 = 0;
    uint32_t rx_dbg = 0;
    for (unsigned r = 0; r < 350u && !__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE); ++r) {
        const uint8_t *frm = NULL; uint32_t flen = 0; int ht = 0;
        if (!poll_any_rx(a, rx_tmp, &frm, &flen, &ht, 15u)) continue;
        if (!ht && flen >= 33u && frm[0] == 0xD0u && frm[24] == 3u && frm[25] == 0u) {
            handle_addba_request_host(a, frm, flen);
            continue;
        }
        uint32_t elen = 0;
        int eok = rx_to_eth(frm, flen, ht, eth, sizeof(eth), &elen);
        if (rx_dbg < 8u) {
            rx_dbg++;
            uint32_t et = (eok && elen >= 14u) ? (((uint32_t)eth[12] << 8) | eth[13]) : 0u;
            wlog_str("e4 rx ht="); wlog_hex((uint32_t)ht); wlog_str(" fl="); wlog_hex(flen);
            wlog_str(" eok="); wlog_hex((uint32_t)eok); wlog_str(" el="); wlog_hex(elen);
            wlog_str(" et="); wlog_hex(et); wlog_str("\r\n");
        }
        if (!eok || elen < 14u + 99u) continue;
        if (eth[12] != 0x88u || eth[13] != 0x8Eu) continue;
        const uint8_t *ep = eth + 14u;
        uint32_t eplen = 4u + (((uint32_t)ep[2] << 8) | ep[3]);
        if (ep[1] != 3u || eplen < 99u || 14u + eplen > elen || ep[4] != 2u) continue;
        uint16_t kinfo = (uint16_t)(((uint16_t)ep[5] << 8) | ep[6]);
        uint8_t kver = (uint8_t)(kinfo & 7u);
        int is_ack = (kinfo & (1u << 7)) != 0, is_mic = (kinfo & (1u << 8)) != 0;
        int is_inst = (kinfo & (1u << 6)) != 0, is_enc = (kinfo & (1u << 12)) != 0;
        uint16_t kdlen = (uint16_t)(((uint16_t)ep[97] << 8) | ep[98]);
        wlog_str("e4 ki="); wlog_hex(kinfo); wlog_str(" kd="); wlog_hex(kdlen); wlog_str("\r\n");

        if (is_ack && !is_mic && kver == 2u) {
            memcpy(m1_rep, ep + 9, 8u);
            if (o1_wpa2_prf384(pmk, a->cur_bssid, a->mac, ep + 17, snonce, ptk) != 0) break;
            uint8_t m2[14u + 99u + 22u]; memset(m2, 0, sizeof(m2));
            memcpy(m2, a->cur_bssid, 6u); memcpy(m2 + 6, a->mac, 6u); m2[12] = 0x88u; m2[13] = 0x8Eu;
            uint8_t *o = m2 + 14u;
            o[0] = 1u; o[1] = 3u; o[3] = 95u + 22u; o[4] = 2u; o[5] = 1u; o[6] = 0x0Au; o[8] = 0x10u;
            memcpy(o + 9, m1_rep, 8u); memcpy(o + 17, snonce, 32u);
            o[98] = 22u; memcpy(o + 99, rsn_ie, 22u);
            if (o1_wpa2_eapol_mic(ptk, 2u, o, 99u + 22u, o + 81) != 0) break;
            int m2_ok = tx0_send_eth(a, O1_WTBL_AP_IDX, 0, m2, sizeof(m2));
            for (unsigned w = 0; m2_ok == 1 && w < 200u; ++w) {
                if (rd32(a->bar0, REG_TX_BASE + 0x0Cu) == a->tx_data.cidx) break;
                KeStallExecutionProcessor(50);
            }
            wlog_str("eapol m1->m2 ok="); wlog_hex((uint32_t)m2_ok); wlog_str("\r\n");
            if (!got_m1) dump_tx0_dsh(a, "m2");
            got_m1 = (m2_ok == 1);
        } else if (got_m1 && is_ack && is_mic && is_inst && is_enc && kver == 2u && 99u + kdlen <= eplen) {
            uint8_t cmic[16];
            if (o1_wpa2_eapol_mic(ptk, 2u, ep, eplen, cmic) != 0 || !o1_ct_eq(cmic, ep + 81, 16u)) {
                wlog_str("eapol m3 mic_fail\r\n");
                o1_strcpy_n(a->detail, sizeof(a->detail), "eapol_m3_mic_fail"); break;
            }
            uint8_t plain[256]; size_t plen = 0;
            if (kdlen < 24u || kdlen > sizeof(plain) + 8u ||
                o1_wpa2_aes_unwrap(ptk + 16, ep + 99, kdlen, plain, sizeof(plain), &plen) != 0 ||
                !o1_wpa2_parse_gtk_kde(plain, plen, gtk, &gtk_id)) {
                o1_sec_zero(plain, sizeof(plain));
                wlog_str("eapol m3 gtk_fail\r\n");
                o1_strcpy_n(a->detail, sizeof(a->detail), "eapol_m3_gtk_fail"); break;
            }
            o1_sec_zero(plain, sizeof(plain));
            uint8_t m4[14u + 99u]; memset(m4, 0, sizeof(m4));
            memcpy(m4, a->cur_bssid, 6u); memcpy(m4 + 6, a->mac, 6u); m4[12] = 0x88u; m4[13] = 0x8Eu;
            uint8_t *o = m4 + 14u;
            o[0] = 1u; o[1] = 3u; o[3] = 95u; o[4] = 2u; o[5] = 3u; o[6] = 0x0Au;
            memcpy(o + 9, ep + 9, 8u);
            if (o1_wpa2_eapol_mic(ptk, 2u, o, 99u, o + 81) != 0) break;
            int m4_ok = tx0_send_eth(a, O1_WTBL_AP_IDX, 0, m4, sizeof(m4));
            wlog_str("eapol m3->m4 ok="); wlog_hex((uint32_t)m4_ok); wlog_str("\r\n");
            if (m4_ok != 1) break;
            o1_sleep_ms(35);
            static const uint8_t bcast[6] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF };
            int k1 = cmd_install_key(a, O1_WTBL_AP_IDX, a->cur_bssid, 1, 0u, ptk + 32, rx_tmp);
            int k2 = cmd_install_key(a, O1_WTBL_BMC_IDX, bcast, 0, gtk_id, gtk, rx_tmp);
            wlog_str("eapol keys ptk="); wlog_hex((uint32_t)k1); wlog_str(" gtk="); wlog_hex((uint32_t)k2); wlog_str("\r\n");
            got_m3 = k1;
            if (k1) memcpy(a->cur_ptk, ptk, 48u);
            else o1_strcpy_n(a->detail, sizeof(a->detail), "install_ptk_fail");
            break;
        }
    }
    o1_sec_zero(snonce, sizeof(snonce)); o1_sec_zero(ptk, sizeof(ptk)); o1_sec_zero(gtk, sizeof(gtk));
    if (!got_m3 && a->detail[0] == '\0') o1_strcpy_n(a->detail, sizeof(a->detail), got_m1 ? "eapol_m3_timeout" : "eapol_m1_timeout");
    return got_m3;
}

#ifndef O1WIFI_WDI_MODE
static void handle_connected_eapol_gtk(O1_WIFI_ADAPTER *a, const uint8_t *eth, uint32_t elen, uint8_t *rx_tmp)
{
    if (!a->use_enc || !a->keys_ready || elen < 14u + 99u) return;
    if (eth[12] != 0x88u || eth[13] != 0x8Eu) return;
    const uint8_t *ep = eth + 14u;
    uint32_t eplen = 4u + (((uint32_t)ep[2] << 8) | ep[3]);
    if (ep[1] != 3u || eplen < 99u || 14u + eplen > elen || ep[4] != 2u) return;
    uint16_t kinfo = (uint16_t)(((uint16_t)ep[5] << 8) | ep[6]);
    uint8_t kver = (uint8_t)(kinfo & 7u);
    int is_pw = (kinfo & (1u << 3)) != 0;
    int is_inst = (kinfo & (1u << 6)) != 0;
    int is_ack = (kinfo & (1u << 7)) != 0, is_mic = (kinfo & (1u << 8)) != 0, is_enc = (kinfo & (1u << 12)) != 0;
    uint16_t kdlen = (uint16_t)(((uint16_t)ep[97] << 8) | ep[98]);
    if (a->eapol_conn_logged < 16u) {
        a->eapol_conn_logged++;
        wlog_str("eapol_c ki="); wlog_hex(kinfo); wlog_str(" kd="); wlog_hex(kdlen); wlog_str("\r\n");
    }

    /* Pairwise 4-way PTK rekey while connected */
    if (is_pw && a->has_saved_pmk) {
        if (is_ack && !is_mic && kver == 2u) {
            uint8_t snonce[32], nptk[48];
            gen_snonce(snonce);
            if (o1_wpa2_prf384(a->saved_pmk, a->cur_bssid, a->mac, ep + 17, snonce, nptk) == 0) {
                uint8_t m2[14u + 99u + 22u]; memset(m2, 0, sizeof(m2));
                memcpy(m2, a->cur_bssid, 6u); memcpy(m2 + 6, a->mac, 6u); m2[12] = 0x88u; m2[13] = 0x8Eu;
                uint8_t *o = m2 + 14u;
                o[0] = 1u; o[1] = 3u; o[3] = 95u + 22u; o[4] = 2u; o[5] = 1u; o[6] = 0x0Au; o[8] = 0x10u;
                memcpy(o + 9, ep + 9, 8u); memcpy(o + 17, snonce, 32u);
                o[98] = 22u; memcpy(o + 99, a->cur_rsn_ie, 22u);
                if (o1_wpa2_eapol_mic(nptk, 2u, o, 99u + 22u, o + 81) == 0) {
                    memcpy(a->rekey_ptk, nptk, 48u);
                    a->rekey_in_prog = 1;
                    int ok = tx0_send_eth(a, O1_WTBL_AP_IDX, 1, m2, sizeof(m2));
                    wlog_str("ptk_rk m1->m2 ok="); wlog_hex((uint32_t)ok); wlog_str("\r\n");
                    wlog_flush();
                }
            }
            o1_sec_zero(snonce, sizeof(snonce)); o1_sec_zero(nptk, sizeof(nptk));
        } else if (a->rekey_in_prog && is_ack && is_mic && is_inst && is_enc && kver == 2u && 99u + kdlen <= eplen) {
            uint8_t cmic[16];
            if (o1_wpa2_eapol_mic(a->rekey_ptk, 2u, ep, eplen, cmic) == 0 && o1_ct_eq(cmic, ep + 81, 16u)) {
                uint8_t plain[256], gtk[16], gtk_id = 1u;
                size_t plen = 0;
                int has_gtk = (kdlen >= 24u && kdlen <= sizeof(plain) + 8u &&
                               o1_wpa2_aes_unwrap(a->rekey_ptk + 16, ep + 99, kdlen, plain, sizeof(plain), &plen) == 0 &&
                               o1_wpa2_parse_gtk_kde(plain, plen, gtk, &gtk_id));
                o1_sec_zero(plain, sizeof(plain));
                uint8_t m4[14u + 99u]; memset(m4, 0, sizeof(m4));
                memcpy(m4, a->cur_bssid, 6u); memcpy(m4 + 6, a->mac, 6u); m4[12] = 0x88u; m4[13] = 0x8Eu;
                uint8_t *o = m4 + 14u;
                o[0] = 1u; o[1] = 3u; o[3] = 95u; o[4] = 2u; o[5] = 3u; o[6] = 0x0Au;
                memcpy(o + 9, ep + 9, 8u);
                if (o1_wpa2_eapol_mic(a->rekey_ptk, 2u, o, 99u, o + 81) == 0) {
                    (void)tx0_send_eth(a, O1_WTBL_AP_IDX, 1, m4, sizeof(m4));
                    o1_sleep_ms(20);
                    int k1 = cmd_install_key(a, O1_WTBL_AP_IDX, a->cur_bssid, 1, 0u, a->rekey_ptk + 32, rx_tmp);
                    int k2 = 1;
                    if (has_gtk) {
                        static const uint8_t bcast[6] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF };
                        k2 = cmd_install_key(a, O1_WTBL_BMC_IDX, bcast, 0, gtk_id, gtk, rx_tmp);
                    }
                    if (k1) memcpy(a->cur_ptk, a->rekey_ptk, 48u);
                    a->rekey_in_prog = 0;
                    o1_sec_zero(a->rekey_ptk, sizeof(a->rekey_ptk));
                    wlog_str("ptk_rk m3->m4 ptk="); wlog_hex((uint32_t)k1); wlog_str(" gtk="); wlog_hex((uint32_t)k2); wlog_str("\r\n");
                    wlog_flush();
                }
                o1_sec_zero(gtk, sizeof(gtk));
            }
        }
        return;
    }

    if (is_pw || !is_ack || !is_mic || !is_enc || 99u + kdlen > eplen) return;
    uint8_t cmic[16];
    if (o1_wpa2_eapol_mic(a->cur_ptk, kver, ep, eplen, cmic) != 0 ||
        !o1_ct_eq(cmic, ep + 81, 16u)) return;
    uint8_t plain[256], gtk[16], gtk_id = 1u;
    size_t plen = 0;
    int ok = (kdlen >= 24u && kdlen <= sizeof(plain) + 8u &&
              o1_wpa2_aes_unwrap(a->cur_ptk + 16, ep + 99, kdlen, plain, sizeof(plain), &plen) == 0 &&
              o1_wpa2_parse_gtk_kde(plain, plen, gtk, &gtk_id));
    o1_sec_zero(plain, sizeof(plain));
    if (!ok) { o1_sec_zero(gtk, sizeof(gtk)); return; }
    static const uint8_t bcast[6] = { 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF };
    int ik = cmd_install_key(a, O1_WTBL_BMC_IDX, bcast, 0, gtk_id, gtk, rx_tmp);
    o1_sec_zero(gtk, sizeof(gtk));
    uint8_t g2[14u + 99u]; memset(g2, 0, sizeof(g2));
    memcpy(g2, a->cur_bssid, 6u); memcpy(g2 + 6, a->mac, 6u); g2[12] = 0x88u; g2[13] = 0x8Eu;
    uint8_t *o = g2 + 14u;
    o[0] = 1u; o[1] = 3u; o[3] = 95u; o[4] = 2u; o[5] = 3u; o[6] = kver;
    memcpy(o + 9, ep + 9, 8u);
    if (o1_wpa2_eapol_mic(a->cur_ptk, kver, o, 99u, o + 81) == 0) {
        (void)tx0_send_eth(a, O1_WTBL_AP_IDX, 1, g2, sizeof(g2));
    }
    wlog_str("gtk_rekey id="); wlog_hex(gtk_id); wlog_str(" ok="); wlog_hex((uint32_t)ik); wlog_str("\r\n");
    wlog_flush();
}
#endif

static void init_rx_slab(O1_WIFI_ADAPTER *a)
{
    KeInitializeSpinLock(&a->RxSlabLock);
    a->rx_slab_ready = 0u;
    uint8_t *va = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, (size_t)O1_RX_SLAB_CNT * O1_RX_SLAB_STRIDE, O1WIFI_POOL_TAG);
    if (!va || (((uintptr_t)va & 0xFFFu) != 0u)) {
        if (va) ExFreePoolWithTag(va, O1WIFI_POOL_TAG);
        return;
    }
    a->rx_slab_va = va;
    uint32_t built = 0u;
    for (uint32_t i = 0u; i < O1_RX_SLAB_CNT; ++i) {
        MDL *m = NdisAllocateMdl(a->MiniportHandle, va + (size_t)i * O1_RX_SLAB_STRIDE, 1600u);
        if (!m) break;
        a->rx_slab_mdls[i] = m;
        built++;
    }
    if (built == 0u) {
        ExFreePoolWithTag(va, O1WIFI_POOL_TAG);
        a->rx_slab_va = NULL;
        return;
    }
    o1_rx_slab_init(&a->rx_slab, built);
    a->rx_slab_ready = built;
}

static void destroy_rx_slab(O1_WIFI_ADAPTER *a)
{
    uint32_t cnt = a->rx_slab_ready;
    a->rx_slab_ready = 0u;
    for (uint32_t i = 0u; i < cnt; ++i) {
        if (a->rx_slab_mdls[i]) {
            NdisFreeMdl(a->rx_slab_mdls[i]);
            a->rx_slab_mdls[i] = NULL;
        }
    }
    if (a->rx_slab_va) {
        ExFreePoolWithTag(a->rx_slab_va, O1WIFI_POOL_TAG);
        a->rx_slab_va = NULL;
    }
}

static void release_rx_slab_slot(O1_WIFI_ADAPTER *a, uint32_t idx)
{
    if (!a) return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->RxSlabLock);
    (void)o1_rx_slab_push(&a->rx_slab, idx);
    KeReleaseSpinLock(&a->RxSlabLock, irql);
}

static void free_rx_nbl_chain(NET_BUFFER_LIST *nbls)
{
    while (nbls) {
        NET_BUFFER_LIST *next = nbls->Next;
        uintptr_t tag = (uintptr_t)nbls->MiniportReserved[1];
        if ((tag & O1_RX_SLAB_MASK) == O1_RX_SLAB_TAG) {
#ifdef O1WIFI_WDI_MODE
            O1_WIFI_ADAPTER *owner = g_adapter;
#else
            O1_WIFI_ADAPTER *owner = (O1_WIFI_ADAPTER *)nbls->MiniportReserved[0];
#endif
            uint32_t idx = (uint32_t)(tag & 0xFFFFu);
            NdisFreeNetBufferList(nbls);
            release_rx_slab_slot(owner, idx);
        } else {
#ifdef O1WIFI_WDI_MODE
            uint8_t *raw = (uint8_t *)nbls->MiniportReserved[1];
            MDL *mdl = raw ? *(MDL **)raw : NULL;
            NdisFreeNetBufferList(nbls);
            if (mdl) NdisFreeMdl(mdl);
            if (raw) ExFreePoolWithTag(raw, O1WIFI_POOL_TAG);
#else
            PVOID buf = nbls->MiniportReserved[0];
            MDL *mdl  = (MDL *)nbls->MiniportReserved[1];
            NdisFreeNetBufferList(nbls);
            if (mdl) NdisFreeMdl(mdl);
            if (buf) ExFreePoolWithTag(buf, O1WIFI_POOL_TAG);
#endif
        }
        nbls = next;
    }
}

#ifndef O1WIFI_WDI_MODE
static NET_BUFFER_LIST *alloc_rx_nbl(O1_WIFI_ADAPTER *a, uint8_t *buf, uint32_t elen)
{
    MDL *mdl = NdisAllocateMdl(a->MiniportHandle, buf, elen);
    if (!mdl) { ExFreePoolWithTag(buf, O1WIFI_POOL_TAG); return NULL; }
    NET_BUFFER_LIST *nbl = NdisAllocateNetBufferAndNetBufferList(a->RxNblPool, 0, 0, mdl, 0, elen);
    if (!nbl) { NdisFreeMdl(mdl); ExFreePoolWithTag(buf, O1WIFI_POOL_TAG); return NULL; }
    nbl->Next = NULL;
    nbl->MiniportReserved[0] = buf;
    nbl->MiniportReserved[1] = mdl;
    return nbl;
}
#endif

static NET_BUFFER_LIST *alloc_rx_nbl_from_slab_or_heap(O1_WIFI_ADAPTER *a, const void *src, uint32_t elen, int from_dma)
{
    if (elen < 14u || elen > 1600u) return NULL;
    if (a->rx_slab_ready > 0u) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->RxSlabLock);
        int idx = o1_rx_slab_pop(&a->rx_slab);
        KeReleaseSpinLock(&a->RxSlabLock, irql);
        if (idx >= 0) {
            uint8_t *buf = a->rx_slab_va + (size_t)(uint32_t)idx * O1_RX_SLAB_STRIDE;
            MDL *mdl = a->rx_slab_mdls[(uint32_t)idx];
            if (from_dma) o1_dma_read(buf, src, elen);
            else memcpy(buf, src, elen);
            mdl->ByteCount = elen;
            NET_BUFFER_LIST *nbl = NdisAllocateNetBufferAndNetBufferList(a->RxNblPool, 0, 0, mdl, 0, elen);
            if (nbl) {
                nbl->Next = NULL;
#ifndef O1WIFI_WDI_MODE
                nbl->MiniportReserved[0] = a;
#endif
                nbl->MiniportReserved[1] = (PVOID)(O1_RX_SLAB_TAG | (uintptr_t)(uint32_t)idx);
                a->rx_slab_hits++;
                return nbl;
            }
            release_rx_slab_slot(a, (uint32_t)idx);
            return NULL;
        }
    }
#ifdef O1WIFI_WDI_MODE
    uint8_t *raw = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, elen + 16u, O1WIFI_POOL_TAG);
    if (!raw) return NULL;
    uint8_t *buf = raw + 16u;
    if (from_dma) o1_dma_read(buf, src, elen);
    else memcpy(buf, src, elen);
    MDL *mdl = NdisAllocateMdl(a->MiniportHandle, buf, elen);
    if (!mdl) { ExFreePoolWithTag(raw, O1WIFI_POOL_TAG); return NULL; }
    *(MDL **)raw = mdl;
    NET_BUFFER_LIST *nbl = NdisAllocateNetBufferAndNetBufferList(a->RxNblPool, 0, 0, mdl, 0, elen);
    if (!nbl) { NdisFreeMdl(mdl); ExFreePoolWithTag(raw, O1WIFI_POOL_TAG); return NULL; }
    nbl->Next = NULL;
    nbl->MiniportReserved[1] = raw;
    a->rx_slab_fallback++;
    return nbl;
#else
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, elen, O1WIFI_POOL_TAG);
    if (!buf) return NULL;
    if (from_dma) o1_dma_read(buf, src, elen);
    else memcpy(buf, src, elen);
    a->rx_slab_fallback++;
    return alloc_rx_nbl(a, buf, elen);
#endif
}

static void rx_ba_reset_all(O1_WIFI_ADAPTER *a)
{
    for (uint32_t tid = 0u; tid < O1_RX_BA_TIDS; ++tid) {
        o1_ba_drop_all(&a->rx_ba[tid], free_rx_nbl_chain);
    }
    memset(&a->rx_ba_st, 0, sizeof(a->rx_ba_st));
}

static void flush_rx_nbl_batch(O1_WIFI_ADAPTER *a, NET_BUFFER_LIST **head, NET_BUFFER_LIST **tail, uint32_t *cnt)
{
    if (*head && *cnt > 0u) {
#ifdef O1WIFI_WDI_MODE
        NET_BUFFER_LIST *cur = *head;
        while (cur) {
            NET_BUFFER_LIST *next = cur->Next;
            cur->Next = NULL;
            a->rx_pkts++;
            if (cur->FirstNetBuffer) a->rx_octets += cur->FirstNetBuffer->DataLength;
            if (o1w_shim_rx_deliver_nbl(&a->wdi_shim, 1U, O1W_WDI_EXT_TID_NON_QOS, (O1W_NET_BUFFER_LIST *)cur, (O1W_S32)a->cur_rssi) != O1W_NDIS_STATUS_SUCCESS) {
                free_rx_nbl_chain(cur);
            }
            cur = next;
        }
#else
        for (NET_BUFFER_LIST *cur = *head; cur; cur = cur->Next) {
            a->rx_pkts++;
            if (cur->FirstNetBuffer) a->rx_octets += cur->FirstNetBuffer->DataLength;
        }
        NdisMIndicateReceiveNetBufferLists(a->MiniportHandle, *head, 0, *cnt, 0);
#endif
        *head = NULL; *tail = NULL; *cnt = 0u;
    }
}

static void handle_ba_offload_event(O1_WIFI_ADAPTER *a, const uint8_t *rx_tmp, uint32_t rl)
{
    /* Verified from stock dijun nicUniEventBaOffload (eid=0x2C, TLVs start at +0x30):
     *   tag=0: RX ADDBA (widx=+4, win_size=+6, ssn<<4=+10, tid=+13)
     *   tag=1: RX DELBA (widx=+4, tid=+6)
     *   tag=2: TX ADDBA
     */
    if (rl < 0x34u) return;
    uint32_t end = 0x20u + get_le16(rx_tmp + 0x20u);
    if (end > rl) end = rl;
    NET_BUFFER_LIST *f_head = NULL, *f_tail = NULL;
    uint32_t f_cnt = 0u;
    for (uint32_t p = 0x30u; p + 4u <= end; ) {
        uint16_t tag = get_le16(rx_tmp + p), tlen = get_le16(rx_tmp + p + 2u);
        if (tlen < 4u || p + tlen > end) break;
        if (tag == 0u && tlen >= 14u) {
            uint8_t widx = rx_tmp[p + 4u];
            uint16_t ws  = get_le16(rx_tmp + p + 6u);
            uint16_t ssn = (uint16_t)((get_le16(rx_tmp + p + 10u) >> 4) & 0x0FFFu);
            uint8_t tid  = rx_tmp[p + 13u];
            a->ba_rx_cnt++;
            if (widx == O1_WTBL_AP_IDX && tid < O1_RX_BA_TIDS) {
                o1_ba_init(&a->rx_ba[tid], ssn, ws, &f_head, &f_tail, &f_cnt);
            }
            if (a->ba_ev_logged < 16u) {
                a->ba_ev_logged++;
                wlog_str("ba_rx w="); wlog_hex(widx); wlog_str(" tid="); wlog_hex(tid);
                wlog_str(" ws="); wlog_hex(ws); wlog_str(" ssn="); wlog_hex(ssn); wlog_str("\r\n");
                if (a->ba_rx_cnt == 1u) wlog_flush();
            }
        } else if (tag == 1u && tlen >= 7u) {
            uint8_t widx = rx_tmp[p + 4u], tid = rx_tmp[p + 6u];
            a->ba_del_cnt++;
            if (widx == O1_WTBL_AP_IDX && tid < O1_RX_BA_TIDS) {
                o1_ba_flush_all(&a->rx_ba[tid], &f_head, &f_tail, &f_cnt);
                a->rx_ba[tid].active = 0;
            }
            if (a->ba_ev_logged < 16u) {
                a->ba_ev_logged++;
                wlog_str("ba_del w="); wlog_hex(widx); wlog_str(" tid="); wlog_hex(tid); wlog_str("\r\n");
            }
        } else if (tag == 2u) {
            a->ba_tx_cnt++;
            if (a->ba_ev_logged < 16u) {
                a->ba_ev_logged++;
                wlog_str("ba_tx w="); wlog_hex((tlen >= 5u) ? rx_tmp[p + 4u] : 0u);
                wlog_str(" t="); wlog_hex((tlen >= 11u) ? rx_tmp[p + 10u] : 0u); wlog_str("\r\n");
            }
        }
        p += tlen;
    }
    if (f_head && f_cnt > 0u) {
        if (a->MiniportHandle && a->RxNblPool && !__atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE))
            flush_rx_nbl_batch(a, &f_head, &f_tail, &f_cnt);
        else
            free_rx_nbl_chain(f_head);
    }
}

static void handle_fw_drop_ssn_event(O1_WIFI_ADAPTER *a, const uint8_t *rx_tmp, uint32_t rl)
{
    /* Verified from stock dijun nicUniEventFwDropSSN (0x233ab0, eid=0x62) & nicEventHandleFwDropSSN (0x0fdd7c):
     *   TLV tag=0: byte[4] = count (<=10), followed at +8 by count x 8B records:
     *   rec[0..1]=u2Ssn (12-bit), rec[2]=ucTid, rec[3]=ucWlanIdx, rec[4]=ucReason
     */
    if (rl < 0x34u) return;
    uint32_t end = 0x20u + get_le16(rx_tmp + 0x20u);
    if (end > rl) end = rl;
    NET_BUFFER_LIST *f_head = NULL, *f_tail = NULL;
    uint32_t f_cnt = 0u;
    LONGLONG now_qpc = KeQueryPerformanceCounter(NULL);
    for (uint32_t p = 0x30u; p + 4u <= end; ) {
        uint16_t tag = get_le16(rx_tmp + p), tlen = get_le16(rx_tmp + p + 2u);
        if (tlen < 4u || p + tlen > end) break;
        if (tag == 0u && tlen >= 16u) {
            uint8_t cnt = rx_tmp[p + 4u];
            if (cnt > 10u) cnt = 10u;
            for (uint32_t i = 0u; i < (uint32_t)cnt && (8u + (i + 1u) * 8u) <= tlen; ++i) {
                const uint8_t *rec = rx_tmp + p + 8u + i * 8u;
                uint16_t ssn  = get_le16(rec) & 0x0FFFu;
                uint8_t  tid  = rec[2];
                uint8_t  widx = rec[3];
                if (widx == O1_WTBL_AP_IDX && tid < O1_RX_BA_TIDS && a->rx_ba[tid].active) {
                    o1_ba_bar(&a->rx_ba[tid], o1_ba_next_sn(ssn), now_qpc, &f_head, &f_tail, &f_cnt, &a->rx_ba_st);
                    a->fw_drop_ssn_cnt++;
                }
            }
        }
        p += tlen;
    }
    if (f_head && f_cnt > 0u) {
        if (a->MiniportHandle && a->RxNblPool && !__atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE))
            flush_rx_nbl_batch(a, &f_head, &f_tail, &f_cnt);
        else
            free_rx_nbl_chain(f_head);
    }
}

static uint32_t drain_rx_evt_connected(O1_WIFI_ADAPTER *a, uint8_t *rx_tmp, uint8_t *eth_buf)
{
    uint32_t work = 0u, rl = 0u;
    for (unsigned i = 0; i < RX_EVT_CNT; ++i) {
        if (!poll_rx(a, &a->rx_evt, rx_tmp, RX_EVT_SLOT_SZ, &rl, 0u)) break;
        work++;
        if (rl < 4u) continue;
        uint32_t dw0 = get_le32(rx_tmp), pt = dw0 >> 27;
        if (pt == 6u) {
            (void)process_rx6_tok_free(a, rx_tmp, rl);
            continue;
        }
        const uint8_t *frm = NULL; uint32_t flen = 0; int ht = 0;
        if (decode_rx_payload(rx_tmp, rl, &frm, &flen, &ht)) {
            if (!ht && flen >= 26u && (frm[0] == 0xC0u || frm[0] == 0xA0u) &&
                o1_memcmp_c(frm + 16, a->cur_bssid, 6u) == 0) {
                wlog_str("ap_deauth fc="); wlog_hex(frm[0]);
                wlog_str(" rsn="); wlog_hex(get_le16(frm + 24)); wlog_str("\r\n");
                wlog_flush();
                a->deauth_seen = 1;
            } else if (!ht && flen >= 20u && frm[0] == 0x84u) {
                /* 802.11 Block Ack Request (BAR) on RX6 */
                uint8_t btid = (uint8_t)(get_le16(frm + 16u) >> 12);
                uint16_t bssn = (uint16_t)((get_le16(frm + 18u) >> 4) & 0x0FFFu);
                if (btid < O1_RX_BA_TIDS && a->rx_ba[btid].active) {
                    NET_BUFFER_LIST *fh = NULL, *ft = NULL; uint32_t fc = 0u;
                    o1_ba_bar(&a->rx_ba[btid], bssn, KeQueryPerformanceCounter(NULL), &fh, &ft, &fc, &a->rx_ba_st);
                    if (fh && fc > 0u) {
                        if (a->MiniportHandle && a->RxNblPool && !__atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE))
                            flush_rx_nbl_batch(a, &fh, &ft, &fc);
                        else
                            free_rx_nbl_chain(fh);
                    }
                }
            } else if (!ht && flen >= 33u && frm[0] == 0xD0u && frm[24] == 3u && frm[25] == 0u &&
                       o1_memcmp_c(frm + 16, a->cur_bssid, 6u) == 0) {
                handle_addba_request_host(a, frm, flen);
            } else if (eth_buf) {
                uint32_t elen = 0;
                if (rx_to_eth(frm, flen, ht, eth_buf, 1600u, &elen)) {
                    if (elen >= 14u && eth_buf[12] == 0x88u && eth_buf[13] == 0x8Eu)
#ifdef O1WIFI_WDI_MODE
                    {
                        wlog_str("wdi_rx_eapol_ev l="); wlog_hex(elen); wlog_str("\r\n"); wlog_flush();
                        indicate_rx_eth(a, eth_buf, elen);
                    }
#else
                        handle_connected_eapol_gtk(a, eth_buf, elen, rx_tmp);
#endif
                    else
                        indicate_rx_eth(a, eth_buf, elen);
                }
            }
        } else if (pt == 7u && rl >= 0x2Cu) {
            uint8_t eid = rx_tmp[0x24u];
            if (eid == 0x2Cu) {
                handle_ba_offload_event(a, rx_tmp, rl);
            } else if (eid == 0x62u) {
                handle_fw_drop_ssn_event(a, rx_tmp, rl);
            } else if (eid == 0x0Bu) {
                if (a->sleep_ev_logged < 2u) {
                    a->sleep_ev_logged++;
                    wlog_str("fw_sleep b34="); wlog_hex((rl >= 0x38u) ? get_le32(rx_tmp + 0x34u) : 0u); wlog_str("\r\n");
                }
            } else {
#ifdef O1WIFI_WDI_MODE
                if (eid == 0x91u && rl >= 0x34u) {
                    uint32_t cb30 = get_le32(rx_tmp + 0x30u);
                    int was_deg = a->coex_degraded;
                    a->last_coex_b30 = cb30;
                    if (o1w_coex_b30_is_degraded(cb30)) {
                        a->coex_degraded = 1;
                    } else if (o1w_coex_b30_is_normal(cb30)) {
                        a->coex_degraded = 0;
                        if (was_deg && a->state == O1WIFI_STATE_CONNECTED) a->coex_recovered_pending = 1;
                    }
                }
#endif
                if (a->fw_ev_logged < 32u && (eid != 4u || a->fw_ev_logged < 8u)) {
                    a->fw_ev_logged++;
                    wlog_str("fw_ev eid="); wlog_hex(eid); wlog_str(" rl="); wlog_hex(rl);
                    if (rl >= 0x34u) { wlog_str(" b30="); wlog_hex(get_le32(rx_tmp + 0x30u)); }
                    if (rl >= 0x38u) { wlog_str(" b34="); wlog_hex(get_le32(rx_tmp + 0x34u)); }
                    if (eid == 4u && rl > 0x38u) {
                        uint32_t mlen = rl - 0x38u; if (mlen > 64u) mlen = 64u;
                        wlog_str(" ["); wlog_ascii_sanitized(rx_tmp + 0x38u, mlen); wlog_str("]");
                    }
                    wlog_str("\r\n");
                }
            }
        }
    }
    return work;
}

/* Zero-intermediate RX fast-path: single aligned 64-bit DMA read + Per-TID BA Reorder + batched NDIS & doorbell */
static uint32_t drain_rx_ring_fast(O1_WIFI_ADAPTER *a, DMA_RING *r, uint8_t *rx_tmp, uint8_t *eth_buf,
                                   NET_BUFFER_LIST **b_head, NET_BUFFER_LIST **b_tail, uint32_t *b_cnt,
                                   uint32_t *s_drx_log, LONGLONG now_qpc)
{
    uint32_t reg = REG_RX_BASE + r->hw_idx * 0x10u;
    uint32_t got = 0u, dirty = 0u;
    int can_ind = (a->MiniportHandle != NULL && a->RxNblPool != NULL &&
                   !__atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE));

    for (uint32_t burst = 0u; burst < r->cnt; ++burst) {
        uint32_t idx = r->didx_sw;
        __asm__ volatile("dsb ld" ::: "memory");
        uint32_t ctrl = r->descs[idx].ctrl;
        if ((ctrl & (1u << 31)) == 0u) break;
        got++;

        uint32_t n = (ctrl >> 16) & 0x3FFFu;
        if (n > r->slot_sz) n = r->slot_sz;
        const uint8_t *slot = r->bufs + (size_t)idx * r->slot_sz;

        int handled_fast = 0;
        if (n >= 40u) {
            const volatile uint32_t *dw = (const volatile uint32_t *)slot;
            uint32_t dw0 = dw[0], dw1 = dw[1], dw2 = dw[2], dw3 = dw[3], dw4 = dw[4];
            uint32_t pt  = dw0 >> 27, sub = (dw0 >> 16) & 0x380Fu;
            uint32_t rxb = dw0 & 0xFFFFu;
            int ht = (dw2 & (1u << 7)) != 0;
            if (ht && (pt == 2u || (pt == 7u && sub == 0x3801u)) && rxb >= 40u && rxb <= n) {
                uint32_t grps = (dw1 >> 16) & 0x1Fu;
                uint32_t off = 32u, g3_off = 0u;
                if (grps & 0x08u) off += 16u;
                if (grps & 0x01u) off += 16u;
                if (grps & 0x02u) off += 16u;
                if (grps & 0x04u) { g3_off = off; off += 16u; }
                if (grps & 0x10u) off += 96u;
                off += (dw2 >> 12) & 0x0Eu;
                if (off + 14u <= rxb) {
                    uint32_t flen = rxb - off;
                    uint16_t et = (uint16_t)(((uint16_t)((const volatile uint8_t *)slot)[off + 12u] << 8) |
                                             ((const volatile uint8_t *)slot)[off + 13u]);
                    if (et != 0x888Eu && flen <= 1536u) {
                        handled_fast = 1;
                        if (g3_off && g3_off + 16u <= rxb && (dw3 & 0x00020000u) == 0u) {
                            a->last_rxv0 = *(const volatile uint32_t *)(slot + g3_off);
                            a->last_rxv3 = *(const volatile uint32_t *)(slot + g3_off + 12u);
                        }
                        if (can_ind) {
#ifdef O1WIFI_WDI_MODE
                            NET_BUFFER_LIST *nbl = NULL;
                            o1_dma_read(eth_buf, slot + off, flen);
                            uint8_t f80211[1600];
                            uint32_t wlen = wdi_eth_to_80211(a->cur_bssid, eth_buf, flen, f80211, sizeof(f80211), a->wdi_rx_seq++);
                            if (wlen > 0u) nbl = alloc_rx_nbl_from_slab_or_heap(a, f80211, wlen, 0);
#else
                            NET_BUFFER_LIST *nbl = alloc_rx_nbl_from_slab_or_heap(a, slot + off, flen, 1);
#endif
                            if (nbl) {
                                /* Connac3 RXD v3 (verified from nic_rxd_v3_fill_rfb 0x234f68..0x234fa8 & nicRxFillRFB 0x100ef0):
                                 *   DW3[17:16] A1_TYPE: 1=Unicast(UC2ME), 2=Multicast, 3=Broadcast -> Unicast iff (dw3 & 0x20000)==0
                                 *   Group 4 (at slot+32) = (grps & 0x08) -> SeqCtrl at slot+40 (>>4 = 12-bit SN)
                                 *   TID = DW4[6:3], PayloadFormat = DW4[1:0]
                                 */
                                int is_ucast = ((dw3 & 0x00020000u) == 0u);
                                uint8_t tid = (uint8_t)((dw4 >> 3) & 0x0Fu);
                                uint8_t pf  = (uint8_t)(dw4 & 0x03u);
                                uint16_t g4_fc = ((grps & 0x08u) && n >= 42u)
                                    ? (*(const volatile uint16_t *)(slot + 32u)) : 0u;
                                int is_qos_fc = ((g4_fc & 0x008Cu) == 0x0088u); /* Type=Data(2), Subtype bit3=QoS */
                                int has_sn  = (is_ucast && is_qos_fc && (grps & 0x08u) && n >= 42u);
                                uint16_t ssn = has_sn ? (uint16_t)((*(const volatile uint16_t *)(slot + 40u)) >> 4) : 0u;
                                int do_reord = (a->use_qos && has_sn && tid < O1_RX_BA_TIDS && a->rx_ba[tid].active);
                                if (*s_drx_log < 4u) {
                                    (*s_drx_log)++;
                                    wlog_str("drx ht=1 et="); wlog_hex(et);
                                    wlog_str(" l="); wlog_hex(flen);
                                    wlog_str(" d3="); wlog_hex(dw3);
                                    wlog_str(" g="); wlog_hex(grps);
                                    wlog_str(" t="); wlog_hex(tid);
                                    wlog_str(" sn="); wlog_hex(ssn); wlog_str("\r\n");
                                }
                                if (do_reord) {
                                    o1_ba_feed(&a->rx_ba[tid], ssn, pf, nbl, now_qpc,
                                               b_head, b_tail, b_cnt, free_rx_nbl_chain, &a->rx_ba_st);
                                } else {
                                    o1_ba_append_chain(nbl, nbl, 1u, b_head, b_tail, b_cnt);
                                }
                            }
                        }
                    }
                }
            }
        }

        if (!handled_fast) {
            uint32_t cp = (n < RX_EVT_SLOT_SZ) ? n : RX_EVT_SLOT_SZ;
            if (cp) o1_dma_read(rx_tmp, slot, cp);
            write_rx_desc_nodsb(r, idx);
            r->cidx = idx;
            r->didx_sw = (idx + 1u) % r->cnt;
            dirty++;

            const uint8_t *frm = NULL; uint32_t flen = 0u; int ht = 0;
            if (decode_rx_payload(rx_tmp, cp, &frm, &flen, &ht)) {
                if (!ht && flen >= 26u && (frm[0] == 0xC0u || frm[0] == 0xA0u) &&
                    o1_memcmp_c(frm + 16, a->cur_bssid, 6u) == 0) {
                    wlog_str("ap_deauth_d fc="); wlog_hex(frm[0]);
                    wlog_str(" rsn="); wlog_hex(get_le16(frm + 24)); wlog_str("\r\n");
                    wlog_flush();
                    a->deauth_seen = 1;
                } else if (!ht && flen >= 20u && frm[0] == 0x84u) {
                    /* 802.11 Block Ack Request (BAR) advances reorder window */
                    uint8_t btid = (uint8_t)(get_le16(frm + 16u) >> 12);
                    uint16_t bssn = (uint16_t)((get_le16(frm + 18u) >> 4) & 0x0FFFu);
                    if (btid < O1_RX_BA_TIDS && a->rx_ba[btid].active) {
                        o1_ba_bar(&a->rx_ba[btid], bssn, now_qpc, b_head, b_tail, b_cnt, &a->rx_ba_st);
                    }
                } else if (!ht && flen >= 33u && frm[0] == 0xD0u && frm[24] == 3u && frm[25] == 0u &&
                           o1_memcmp_c(frm + 16, a->cur_bssid, 6u) == 0) {
                    handle_addba_request_host(a, frm, flen);
                } else {
                    uint32_t elen = 0u;
                    if (rx_to_eth(frm, flen, ht, eth_buf, 1600u, &elen)) {
                        if (elen >= 14u && eth_buf[12] == 0x88u && eth_buf[13] == 0x8Eu) {
                            /* Flush any pending doorbell & NBL batch before EAPOL key exchange */
                            __asm__ volatile("dsb sy" ::: "memory");
                            wr32(a->bar0, reg + 0x08u, r->cidx);
                            dirty = 0u;
                            flush_rx_nbl_batch(a, b_head, b_tail, b_cnt);
#ifdef O1WIFI_WDI_MODE
                            wlog_str("wdi_rx_eapol l="); wlog_hex(elen); wlog_str("\r\n"); wlog_flush();
                            indicate_rx_eth(a, eth_buf, elen);
#else
                            handle_connected_eapol_gtk(a, eth_buf, elen, rx_tmp);
#endif
                        } else if (can_ind && elen >= 14u && elen <= 1536u) {
#ifdef O1WIFI_WDI_MODE
                            NET_BUFFER_LIST *nbl = NULL;
                            uint8_t f80211[1600];
                            uint32_t wlen = wdi_eth_to_80211(a->cur_bssid, eth_buf, elen, f80211, sizeof(f80211), a->wdi_rx_seq++);
                            if (wlen > 0u) nbl = alloc_rx_nbl_from_slab_or_heap(a, f80211, wlen, 0);
#else
                            NET_BUFFER_LIST *nbl = alloc_rx_nbl_from_slab_or_heap(a, eth_buf, elen, 0);
#endif
                            if (nbl) o1_ba_append_chain(nbl, nbl, 1u, b_head, b_tail, b_cnt);
                        }
                    }
                }
            }
        } else {
            write_rx_desc_nodsb(r, idx);
            r->cidx = idx;
            r->didx_sw = (idx + 1u) % r->cnt;
            dirty++;
        }

        if (dirty >= 32u) {
            __asm__ volatile("dsb sy" ::: "memory");
            wr32(a->bar0, reg + 0x08u, r->cidx);
            dirty = 0u;
        }
        if (*b_cnt >= 64u) {
            flush_rx_nbl_batch(a, b_head, b_tail, b_cnt);
        }
    }
    if (dirty > 0u) {
        __asm__ volatile("dsb sy" ::: "memory");
        wr32(a->bar0, reg + 0x08u, r->cidx);
    }
    return got;
}

#ifndef O1WIFI_WDI_MODE
static int execute_join_ex(O1_WIFI_ADAPTER *a, int use_saved_pmk)
{
    uint8_t ssid[32], psk[64], pmk[32];
    memset(ssid, 0, sizeof(ssid)); memset(psk, 0, sizeof(psk)); memset(pmk, 0, sizeof(pmk));
    uint8_t slen = 0, plen = 0;
    int has_pmk = 0;
    if (use_saved_pmk) {
        slen = a->cur_ssid_len;
        if (slen > 32u) slen = 32u;
        memcpy(ssid, a->cur_ssid, slen);
        if (a->has_saved_pmk) { memcpy(pmk, a->saved_pmk, 32u); has_pmk = 1; }
    } else {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
        slen = a->req_ssid_len; plen = a->req_psk_len;
        if (slen > 32u) slen = 32u;
        if (plen > 63u) plen = 63u;
        memcpy(ssid, a->req_ssid, slen);
        memcpy(psk, a->req_psk, plen);
        o1_sec_zero(a->req_psk, sizeof(a->req_psk));
        a->req_psk_len = 0;
        KeReleaseSpinLock(&a->Lock, irql);

        if (plen >= 8u) {
            if (o1_wpa2_pbkdf2(psk, plen, ssid, slen, pmk) != 0) {
                o1_sec_zero(psk, sizeof(psk)); o1_strcpy_n(a->detail, sizeof(a->detail), "pbkdf2_fail"); return 0;
            }
            memcpy(a->saved_pmk, pmk, 32u);
            a->has_saved_pmk = 1;
            has_pmk = 1;
        } else {
            o1_sec_zero(a->saved_pmk, sizeof(a->saved_pmk));
            a->has_saved_pmk = 0;
        }
        a->auto_rejoin_left = 2;
        o1_sec_zero(psk, sizeof(psk));
    }

    if (!wfdma_bringup_and_load_fw(a)) { o1_sec_zero(pmk, sizeof(pmk)); return 0; }
    uint8_t *rx_tmp = get_rx_tmp(a);
    flush_tx_q(a);
    rx_ba_reset_all(a);
    a->deauth_seen = 0;

    int idx = -1;
    for (int pass = 0; pass < 2 && idx < 0; ++pass) {
        if (pass == 1) run_full_scan(a, ssid, slen);
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
        for (uint32_t i = 0; i < a->scan_cnt; ++i) {
            if (a->scans[i].ssid_len == slen && o1_memcmp_c(a->scans[i].ssid, ssid, slen) == 0) {
                if (idx < 0 || a->scans[i].rssi > a->scans[idx].rssi) idx = (int)i;
            }
        }
        KeReleaseSpinLock(&a->Lock, irql);
    }
    if (idx < 0) { o1_sec_zero(pmk, sizeof(pmk)); o1_strcpy_n(a->detail, sizeof(a->detail), "ap_not_found"); return 0; }
    SCAN_ENTRY ap = a->scans[idx];
    if (ap.has_rsn && !ap.rsn.has_psk && ap.rsn.has_sae) { o1_sec_zero(pmk, sizeof(pmk)); o1_strcpy_n(a->detail, sizeof(a->detail), "wpa3_sae_only"); return 0; }
    if (ap.has_rsn && !has_pmk) { o1_sec_zero(pmk, sizeof(pmk)); o1_strcpy_n(a->detail, sizeof(a->detail), "psk_required"); return 0; }

    int is5g = (ap.ch > 14u);
    uint8_t rf_band = is5g ? 2u : 1u, hw_band = is5g ? 1u : 0u;
    memcpy(a->cur_bssid, ap.bssid, 6u);
    memcpy(a->cur_ssid, ssid, slen); a->cur_ssid[slen] = '\0'; a->cur_ssid_len = slen;
    a->cur_ch = ap.ch; a->cur_hw_band = hw_band; a->cur_rssi = ap.rssi;
    a->use_enc = ap.has_rsn; a->use_qos = (ap.has_ht || ap.has_vht) ? 1 : 0;
    a->keys_ready = 0; a->addba_logged = 0; a->detail[0] = '\0';

    /*
     * CRITICAL MT6639 SEQUENCE (matches stock nicActivateNetworkEx -> cnmChMngrRequestPrivilege
     * -> aisFsmRunEventChGrant -> aisFsmStateInit_JOIN -> nicUpdateBssEx):
     *   1) Remove stale StaRec + deactivate BSS 0, and if TX0 was previously used, cleanly
     *      reset WFDMA + DMASHDL + token table so reconnects never hit stale DMASHDL/WTBL state!
     *   2) Activate DEV_INFO + BSS_INFO (ConnState=1 DISCONNECTED), request CH_PRIVILEGE_REQ.
     *   3) Program STAREC(AP) + BSS_INFO update -> Auth -> Assoc -> 4-way!
     */
    send_domain_info_cn(a, rx_tmp);
    abort_ch_priv(a, rx_tmp);
    cmd_bss_deactivate(a, rx_tmp);
    if (a->need_tx0_reset || !a->tx0_active || any_tx_tok_busy(a)) {
        dump_tx0_dsh(a, "pre_sw");
        a->tx0_active = 0;
        if (!switch_to_tx0_dmashdl(a)) {
            o1_sec_zero(pmk, sizeof(pmk));
            o1_strcpy_n(a->detail, sizeof(a->detail), "tx0_reset_fail");
            return 0;
        }
        a->need_tx0_reset = 0;
    }
    wlog_str("join ch="); wlog_hex(ap.ch); wlog_str(" b="); wlog_hex(rf_band);
    wlog_str(" tx0="); wlog_hex((uint32_t)a->tx0_active); wlog_str("\r\n");
    dump_hw_state(a, "pre_join");
    uint8_t devp[16]; memset(devp, 0, sizeof(devp));
    devp[0] = 0u; devp[1] = 0xFFu; /* ENUM_BAND_AUTO matching stock nicUniCmdBssActivateCtrl */
    put_le16(devp + 4, 0u); put_le16(devp + 6, 12u); devp[8] = 1u; memcpy(devp + 10, a->mac, 6u);
    uint32_t dev_st = 0xFFu, st = 0xFFu, rl = 0;
    int dev_ok = submit_uni_cmd(a, 1u, 7u, devp, sizeof(devp), 1u, &dev_st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 350u, 0) && dev_st == 0;
    /*
     * Initial BSS activate matching stock dijun nicUniCmdBssActivateCtrl byte-for-byte:
     *   DevInfo[OMAC=0, DBDC=255]
     *   BssInfo0[DBDC=255, OMAC=0, WMM=3, ConnType=0x10001, ConnState=1, BcIdx=1,
     *            BSSID=00:00:00:00:00:00, PhyMode=0x0, PhyModeEx=0x0, StaRecOfAP=0xFE]
     */
    uint8_t bss_init[56]; memset(bss_init, 0, sizeof(bss_init));
    put_le16(bss_init + 4, 0u); put_le16(bss_init + 6, 32u);
    bss_init[8] = 1u; bss_init[11] = 0xFFu;
    put_le32(bss_init + 12, 0x00010001u);
    bss_init[16] = 1u; /* MEDIA_STATE_DISCONNECTED */
    bss_init[17] = 0u; /* ucWmmIdx = 0 -> WFDMA TX0 / DMASHDL Group 0 */
    put_le16(bss_init + 24, O1_WTBL_BMC_IDX);
    put_le16(bss_init + 30, O1_STA_REC_NOT_FOUND);
    put_le16(bss_init + 36, 0x001Au); put_le16(bss_init + 38, 20u);
    bss_init[40] = 0xFFu; bss_init[41] = O1_OWN_MLD_ID_BSS0;
    memcpy(bss_init + 42, a->mac, 6u);
    put_le16(bss_init + 48, 0xFFFFu);
    uint32_t bss_st = 0xFFu;
    int bss_ok = submit_uni_cmd(a, 0x0002u, 0x07u, bss_init, sizeof(bss_init), 1u, &bss_st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 350u, 0) && bss_st == 0;
    if (dev_ok || bss_ok) a->bss_active = 1;
    wlog_str("act dev="); wlog_hex((uint32_t)dev_ok); wlog_str("/"); wlog_hex(dev_st);
    wlog_str(" bss="); wlog_hex((uint32_t)bss_ok); wlog_str("/"); wlog_hex(bss_st); wlog_str("\r\n");

    a->ch_tok = (uint8_t)((a->ch_tok % 200u) + 1u);
    uint8_t chreq[28]; memset(chreq, 0, sizeof(chreq));
    put_le16(chreq + 4, 0u); put_le16(chreq + 6, 24u);
    chreq[8] = 0u; chreq[9] = a->ch_tok; chreq[10] = ap.ch; chreq[12] = rf_band;
    chreq[14] = ap.ch; chreq[17] = ap.ch; put_le32(chreq + 20, 4000u); chreq[24] = 0xFFu;
    a->ch_granted = submit_uni_cmd(a, 0x0027u, 6u, chreq, sizeof(chreq), 0x27u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 2500u, a->ch_tok);
    if (!a->ch_granted) {
        /* Read-only CNM state query (UNI_CMD_CNM_TAG_GET_INFO, tag=2) to inspect FW CNM/BSS table */
        uint8_t cnmq[8]; memset(cnmq, 0, sizeof(cnmq));
        put_le16(cnmq + 4, 2u); put_le16(cnmq + 6, 4u);
        uint32_t qst = 0xFFu, qrl = 0;
        int qok = submit_uni_cmd(a, 0x0027u, 3u, cnmq, sizeof(cnmq), 0x27u, &qst, rx_tmp, RX_EVT_SLOT_SZ, &qrl, 500u, 0xFEu);
        wlog_str("cnm_info ok="); wlog_hex((uint32_t)qok); wlog_str(" rl="); wlog_hex(qrl);
        if (qok && qrl > 0x30u) {
            uint32_t dlen = qrl - 0x30u;
            if (dlen > 96u) dlen = 96u;
            wlog_str(" hx="); wlog_hex_bytes(rx_tmp + 0x30u, dlen);
        }
        wlog_str("\r\n");

        /* Abort pending req cleanly and retry ONCE with ACK=1 (opt=7), keeping valid seg1=ap.ch & dbdc=0xFF */
        uint8_t abt[16]; memset(abt, 0, sizeof(abt));
        put_le16(abt + 4, 1u); put_le16(abt + 6, 12u);
        abt[9] = a->ch_tok; abt[10] = 0xFFu;
        (void)submit_uni_cmd(a, 0x0027u, 6u, abt, sizeof(abt), 0xFFu, NULL, rx_tmp, RX_EVT_SLOT_SZ, NULL, 50u, 0);
        KeStallExecutionProcessor(5000);
        a->ch_tok = (uint8_t)((a->ch_tok % 200u) + 1u);
        chreq[9] = a->ch_tok;
        a->ch_granted = submit_uni_cmd(a, 0x0027u, 7u, chreq, sizeof(chreq), 0x27u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 1500u, a->ch_tok);
    }
    if (a->ch_granted && rl >= 0x3Fu) {
        a->cur_hw_band = rx_tmp[0x3Eu]; /* capture FW-assigned DBDC band */
    }
    wlog_str("ch_grant ok="); wlog_hex((uint32_t)a->ch_granted);
    wlog_str(" st="); wlog_hex(st); wlog_str(" band="); wlog_hex(a->cur_hw_band); wlog_str("\r\n");

    if (!a->ch_granted) {
        uint8_t abt[16]; memset(abt, 0, sizeof(abt));
        put_le16(abt + 4, 1u); put_le16(abt + 6, 12u);
        abt[9] = a->ch_tok; abt[10] = 0xFFu;
        (void)submit_uni_cmd(a, 0x0027u, 6u, abt, sizeof(abt), 0xFFu, NULL, rx_tmp, RX_EVT_SLOT_SZ, NULL, 50u, 0);
        KeStallExecutionProcessor(5000);
        cmd_bss_deactivate(a, rx_tmp);
        o1_sec_zero(pmk, sizeof(pmk));
        size_t dp = 0; a->detail[0] = '\0';
        o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, "ch_to ch=");
        o1_fmt_append_hex(a->detail, sizeof(a->detail), &dp, ap.ch);
        o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, " d=");
        o1_fmt_append_hex(a->detail, sizeof(a->detail), &dp, (uint32_t)dev_ok);
        o1_fmt_append_str(a->detail, sizeof(a->detail), &dp, " b=");
        o1_fmt_append_hex(a->detail, sizeof(a->detail), &dp, (uint32_t)bss_ok);
        return 0;
    }

    /* Program AP StaRec (STA_STATE_1 = 0) + full BSS update (RLM + PROTECT + IFS_TIME + RATE + MLD) */
    int s1_ok = cmd_starec(a, O1_WTBL_AP_IDX, &ap, O1_STA_STATE_1, 0u, 0x00010002u, 3u, rx_tmp);
    int bss2_ok = cmd_bss_update(a, &ap, 0, 0, rx_tmp);
    wlog_str("join_prep s1="); wlog_hex((uint32_t)s1_ok);
    wlog_str(" bss2="); wlog_hex((uint32_t)bss2_ok); wlog_str("\r\n");
    if (!switch_to_tx0_dmashdl(a)) { abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp); o1_sec_zero(pmk, sizeof(pmk)); o1_strcpy_n(a->detail, sizeof(a->detail), "tx0_switch_fail"); return 0; }

    /* Open Auth */
    a->state = O1WIFI_STATE_AUTH;
    int auth_ok = 0; uint32_t last_rx_fc = 0, rx_cnt = 0, ev_log_cnt = 0;
    for (unsigned att = 0; att < 4u && !auth_ok; ++att) {
        uint8_t af[30]; memset(af, 0, sizeof(af));
        uint16_t sn = ++a->mgmt_seq;
        af[0] = 0xB0u; memcpy(af + 4, ap.bssid, 6u); memcpy(af + 10, a->mac, 6u); memcpy(af + 16, ap.bssid, 6u);
        put_le16(af + 22, (uint16_t)(sn << 4)); put_le16(af + 26, 1u);
        int tx_ok = tx15_send_mgmt(a, O1_WTBL_AP_IDX, 0x0Bu, sn, af, sizeof(af));
        if (att == 0) { wlog_str("auth_tx ok="); wlog_hex((uint32_t)tx_ok); wlog_str(" band="); wlog_hex(a->cur_hw_band); wlog_str("\r\n"); }
        for (unsigned w = 0; w < 25u && !auth_ok; ++w) {
            const uint8_t *frm = NULL; uint32_t flen = 0; int ht = 0;
            if (!poll_any_rx_ex(a, rx_tmp, &frm, &flen, &ht, 15u, ev_log_cnt < 8u)) continue;
            rx_cnt++;
            if (!ht && flen >= 4u) last_rx_fc = (uint32_t)frm[0] | ((uint32_t)frm[1] << 8);
            if (!ht && flen >= 30u && frm[0] == 0xB0u && o1_memcmp_c(frm + 4, a->mac, 6u) == 0) {
                uint16_t aseq = get_le16(frm + 26), ast = get_le16(frm + 28);
                wlog_str("auth_rx seq="); wlog_hex(aseq); wlog_str(" st="); wlog_hex(ast); wlog_str("\r\n");
                if (aseq == 2u && ast == 0u) auth_ok = 1;
            }
            ev_log_cnt++;
        }
    }
    if (!auth_ok) {
        wlog_str("auth_to ch="); wlog_hex(ap.ch); wlog_str(" rx="); wlog_hex(rx_cnt);
        wlog_str(" fc="); wlog_hex(last_rx_fc); wlog_str("\r\n");
        abort_ch_priv(a, rx_tmp);
        cmd_bss_deactivate(a, rx_tmp);
        o1_sec_zero(pmk, sizeof(pmk));
        write_diag_log(a, "auth_to", ap.ch, (uint32_t)a->ch_granted, rx_cnt, last_rx_fc);
        return 0;
    }

    /* Assoc (with HT Capabilities, VHT Capabilities on 5G, and WMM Info IE for full throughput) */
    a->state = O1WIFI_STATE_ASSOC;
    (void)cmd_starec(a, O1_WTBL_AP_IDX, &ap, O1_STA_STATE_2, 0u, 0x00010002u, 3u, rx_tmp);
    uint8_t rsn_ie[22]; (void)o1_wpa2_build_rsn_ie(rsn_ie, ap.rsn.group_cipher);
    memcpy(a->cur_rsn_ie, rsn_ie, sizeof(rsn_ie));
    uint8_t as[256]; memset(as, 0, sizeof(as)); uint32_t al = 28u;
    as[0] = 0x00u; memcpy(as + 4, ap.bssid, 6u); memcpy(as + 10, a->mac, 6u); memcpy(as + 16, ap.bssid, 6u);
    put_le16(as + 24, ap.has_rsn ? 0x0411u : 0x0401u); put_le16(as + 26, 10u);
    as[al++] = 0u; as[al++] = slen; memcpy(as + al, ssid, slen); al += slen;
    if (is5g) {
        static const uint8_t r5[8] = {0x8C,0x12,0x98,0x24,0xB0,0x48,0x60,0x6C};
        as[al++] = 1u; as[al++] = 8u; memcpy(as + al, r5, 8u); al += 8u;
    } else {
        static const uint8_t r2[8] = {0x82,0x84,0x8B,0x96,0x0C,0x12,0x18,0x24};
        static const uint8_t e2[4] = {0x30,0x48,0x60,0x6C};
        as[al++] = 1u; as[al++] = 8u; memcpy(as + al, r2, 8u); al += 8u;
        as[al++] = 50u; as[al++] = 4u; memcpy(as + al, e2, 4u); al += 4u;
    }
    if (ap.has_rsn) { memcpy(as + al, rsn_ie, 22u); al += 22u; }
    if (ap.has_ht) {
        uint16_t htc = ap.ht_bw40 ? 0x01EFu : 0x01EDu;
        as[al++] = 45u; as[al++] = 26u;
        put_le16(as + al, htc);
        as[al + 2u] = 0x1Bu; /* A-MPDU: 64KB, 8us */
        as[al + 3u] = 0xFFu; /* Rx MCS 0..7 */
        as[al + 4u] = 0xFFu; /* Rx MCS 8..15 (2x2) */
        al += 26u;
    }
    if (is5g && ap.has_vht) {
        as[al++] = 191u; as[al++] = 12u;
        put_le32(as + al,      0x338001B2u); /* Max MPDU 11454, 80MHz, LDPC, SGI80, STBC, A-MPDU exp=7 */
        put_le16(as + al + 4u, 0xFFFAu);     /* Rx VHT MCS 0..9 2x2 */
        put_le16(as + al + 8u, 0xFFFAu);     /* Tx VHT MCS 0..9 2x2 */
        al += 12u;
    }
    if (ap.has_ht || ap.has_vht) {
        static const uint8_t wmm_ie[9] = { 221u, 7u, 0x00u, 0x50u, 0xF2u, 0x02u, 0x00u, 0x01u, 0x00u };
        memcpy(as + al, wmm_ie, sizeof(wmm_ie)); al += sizeof(wmm_ie);
    }

    int assoc_ok = 0; uint16_t aid = 0;
    for (unsigned att = 0; att < 3u && !assoc_ok; ++att) {
        uint16_t sn = ++a->mgmt_seq;
        put_le16(as + 22, (uint16_t)(sn << 4));
        int atx = tx15_send_mgmt(a, O1_WTBL_AP_IDX, 0x00u, sn, as, al);
        if (att == 0) { wlog_str("assoc_tx ok="); wlog_hex((uint32_t)atx); wlog_str(" al="); wlog_hex(al); wlog_str("\r\n"); }
        for (unsigned w = 0; w < 25u && !assoc_ok; ++w) {
            const uint8_t *frm = NULL; uint32_t flen = 0; int ht = 0;
            if (!poll_any_rx_ex(a, rx_tmp, &frm, &flen, &ht, 15u, att == 0 && w < 8u)) continue;
            if (!ht && flen >= 30u && frm[0] == 0x10u && o1_memcmp_c(frm + 4, a->mac, 6u) == 0) {
                uint16_t ast = get_le16(frm + 26);
                aid = get_le16(frm + 28) & 0x3FFFu;
                wlog_str("assoc_rx st="); wlog_hex(ast); wlog_str(" aid="); wlog_hex(aid); wlog_str("\r\n");
                if (ast == 0u) {
                    assoc_ok = 1;
                    /* Parse WMM Parameter IE from Assoc Response if present */
                    for (uint32_t iep = 30u; iep + 2u <= flen; ) {
                        uint8_t ieid = frm[iep], iel = frm[iep + 1u];
                        if (iep + 2u + iel > flen) break;
                        if (ieid == 0xDDu && o1_parse_wmm_param_ie(frm + iep + 2u, iel,
                                ap.edca_aifsn, ap.edca_ecw_min, ap.edca_ecw_max, ap.edca_txop)) {
                            ap.has_wmm = 1;
                            break;
                        }
                        iep += 2u + iel;
                    }
                }
            }
        }
    }
    if (!assoc_ok) { wlog_str("assoc_to\r\n"); abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp); o1_sec_zero(pmk, sizeof(pmk)); o1_strcpy_n(a->detail, sizeof(a->detail), "assoc_timeout"); return 0; }
    a->cur_aid = aid;
    uint8_t n_seg0 = ap.ch, n_sco = 0u;
    a->cur_bw = compute_ap_bw(&ap, &n_seg0, &n_sco);
    int bss3_ok = cmd_bss_update(a, &ap, 1, ap.has_rsn, rx_tmp);
    int s3_ok = cmd_starec(a, O1_WTBL_AP_IDX, &ap, O1_STA_STATE_3, aid, 0x00010002u, 3u, rx_tmp);
    wlog_str("assoc aid="); wlog_hex(aid); wlog_str(" bss3="); wlog_hex((uint32_t)bss3_ok);
    wlog_str(" s3="); wlog_hex((uint32_t)s3_ok); wlog_str(" s3_st=2");
    wlog_str(" ht="); wlog_hex(ap.has_ht); wlog_str(" vht="); wlog_hex(ap.has_vht);
    wlog_str(" bw="); wlog_hex(a->cur_bw); wlog_str(" s0="); wlog_hex(n_seg0); wlog_str("\r\n");

    if (ap.has_rsn) {
        a->state = O1WIFI_STATE_EAPOL;
        int hs = run_wpa2_4way(a, pmk, rsn_ie, rx_tmp);
        o1_sec_zero(pmk, sizeof(pmk));
        wlog_str("eapol hs="); wlog_hex((uint32_t)hs); wlog_str("\r\n");
        if (!hs) { abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp); a->need_tx0_reset = 1; return 0; }
        a->keys_ready = 1;
    } else {
        o1_sec_zero(pmk, sizeof(pmk));
    }
    abort_ch_priv(a, rx_tmp);
    cmd_set_ps_cam(a, rx_tmp);
    if (a->use_qos) {
        cmd_update_edca(a, &ap, rx_tmp);
        cmd_set_ampdu_global(a, rx_tmp);
    }
    a->state = O1WIFI_STATE_CONNECTED;
    a->tx_tok_freed = 0; a->tx_tok_busy_hits = 0; a->tx_q_drops = 0;
    a->ba_rx_cnt = 0; a->ba_tx_cnt = 0; a->ba_del_cnt = 0; a->addba_acc_cnt = 0; a->fw_drop_ssn_cnt = 0;
    a->last_rxv0 = 0; a->last_rxv3 = 0;
    a->rx_slab_hits = 0; a->rx_slab_fallback = 0;
    a->rekey_in_prog = 0; a->fw_ev_logged = 0; a->sleep_ev_logged = 0; a->ba_ev_logged = 0; a->eapol_conn_logged = 0;
    a->wd_last_tf = 0; a->wd_stall_qpc = 0;
    a->stat_prev_rx_oct = a->rx_octets; a->stat_prev_tx_oct = a->tx_octets;
    a->stat_max_rx_burst = 0u; a->stat_slp_cnt = 0u; a->stat_slp_qpc = 0;
    a->last_stat_qpc = KeQueryPerformanceCounter(NULL);
    a->stat_next_log = 100u;
    if (!a->timer_res_set) { (void)ExSetTimerResolution(5000u, 1); a->timer_res_set = 1; }
    o1_strcpy_n(a->detail, sizeof(a->detail), "connected");
    uint32_t mbps = 54u;
    if (is5g && ap.has_vht) mbps = (a->cur_bw >= 2u) ? 866u : ((a->cur_bw == 1u) ? 400u : 173u);
    else if (ap.has_ht)     mbps = (a->cur_bw >= 1u) ? 300u : 144u;
    wlog_str("connected! phy="); wlog_hex(a->cur_bw); wlog_str("/"); wlog_hex(mbps);
    wlog_str(" qos="); wlog_hex((uint32_t)a->use_qos); wlog_str("\r\n");
    indicate_link_state(a, 1, mbps);
    return 1;
}

static int execute_join(O1_WIFI_ADAPTER *a)
{
    return execute_join_ex(a, 0);
}
#endif

static int wfdma_bringup_with_retry(O1_WIFI_ADAPTER *a, uint32_t max_tries);

static void wifi_worker_thread(PVOID ctx)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx;
#ifdef O1WIFI_WDI_MODE
    uint8_t *eth_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 1600u, O1WIFI_POOL_TAG);
    uint32_t idle_spins = 0u;
    int prewarm_done = 0;
    wlog_str("wdi_worker start\r\n"); wlog_flush();
    while (!__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE)) {
        if (__atomic_exchange_n(&a->wdi_radio_ind_pending, 0, __ATOMIC_ACQ_REL)) {
            O1W_U8 rbuf[32];
            O1W_U32 rlen = o1w_tlv_encode_radio_status(rbuf, (O1W_U32)sizeof(rbuf),
                                                       a->wdi_shim.hw_radio_on, a->wdi_shim.sw_radio_on);
            if (rlen > 0U && a->wdi_shim.hw_ops && a->wdi_shim.hw_ops->hw_indicate_status) {
                a->wdi_shim.hw_ops->hw_indicate_status(a, O1W_IND_WDI_RADIO_STATUS, rbuf, rlen);
            }
        }
        LONG cmd = __atomic_exchange_n(&a->wdi_cmd_type, 0, __ATOMIC_ACQ_REL);
        if (cmd != 0) {
            extern O1W_NDIS_STATUS o1w_worker_exec_cmd(O1_WIFI_ADAPTER *a, LONG cmd);
            a->wdi_cmd_status = o1w_worker_exec_cmd(a, cmd);
            idle_spins = 0u;
            KeSetEvent(&a->WdiCmdDoneEvent, 0, 0);
            wlog_flush();
            continue;
        }
        O1W_PENDING_TASK m4_task;
        int has_m4 = 0;
        {
            KIRQL tirql = KeAcquireSpinLockRaiseToDpc(&a->WdiTaskLock);
            if (a->wdi_m4_cnt > 0u) {
                m4_task = a->wdi_m4_q[a->wdi_m4_head];
                a->wdi_m4_head = (a->wdi_m4_head + 1u) & 7u;
                a->wdi_m4_cnt--;
                has_m4 = 1;
            }
            KeReleaseSpinLock(&a->WdiTaskLock, tirql);
        }
        if (has_m4) {
            if (g_wlog_len < sizeof(g_wlog) - 4096u) {
                wlog_str("m4_go oid="); wlog_hex(m4_task.oid); wlog_str(" tx="); wlog_hex(m4_task.tx_id);
                wlog_str("\r\n"); wlog_flush();
            }
            __atomic_store_n(&a->wdi_in_worker_task, 1, __ATOMIC_RELEASE);
            o1w_shim_run_task(&a->wdi_shim, &m4_task);
            __atomic_store_n(&a->wdi_in_worker_task, 0, __ATOMIC_RELEASE);
            if (g_wlog_len < sizeof(g_wlog) - 4096u) {
                wlog_str("m4_ok oid="); wlog_hex(m4_task.oid); wlog_str(" tx="); wlog_hex(m4_task.tx_id);
                wlog_str("\r\n"); wlog_flush();
            }
            idle_spins = 0u;
            continue;
        }
        if (!prewarm_done && !a->fw_ready) {
            /* Pre-warm MT6639 FW only AFTER wdi_post_restart clears Paused AND \BaseNamedObjects
             * is ready (O1SpmiFfaSync can be created/opened), so we never run during early kernel
             * boot before smss.exe and never block WDI init OIDs. */
            if (__atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE)) {
                LONGLONG pw_to = -2000000LL; /* 200ms */
                KeWaitForSingleObject(&a->WakeEvent, 0, 0, 0, &pw_to);
                continue;
            }
            if (!a->SharedSyncEvent) {
                UNICODE_STRING ev_name;
                RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
                a->SharedSyncEvent = IoCreateSynchronizationEvent(&ev_name, &a->SharedSyncHandle);
                if (!a->SharedSyncEvent) {
                    LONGLONG pw_to = -5000000LL; /* 500ms retry until \BaseNamedObjects exists */
                    KeWaitForSingleObject(&a->WakeEvent, 0, 0, 0, &pw_to);
                    continue;
                }
            }
            LONGLONG pw_to = -2000000LL; /* 200ms idle settle; wakes immediately on any OS command */
            KeWaitForSingleObject(&a->WakeEvent, 0, 0, 0, &pw_to);
            if (!__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE) &&
                !__atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE) &&
                __atomic_load_n(&a->wdi_cmd_type, __ATOMIC_ACQUIRE) == 0 &&
                a->wdi_m4_cnt == 0u && !a->fw_ready) {
                prewarm_done = 1;
                wlog_str("wdi_prewarm start\r\n"); wlog_flush();
                int pw_ok = wfdma_bringup_with_retry(a, 2u);
                wlog_str("wdi_prewarm ok="); wlog_hex((uint32_t)pw_ok); wlog_str("\r\n"); wlog_flush();
            }
            continue;
        }
#else
    /* Delay 3s so o1touch finishes SPMI/FF-A bring-up cleanly */
    o1_sleep_ms(3000);
    if (__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE)) goto exit_th;

    a->state = O1WIFI_STATE_INIT;
    if (wfdma_bringup_and_load_fw(a)) {
        a->state = O1WIFI_STATE_SCANNING;
        run_full_scan(a, NULL, 0);
        a->state = O1WIFI_STATE_IDLE;
        o1_strcpy_n(a->detail, sizeof(a->detail), "ready");
        wlog_flush();
    } else {
        a->state = O1WIFI_STATE_FAILED;
        wlog_flush();
    }

    uint8_t *eth_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 1600u, O1WIFI_POOL_TAG);
    uint32_t idle_spins = 0u;
    while (!__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE)) {
        LONG op = __atomic_exchange_n(&a->PendingOp, 0, __ATOMIC_ACQ_REL);
        if (op == 1) {
            int was_conn = (a->state == O1WIFI_STATE_CONNECTED);
            int need_rst = (a->state == O1WIFI_STATE_FAILED || !a->fw_ready);
            if (need_rst) pcie1_hard_reset_chip(a, "op1_retry");
            if (!was_conn) a->state = O1WIFI_STATE_SCANNING;
            if (wfdma_bringup_and_load_fw(a)) {
                int scan_ok = run_full_scan(a, NULL, 0);
                if (!was_conn) {
                    a->state = scan_ok ? O1WIFI_STATE_IDLE : O1WIFI_STATE_FAILED;
                    o1_strcpy_n(a->detail, sizeof(a->detail), scan_ok ? "scan_done" : "fw_no_resp");
                }
            } else if (!was_conn) {
                a->state = O1WIFI_STATE_FAILED;
            }
            wlog_flush();
        } else if (op == 2) {
            if (a->link_up) {
                indicate_link_state(a, 0, 0);
                send_deauth_polite(a);
            }
            if (a->state == O1WIFI_STATE_FAILED || !a->fw_ready) {
                pcie1_hard_reset_chip(a, "op2_retry");
            }
            o1_sec_zero(a->cur_ptk, sizeof(a->cur_ptk));
            a->state = O1WIFI_STATE_JOINING;
            if (!execute_join(a)) a->state = O1WIFI_STATE_FAILED;
            idle_spins = 0u;
            wlog_flush();
        } else if (op == 3) {
            if (a->link_up) indicate_link_state(a, 0, 0);
            if (a->timer_res_set) { (void)ExSetTimerResolution(0u, 0); a->timer_res_set = 0; }
            flush_tx_q(a);
            rx_ba_reset_all(a);
            if (a->pool_va && a->fw_ready) {
                uint8_t *rx_tmp = get_rx_tmp(a);
                send_deauth_polite(a);
                abort_ch_priv(a, rx_tmp);
                cmd_bss_deactivate(a, rx_tmp);
                a->need_tx0_reset = 1;
            }
            o1_sec_zero(a->cur_ptk, sizeof(a->cur_ptk));
            o1_sec_zero(a->rekey_ptk, sizeof(a->rekey_ptk));
            o1_sec_zero(a->saved_pmk, sizeof(a->saved_pmk));
            a->has_saved_pmk = 0; a->auto_rejoin_left = 0; a->deauth_seen = 0; a->rekey_in_prog = 0;
            a->keys_ready = 0; a->cur_ssid_len = 0; a->cur_ssid[0] = '\0';
            a->state = O1WIFI_STATE_IDLE;
            o1_strcpy_n(a->detail, sizeof(a->detail), "disconnected");
            wlog_flush();
        }
#endif

        if (a->state == O1WIFI_STATE_CONNECTED && a->pool_va && eth_buf) {
            static uint32_t s_dtx_log = 0, s_drx_log = 0;
            uint8_t *rx_tmp = get_rx_tmp(a);
            uint32_t did_tx = 0u, did_rx = 0u, did_ev = 0u;

            /* 1. Drain RX4 + RX5 data rings FIRST before RX6 BAR events so queued data frames
             *    never get outrun by an RX6 BAR advancing win_start! */
            LONGLONG now_qpc = KeQueryPerformanceCounter(NULL);
            NET_BUFFER_LIST *b_head = NULL, *b_tail = NULL;
            uint32_t b_cnt = 0u;
            did_rx += drain_rx_ring_fast(a, &a->rx_dat,  rx_tmp, eth_buf, &b_head, &b_tail, &b_cnt, &s_drx_log, now_qpc);
            did_rx += drain_rx_ring_fast(a, &a->rx_dat1, rx_tmp, eth_buf, &b_head, &b_tail, &b_cnt, &s_drx_log, now_qpc);
            flush_rx_nbl_batch(a, &b_head, &b_tail, &b_cnt);

            /* 2. Drain ICS + RX6 token-free & BAR/BA-offload reports so TX tokens are fresh */
            drain_rx_ics(a);
            did_ev += drain_rx_evt_connected(a, rx_tmp, eth_buf);

            /* 2. Drain TX queue directly (zero intermediate copy) with batched TX0 doorbell */
            uint32_t tx_pending_db = 0u;
            for (unsigned burst = 0; burst < TX_DATA_CNT && !a->deauth_seen; ++burst) {
                uint32_t head_idx = 0u, plen = 0u;
                int has_tx = 0;
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
                if (a->tx_count > 0u) {
                    head_idx = a->tx_head;
                    plen = a->tx_q[head_idx].len;
                    if (plen > 1536u) plen = 1536u;
                    has_tx = 1;
                }
                KeReleaseSpinLock(&a->Lock, irql);
                if (!has_tx) break;

                const uint8_t *pbuf = a->tx_q[head_idx].data;
                int is_eapol = (plen >= 14u && pbuf[12] == 0x88u && pbuf[13] == 0x8Eu);
                int tx_enc = (a->use_enc && a->keys_ready && !a->tx_q[head_idx].exempt && !(is_eapol && !a->keys_ready));
                int txok = tx0_send_eth_ex(a, O1_WTBL_AP_IDX, tx_enc, pbuf, plen, 0);
                if (txok < 0) {
                    if (tx_pending_db > 0u) {
                        __asm__ volatile("dsb sy" ::: "memory");
                        wr32(a->bar0, REG_TX_BASE + 0x08u, a->tx_data.cidx);
                        tx_pending_db = 0u;
                    }
                    did_ev += drain_rx_evt_connected(a, rx_tmp, eth_buf);
                    txok = tx0_send_eth_ex(a, O1_WTBL_AP_IDX, tx_enc, pbuf, plen, 0);
                    if (txok < 0) break;
                }
                uint32_t dbg_et = (s_dtx_log < 4u && plen >= 14u) ? (((uint32_t)pbuf[12] << 8) | pbuf[13]) : 0u;
                irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
                if (a->tx_count > 0u) {
                    a->tx_head = (a->tx_head + 1u) % TX_Q_SLOTS;
                    a->tx_count--;
                }
                KeReleaseSpinLock(&a->Lock, irql);
                if (txok == 1) {
                    did_tx++;
                    tx_pending_db++;
                    if (tx_pending_db >= 16u) {
                        __asm__ volatile("dsb sy" ::: "memory");
                        wr32(a->bar0, REG_TX_BASE + 0x08u, a->tx_data.cidx);
                        tx_pending_db = 0u;
                    }
                    if ((did_tx & 63u) == 0u) {
                        did_ev += drain_rx_evt_connected(a, rx_tmp, eth_buf);
                    }
                    if (is_eapol || s_dtx_log < 4u) {
                        if (!is_eapol) s_dtx_log++;
                        wlog_str("dtx ok="); wlog_hex((uint32_t)txok); wlog_str(" et="); wlog_hex(is_eapol ? 0x888Eu : dbg_et);
                        wlog_str(" l="); wlog_hex(plen); wlog_str(" enc="); wlog_hex((uint32_t)tx_enc); wlog_str("\r\n");
                        if (is_eapol) {
                            if (tx_pending_db > 0u) {
                                __asm__ volatile("dsb sy" ::: "memory");
                                wr32(a->bar0, REG_TX_BASE + 0x08u, a->tx_data.cidx);
                                tx_pending_db = 0u;
                            }
                            for (unsigned dw = 0; dw < 40u; ++dw) {
                                if (rd32(a->bar0, REG_TX_BASE + 0x0Cu) == a->tx_data.cidx) break;
                                KeStallExecutionProcessor(50);
                            }
                            dump_tx0_dsh(a, "eap");
                            wlog_flush();
                        }
                    }
                }
            }
            if (tx_pending_db > 0u) {
                __asm__ volatile("dsb sy" ::: "memory");
                wr32(a->bar0, REG_TX_BASE + 0x08u, a->tx_data.cidx);
            }

            /* 3. Second RX4 + RX5 drain + BA reorder timeout flush */
            now_qpc = KeQueryPerformanceCounter(NULL);
            did_rx += drain_rx_ring_fast(a, &a->rx_dat,  rx_tmp, eth_buf, &b_head, &b_tail, &b_cnt, &s_drx_log, now_qpc);
            did_rx += drain_rx_ring_fast(a, &a->rx_dat1, rx_tmp, eth_buf, &b_head, &b_tail, &b_cnt, &s_drx_log, now_qpc);
            if (did_rx > a->stat_max_rx_burst) a->stat_max_rx_burst = did_rx;
            if (a->qpc_freq > 0) {
                LONGLONG ba_to = a->qpc_freq / 50LL; /* 20 ms reorder hole timeout */
                for (uint32_t tid = 0u; tid < O1_RX_BA_TIDS; ++tid) {
                    if (a->rx_ba[tid].buffered_slots > 0u) {
                        (void)o1_ba_flush_expired(&a->rx_ba[tid], now_qpc, ba_to, &b_head, &b_tail, &b_cnt, &a->rx_ba_st);
                    }
                }
            }
            flush_rx_nbl_batch(a, &b_head, &b_tail, &b_cnt);

            /* 4. Final non-blocking RX6 drain so newly completed TX tokens free immediately */
            did_ev += drain_rx_evt_connected(a, rx_tmp, eth_buf);

            /* 5. 4-second TX/FW stall watchdog: catch any late token/FW/DMASHDL hang and auto-recover! */
            uint32_t tb_now = count_tx_tok_busy(a);
            if (a->tx_tok_freed != a->wd_last_tf) {
                a->wd_last_tf = a->tx_tok_freed;
                a->wd_stall_qpc = 0;
            } else if (!a->deauth_seen && a->qpc_freq > 0 && (a->tx_count > 0 || tb_now >= TX_DATA_CNT)) {
                if (a->wd_stall_qpc == 0) {
                    a->wd_stall_qpc = now_qpc;
                } else if ((now_qpc - a->wd_stall_qpc) >= (a->qpc_freq * 4LL)) {
                    uint32_t fwr = rd32(a->bar0, OFF_FW_READY);
                    uint32_t lp  = rd32(a->bar0, 0x000E0010u);
                    wlog_str("tx_stall tx="); wlog_hex((uint32_t)a->tx_pkts);
                    wlog_str(" rx="); wlog_hex((uint32_t)a->rx_pkts);
                    wlog_str(" tf="); wlog_hex(a->tx_tok_freed);
                    wlog_str(" tb="); wlog_hex(tb_now);
                    wlog_str(" q="); wlog_hex(a->tx_count);
                    wlog_str(" fwr="); wlog_hex(fwr);
                    wlog_str(" lp="); wlog_hex(lp); wlog_str("\r\n");
                    dump_tx0_dsh(a, "stall");
                    dump_hw_state(a, "stall");
                    wlog_flush();
                    if ((fwr & 3u) != 3u || (lp & 4u) != 0u) {
                        wlog_str("fw_dead reload\r\n");
                        pcie1_hard_reset_chip(a, "fw_dead");
                    }
                    a->wd_stall_qpc = 0;
                    a->auto_rejoin_left = 3;
                    a->deauth_seen = 1;
                }
            } else {
                a->wd_stall_qpc = 0;
            }

#ifdef O1WIFI_WDI_MODE
            /* 5b. Cold-boot BT-WiFi coex degraded-RX (eid=0x91 b30=0x10100) detection & clean recovery */
            if (a->coex_recovered_pending && a->fw_ready) {
                a->coex_recovered_pending = 0;
                wlog_str("wdi_coex_norm b30="); wlog_hex(a->last_coex_b30); wlog_str("\r\n"); wlog_flush();
                cmd_set_ps_cam(a, rx_tmp);
                if (a->use_qos) {
                    cmd_update_edca(a, &a->cur_ap, rx_tmp);
                    cmd_set_ampdu_global(a, rx_tmp);
                }
            } else if (!a->deauth_seen && a->keys_ready && a->post_4way_done &&
                       a->keys_ready_qpc != 0 && a->qpc_freq > 0 && a->coex_degraded) {
                LONGLONG dt_qpc = now_qpc - a->keys_ready_qpc;
                uint32_t elapsed_ms = (dt_qpc > 0) ? (uint32_t)(((ULONGLONG)dt_qpc * 1000ULL) / (ULONGLONG)a->qpc_freq) : 0u;
                uint32_t dtx = (a->tx_pkts >= a->keys_ready_tx_pkts) ? (uint32_t)(a->tx_pkts - a->keys_ready_tx_pkts) : 0u;
                uint32_t drx = (a->rx_pkts >= a->keys_ready_rx_pkts) ? (uint32_t)(a->rx_pkts - a->keys_ready_rx_pkts) : 0u;
                if (o1w_coex_should_refresh_bss(O1W_TRUE, a->coex_bss_refresh_done ? O1W_TRUE : O1W_FALSE,
                                                elapsed_ms, dtx, drx, a->last_rxv0)) {
                    a->coex_bss_refresh_done = 1;
                    wlog_str("wdi_coex_bss_ref b30="); wlog_hex(a->last_coex_b30);
                    wlog_str(" tx="); wlog_hex(dtx); wlog_str(" rx="); wlog_hex(drx);
                    wlog_str(" rxv="); wlog_hex(a->last_rxv0); wlog_str("\r\n"); wlog_flush();
                    (void)cmd_bss_update(a, &a->cur_ap, 1, a->use_enc, rx_tmp);
                    cmd_set_ps_cam(a, rx_tmp);
                    if (a->use_qos) {
                        cmd_update_edca(a, &a->cur_ap, rx_tmp);
                        cmd_set_ampdu_global(a, rx_tmp);
                    }
                } else if (o1w_coex_should_recover_stall(O1W_TRUE,
                                                         a->coex_bss_refresh_done ? O1W_TRUE : O1W_FALSE,
                                                         a->cold_reassoc_tried ? O1W_TRUE : O1W_FALSE,
                                                         elapsed_ms, dtx, drx, a->last_rxv0, a->rx_ba_st.bar)) {
                    a->cold_reassoc_tried = 1;
                    wlog_str("wdi_coex_stall_rec b30="); wlog_hex(a->last_coex_b30);
                    wlog_str(" tx="); wlog_hex(dtx); wlog_str(" rx="); wlog_hex(drx);
                    wlog_str(" rxv="); wlog_hex(a->last_rxv0); wlog_str("\r\n"); wlog_flush();
                    send_deauth_polite(a);
                    a->deauth_seen = 1;
                }
            }
#endif

            /* 6. Clean deauth/stall recovery: tear down stale WTBL/BSS/TX0 and auto-rejoin cleanly */
            if (a->deauth_seen) {
                a->deauth_seen = 0;
                a->keys_ready = 0;
                a->rekey_in_prog = 0;
                flush_tx_q(a);
                rx_ba_reset_all(a);
                o1_sec_zero(a->cur_ptk, sizeof(a->cur_ptk));
                o1_sec_zero(a->rekey_ptk, sizeof(a->rekey_ptk));
                if (a->fw_ready) {
                    abort_ch_priv(a, rx_tmp);
                    cmd_bss_deactivate(a, rx_tmp);
                }
                a->need_tx0_reset = 1;
#ifdef O1WIFI_WDI_MODE
                if (a->timer_res_set) { (void)ExSetTimerResolution(0u, 0); a->timer_res_set = 0; }
                a->state = O1WIFI_STATE_IDLE;
                o1_strcpy_n(a->detail, sizeof(a->detail), "ap_deauth");
                o1w_shim_notify_unsolicited_disassoc(&a->wdi_shim, a->wdi_active_port_id, a->cur_bssid, 3U);
                wlog_flush();
#else
                if (a->link_up) indicate_link_state(a, 0, 0);
                if (a->auto_rejoin_left > 0 && a->cur_ssid_len > 0 && (!a->use_enc || a->has_saved_pmk)) {
                    a->auto_rejoin_left--;
                    wlog_str("auto_rejoin left="); wlog_hex((uint32_t)a->auto_rejoin_left); wlog_str("\r\n");
                    wlog_flush();
                    o1_sleep_ms(300);
                    a->state = O1WIFI_STATE_JOINING;
                    if (!execute_join_ex(a, 1)) a->state = O1WIFI_STATE_FAILED;
                    idle_spins = 0u;
                    wlog_flush();
                } else {
                    if (a->timer_res_set) { (void)ExSetTimerResolution(0u, 0); a->timer_res_set = 0; }
                    a->state = O1WIFI_STATE_IDLE;
                    o1_strcpy_n(a->detail, sizeof(a->detail), "ap_deauth");
                    wlog_flush();
                }
#endif
                continue;
            }

            /* 7. Initial milestones + continuous 15-second periodic health snapshot (reserves 8 KiB for errors) */
            uint32_t tot = (uint32_t)(a->tx_pkts + a->rx_pkts);
            int do_stat = 0;
            if (a->stat_next_log && tot >= a->stat_next_log) {
                do_stat = 1;
                if (a->stat_next_log < 1000u) a->stat_next_log = 1000u;
                else if (a->stat_next_log < 5000u) a->stat_next_log = 5000u;
                else a->stat_next_log = 0u;
            } else if (a->qpc_freq > 0 && (now_qpc - a->last_stat_qpc) >= (a->qpc_freq * 15LL) &&
                       g_wlog_len < sizeof(g_wlog) - 8192u) {
                do_stat = 1;
            }
            if (do_stat) {
                LONGLONG dt_qpc = now_qpc - a->last_stat_qpc;
                uint32_t dl_kbps = 0u, ul_kbps = 0u, slp_us = 0u;
                if (a->qpc_freq > 0 && dt_qpc > 0) {
                    ULONGLONG drx = a->rx_octets - a->stat_prev_rx_oct;
                    ULONGLONG dtx = a->tx_octets - a->stat_prev_tx_oct;
                    /* Throughput in KiB/s: (bytes * freq) / (dt_qpc * 1024) */
                    dl_kbps = (uint32_t)(((drx >> 10) * (ULONGLONG)a->qpc_freq) / (ULONGLONG)dt_qpc);
                    ul_kbps = (uint32_t)(((dtx >> 10) * (ULONGLONG)a->qpc_freq) / (ULONGLONG)dt_qpc);
                    if (a->stat_slp_cnt > 0u) {
                        slp_us = (uint32_t)((((ULONGLONG)a->stat_slp_qpc * 1000000ULL) / (ULONGLONG)a->qpc_freq) / a->stat_slp_cnt);
                    }
                }
                a->stat_prev_rx_oct = a->rx_octets;
                a->stat_prev_tx_oct = a->tx_octets;
                a->last_stat_qpc = now_qpc;
                wlog_str("stat tx="); wlog_hex((uint32_t)a->tx_pkts);
                wlog_str(" rx="); wlog_hex((uint32_t)a->rx_pkts);
                wlog_str(" tf="); wlog_hex(a->tx_tok_freed);
                wlog_str(" tb="); wlog_hex(tb_now);
                wlog_str(" bsy="); wlog_hex(a->tx_tok_busy_hits);
                wlog_str(" qd="); wlog_hex(a->tx_q_drops);
                wlog_str(" kB="); wlog_hex(dl_kbps); wlog_str("/"); wlog_hex(ul_kbps);
                wlog_str(" rb="); wlog_hex(a->stat_max_rx_burst);
                wlog_str(" slp="); wlog_hex(slp_us);
                wlog_str(" ba="); wlog_hex(a->rx_ba_st.ooo);
                wlog_str("/"); wlog_hex(a->rx_ba_st.dup);
                wlog_str("/"); wlog_hex(a->rx_ba_st.to);
                wlog_str("/"); wlog_hex(a->rx_ba_st.bar);
                wlog_str("/"); wlog_hex(a->rx_ba_st.oor_bar);
                wlog_str(" brt="); wlog_hex(a->ba_rx_cnt);
                wlog_str("/"); wlog_hex(a->ba_tx_cnt);
                wlog_str("/"); wlog_hex(a->addba_acc_cnt);
                wlog_str(" bae="); wlog_hex(a->fw_drop_ssn_cnt);
                wlog_str(" phy="); wlog_hex(a->cur_bw);
                wlog_str("/"); wlog_hex(a->link_speed_mbps);
                wlog_str(" rxv="); wlog_hex(a->last_rxv0);
                wlog_str("/"); wlog_hex(a->last_rxv3);
                wlog_str(" slb="); wlog_hex(a->rx_slab_hits);
                wlog_str("/"); wlog_hex(a->rx_slab_fallback); wlog_str("\r\n");
                a->stat_max_rx_burst = 0u; a->stat_slp_cnt = 0u; a->stat_slp_qpc = 0;
                dump_tx0_dsh(a, "st");
                wlog_flush();
                if (tot >= 500u && a->auto_rejoin_left < 2) a->auto_rejoin_left = 2;
                if (tot >= 500u && a->last_rxv0 > 0x0Fu) a->cold_reassoc_tried = 0;
            }

#ifdef O1WIFI_WDI_MODE
            if (a->ch_granted && !a->post_4way_done && a->qpc_freq > 0 && a->connect_qpc != 0 &&
                (now_qpc - a->connect_qpc) >= ((a->qpc_freq * 38LL) / 10LL)) {
                /* 3.8 s safety fallback: release channel privilege if 4-way handshake has not completed yet */
                wlog_str("wdi_4way_ch_rel\r\n"); wlog_flush();
                abort_ch_priv(a, rx_tmp);
                cmd_set_ps_cam(a, rx_tmp);
                if (a->use_qos) {
                    cmd_update_edca(a, &a->cur_ap, rx_tmp);
                    cmd_set_ampdu_global(a, rx_tmp);
                }
                a->post_4way_done = 1;
            }
#endif
            if (did_tx || did_rx || did_ev) {
                idle_spins = 0u;
            } else if (a->tx_count > 0) {
                /* All 256 TX tokens currently in flight over air: fast 20us poll for HW RX6 free */
                KeStallExecutionProcessor(20);
            } else if (idle_spins < 80u) {
                /* Active-traffic low-latency window (~2 ms total) for fast TCP ACKs & bursts */
                idle_spins++;
                KeStallExecutionProcessor(25);
            } else {
                LONGLONG t0 = KeQueryPerformanceCounter(NULL);
                LONGLONG to = -5000LL; /* ~0.5 ms wait (ExSetTimerResolution=5000) or instant wake on TX */
                KeWaitForSingleObject(&a->WakeEvent, 0, 0, 0, &to);
                LONGLONG dt = KeQueryPerformanceCounter(NULL) - t0;
                if (dt > 0) { a->stat_slp_qpc += dt; a->stat_slp_cnt++; }
            }
        } else {
            LONGLONG to = -500000LL; /* 50 ms idle wait */
            KeWaitForSingleObject(&a->WakeEvent, 0, 0, 0, &to);
        }
    }
    if (a->timer_res_set) { (void)ExSetTimerResolution(0u, 0); a->timer_res_set = 0; }
    if (eth_buf) ExFreePoolWithTag(eth_buf, O1WIFI_POOL_TAG);
#ifndef O1WIFI_WDI_MODE
exit_th:
#endif
    PsTerminateSystemThread(STATUS_SUCCESS);
}
#ifdef O1WIFI_WDI_MODE
/* =========================================================================
 * Native Windows 11 WDI 1.1.12 Lower Edge Integration (O1WIFI_WDI_MODE)
 * ========================================================================= */

static O1W_U8 wdi_rssi_to_lq(int8_t rssi)
{
    if (rssi >= -50) return 100U;
    if (rssi <= -100) return 1U;
    return (O1W_U8)((rssi + 100) * 2);
}

static int wdi_fw_is_dead(const O1_WIFI_ADAPTER *a)
{
    if (!a || !a->fw_ready || !a->bar0) return 1;
    uint32_t fwr = rd32(a->bar0, OFF_FW_READY);
    uint32_t lp  = rd32(a->bar0, 0x000E0010u);
    if (fwr == 0xFFFFFFFFu || lp == 0xFFFFFFFFu || (fwr & 3u) != 3u || (lp & 4u) != 0u) {
        wlog_str("wdi_fw_dead fwr="); wlog_hex(fwr); wlog_str(" lp="); wlog_hex(lp); wlog_str("\r\n");
        wlog_flush();
        return 1;
    }
    return 0;
}

static int wdi_scan_should_abort(O1_WIFI_ADAPTER *a)
{
    if (!__atomic_load_n(&a->wdi_abort_scan, __ATOMIC_ACQUIRE)) return 0;
    uint32_t atx = __atomic_load_n(&a->wdi_abort_scan_tx, __ATOMIC_ACQUIRE);
    return (atx == 0u || atx == a->wdi_cmd_tx_id) ? 1 : 0;
}

static int wdi_scan_consume_abort(O1_WIFI_ADAPTER *a)
{
    if (!wdi_scan_should_abort(a)) return 0;
    __atomic_store_n(&a->wdi_abort_scan, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&a->wdi_abort_scan_tx, 0u, __ATOMIC_RELEASE);
    return 1;
}

static int wfdma_bringup_with_retry(O1_WIFI_ADAPTER *a, uint32_t max_tries)
{
    if (a->fw_ready) return 1;
    for (uint32_t t = 1u; t <= max_tries; ++t) {
        if (__atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&g_shutting_down, __ATOMIC_ACQUIRE)) {
            return 0;
        }
        if (wfdma_bringup_and_load_fw(a)) return 1;
        wlog_str("wf_bringup retry="); wlog_hex(t); wlog_str("/"); wlog_hex(max_tries);
        wlog_str(" d="); wlog_str(a->detail); wlog_str("\r\n"); wlog_flush();
        if (t < max_tries) {
            if (!a->pcie_up && !a->SharedSyncEvent) {
                o1_sleep_ms(500);
            } else {
                pcie1_hard_reset_chip(a, "cold_boot_retry");
                o1_sleep_ms(250);
            }
        }
    }
    return 0;
}

static O1W_NDIS_STATUS wdi_worker_do_scan(O1_WIFI_ADAPTER *a)
{
    wlog_str("wdi_scan start p="); wlog_hex(a->wdi_cmd_port_id);
    wlog_str(" tx="); wlog_hex(a->wdi_cmd_tx_id); wlog_str("\r\n"); wlog_flush();
    if (wdi_scan_consume_abort(a)) {
        wlog_str("wdi_scan aborted_early\r\n"); wlog_flush();
        return O1W_NDIS_STATUS_REQUEST_ABORTED;
    }
    if (!a->fw_ready) {
        if (!wfdma_bringup_with_retry(a, 2u)) {
            wlog_str("wdi_scan fw_fail\r\n"); wlog_flush();
            return O1W_NDIS_STATUS_FAILURE;
        }
    }
    if (wdi_scan_consume_abort(a)) {
        wlog_str("wdi_scan aborted_pre\r\n"); wlog_flush();
        return O1W_NDIS_STATUS_REQUEST_ABORTED;
    }
    const uint8_t *dir_ssid = NULL;
    uint8_t dir_len = 0u;
    if (a->wdi_cmd_scan.ssid_count > 0U && a->wdi_cmd_scan.ssids[0].len > 0U) {
        dir_ssid = a->wdi_cmd_scan.ssids[0].bytes;
        dir_len = a->wdi_cmd_scan.ssids[0].len;
    }
    /* Never go off-channel during 4-way handshake or initial 15s DHCP/ARP window,
     * and avoid 3.5s off-channel data-plane blackouts during Windows background scans! */
    LONGLONG now_qpc = KeQueryPerformanceCounter(NULL);
    int in_conn_protect = (a->state == O1WIFI_STATE_CONNECTED &&
                           ((a->use_enc && !a->keys_ready) ||
                            (a->connect_qpc != 0 && a->qpc_freq > 0 && (now_qpc - a->connect_qpc) < (a->qpc_freq * 15LL))));
    int use_cache = (a->state == O1WIFI_STATE_CONNECTED && a->scan_cnt > 0u &&
                     (in_conn_protect ||
                      (dir_len == 0u && a->last_scan_qpc != 0 && a->qpc_freq > 0 &&
                       ((now_qpc - a->last_scan_qpc) < (a->qpc_freq * 180LL) || a->tx_count > 0u))));
    int ok = 1;
    if (use_cache) {
        wlog_str("wdi_scan cached cnt="); wlog_hex(a->scan_cnt); wlog_str("\r\n"); wlog_flush();
    } else {
        if (wdi_fw_is_dead(a)) {
            pcie1_hard_reset_chip(a, "scan_fw_dead");
            if (!wfdma_bringup_and_load_fw(a)) {
                wlog_str("wdi_scan reload_fail\r\n"); wlog_flush();
                return O1W_NDIS_STATUS_FAILURE;
            }
        }
        ok = run_full_scan(a, dir_ssid, dir_len);
        if (!ok && !wdi_scan_should_abort(a)) {
            wlog_str("wdi_scan hang_recover\r\n"); wlog_flush();
            pcie1_hard_reset_chip(a, "scan_fw_hang");
            if (wfdma_bringup_and_load_fw(a)) {
                ok = run_full_scan(a, dir_ssid, dir_len);
            }
        }
        a->wd_stall_qpc = 0; /* Never let an off-channel scan trip the 4s TX stall watchdog */
        if (ok) a->last_scan_qpc = KeQueryPerformanceCounter(NULL);
    }
    int aborted = wdi_scan_consume_abort(a);
    if (!use_cache) {
        wlog_str("wdi_scan ok="); wlog_hex((uint32_t)ok); wlog_str(" cnt="); wlog_hex(a->scan_cnt);
        if (aborted) wlog_str(" ABORTED");
        wlog_str("\r\n"); wlog_flush();
    }
    if (aborted) return O1W_NDIS_STATUS_REQUEST_ABORTED;
    if (!ok) return O1W_NDIS_STATUS_FAILURE;

    LONGLONG sys_time = 0;
    KeQuerySystemTimePrecise(&sys_time);
    uint64_t now_ts = (uint64_t)sys_time;
    for (uint32_t i = 0u; i < a->scan_cnt; ++i) {
        SCAN_ENTRY *e = &a->scans[i];
        uint8_t synth[320];
        uint32_t blen = 0u;
        /* Emit clean 802.11 Beacon body preserving AP's exact verbatim RSN / WPA security IEs
         * so WlanSvc sees real 802.1X Enterprise, WPA2/WPA3-Transition, and RSN Caps verbatim! */
        if (e->rsn_ie_len >= 10u || e->wpa_ie_len >= 8u || !e->has_rsn) {
            blen = o1w_build_beacon_body_ies(
                synth, (O1W_U32)sizeof(synth), e->ssid, e->ssid_len, e->ch, e->bcn_int, e->cap_info,
                (e->rsn_ie_len >= 10u) ? e->rsn_ie_raw : NULL, e->rsn_ie_len,
                (e->wpa_ie_len >= 8u) ? e->wpa_ie_raw : NULL, e->wpa_ie_len,
                (e->rsnxe_ie_len >= 3u) ? e->rsnxe_ie_raw : NULL, e->rsnxe_ie_len, now_ts);
        } else {
            uint8_t grp = (e->rsn.group_cipher == 2u) ? 2u : 4u;
            blen = o1w_build_beacon_body_ex(synth, (O1W_U32)sizeof(synth), e->ssid, e->ssid_len,
                                            e->ch, O1W_TRUE, O1W_FALSE, grp, now_ts);
        }
        if (blen < 12u) continue;
        O1W_BSS_DESC desc;
        memset(&desc, 0, sizeof(desc));
        memcpy(desc.bssid, e->bssid, 6u);
        desc.rssi_dbm = (O1W_S32)e->rssi;
        desc.link_quality = (O1W_U32)wdi_rssi_to_lq(e->rssi);
        desc.channel = (O1W_U32)e->ch;
        desc.band_id = (e->ch > 14u) ? O1W_BAND_ID_5000 : O1W_BAND_ID_2400;
        desc.host_timestamp = now_ts;
        desc.is_probe_response = O1W_FALSE;
        desc.frame_body = synth;
        desc.frame_body_len = blen;
        o1w_shim_notify_bss_list(&a->wdi_shim, a->wdi_cmd_port_id, &desc, 1U);
    }
    wlog_str("bss_done cnt="); wlog_hex(a->scan_cnt); wlog_str("\r\n"); wlog_flush();
    return aborted ? O1W_NDIS_STATUS_REQUEST_ABORTED : O1W_NDIS_STATUS_SUCCESS;
}

static int wdi_find_scan_entry(O1_WIFI_ADAPTER *a, const O1W_PARSED_CONNECT *conn)
{
    int best = -1;
    if (conn->bss_count > 0U) {
        for (uint32_t b = 0u; b < conn->bss_count; ++b) {
            for (uint32_t i = 0u; i < a->scan_cnt; ++i) {
                if (o1_memcmp_c(a->scans[i].bssid, conn->bss_list[b].bssid, 6u) == 0) {
                    if (best < 0 || a->scans[i].rssi > a->scans[best].rssi) best = (int)i;
                }
            }
        }
        if (best >= 0) return best;
    }
    if (conn->has_ssid && conn->ssid.len > 0U) {
        for (uint32_t i = 0u; i < a->scan_cnt; ++i) {
            if (a->scans[i].ssid_len == conn->ssid.len &&
                o1_memcmp_c(a->scans[i].ssid, conn->ssid.bytes, conn->ssid.len) == 0) {
                if (best < 0 || a->scans[i].rssi > a->scans[best].rssi) best = (int)i;
            }
        }
    }
    return best;
}

static uint8_t wdi_cipher_to_suite_id(O1W_U32 cipher)
{
    if (cipher == O1W_CIPHER_TKIP) return 2u;
    if (cipher == O1W_CIPHER_CCMP) return 4u;
    if (cipher == O1W_CIPHER_GCMP) return 8u;
    if (cipher == O1W_CIPHER_GCMP_256) return 9u;
    return 0u;
}

static O1W_U32 wdi_suite_id_to_cipher(uint8_t suite_id)
{
    if (suite_id == 2u) return O1W_CIPHER_TKIP;
    if (suite_id == 4u) return O1W_CIPHER_CCMP;
    if (suite_id == 8u) return O1W_CIPHER_GCMP;
    if (suite_id == 9u) return O1W_CIPHER_GCMP_256;
    return O1W_CIPHER_NONE;
}

static O1W_U32 wdi_select_mcast_cipher(const O1W_PARSED_CONNECT *conn, const SCAN_ENTRY *ap, int use_enc, uint8_t *out_suite)
{
    uint8_t ap_grp = ap->rsn.group_cipher;
    if (!use_enc) {
        if (out_suite) *out_suite = 0u;
        return O1W_CIPHER_NONE;
    }
    /* Prefer AP's advertised group cipher whenever Windows' allowed list permits it (or is empty) */
    if (ap_grp == 2u || ap_grp == 4u || ap_grp == 8u || ap_grp == 9u) {
        O1W_U32 ap_c = wdi_suite_id_to_cipher(ap_grp);
        if (conn->mcast_count == 0U) {
            if (out_suite) *out_suite = ap_grp;
            return ap_c;
        }
        for (O1W_U32 i = 0U; i < conn->mcast_count; ++i) {
            if (conn->mcast_ciphers[i] == ap_c) {
                if (out_suite) *out_suite = ap_grp;
                return ap_c;
            }
        }
    }
    /* Fallback: prefer CCMP if present in Windows' list, else first valid cipher */
    for (O1W_U32 i = 0U; i < conn->mcast_count; ++i) {
        if (conn->mcast_ciphers[i] == O1W_CIPHER_CCMP) {
            if (out_suite) *out_suite = 4u;
            return O1W_CIPHER_CCMP;
        }
    }
    for (O1W_U32 i = 0U; i < conn->mcast_count; ++i) {
        uint8_t sid = wdi_cipher_to_suite_id(conn->mcast_ciphers[i]);
        if (sid != 0u) {
            if (out_suite) *out_suite = sid;
            return conn->mcast_ciphers[i];
        }
    }
    if (out_suite) *out_suite = 4u;
    return O1W_CIPHER_CCMP;
}

static O1W_U32 wdi_select_auth_algo(const O1W_PARSED_CONNECT *conn, const SCAN_ENTRY *ap, int use_enc)
{
    if (!use_enc) return O1W_AUTH_OPEN;
    if (conn->auth_count > 1U) {
        int ap_is_8021x = (ap->rsn.has_8021x || ap->rsn.has_8021x_256);
        int ap_is_psk   = (ap->rsn.has_psk || ap->rsn.has_psk_256);
        for (O1W_U32 i = 0U; i < conn->auth_count; ++i) {
            if (ap_is_psk && conn->auth_algos[i] == O1W_AUTH_RSNA_PSK) return O1W_AUTH_RSNA_PSK;
            if (ap_is_8021x && !ap_is_psk && conn->auth_algos[i] == O1W_AUTH_RSNA) return O1W_AUTH_RSNA;
        }
    }
    if (conn->auth_algo != 0U) return conn->auth_algo;
    if ((ap->rsn.has_8021x || ap->rsn.has_8021x_256) && !ap->rsn.has_psk) return O1W_AUTH_RSNA;
    return O1W_AUTH_RSNA_PSK;
}

static O1W_U32 wdi_select_ucast_cipher(const O1W_PARSED_CONNECT *conn, int use_enc)
{
    if (!use_enc) return O1W_CIPHER_NONE;
    for (O1W_U32 i = 0U; i < conn->ucast_count; ++i) {
        if (conn->ucast_ciphers[i] == O1W_CIPHER_CCMP) return O1W_CIPHER_CCMP;
    }
    if (conn->ucast_cipher != 0U) return conn->ucast_cipher;
    return O1W_CIPHER_CCMP;
}

static void wdi_drain_tx_before_ptk(O1_WIFI_ADAPTER *a)
{
    /*
     * CRITICAL 4-WAY ORDERING:
     * Windows sends EAPOL M4 through TAL TxDataSend (queuing it into a->tx_q) and
     * immediately sends OID_WDI_SET_ADD_CIPHER_KEYS(PTK) once TxSendCompleteIndication
     * returns. Drain ALL pending plaintext frames from a->tx_q BEFORE installing PTK
     * into MT6639 WTBL, wait for WFDMA TX0 + air completion, and settle 25 ms so the AP
     * processes plaintext M4 before we start encrypting DHCP Discover!
     */
    uint8_t *rx_tmp = get_rx_tmp(a);
    uint32_t sent = 0u;
    for (unsigned burst = 0u; burst < TX_DATA_CNT; ++burst) {
        uint32_t head_idx = 0u, plen = 0u;
        int has_tx = 0;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
        if (a->tx_count > 0u) {
            head_idx = a->tx_head;
            plen = a->tx_q[head_idx].len;
            if (plen > 1536u) plen = 1536u;
            has_tx = 1;
        }
        KeReleaseSpinLock(&a->Lock, irql);
        if (!has_tx) break;

        const uint8_t *pbuf = a->tx_q[head_idx].data;
        int is_eap = (plen >= 14u && pbuf[12] == 0x88u && pbuf[13] == 0x8Eu);
        int tx_enc = (a->use_enc && a->keys_ready && !a->tx_q[head_idx].exempt && !(is_eap && !a->keys_ready));
        int txok = tx0_send_eth_ex(a, O1_WTBL_AP_IDX, tx_enc, pbuf, plen, 1);
        if (txok < 0) {
            (void)drain_rx_evt_connected(a, rx_tmp, NULL);
            txok = tx0_send_eth_ex(a, O1_WTBL_AP_IDX, tx_enc, pbuf, plen, 1);
            if (txok < 0) break;
        }
        irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
        if (a->tx_count > 0u) {
            a->tx_head = (a->tx_head + 1u) % TX_Q_SLOTS;
            a->tx_count--;
        }
        KeReleaseSpinLock(&a->Lock, irql);
        if (txok == 1) {
            sent++;
            if (is_eap) {
                wlog_str("wdi_preptk_eap l="); wlog_hex(plen); wlog_str(" enc="); wlog_hex((uint32_t)tx_enc); wlog_str("\r\n");
            }
        }
    }
    if (sent > 0u || any_tx_tok_busy(a)) {
        for (unsigned w = 0u; w < 80u; ++w) {
            (void)drain_rx_evt_connected(a, rx_tmp, NULL);
            uint32_t didx = rd32(a->bar0, REG_TX_BASE + 0x0Cu) % a->tx_data.cnt;
            if (didx == a->tx_data.cidx && !any_tx_tok_busy(a)) break;
            o1_sleep_ms(1);
        }
        /* Air-ACK settle window (matches proven non-WDI run_wpa2_4way M4 settle) */
        o1_sleep_ms(25);
        wlog_str("wdi_preptk sent="); wlog_hex(sent);
        wlog_str(" tb="); wlog_hex(count_tx_tok_busy(a));
        wlog_str(" tf="); wlog_hex(a->tx_tok_freed); wlog_str("\r\n");
    }
}

static O1W_NDIS_STATUS wdi_worker_do_connect(O1_WIFI_ADAPTER *a)
{
    const O1W_PARSED_CONNECT *conn = &a->wdi_cmd_connect;
    /* Clear any stale ABORT_TASK(SCAN) flag so fallback scan never aborts mid-2.4G and skips 5G! */
    __atomic_store_n(&a->wdi_abort_scan, 0, __ATOMIC_RELEASE);
    wlog_str("wdi_conn enter auth="); wlog_hex(conn->auth_algo);
    wlog_str(" uc="); wlog_hex(conn->ucast_cipher);
    wlog_str(" mc="); wlog_hex(conn->mcast_cipher);
    wlog_str(" n="); wlog_hex(conn->mcast_count);
    wlog_str(" ie="); wlog_hex(conn->extra_ie_len);
    wlog_str(" bss="); wlog_hex(conn->bss_count); wlog_str("\r\n"); wlog_flush();

    if (a->fw_ready && wdi_fw_is_dead(a)) {
        pcie1_hard_reset_chip(a, "conn_fw_dead");
    }
    if (!wfdma_bringup_with_retry(a, 2u)) return O1W_NDIS_STATUS_FAILURE;
    uint8_t *rx_tmp = get_rx_tmp(a);
    flush_tx_q(a);
    rx_ba_reset_all(a);
    a->deauth_seen = 0;

    int idx = wdi_find_scan_entry(a, conn);
    if (idx < 0) {
        const uint8_t *d_ssid = (conn->has_ssid && conn->ssid.len > 0U) ? conn->ssid.bytes : NULL;
        uint8_t d_len = d_ssid ? conn->ssid.len : 0u;
        /* Fast targeted probe on Windows-supplied BSS hint channels first (works even after DOT11_RESET or no SSID) */
        if (conn->bss_count > 0U) {
            uint8_t t_ch[16];
            uint8_t t_cnt = 0u;
            for (uint32_t b = 0u; b < conn->bss_count && t_cnt < 8u; ++b) {
                uint32_t ch = conn->bss_list[b].channel;
                if (ch == 0u || ch > 177u) continue;
                int dup = 0;
                for (uint8_t j = 0u; j < t_cnt; ++j) {
                    if (t_ch[j * 2u + 1u] == (uint8_t)ch) { dup = 1; break; }
                }
                if (!dup) {
                    t_ch[t_cnt * 2u + 0u] = (ch > 14u) ? 2u : 1u;
                    t_ch[t_cnt * 2u + 1u] = (uint8_t)ch;
                    t_cnt++;
                }
            }
            if (t_cnt > 0u) {
                send_domain_info_cn(a, rx_tmp);
                (void)run_scan_batch(a, t_ch, t_cnt, d_ssid, d_len, 160u);
                idx = wdi_find_scan_entry(a, conn);
            }
        }
        if (idx < 0) {
            if (run_full_scan(a, d_ssid, d_len)) {
                a->last_scan_qpc = KeQueryPerformanceCounter(NULL);
            }
            idx = wdi_find_scan_entry(a, conn);
        }
    }
    if (idx < 0) {
        wlog_str("wdi_conn ap_not_found\r\n"); wlog_flush();
        return O1W_NDIS_STATUS_FAILURE;
    }
    SCAN_ENTRY ap = a->scans[idx];
    uint8_t slen = conn->has_ssid ? conn->ssid.len : ap.ssid_len;
    const uint8_t *ssid = conn->has_ssid ? conn->ssid.bytes : ap.ssid;
    if (slen > 32u) slen = 32u;
    int is5g = (ap.ch > 14u);
    uint8_t rf_band = is5g ? 2u : 1u, hw_band = is5g ? 1u : 0u;
    int use_enc = (conn->ucast_cipher != O1W_CIPHER_NONE && conn->ucast_cipher != 0U) ? 1 : ((ap.has_rsn || ap.wpa_ie_len >= 8u) ? 1 : 0);
    uint8_t grp = 4u;
    O1W_U32 eff_mcast = wdi_select_mcast_cipher(conn, &ap, use_enc, &grp);
    O1W_U32 eff_auth  = wdi_select_auth_algo(conn, &ap, use_enc);
    O1W_U32 eff_ucast = wdi_select_ucast_cipher(conn, use_enc);
    const uint8_t *matched_pmkid = NULL;
    O1W_BOOL has_matched_pmkid = O1W_FALSE;
    for (uint32_t b = 0u; b < conn->bss_count; ++b) {
        if (conn->bss_list[b].has_pmkid && o1_memcmp_c(conn->bss_list[b].bssid, ap.bssid, 6u) == 0) {
            matched_pmkid = conn->bss_list[b].pmkid;
            has_matched_pmkid = O1W_TRUE;
            break;
        }
    }
    wlog_str("wdi_ap ch="); wlog_hex(ap.ch); wlog_str(" grp="); wlog_hex(grp);
    wlog_str(" auth="); wlog_hex(eff_auth); wlog_str(" psk="); wlog_hex(ap.rsn.has_psk);
    wlog_str(" x1="); wlog_hex(ap.rsn.has_8021x); wlog_str(" x256="); wlog_hex(ap.rsn.has_8021x_256);
    wlog_str(" sae="); wlog_hex(ap.rsn.has_sae); wlog_str(" rc="); wlog_hex(ap.rsn.rsn_caps);
    wlog_str(" rsnl="); wlog_hex(ap.rsn_ie_len); wlog_str(" mfp="); wlog_hex(conn->mfp_enabled ? 1u : 0u);
    wlog_str(" pmk="); wlog_hex(has_matched_pmkid ? 1u : 0u); wlog_str("\r\n"); wlog_flush();

    memcpy(a->cur_bssid, ap.bssid, 6u);
    memcpy(a->cur_ssid, ssid, slen); a->cur_ssid[slen] = '\0'; a->cur_ssid_len = slen;
    a->cur_ch = ap.ch; a->cur_hw_band = hw_band; a->cur_rssi = ap.rssi;
    a->cur_ap = ap;
    a->use_enc = use_enc; a->use_qos = (ap.has_ht || ap.has_vht) ? 1 : 0;
    a->keys_ready = 0; a->post_4way_done = 0; a->addba_logged = 0;
    a->coex_recovered_pending = 0; a->coex_bss_refresh_done = 0;
    a->keys_ready_qpc = 0; a->keys_ready_tx_pkts = 0; a->keys_ready_rx_pkts = 0;
    a->sleep_ev_logged = 0; a->fw_ev_logged = 0; a->ba_ev_logged = 0;
    a->wdi_last_assoc_req_len = 0u; a->wdi_last_assoc_resp_len = 0u;

    send_domain_info_cn(a, rx_tmp);
    abort_ch_priv(a, rx_tmp);
    cmd_bss_deactivate(a, rx_tmp);
    if (a->need_tx0_reset || !a->tx0_active || any_tx_tok_busy(a)) {
        a->tx0_active = 0;
        if (!switch_to_tx0_dmashdl(a)) return O1W_NDIS_STATUS_FAILURE;
        a->need_tx0_reset = 0;
    }

    uint8_t devp[16]; memset(devp, 0, sizeof(devp));
    devp[0] = 0u; devp[1] = 0xFFu;
    put_le16(devp + 4, 0u); put_le16(devp + 6, 12u); devp[8] = 1u; memcpy(devp + 10, a->mac, 6u);
    uint32_t dev_st = 0xFFu, st = 0xFFu, rl = 0;
    int dev_ok = submit_uni_cmd(a, 1u, 7u, devp, sizeof(devp), 1u, &dev_st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 350u, 0) && dev_st == 0;
    uint8_t bss_init[56]; memset(bss_init, 0, sizeof(bss_init));
    put_le16(bss_init + 4, 0u); put_le16(bss_init + 6, 32u);
    bss_init[8] = 1u; bss_init[11] = 0xFFu;
    put_le32(bss_init + 12, 0x00010001u);
    bss_init[16] = 1u; bss_init[17] = 0u;
    put_le16(bss_init + 24, O1_WTBL_BMC_IDX);
    put_le16(bss_init + 30, O1_STA_REC_NOT_FOUND);
    put_le16(bss_init + 36, 0x001Au); put_le16(bss_init + 38, 20u);
    bss_init[40] = 0xFFu; bss_init[41] = O1_OWN_MLD_ID_BSS0;
    memcpy(bss_init + 42, a->mac, 6u);
    put_le16(bss_init + 48, 0xFFFFu);
    uint32_t bss_st = 0xFFu;
    int bss_ok = submit_uni_cmd(a, 0x0002u, 0x07u, bss_init, sizeof(bss_init), 1u, &bss_st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 350u, 0) && bss_st == 0;
    if (dev_ok || bss_ok) a->bss_active = 1;

    a->ch_tok = (uint8_t)((a->ch_tok % 200u) + 1u);
    uint8_t chreq[28]; memset(chreq, 0, sizeof(chreq));
    put_le16(chreq + 4, 0u); put_le16(chreq + 6, 24u);
    chreq[8] = 0u; chreq[9] = a->ch_tok; chreq[10] = ap.ch; chreq[12] = rf_band;
    chreq[14] = ap.ch; chreq[17] = ap.ch; put_le32(chreq + 20, 4000u); chreq[24] = 0xFFu;
    a->ch_granted = submit_uni_cmd(a, 0x0027u, 6u, chreq, sizeof(chreq), 0x27u, &st, rx_tmp, RX_EVT_SLOT_SZ, &rl, 2500u, a->ch_tok);
    if (a->ch_granted && rl >= 0x3Fu) a->cur_hw_band = rx_tmp[0x3Eu];
    if (!a->ch_granted) {
        abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp);
        wlog_str("wdi_conn ch_fail\r\n"); wlog_flush();
        return O1W_NDIS_STATUS_FAILURE;
    }

    (void)cmd_starec(a, O1_WTBL_AP_IDX, &ap, O1_STA_STATE_1, 0u, 0x00010002u, 3u, rx_tmp);
    (void)cmd_bss_update(a, &ap, 0, 0, rx_tmp);
    if (!switch_to_tx0_dmashdl(a)) { abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp); return O1W_NDIS_STATUS_FAILURE; }

    /* Open Auth */
    int auth_ok = 0;
    for (unsigned att = 0; att < 4u && !auth_ok; ++att) {
        uint8_t af[30]; memset(af, 0, sizeof(af));
        uint16_t sn = ++a->mgmt_seq;
        af[0] = 0xB0u; memcpy(af + 4, ap.bssid, 6u); memcpy(af + 10, a->mac, 6u); memcpy(af + 16, ap.bssid, 6u);
        put_le16(af + 22, (uint16_t)(sn << 4)); put_le16(af + 26, 1u);
        (void)tx15_send_mgmt(a, O1_WTBL_AP_IDX, 0x0Bu, sn, af, sizeof(af));
        for (unsigned w = 0; w < 25u && !auth_ok; ++w) {
            const uint8_t *frm = NULL; uint32_t flen = 0; int ht = 0;
            if (!poll_any_rx_ex(a, rx_tmp, &frm, &flen, &ht, 15u, 0)) continue;
            if (!ht && flen >= 30u && frm[0] == 0xB0u && o1_memcmp_c(frm + 4, a->mac, 6u) == 0) {
                if (get_le16(frm + 26) == 2u && get_le16(frm + 28) == 0u) auth_ok = 1;
            }
        }
    }
    if (!auth_ok) {
        abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp);
        wlog_str("wdi_conn auth_to\r\n"); wlog_flush();
        return O1W_NDIS_STATUS_FAILURE;
    }

    /* Assoc Request */
    (void)cmd_starec(a, O1_WTBL_AP_IDX, &ap, O1_STA_STATE_2, 0u, 0x00010002u, 3u, rx_tmp);
    uint8_t as[512]; memset(as, 0, sizeof(as)); uint32_t al = 28u;
    as[0] = 0x00u; memcpy(as + 4, ap.bssid, 6u); memcpy(as + 10, a->mac, 6u); memcpy(as + 16, ap.bssid, 6u);
    put_le16(as + 24, use_enc ? 0x0411u : 0x0401u); put_le16(as + 26, 10u);
    as[al++] = 0u; as[al++] = slen; memcpy(as + al, ssid, slen); al += slen;
    if (is5g) {
        static const uint8_t r5[8] = {0x8C,0x12,0x98,0x24,0xB0,0x48,0x60,0x6C};
        as[al++] = 1u; as[al++] = 8u; memcpy(as + al, r5, 8u); al += 8u;
    } else {
        static const uint8_t r2[8] = {0x82,0x84,0x8B,0x96,0x0C,0x12,0x18,0x24};
        static const uint8_t e2[4] = {0x30,0x48,0x60,0x6C};
        as[al++] = 1u; as[al++] = 8u; memcpy(as + al, r2, 8u); al += 8u;
        as[al++] = 50u; as[al++] = 4u; memcpy(as + al, e2, 4u); al += 4u;
    }
    int extra_has_rsn = 0;
    if (conn->extra_ie_len > 0U && al + conn->extra_ie_len <= sizeof(as) - 64u) {
        for (uint32_t p = 0u; p + 2u <= conn->extra_ie_len; ) {
            uint8_t id = conn->extra_ies[p], el = conn->extra_ies[p + 1u];
            if (p + 2u + el > conn->extra_ie_len) break;
            if (id == 0x30u) extra_has_rsn = 1;
            p += 2u + el;
        }
        memcpy(as + al, conn->extra_ies, conn->extra_ie_len);
        al += conn->extra_ie_len;
    }
    if (use_enc && !extra_has_rsn) {
        if ((eff_auth == O1W_AUTH_WPA_PSK || eff_auth == O1W_AUTH_WPA) && !ap.has_rsn &&
            ap.wpa_ie_len >= 8u && al + ap.wpa_ie_len <= sizeof(as) - 64u) {
            memcpy(as + al, ap.wpa_ie_raw, ap.wpa_ie_len);
            al += ap.wpa_ie_len;
        } else {
            uint8_t rsn_ie[64];
            O1W_U32 rsn_len = o1w_build_assoc_rsn_ie(
                rsn_ie, (O1W_U32)sizeof(rsn_ie),
                eff_auth, eff_ucast, grp,
                conn->mfp_enabled, ap.rsn.rsn_caps,
                ap.rsn.has_8021x ? O1W_TRUE : O1W_FALSE,
                ap.rsn.has_8021x_256 ? O1W_TRUE : O1W_FALSE,
                ap.rsn.has_psk ? O1W_TRUE : O1W_FALSE,
                ap.rsn.has_psk_256 ? O1W_TRUE : O1W_FALSE,
                ap.rsn.mgmt_cipher,
                matched_pmkid, has_matched_pmkid);
            if (rsn_len > 0U && al + rsn_len <= sizeof(as) - 64u) {
                memcpy(as + al, rsn_ie, rsn_len);
                al += rsn_len;
                wlog_str("wdi_assoc_rsn l="); wlog_hex(rsn_len);
                wlog_str(" akm="); wlog_hex((rsn_len >= 20U) ? rsn_ie[19] : 0u);
                wlog_str(" g="); wlog_hex((rsn_len >= 8U) ? rsn_ie[7] : 0u);
                wlog_str("\r\n"); wlog_flush();
            }
        }
    }
    if (ap.has_ht && al + 28u <= sizeof(as)) {
        uint16_t htc = ap.ht_bw40 ? 0x01EFu : 0x01EDu;
        as[al++] = 45u; as[al++] = 26u;
        put_le16(as + al, htc); as[al + 2u] = 0x1Bu; as[al + 3u] = 0xFFu; as[al + 4u] = 0xFFu;
        al += 26u;
    }
    if (is5g && ap.has_vht && al + 14u <= sizeof(as)) {
        as[al++] = 191u; as[al++] = 12u;
        put_le32(as + al, 0x338001B2u); put_le16(as + al + 4u, 0xFFFAu); put_le16(as + al + 8u, 0xFFFAu);
        al += 12u;
    }
    if ((ap.has_ht || ap.has_vht) && al + 9u <= sizeof(as)) {
        static const uint8_t wmm_ie[9] = { 221u, 7u, 0x00u, 0x50u, 0xF2u, 0x02u, 0x00u, 0x01u, 0x00u };
        memcpy(as + al, wmm_ie, sizeof(wmm_ie)); al += sizeof(wmm_ie);
    }
    if (al > 24u) {
        uint32_t bl = al - 24u;
        if (bl > sizeof(a->wdi_last_assoc_req)) bl = sizeof(a->wdi_last_assoc_req);
        memcpy(a->wdi_last_assoc_req, as + 24u, bl);
        a->wdi_last_assoc_req_len = bl;
    }

    int assoc_ok = 0; uint16_t aid = 0; uint16_t assoc_rej_st = 0u;
    for (unsigned att = 0; att < 3u && !assoc_ok && !assoc_rej_st; ++att) {
        uint16_t sn = ++a->mgmt_seq;
        put_le16(as + 22, (uint16_t)(sn << 4));
        (void)tx15_send_mgmt(a, O1_WTBL_AP_IDX, 0x00u, sn, as, al);
        for (unsigned w = 0; w < 25u && !assoc_ok && !assoc_rej_st; ++w) {
            const uint8_t *frm = NULL; uint32_t flen = 0; int ht = 0;
            if (!poll_any_rx_ex(a, rx_tmp, &frm, &flen, &ht, 15u, 0)) continue;
            if (!ht && flen >= 30u && frm[0] == 0x10u && o1_memcmp_c(frm + 4, a->mac, 6u) == 0) {
                uint16_t ast = get_le16(frm + 26);
                aid = get_le16(frm + 28) & 0x3FFFu;
                if (ast == 0u) {
                    assoc_ok = 1;
                    uint32_t rl2 = flen - 24u;
                    if (rl2 > sizeof(a->wdi_last_assoc_resp)) rl2 = sizeof(a->wdi_last_assoc_resp);
                    memcpy(a->wdi_last_assoc_resp, frm + 24u, rl2);
                    a->wdi_last_assoc_resp_len = rl2;
                    for (uint32_t iep = 30u; iep + 2u <= flen; ) {
                        uint8_t ieid = frm[iep], iel = frm[iep + 1u];
                        if (iep + 2u + iel > flen) break;
                        if (ieid == 0xDDu && o1_parse_wmm_param_ie(frm + iep + 2u, iel,
                                ap.edca_aifsn, ap.edca_ecw_min, ap.edca_ecw_max, ap.edca_txop)) {
                            ap.has_wmm = 1;
                            break;
                        }
                        iep += 2u + iel;
                    }
                } else {
                    assoc_rej_st = ast;
                }
            }
        }
    }
    if (!assoc_ok) {
        abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp);
        if (assoc_rej_st) {
            wlog_str("wdi_conn assoc_rej st="); wlog_hex(assoc_rej_st); wlog_str("\r\n"); wlog_flush();
        } else {
            wlog_str("wdi_conn assoc_to\r\n"); wlog_flush();
        }
        return O1W_NDIS_STATUS_FAILURE;
    }

    a->cur_aid = aid;
    a->cur_ap = ap;
    uint8_t n_seg0 = ap.ch, n_sco = 0u;
    a->cur_bw = compute_ap_bw(&ap, &n_seg0, &n_sco);
    (void)cmd_bss_update(a, &ap, 1, use_enc, rx_tmp);
    (void)cmd_starec(a, O1_WTBL_AP_IDX, &ap, O1_STA_STATE_3, aid, 0x00010002u, 3u, rx_tmp);
    /*
     * CRITICAL 5GHz 4-WAY ORDERING (matching proven non-WDI execute_join_ex!):
     * Keep channel privilege active (preventing FW sleep / RF off-channel) and defer
     * PS_CAM + EDCA + AMPDU(1,1) until AFTER PTK installs in cmd==6!
     * For Open networks (!use_enc), there is no 4-way handshake so apply immediately.
     */
    if (!use_enc) {
        abort_ch_priv(a, rx_tmp);
        cmd_set_ps_cam(a, rx_tmp);
        if (a->use_qos) {
            cmd_update_edca(a, &ap, rx_tmp);
            cmd_set_ampdu_global(a, rx_tmp);
        }
        a->post_4way_done = 1;
    } else {
        a->post_4way_done = 0;
    }

    a->state = O1WIFI_STATE_CONNECTED;
    a->wdi_active_port_id = a->wdi_cmd_port_id;
    a->keys_ready = use_enc ? 0 : 1;
    a->tx_tok_freed = 0; a->tx_tok_busy_hits = 0; a->tx_q_drops = 0;
    a->ba_rx_cnt = 0; a->ba_tx_cnt = 0; a->ba_del_cnt = 0; a->addba_acc_cnt = 0; a->fw_drop_ssn_cnt = 0;
    a->last_rxv0 = 0; a->last_rxv3 = 0;
    a->rx_slab_hits = 0; a->rx_slab_fallback = 0;
    a->wd_last_tf = 0; a->wd_stall_qpc = 0;
    a->connect_qpc = KeQueryPerformanceCounter(NULL);
    if (a->keys_ready) {
        a->keys_ready_qpc = a->connect_qpc;
        a->keys_ready_tx_pkts = a->tx_pkts;
        a->keys_ready_rx_pkts = a->rx_pkts;
    }
    a->last_stat_qpc = a->connect_qpc;
    a->stat_next_log = 100u;
    if (!a->timer_res_set) { (void)ExSetTimerResolution(5000u, 1); a->timer_res_set = 1; }

    uint32_t mbps = 54u;
    if (is5g && ap.has_vht) mbps = (a->cur_bw >= 2u) ? 866u : ((a->cur_bw == 1u) ? 400u : 173u);
    else if (ap.has_ht)     mbps = (a->cur_bw >= 1u) ? 300u : 144u;
    a->link_speed_mbps = mbps;

    O1W_ASSOC_RESULT_DESC desc;
    memset(&desc, 0, sizeof(desc));
    memcpy(desc.bssid, ap.bssid, 6u);
    desc.assoc_status      = O1W_ASSOC_STATUS_SUCCESS;
    desc.dot11_status_code = 0U;
    desc.reassociation     = conn->roam_request;
    desc.auth_algo         = eff_auth;
    desc.ucast_cipher      = eff_ucast;
    desc.mcast_data_cipher = eff_mcast;
    desc.mcast_mgmt_cipher = (use_enc && conn->mfp_enabled) ? O1W_CIPHER_BIP : O1W_CIPHER_NONE;
    desc.port_authorized   = use_enc ? O1W_FALSE : O1W_TRUE;
    desc.wmm_qos_enabled   = a->use_qos ? O1W_TRUE : O1W_FALSE;
    desc.band_id           = is5g ? O1W_BAND_ID_5000 : O1W_BAND_ID_2400;
    desc.active_phy_type   = (is5g && ap.has_vht) ? O1W_PHY_TYPE_VHT : (ap.has_ht ? O1W_PHY_TYPE_HT : O1W_PHY_TYPE_OFDM);
    desc.assoc_req_body    = a->wdi_last_assoc_req;
    desc.assoc_req_len     = a->wdi_last_assoc_req_len;
    desc.assoc_resp_body   = a->wdi_last_assoc_resp;
    desc.assoc_resp_len    = a->wdi_last_assoc_resp_len;
    uint8_t synth_bcn[320];
    LONGLONG st_now = 0;
    KeQuerySystemTimePrecise(&st_now);
    uint32_t synth_bcn_len = 0u;
    if (ap.rsn_ie_len >= 10u || ap.wpa_ie_len >= 8u || !use_enc) {
        synth_bcn_len = o1w_build_beacon_body_ies(
            synth_bcn, (O1W_U32)sizeof(synth_bcn), ssid, slen, ap.ch, ap.bcn_int, ap.cap_info,
            (ap.rsn_ie_len >= 10u) ? ap.rsn_ie_raw : NULL, ap.rsn_ie_len,
            (ap.wpa_ie_len >= 8u) ? ap.wpa_ie_raw : NULL, ap.wpa_ie_len,
            (ap.rsnxe_ie_len >= 3u) ? ap.rsnxe_ie_raw : NULL, ap.rsnxe_ie_len, (uint64_t)st_now);
    } else {
        synth_bcn_len = o1w_build_beacon_body_ex(synth_bcn, (O1W_U32)sizeof(synth_bcn), ssid, slen,
                                                 ap.ch, O1W_TRUE, O1W_FALSE, grp, (uint64_t)st_now);
    }
    desc.beacon_body = (synth_bcn_len >= 12u) ? synth_bcn : NULL;
    desc.beacon_len  = (synth_bcn_len >= 12u) ? synth_bcn_len : 0u;

    wlog_str("wdi_assoc_ok aid="); wlog_hex(aid); wlog_str(" enc="); wlog_hex((uint32_t)use_enc);
    wlog_str(" mbps="); wlog_hex(mbps); wlog_str(" bw="); wlog_hex(a->cur_bw);
    wlog_str(" hwb="); wlog_hex(a->cur_hw_band); wlog_str("\r\n"); wlog_flush();
    o1w_shim_notify_assoc_complete(&a->wdi_shim, a->wdi_cmd_port_id, a->wdi_cmd_tx_id,
                                   &desc, mbps * 1000U, mbps * 1000U, wdi_rssi_to_lq(ap.rssi));
    return O1W_NDIS_STATUS_SUCCESS;
}

static O1W_NDIS_STATUS wdi_worker_do_disconnect(O1_WIFI_ADAPTER *a)
{
    wlog_str("wdi_disc\r\n"); wlog_flush();
    if (a->timer_res_set) { (void)ExSetTimerResolution(0u, 0); a->timer_res_set = 0; }
    flush_tx_q(a);
    rx_ba_reset_all(a);
    if (a->pool_va && a->fw_ready) {
        uint8_t *rx_tmp = get_rx_tmp(a);
        send_deauth_polite(a);
        abort_ch_priv(a, rx_tmp);
        cmd_bss_deactivate(a, rx_tmp);
        a->need_tx0_reset = 1;
    }
    a->keys_ready = 0;
    a->post_4way_done = 0;
    a->connect_qpc = 0;
    a->keys_ready_qpc = 0;
    a->coex_recovered_pending = 0;
    a->coex_bss_refresh_done = 0;
    a->cold_reassoc_tried = 0;
    a->deauth_seen = 0;
    a->state = O1WIFI_STATE_IDLE;
    return O1W_NDIS_STATUS_SUCCESS;
}

static O1W_NDIS_STATUS wdi_worker_do_reset(O1_WIFI_ADAPTER *a)
{
    wlog_str("wdi_dot11_reset keep_scan="); wlog_hex(a->scan_cnt); wlog_str("\r\n"); wlog_flush();
    (void)wdi_worker_do_disconnect(a);
    /* Preserve a->scans[] cache across DOT11_RESET (Windows resets port right before connecting to a new Wi-Fi!) */
    __atomic_store_n(&a->wdi_abort_scan, 0, __ATOMIC_RELEASE);
    if (a->fw_ready && wdi_fw_is_dead(a)) {
        pcie1_hard_reset_chip(a, "dot11_reset");
        (void)wfdma_bringup_and_load_fw(a);
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_worker_exec_cmd(O1_WIFI_ADAPTER *a, LONG cmd)
{
    if (cmd == 1) { /* hw_open */
        wlog_str("wdi_open enter\r\n"); wlog_flush();
        if (a->fw_ready && wdi_fw_is_dead(a)) {
            pcie1_hard_reset_chip(a, "open_fw_dead");
        }
        int ok = wfdma_bringup_with_retry(a, 3u);
        wlog_str("wdi_open ok="); wlog_hex((uint32_t)ok);
        if (!ok) {
            /* NEVER fail OID_WDI_TASK_OPEN permanently (Code 10) on early-boot BT/SPMI/NTFS races:
             * succeed TASK_OPEN as long as MMIO maps cleanly; scan/connect/radio lazily bring up FW! */
            int mapped = pcie_map_all(a);
            wlog_str(" deferred=1 mapped="); wlog_hex((uint32_t)mapped);
            wlog_str(" detail="); wlog_str(a->detail); wlog_str("\r\n"); wlog_flush();
            return mapped ? O1W_NDIS_STATUS_SUCCESS : O1W_NDIS_STATUS_FAILURE;
        }
        wlog_str("\r\n"); wlog_flush();
        return O1W_NDIS_STATUS_SUCCESS;
    } else if (cmd == 2) { /* hw_close */
        (void)wdi_worker_do_disconnect(a);
        a->last_scan_qpc = 0;
        if (a->fw_ready && wdi_fw_is_dead(a)) {
            pcie1_hard_reset_chip(a, "close_fw_dead");
        }
        return O1W_NDIS_STATUS_SUCCESS;
    } else if (cmd == 3) { /* hw_scan */
        return wdi_worker_do_scan(a);
    } else if (cmd == 4) { /* hw_connect */
        return wdi_worker_do_connect(a);
    } else if (cmd == 5) { /* hw_disconnect */
        return wdi_worker_do_disconnect(a);
    } else if (cmd == 8) { /* hw_reset (OID_WDI_TASK_DOT11_RESET) */
        return wdi_worker_do_reset(a);
    } else if (cmd == 6) { /* hw_set_key */
        const O1W_PARSED_CIPHER_KEY *k = &a->wdi_cmd_key;
        if (!a->fw_ready) return O1W_NDIS_STATUS_FAILURE;
        if (k->key_type == O1W_KEY_TYPE_IGTK) {
            wlog_str("wdi_key igtk ok\r\n"); wlog_flush();
            return O1W_NDIS_STATUS_SUCCESS;
        }
        if (k->key_len < 16u) return O1W_NDIS_STATUS_SUCCESS;
        int pw = (k->key_type == O1W_KEY_TYPE_PAIRWISE) ? 1 : 0;
        uint8_t *rx_tmp = get_rx_tmp(a);
        if (pw && !a->keys_ready) {
            /* Drain queued plaintext EAPOL M4 and wait for air-ACK BEFORE programming WTBL PTK! */
            wdi_drain_tx_before_ptk(a);
        }
        uint8_t bcast[6] = {0xFFu,0xFFu,0xFFu,0xFFu,0xFFu,0xFFu};
        const uint8_t *peer = pw ? (k->has_peer_mac ? k->peer_mac : a->cur_bssid) : bcast;
        uint8_t widx = pw ? (uint8_t)O1_WTBL_AP_IDX : (uint8_t)O1_WTBL_BMC_IDX;
        uint8_t cipher = 4u;
        uint8_t klen = 16u;
        if (k->cipher_algo == O1W_CIPHER_TKIP) { cipher = 2u; klen = (k->key_len >= 32u) ? 32u : 16u; }
        else if (k->cipher_algo == O1W_CIPHER_GCMP) { cipher = 8u; klen = 16u; }
        else if (k->cipher_algo == O1W_CIPHER_GCMP_256) { cipher = 9u; klen = (k->key_len >= 32u) ? 32u : 16u; }
        int ok = cmd_install_key_ex(a, widx, peer, pw, (uint8_t)k->key_id, cipher, k->key_bytes, klen, rx_tmp);
        if (ok && pw) {
            a->keys_ready = 1;
            a->keys_ready_qpc = KeQueryPerformanceCounter(NULL);
            a->keys_ready_tx_pkts = a->tx_pkts;
            a->keys_ready_rx_pkts = a->rx_pkts;
            if (!a->post_4way_done) {
                /* Now that 4-way PTK is installed, release ch_priv and activate PS_CAM + EDCA + AMPDU */
                abort_ch_priv(a, rx_tmp);
                cmd_set_ps_cam(a, rx_tmp);
                if (a->use_qos) {
                    cmd_update_edca(a, &a->cur_ap, rx_tmp);
                    cmd_set_ampdu_global(a, rx_tmp);
                }
                a->post_4way_done = 1;
            }
        }
        wlog_str("wdi_set_key pw="); wlog_hex((uint32_t)pw); wlog_str(" id="); wlog_hex(k->key_id);
        wlog_str(" c="); wlog_hex(cipher); wlog_str(" kl="); wlog_hex(klen);
        wlog_str(" ok="); wlog_hex((uint32_t)ok); wlog_str("\r\n"); wlog_flush();
        return ok ? O1W_NDIS_STATUS_SUCCESS : O1W_NDIS_STATUS_FAILURE;
    } else if (cmd == 7) { /* hw_del_key */
        const O1W_PARSED_CIPHER_KEY *k = &a->wdi_cmd_key;
        if (!a->fw_ready || k->key_type == O1W_KEY_TYPE_IGTK) return O1W_NDIS_STATUS_SUCCESS;
        int pw = (k->key_type == O1W_KEY_TYPE_PAIRWISE) ? 1 : 0;
        uint8_t bcast[6] = {0xFFu,0xFFu,0xFFu,0xFFu,0xFFu,0xFFu};
        const uint8_t *peer = pw ? (k->has_peer_mac ? k->peer_mac : a->cur_bssid) : bcast;
        uint8_t widx = pw ? (uint8_t)O1_WTBL_AP_IDX : (uint8_t)O1_WTBL_BMC_IDX;
        (void)cmd_delete_key(a, widx, peer, pw, (uint8_t)k->key_id, get_rx_tmp(a));
        if (pw) a->keys_ready = 0;
        return O1W_NDIS_STATUS_SUCCESS;
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

static O1W_NDIS_STATUS wdi_submit_hw_cmd(O1_WIFI_ADAPTER *a, LONG cmd_type)
{
    if (!a || __atomic_load_n(&a->StopFlag, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&g_shutting_down, __ATOMIC_ACQUIRE)) {
        return O1W_NDIS_STATUS_FAILURE;
    }
    a->wdi_cmd_status = O1W_NDIS_STATUS_FAILURE;
    __atomic_store_n(&a->wdi_cmd_type, cmd_type, __ATOMIC_RELEASE);
    KeSetEvent(&a->WakeEvent, 0, 0);
    LONGLONG to = -80000000LL; /* 8 s bounded wait (covers prewarm/scan without freezing WdiWiFi CEventQueue) */
    NTSTATUS ws = KeWaitForSingleObject(&a->WdiCmdDoneEvent, 0, 0, 0, &to);
    if (ws != STATUS_SUCCESS) {
        wlog_str("wdi_cmd_to cmd="); wlog_hex((uint32_t)cmd_type); wlog_str("\r\n"); wlog_flush();
        return O1W_NDIS_STATUS_FAILURE;
    }
    return a->wdi_cmd_status;
}

/* M4 task HW ops run directly on wifi_worker_thread (via o1w_shim_run_task) -> call o1w_worker_exec_cmd inline! */
static O1W_NDIS_STATUS wdi_hw_open(void *hw_ctx) { return o1w_worker_exec_cmd((O1_WIFI_ADAPTER *)hw_ctx, 1); }
static void wdi_hw_close(void *hw_ctx)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    if (!a) return;
    if (__atomic_load_n(&a->wdi_in_worker_task, __ATOMIC_ACQUIRE)) {
        (void)o1w_worker_exec_cmd(a, 2);
    } else {
        (void)wdi_submit_hw_cmd(a, 2);
    }
}
static O1W_NDIS_STATUS wdi_hw_scan(void *hw_ctx, O1W_WDI_PORT_ID pid, O1W_U32 tx_id, const O1W_PARSED_SCAN *scan)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    a->wdi_cmd_port_id = pid; a->wdi_cmd_tx_id = tx_id;
    if (scan) a->wdi_cmd_scan = *scan; else memset(&a->wdi_cmd_scan, 0, sizeof(a->wdi_cmd_scan));
    return o1w_worker_exec_cmd(a, 3);
}
static O1W_NDIS_STATUS wdi_hw_connect(void *hw_ctx, O1W_WDI_PORT_ID pid, O1W_U32 tx_id, const O1W_PARSED_CONNECT *conn)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    a->wdi_cmd_port_id = pid; a->wdi_cmd_tx_id = tx_id;
    if (conn) a->wdi_cmd_connect = *conn; else memset(&a->wdi_cmd_connect, 0, sizeof(a->wdi_cmd_connect));
    return o1w_worker_exec_cmd(a, 4);
}
static O1W_NDIS_STATUS wdi_hw_disconnect(void *hw_ctx, O1W_WDI_PORT_ID pid, O1W_U32 tx_id, const O1W_U8 bssid[6], O1W_U16 reason)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    a->wdi_cmd_port_id = pid; a->wdi_cmd_tx_id = tx_id; a->wdi_cmd_reason = reason;
    if (bssid) memcpy(a->wdi_cmd_bssid, bssid, 6u);
    return o1w_worker_exec_cmd(a, 5);
}
static O1W_NDIS_STATUS wdi_hw_set_key(void *hw_ctx, O1W_WDI_PORT_ID pid, const O1W_PARSED_CIPHER_KEY *key)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    (void)pid;
    if (key) a->wdi_cmd_key = *key; else memset(&a->wdi_cmd_key, 0, sizeof(a->wdi_cmd_key));
    return wdi_submit_hw_cmd(a, 6);
}
static O1W_NDIS_STATUS wdi_hw_del_key(void *hw_ctx, O1W_WDI_PORT_ID pid, const O1W_PARSED_CIPHER_KEY *key)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    (void)pid;
    if (key) a->wdi_cmd_key = *key; else memset(&a->wdi_cmd_key, 0, sizeof(a->wdi_cmd_key));
    return wdi_submit_hw_cmd(a, 7);
}
static O1W_NDIS_STATUS wdi_hw_set_radio(void *hw_ctx, O1W_BOOL on)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    wlog_str("wdi_radio on="); wlog_hex(on ? 1u : 0u); wlog_str("\r\n"); wlog_flush();
    if (a && !on) {
        __atomic_store_n(&a->wdi_abort_scan_tx, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&a->wdi_abort_scan, 1, __ATOMIC_RELEASE);
        if (a->state == O1WIFI_STATE_CONNECTED) {
            (void)wdi_worker_do_disconnect(a);
        }
    } else if (a && on) {
        __atomic_store_n(&a->wdi_abort_scan_tx, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&a->wdi_abort_scan, 0, __ATOMIC_RELEASE);
        if (!a->fw_ready || wdi_fw_is_dead(a)) {
            if (a->fw_ready) pcie1_hard_reset_chip(a, "radio_on_heal");
            (void)wfdma_bringup_with_retry(a, 2u);
        }
    }
    return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS wdi_hw_set_power(void *hw_ctx, O1W_U32 d)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    if (a && d == 1u && a->fw_ready && wdi_fw_is_dead(a)) {
        a->force_hard_reset = 1;
    }
    return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS wdi_hw_set_filter(void *hw_ctx, O1W_WDI_PORT_ID pid, O1W_U32 f)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    (void)pid; if (a) a->packet_filter = f;
    return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS wdi_hw_set_mcast(void *hw_ctx, O1W_WDI_PORT_ID pid, const O1W_U8 *m, O1W_U32 c)
{
    (void)hw_ctx; (void)pid; (void)m; (void)c; return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS wdi_hw_set_sae(void *hw_ctx, O1W_WDI_PORT_ID pid, const O1W_PARSED_SAE_PARAMS *sae)
{
    (void)hw_ctx; (void)pid; (void)sae; return O1W_NDIS_STATUS_NOT_SUPPORTED;
}
static O1W_NDIS_STATUS wdi_hw_tx_8023(void *hw_ctx, O1W_WDI_PORT_ID pid, O1W_WDI_PEER_ID peer, O1W_WDI_EXTENDED_TID tid,
                                      O1W_NET_BUFFER_LIST *nbl, O1W_BOOL exempt, O1W_U16 et, O1W_WDI_FRAME_ID fid)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    (void)pid; (void)peer; (void)tid; (void)fid;
    if (!a || !nbl || !a->tx_q || __atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE)) return O1W_NDIS_STATUS_FAILURE;
    NET_BUFFER_LIST *nl = (NET_BUFFER_LIST *)nbl;
    int queued_any = 0;
    for (NET_BUFFER *nb = nl->FirstNetBuffer; nb; nb = nb->Next) {
        uint32_t dlen = nb->DataLength;
        if (dlen < 14u || dlen > 1600u) continue;
        uint8_t tmp[1600];
        uint8_t eth[1536];
        uint8_t *src = (uint8_t *)NdisGetDataBuffer(nb, dlen, tmp, 1, 0);
        if (!src) continue;
        uint16_t wire_et = 0u;
        int was_80211 = 0;
        uint32_t elen = wdi_80211_to_eth(src, dlen, eth, sizeof(eth), &wire_et, &was_80211);
        if (elen < 14u || elen > 1536u) continue;
        /* Initial 4-way handshake EAPOL (before PTK installed) must always be plaintext;
         * once keys_ready=1, honor WDI's per-frame exempt flag so GTK rekey EAPOL is encrypted. */
        uint8_t ex = (exempt || (!a->keys_ready && (wire_et == 0x888Eu || et == 0x888Eu || et == 0x8E88u))) ? 1u : 0u;
        {
            static uint32_t s_wtx_log = 0u;
            if (wire_et == 0x888Eu || s_wtx_log < 12u) {
                if (wire_et != 0x888Eu) s_wtx_log++;
                if (g_wlog_len < sizeof(g_wlog) - 4096u) {
                    wlog_str("wdi_tx d11="); wlog_hex((uint32_t)was_80211);
                    wlog_str(" et="); wlog_hex(wire_et);
                    wlog_str(" ex="); wlog_hex(ex);
                    wlog_str(" l="); wlog_hex(elen);
                    if (wire_et == 0x888Eu && elen >= 21u) {
                        uint32_t ki = ((uint32_t)eth[19] << 8) | eth[20];
                        wlog_str(" ki="); wlog_hex(ki);
                        if (elen >= 135u && eth[113] == 0x30u) {
                            wlog_str(" rsn="); wlog_hex_bytes(eth + 113u, 22u);
                        }
                    }
                    wlog_str("\r\n");
                }
            }
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
        if (a->tx_count < TX_Q_SLOTS) {
            TX_QUEUED_PKT *slot = &a->tx_q[a->tx_tail];
            slot->len = elen;
            slot->exempt = ex;
            memcpy(slot->data, eth, elen);
            a->tx_tail = (a->tx_tail + 1u) % TX_Q_SLOTS;
            a->tx_count++;
            queued_any = 1;
        } else {
            a->tx_q_drops++;
        }
        KeReleaseSpinLock(&a->Lock, irql);
    }
    if (queued_any) KeSetEvent(&a->WakeEvent, 0, 0);
    return O1W_NDIS_STATUS_SUCCESS;
}
static void wdi_hw_rx_return(void *hw_ctx, O1W_NET_BUFFER_LIST *nbl)
{
    (void)hw_ctx;
    if (nbl) free_rx_nbl_chain((NET_BUFFER_LIST *)nbl);
}
static void wdi_hw_indicate_status(void *hw_ctx, O1W_NDIS_STATUS code, const void *buf, O1W_U32 len)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    if (!a || !a->MiniportHandle) return;
    int is_bss = (code == O1W_IND_WDI_BSS_ENTRY_LIST);
    if ((!is_bss || a->wdi_bss_log_cnt < 2u) && g_wlog_len < sizeof(g_wlog) - 4096u) {
        if (is_bss) a->wdi_bss_log_cnt++;
        O1W_U16 pid = (buf && len >= 16u) ? ((const O1W_WDI_MESSAGE_HEADER *)buf)->PortId : 0xFFFFu;
        O1W_U32 stv = (buf && len >= 16u) ? ((const O1W_WDI_MESSAGE_HEADER *)buf)->Status : 0u;
        wlog_str("ind="); wlog_hex(code); wlog_str(" p="); wlog_hex(pid);
        wlog_str(" st="); wlog_hex(stv); wlog_str(" len="); wlog_hex(len); wlog_str("\r\n");
        if (!is_bss) wlog_flush();
    }
    NDIS_STATUS_INDICATION ind;
    memset(&ind, 0, sizeof(ind));
    ind.Header.Type = 0x98u; ind.Header.Revision = 1u; ind.Header.Size = sizeof(ind);
    ind.SourceHandle = a->MiniportHandle;
    ind.PortNumber = 0u;
    ind.StatusCode = (NDIS_STATUS)code;
    ind.StatusBuffer = (PVOID)buf;
    ind.StatusBufferSize = len;
    /* Raise to DISPATCH_LEVEL using ARM64-proven KeAcquireSpinLockRaiseToDpc/KeReleaseSpinLock
     * so wdiwifi!CEventQueue defers completion to its own workitem instead of hijacking ours! */
    KIRQL old_irql = KeAcquireSpinLockRaiseToDpc(&a->WdiIndDpcLock);
    NdisMIndicateStatusEx(a->MiniportHandle, &ind);
    KeReleaseSpinLock(&a->WdiIndDpcLock, old_irql);
    if (!is_bss && g_wlog_len < sizeof(g_wlog) - 4096u) {
        wlog_str("ind_ret="); wlog_hex(code); wlog_str("\r\n"); wlog_flush();
    }
}
static void wdi_hw_log(void *hw_ctx, const char *msg)
{
    (void)hw_ctx;
    if (!msg) return;
    wlog_str(msg); wlog_str("\r\n"); wlog_flush();
}
static O1W_U64 wdi_hw_rxq_lock(void *hw_ctx)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    return a ? (O1W_U64)KeAcquireSpinLockRaiseToDpc(&a->WdiRxqLock) : 0ULL;
}
static void wdi_hw_rxq_unlock(void *hw_ctx, O1W_U64 tok)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    if (a) KeReleaseSpinLock(&a->WdiRxqLock, (KIRQL)tok);
}

static O1W_NDIS_STATUS wdi_hw_reset(void *hw_ctx, O1W_WDI_PORT_ID pid)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)hw_ctx;
    (void)pid;
    return o1w_worker_exec_cmd(a, 8);
}

static O1W_HW_OPS g_wdi_hw_ops = {
    wdi_hw_open, wdi_hw_close, wdi_hw_scan, wdi_hw_connect, wdi_hw_disconnect,
    wdi_hw_set_key, wdi_hw_del_key, wdi_hw_set_radio, wdi_hw_set_power,
    wdi_hw_set_filter, wdi_hw_set_mcast, wdi_hw_set_sae,
    wdi_hw_tx_8023, wdi_hw_rx_return, wdi_hw_indicate_status, wdi_hw_log,
    wdi_hw_rxq_lock, wdi_hw_rxq_unlock, wdi_hw_reset
};

static void wdi_task_workitem_cb(PVOID WorkItemContext, NDIS_HANDLE NdisIoWorkItemHandle)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)WorkItemContext;
    (void)NdisIoWorkItemHandle;
    if (!a) return;
    for (;;) {
        O1W_NDIS_OID_REQUEST *req = NULL;
        O1W_PENDING_TASK task;
        int has_item = 0;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->WdiTaskLock);
        if (a->wdi_tq_cnt > 0u) {
            req  = a->wdi_pending_oid_q[a->wdi_tq_head];
            task = a->wdi_pending_task_q[a->wdi_tq_head];
            a->wdi_pending_oid_q[a->wdi_tq_head] = NULL;
            a->wdi_tq_head = (a->wdi_tq_head + 1u) & 7u;
            a->wdi_tq_cnt--;
            has_item = 1;
        } else {
            a->wdi_tq_running = 0;
        }
        KeReleaseSpinLock(&a->WdiTaskLock, irql);
        if (!has_item) break;
        /* Strictly complete M3 first, then hand M4 off to wifi_worker_thread so workitem NEVER blocks on M4 */
        if (req && a->MiniportHandle) {
            NdisMOidRequestComplete(a->MiniportHandle, req, O1W_NDIS_STATUS_SUCCESS);
        }
        int m4_pushed = 0;
        irql = KeAcquireSpinLockRaiseToDpc(&a->WdiTaskLock);
        if (a->wdi_m4_cnt < 8u) {
            a->wdi_m4_q[a->wdi_m4_tail] = task;
            a->wdi_m4_tail = (a->wdi_m4_tail + 1u) & 7u;
            a->wdi_m4_cnt++;
            m4_pushed = 1;
        }
        KeReleaseSpinLock(&a->WdiTaskLock, irql);
        if (m4_pushed) {
            KeSetEvent(&a->WakeEvent, 0, 0);
        }
        if (g_wlog_len < sizeof(g_wlog) - 4096u) {
            wlog_str("m3_ok oid="); wlog_hex(task.oid); wlog_str(" tx="); wlog_hex(task.tx_id);
            wlog_str("\r\n"); wlog_flush();
        }
    }
}

static O1W_NDIS_STATUS wdi_allocate_adapter(
    O1W_HANDLE NdisMiniportHandle, O1W_HANDLE MiniportDriverContext,
    void *MiniportInitParameters, O1W_NDIS_WDI_INIT_PARAMETERS *NdisWdiInitParameters,
    O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES *RegistrationAttributes)
{
    (void)MiniportDriverContext; (void)MiniportInitParameters;
    wlog_str("wdi_alloc enter\r\n"); wlog_flush();
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*a), O1WIFI_POOL_TAG);
    if (!a) return O1W_NDIS_STATUS_RESOURCES;
    memset(a, 0, sizeof(*a));
    a->MiniportHandle = (NDIS_HANDLE)NdisMiniportHandle;
    (void)KeQueryPerformanceCounter(&a->qpc_freq);
    a->mac[0] = 0x02u; a->mac[1] = 0x66u; a->mac[2] = 0x39u; a->mac[3] = 0x15u; a->mac[4] = 0x50u; a->mac[5] = 0x01u;
    load_nvram_file(a);
    a->mac_frozen = 1; /* Freeze MAC once published to Windows WDI capabilities so cold-boot MAC never diverges */
    wlog_str("wdi_mac=");
    for (unsigned mi = 0u; mi < 6u; ++mi) { wlog_hex(a->mac[mi]); if (mi < 5u) wlog_str(":"); }
    wlog_str("\r\n"); wlog_flush();
    KeInitializeSpinLock(&a->Lock);
    KeInitializeSpinLock(&a->WdiRxqLock);
    KeInitializeSpinLock(&a->WdiTaskLock);
    KeInitializeSpinLock(&a->WdiIndDpcLock);
    KeInitializeEvent(&a->WakeEvent, 1, 0);
    KeInitializeEvent(&a->WdiCmdDoneEvent, 1, 0);

    a->tx_q = (TX_QUEUED_PKT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(TX_QUEUED_PKT) * TX_Q_SLOTS, O1WIFI_POOL_TAG);
    a->rx_tmp_va = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 4096u, O1WIFI_POOL_TAG);
    a->wdi_task_workitem = NdisAllocateIoWorkItem(a->MiniportHandle);
    NET_BUFFER_LIST_POOL_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.Header.Type = 0x80u; pp.Header.Revision = 1u; pp.Header.Size = sizeof(pp);
    pp.fAllocateNetBuffer = 1; pp.PoolTag = O1WIFI_POOL_TAG;
    a->RxNblPool = NdisAllocateNetBufferListPool(a->MiniportHandle, &pp);
    if (!a->tx_q || !a->rx_tmp_va || !a->wdi_task_workitem || !a->RxNblPool) {
        if (a->RxNblPool) NdisFreeNetBufferListPool(a->RxNblPool);
        if (a->wdi_task_workitem) NdisFreeIoWorkItem(a->wdi_task_workitem);
        if (a->rx_tmp_va) ExFreePoolWithTag(a->rx_tmp_va, O1WIFI_POOL_TAG);
        if (a->tx_q) ExFreePoolWithTag(a->tx_q, O1WIFI_POOL_TAG);
        if (a->nvram_buf) ExFreePoolWithTag(a->nvram_buf, O1WIFI_POOL_TAG);
        ExFreePoolWithTag(a, O1WIFI_POOL_TAG);
        return O1W_NDIS_STATUS_RESOURCES;
    }
    memset(a->tx_q, 0, sizeof(TX_QUEUED_PKT) * TX_Q_SLOTS);
    init_rx_slab(a);
    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    a->SharedSyncEvent = IoCreateSynchronizationEvent(&ev_name, &a->SharedSyncHandle);

    O1W_CAPABILITIES_CFG caps;
    memset(&caps, 0, sizeof(caps));
    caps.peer_wdi_version = O1W_WDI_VERSION_1_1_12;
    memcpy(caps.mac_addr, a->mac, 6u);
    caps.hw_radio_on      = O1W_TRUE;
    caps.sw_radio_on      = O1W_TRUE;
    caps.support_5ghz     = O1W_TRUE;
    caps.support_6ghz     = O1W_FALSE;
    caps.support_he_eht   = O1W_FALSE;
    caps.support_wpa3_sae = O1W_FALSE;
    caps.max_tx_rate_kbps = 866700U;
    caps.max_rx_rate_kbps = 866700U;
    caps.num_tx_streams   = 2U;
    caps.num_rx_streams   = 2U;
    caps.fw_version       = "MT6639-O1-WDI-1.0.2.11";

    o1w_shim_init(&a->wdi_shim, &caps, &g_wdi_hw_ops, a);
    O1W_NDIS_STATUS st = o1w_shim_allocate_adapter(&a->wdi_shim, NdisMiniportHandle,
                                                   NdisWdiInitParameters, RegistrationAttributes);
    if (st != O1W_NDIS_STATUS_SUCCESS) {
        if (a->SharedSyncHandle) ZwClose(a->SharedSyncHandle);
        destroy_rx_slab(a);
        NdisFreeNetBufferListPool(a->RxNblPool);
        NdisFreeIoWorkItem(a->wdi_task_workitem);
        ExFreePoolWithTag(a->rx_tmp_va, O1WIFI_POOL_TAG);
        ExFreePoolWithTag(a->tx_q, O1WIFI_POOL_TAG);
        if (a->nvram_buf) ExFreePoolWithTag(a->nvram_buf, O1WIFI_POOL_TAG);
        ExFreePoolWithTag(a, O1WIFI_POOL_TAG);
        return st;
    }
    RegistrationAttributes->MiniportAdapterContext = (O1W_HANDLE)a;
    g_adapter = a;
    HANDLE th = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, wifi_worker_thread, a))) {
        a->ThreadHandle = th;
        (void)ObReferenceObjectByHandle(th, 0x001F03FFu, NULL, 0, &a->ThreadObj, NULL);
    }
    wlog_str("wdi_alloc ok\r\n"); wlog_flush();
    return O1W_NDIS_STATUS_SUCCESS;
}

static void wdi_free_adapter(O1W_HANDLE AdapterCtx)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)AdapterCtx;
    if (!a) return;
    wlog_str("wdi_free enter\r\n"); wlog_flush();
    __atomic_store_n(&a->Paused, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&a->wdi_abort_scan_tx, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&a->wdi_abort_scan, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&a->StopFlag, 1, __ATOMIC_RELEASE);
    KeSetEvent(&a->WakeEvent, 0, 0);
    int th_done = 1;
    if (a->ThreadObj) {
        LONGLONG th_to = -40000000LL; /* 4 s bounded wait 鈥?never hang Windows reboot/PnP! */
        NTSTATUS ws = KeWaitForSingleObject(a->ThreadObj, 0, 0, 0, &th_to);
        if (ws != STATUS_SUCCESS) {
            th_done = 0;
            wlog_str("wdi_free th_to!\r\n"); wlog_flush();
        }
        ObDereferenceObject(a->ThreadObj);
        a->ThreadObj = NULL;
    }
    o1w_shim_free_adapter(&a->wdi_shim);
    if (!th_done) {
        /* Worker still stuck; stop DMA safely and return so PnP/Shutdown never deadlocks */
        if (a->bar0) (void)mt6639_wfdma_stop(a);
        if (g_adapter == a) g_adapter = NULL;
        return;
    }
    rx_ba_reset_all(a);
    if (a->timer_res_set) { (void)ExSetTimerResolution(0u, 0); a->timer_res_set = 0; }

    uint8_t steps[8];
    uint32_t nsteps = o1_build_halt_plan(
        a->fw_ready, a->bss_active, a->pcie_up, a->bar0 != 0,
        (a->spmi != 0 || a->bar0 != 0) ? 1 : 0,
        (a->pool_va != NULL || a->emi_va != NULL) ? 1 : 0,
        steps);
    for (uint32_t i = 0u; i < nsteps; ++i) {
        if (steps[i] == (uint8_t)O1_HALT_STEP_DEAUTH_BSS) {
            uint8_t *rx_tmp = get_rx_tmp(a);
            send_deauth_polite(a); abort_ch_priv(a, rx_tmp); cmd_bss_deactivate(a, rx_tmp);
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_STOP_WFDMA) {
            (void)mt6639_wfdma_stop(a);
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_CLEAR_BME) {
            if (a->cfg) rmw32(a->cfg, 0x04u, 4u, 0u);
            a->bme_on = 0;
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_WFSYS_RST) {
            (void)mt6639_wfsys_sw_rst(a);
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_UNMAP_MMIO) {
            pcie_unmap_all(a);
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_FREE_DMA) {
            if (a->emi_alloc_va) { MmFreeContiguousMemorySpecifyCache(a->emi_alloc_va, a->emi_alloc_sz, 0); a->emi_alloc_va = NULL; a->emi_va = NULL; }
            if (a->pool_alloc_va) { MmFreeContiguousMemorySpecifyCache(a->pool_alloc_va, a->pool_alloc_sz, 0); a->pool_alloc_va = NULL; a->pool_va = NULL; }
        }
    }
    if (a->ThreadHandle) ZwClose(a->ThreadHandle);
    if (a->SharedSyncHandle) ZwClose(a->SharedSyncHandle);
    if (a->wdi_task_workitem) NdisFreeIoWorkItem(a->wdi_task_workitem);
    destroy_rx_slab(a);
    if (a->RxNblPool) NdisFreeNetBufferListPool(a->RxNblPool);
    if (a->nvram_buf) ExFreePoolWithTag(a->nvram_buf, O1WIFI_POOL_TAG);
    if (a->rx_tmp_va) ExFreePoolWithTag(a->rx_tmp_va, O1WIFI_POOL_TAG);
    if (a->tx_q) ExFreePoolWithTag(a->tx_q, O1WIFI_POOL_TAG);
    if (g_adapter == a) g_adapter = NULL;
    ExFreePoolWithTag(a, O1WIFI_POOL_TAG);
}

static O1W_NDIS_STATUS wdi_open_adapter(O1W_HANDLE ctx, void *p) { (void)p; return o1w_shim_open_adapter(ctx ? &((O1_WIFI_ADAPTER *)ctx)->wdi_shim : NULL); }
static O1W_NDIS_STATUS wdi_close_adapter(O1W_HANDLE ctx) { return o1w_shim_close_adapter(ctx ? &((O1_WIFI_ADAPTER *)ctx)->wdi_shim : NULL); }
static O1W_NDIS_STATUS wdi_start_op(O1W_HANDLE ctx) { return o1w_shim_start_operation(ctx ? &((O1_WIFI_ADAPTER *)ctx)->wdi_shim : NULL); }
static void wdi_stop_op(O1W_HANDLE ctx) { o1w_shim_stop_operation(ctx ? &((O1_WIFI_ADAPTER *)ctx)->wdi_shim : NULL); }
static O1W_NDIS_STATUS wdi_post_pause(O1W_HANDLE ctx, void *p)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx; (void)p;
    wlog_str("wdi_post_pause\r\n"); wlog_flush();
    if (a) __atomic_store_n(&a->Paused, 1, __ATOMIC_RELEASE);
    return o1w_shim_post_pause(a ? &a->wdi_shim : NULL);
}
static O1W_NDIS_STATUS wdi_post_restart(O1W_HANDLE ctx, void *p)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx; (void)p;
    wlog_str("wdi_post_restart\r\n"); wlog_flush();
    if (a) {
        __atomic_store_n(&a->Paused, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&a->wdi_radio_ind_pending, 1, __ATOMIC_RELEASE);
        KeSetEvent(&a->WakeEvent, 0, 0);
    }
    return o1w_shim_post_restart(a ? &a->wdi_shim : NULL);
}
static O1W_NDIS_STATUS wdi_hang_diagnose(O1W_HANDLE d, O1W_U32 l, O1W_U32 bs, O1W_U8 *b, O1W_U32 *os)
{
    (void)d; (void)l; (void)bs; (void)b; if (os) *os = 0U; return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS wdi_tal_init(O1W_HANDLE ctx, O1W_HANDLE dph, O1W_NDIS_WDI_DATA_API *api,
                                    O1W_TAL_TXRX_HANDLE *out_ctx, O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS *out_h,
                                    O1W_U32 *out_extra)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx;
    wlog_str("wdi_tal_init\r\n"); wlog_flush();
    return o1w_shim_tal_txrx_initialize(a ? &a->wdi_shim : NULL, dph, api, out_ctx, out_h, out_extra);
}
static void wdi_tal_deinit(O1W_TAL_TXRX_HANDLE tal_ctx) { o1w_shim_tal_txrx_deinitialize((O1W_SHIM *)tal_ctx); }
static O1W_NDIS_STATUS wdi_oid_request(O1W_HANDLE ctx, O1W_NDIS_OID_REQUEST *req)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx;
    if (!a || !req) return O1W_NDIS_STATUS_INVALID_PARAMETER;
    O1W_U32 oid = (req->RequestType == O1W_NdisRequestMethod) ? req->DATA.METHOD_INFORMATION.Oid :
                  (req->RequestType == O1W_NdisRequestSetInformation) ? req->DATA.SET_INFORMATION.Oid :
                  req->DATA.QUERY_INFORMATION.Oid;
    O1W_U8 *ibuf = (req->RequestType == O1W_NdisRequestMethod) ? (O1W_U8 *)req->DATA.METHOD_INFORMATION.InformationBuffer :
                   (req->RequestType == O1W_NdisRequestSetInformation) ? (O1W_U8 *)req->DATA.SET_INFORMATION.InformationBuffer :
                   (O1W_U8 *)req->DATA.QUERY_INFORMATION.InformationBuffer;
    O1W_U16 pid = ibuf ? ((const O1W_WDI_MESSAGE_HEADER *)ibuf)->PortId : 0xFFFFu;
    O1W_U32 txid = ibuf ? ((const O1W_WDI_MESSAGE_HEADER *)ibuf)->TransactionId : 0u;
    if (g_wlog_len < sizeof(g_wlog) - 4096u) {
        wlog_str("oid_in="); wlog_hex(oid); wlog_str(" p="); wlog_hex(pid); wlog_str(" tx="); wlog_hex(txid);
        wlog_str("\r\n"); wlog_flush();
    }
    O1W_U32 in_len = (req->RequestType == O1W_NdisRequestMethod) ? req->DATA.METHOD_INFORMATION.InputBufferLength :
                     (req->RequestType == O1W_NdisRequestSetInformation) ? req->DATA.SET_INFORMATION.InformationBufferLength :
                     req->DATA.QUERY_INFORMATION.InformationBufferLength;
    int abort_is_scan = 0;
    uint32_t abort_tx_id = 0u;
    if (oid == O1W_OID_WDI_ABORT_TASK && ibuf && in_len > sizeof(O1W_WDI_MESSAGE_HEADER)) {
        O1W_WIRE_CANCEL_PARAMS abort_cp;
        if (o1w_tlv_decode_abort_task(ibuf + sizeof(O1W_WDI_MESSAGE_HEADER),
                                      in_len - (O1W_U32)sizeof(O1W_WDI_MESSAGE_HEADER),
                                      &abort_cp) == O1W_NDIS_STATUS_SUCCESS &&
            abort_cp.OriginalTaskOID == O1W_OID_WDI_TASK_SCAN) {
            abort_is_scan = 1;
            abort_tx_id = abort_cp.OriginalTransactionId;
        }
    }
    O1W_NDIS_STATUS st = o1w_shim_handle_oid(&a->wdi_shim, req);
    if (oid == O1W_OID_WDI_TASK_SCAN) {
        if (__atomic_load_n(&a->wdi_abort_scan_tx, __ATOMIC_ACQUIRE) == 0u) {
            __atomic_store_n(&a->wdi_abort_scan, 0, __ATOMIC_RELEASE);
        }
    } else if (oid == O1W_OID_WDI_ABORT_TASK && abort_is_scan) {
        __atomic_store_n(&a->wdi_abort_scan_tx, abort_tx_id, __ATOMIC_RELEASE);
        __atomic_store_n(&a->wdi_abort_scan, 1, __ATOMIC_RELEASE);
    }
    if (g_wlog_len < sizeof(g_wlog) - 4096u) {
        wlog_str("oid="); wlog_hex(oid); wlog_str(" p="); wlog_hex(pid); wlog_str(" tx="); wlog_hex(txid);
        wlog_str(" st="); wlog_hex(st);
        wlog_str(" pend="); wlog_hex(a->wdi_shim.pending_task.active ? 1u : 0u);
        wlog_str("\r\n"); wlog_flush();
    }
    if (st == O1W_NDIS_STATUS_SUCCESS && a->wdi_shim.pending_task.active && a->wdi_task_workitem) {
        O1W_PENDING_TASK snap = a->wdi_shim.pending_task;
        a->wdi_shim.pending_task.active = O1W_FALSE;
        int queue_now = 0;
        int queued_ok = 0;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->WdiTaskLock);
        if (a->wdi_tq_cnt < 8u) {
            a->wdi_pending_oid_q[a->wdi_tq_tail]  = req;
            a->wdi_pending_task_q[a->wdi_tq_tail] = snap;
            a->wdi_tq_tail = (a->wdi_tq_tail + 1u) & 7u;
            a->wdi_tq_cnt++;
            queued_ok = 1;
            if (!a->wdi_tq_running) {
                a->wdi_tq_running = 1;
                queue_now = 1;
            }
        }
        KeReleaseSpinLock(&a->WdiTaskLock, irql);
        if (!queued_ok) return O1W_NDIS_STATUS_RESOURCES;
        if (queue_now) NdisQueueIoWorkItem(a->wdi_task_workitem, wdi_task_workitem_cb, a);
        return O1W_NDIS_STATUS_PENDING;
    }
    return st;
}
static void wdi_cancel_oid(O1W_HANDLE ctx, void *rid) { (void)ctx; (void)rid; }
static void wdi_pnp_event(O1W_HANDLE ctx, void *ev) { (void)ctx; (void)ev; wlog_str("wdi_pnp_event\r\n"); wlog_flush(); }
static void wdi_shutdown(O1W_HANDLE ctx, O1W_U32 act)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx;
    (void)act;
    /* NEVER call wlog_flush() / ZwCreateFile during MiniportShutdownEx (NTFS may be tearing down)! */
    __atomic_store_n(&g_shutting_down, 1, __ATOMIC_RELEASE);
    if (a) {
        __atomic_store_n(&a->Paused, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&a->wdi_abort_scan, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&a->StopFlag, 1, __ATOMIC_RELEASE);
        KeSetEvent(&a->WakeEvent, 0, 0);
        if (a->bar0) (void)mt6639_wfdma_stop(a);
        if (a->cfg && a->bme_on) { rmw32(a->cfg, 0x04u, 4u, 0u); a->bme_on = 0; }
    }
}
static void wdi_unload(DRIVER_OBJECT *drv)
{
    (void)drv;
    wlog_str("wdi_unload\r\n"); wlog_flush();
    if (g_miniport_driver_handle) {
        NdisMDeregisterWdiMiniportDriver(g_miniport_driver_handle);
        g_miniport_driver_handle = NULL;
    }
}

static const void * volatile g_o1wifi_reloc_anchor = (const void *)&wdi_unload;

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    if (!g_o1wifi_reloc_anchor) return STATUS_UNSUCCESSFUL;
    wlog_str("o1wifi_wdi DriverEntry 1.0.2.13 (violin)\r\n"); wlog_flush();
    O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS mdrv;
    O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS wdi;
    o1w_shim_fill_driver_characteristics(&mdrv, (void *)wdi_unload, (void *)wdi_oid_request,
                                         (void *)wdi_cancel_oid, NULL, NULL, (void *)wdi_pnp_event, (void *)wdi_shutdown);
    o1w_shim_fill_wdi_characteristics(&wdi, wdi_allocate_adapter, wdi_free_adapter, wdi_open_adapter,
                                      wdi_close_adapter, wdi_start_op, wdi_stop_op, wdi_post_pause,
                                      wdi_post_restart, wdi_hang_diagnose, wdi_tal_init, wdi_tal_deinit);
    O1W_NDIS_STATUS st = NdisMRegisterWdiMiniportDriver(DriverObject, RegistryPath, (NDIS_HANDLE)&g_wdi_hw_ops,
                                                        &mdrv, &wdi, &g_miniport_driver_handle);
    wlog_str("NdisMRegisterWdiMiniportDriver st="); wlog_hex(st); wlog_str("\r\n"); wlog_flush();
    return (NTSTATUS)st;
}
#else

/* ---------- Control Device IOCTL Dispatch (\Device\O1Wifi) ---------- */

static NTSTATUS ctrl_create_close(DEVICE_OBJECT *dev, IRP *irp)
{
    (void)dev;
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS ctrl_ioctl(DEVICE_OBJECT *dev, IRP *irp)
{
    (void)dev;
    O1_WIFI_ADAPTER *a = g_adapter;
    IO_STACK_LOCATION *sp = irp->CurrentStackLocation;
    ULONG code = sp->DeviceIoControl.IoControlCode;
    ULONG in_len = sp->DeviceIoControl.InputBufferLength;
    ULONG out_len = sp->DeviceIoControl.OutputBufferLength;
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    if (!a) {
        st = STATUS_UNSUCCESSFUL;
    } else if (code == IOCTL_O1WIFI_GET_STATUS) {
        if (!irp->SystemBuffer || out_len < sizeof(O1WIFI_STATUS)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1WIFI_STATUS *s = (O1WIFI_STATUS *)irp->SystemBuffer;
            memset(s, 0, sizeof(*s));
            s->state = a->state;
            s->link_up = (uint32_t)a->link_up;
            s->link_speed_mbps = a->link_speed_mbps;
            s->channel = a->cur_ch;
            s->rssi = a->cur_rssi;
            s->encrypted = (uint32_t)a->use_enc;
            s->scan_count = a->scan_cnt;
            s->rx_packets = (uint32_t)a->rx_pkts;
            s->tx_packets = (uint32_t)a->tx_pkts;
            s->fw_ready = (uint32_t)a->fw_ready;
            s->pcie_link_up = (uint32_t)a->pcie_up;
            memcpy(s->mac, a->mac, 6u);
            memcpy(s->bssid, a->cur_bssid, 6u);
            s->ssid_len = a->cur_ssid_len;
            memcpy(s->ssid, a->cur_ssid, 33u);
            memcpy(s->detail, a->detail, sizeof(s->detail));
            info = sizeof(*s);
        }
    } else if (code == IOCTL_O1WIFI_SCAN) {
        __atomic_store_n(&a->PendingOp, 1, __ATOMIC_RELEASE);
        KeSetEvent(&a->WakeEvent, 0, 0);
    } else if (code == IOCTL_O1WIFI_GET_SCAN_LIST) {
        if (!irp->SystemBuffer || out_len < sizeof(O1WIFI_SCAN_LIST)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1WIFI_SCAN_LIST *lst = (O1WIFI_SCAN_LIST *)irp->SystemBuffer;
            memset(lst, 0, sizeof(*lst));
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
            uint32_t n = a->scan_cnt;
            if (n > O1WIFI_MAX_SCAN_ITEMS) n = O1WIFI_MAX_SCAN_ITEMS;
            lst->count = n;
            for (uint32_t i = 0; i < n; ++i) {
                memcpy(lst->items[i].bssid, a->scans[i].bssid, 6u);
                lst->items[i].channel = a->scans[i].ch;
                lst->items[i].rssi = a->scans[i].rssi;
                lst->items[i].has_rsn = a->scans[i].has_rsn;
                lst->items[i].has_psk = a->scans[i].rsn.has_psk;
                lst->items[i].has_sae = a->scans[i].rsn.has_sae;
                lst->items[i].ssid_len = a->scans[i].ssid_len;
                memcpy(lst->items[i].ssid, a->scans[i].ssid, a->scans[i].ssid_len);
                lst->items[i].ssid[a->scans[i].ssid_len] = '\0';
            }
            KeReleaseSpinLock(&a->Lock, irql);
            info = sizeof(*lst);
        }
    } else if (code == IOCTL_O1WIFI_CONNECT) {
        if (!irp->SystemBuffer || in_len < sizeof(O1WIFI_CONNECT_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            const O1WIFI_CONNECT_REQ *req = (const O1WIFI_CONNECT_REQ *)irp->SystemBuffer;
            if (req->ssid_len == 0 || req->ssid_len > 32u || req->psk_len > 63u) {
                st = STATUS_INVALID_PARAMETER;
            } else {
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
                a->req_ssid_len = (uint8_t)req->ssid_len;
                memcpy(a->req_ssid, req->ssid, req->ssid_len);
                a->req_psk_len = (uint8_t)req->psk_len;
                if (req->psk_len) memcpy(a->req_psk, req->psk, req->psk_len);
                KeReleaseSpinLock(&a->Lock, irql);
                __atomic_store_n(&a->PendingOp, 2, __ATOMIC_RELEASE);
                KeSetEvent(&a->WakeEvent, 0, 0);
            }
        }
    } else if (code == IOCTL_O1WIFI_DISCONNECT) {
        __atomic_store_n(&a->PendingOp, 3, __ATOMIC_RELEASE);
        KeSetEvent(&a->WakeEvent, 0, 0);
    } else {
        st = STATUS_INVALID_DEVICE_REQUEST;
    }

    irp->IoStatus.Status = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

/* ---------- NDIS 6.x Miniport Callbacks ---------- */

static ULONG g_supported_oids[] = {
    0x00010101u, 0x00010102u, 0x00010103u, 0x00010104u, 0x00010106u, 0x00010107u,
    0x00010108u, 0x00010109u, 0x0001010Au, 0x0001010Bu, 0x0001010Cu, 0x0001010Du,
    0x0001010Eu, 0x0001010Fu, 0x00010110u, 0x00010111u, 0x00010112u, 0x00010113u,
    0x00010114u, 0x00010115u, 0x00010116u, 0x0001011Au, 0x0001011Bu,
    0x00020101u, 0x00020102u, 0x00020103u, 0x00020104u, 0x00020105u, 0x00020106u, 0x0002020Eu,
    0x01010101u, 0x01010102u, 0x01010103u, 0x01010104u, 0x01010105u
};

static NDIS_STATUS mp_set_options(NDIS_HANDLE drv, NDIS_HANDLE ctx) { (void)drv; (void)ctx; return NDIS_STATUS_SUCCESS; }
static NDIS_STATUS mp_pause(NDIS_HANDLE ctx, PVOID params) { (void)params; __atomic_store_n(&((O1_WIFI_ADAPTER *)ctx)->Paused, 1, __ATOMIC_RELEASE); return NDIS_STATUS_SUCCESS; }
static NDIS_STATUS mp_restart(NDIS_HANDLE ctx, PVOID params) { (void)params; __atomic_store_n(&((O1_WIFI_ADAPTER *)ctx)->Paused, 0, __ATOMIC_RELEASE); return NDIS_STATUS_SUCCESS; }
static BOOLEAN mp_check_for_hang(NDIS_HANDLE ctx) { (void)ctx; return 0; }
static NDIS_STATUS mp_reset(NDIS_HANDLE ctx, BOOLEAN *addr_rst) { (void)ctx; if (addr_rst) *addr_rst = 0; return NDIS_STATUS_SUCCESS; }
static void mp_cancel_send(NDIS_HANDLE ctx, PVOID id) { (void)ctx; (void)id; }
static void mp_cancel_oid(NDIS_HANDLE ctx, PVOID id) { (void)ctx; (void)id; }
static void mp_pnp_event(NDIS_HANDLE ctx, PVOID ev) { (void)ctx; (void)ev; }
static void mp_shutdown(NDIS_HANDLE ctx, ULONG reason) { (void)ctx; (void)reason; }

static void mp_return_nbls(NDIS_HANDLE ctx, NET_BUFFER_LIST *nbls, ULONG flags)
{
    (void)ctx; (void)flags;
    free_rx_nbl_chain(nbls);
}

static void mp_send_nbls(NDIS_HANDLE ctx, NET_BUFFER_LIST *nbls, ULONG port, ULONG send_flags)
{
    (void)port;
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx;
    ULONG comp_flags = (send_flags & 1u) ? 1u : 0u; /* NDIS_SEND_FLAGS_DISPATCH_LEVEL -> COMPLETE_FLAGS_DISPATCH_LEVEL */
    int queued_any = 0;
    for (NET_BUFFER_LIST *cur = nbls; cur; cur = cur->Next) {
        cur->Status = NDIS_STATUS_SUCCESS;
        if (a->state != O1WIFI_STATE_CONNECTED || __atomic_load_n(&a->Paused, __ATOMIC_ACQUIRE)) continue;
        for (NET_BUFFER *nb = cur->FirstNetBuffer; nb; nb = nb->Next) {
            ULONG len = nb->DataLength;
            if (len < 14u || len > 1536u) continue;
            uint8_t tmp[1536];
            PVOID flat = NdisGetDataBuffer(nb, len, tmp, 1, 0);
            if (!flat) continue;
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&a->Lock);
            if (a->tx_count < TX_Q_SLOTS) {
                a->tx_q[a->tx_tail].len = len;
                memcpy(a->tx_q[a->tx_tail].data, flat, len);
                a->tx_tail = (a->tx_tail + 1u) % TX_Q_SLOTS;
                a->tx_count++;
                queued_any = 1;
            } else {
                a->tx_q_drops++;
            }
            KeReleaseSpinLock(&a->Lock, irql);
        }
    }
    if (queued_any) KeSetEvent(&a->WakeEvent, 0, 0);
    NdisMSendNetBufferListsComplete(a->MiniportHandle, nbls, comp_flags);
}

static NDIS_STATUS mp_oid_request(NDIS_HANDLE ctx, NDIS_OID_REQUEST *req)
{
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx;
    if (req->RequestType == 1u) { /* Set */
        ULONG oid = req->DATA.SET_INFORMATION.Oid;
        ULONG len = req->DATA.SET_INFORMATION.InformationBufferLength;
        if (oid == 0x0001010Eu && len >= 4u) {
            a->packet_filter = *(ULONG *)req->DATA.SET_INFORMATION.InformationBuffer;
            req->DATA.SET_INFORMATION.BytesRead = 4u;
            return NDIS_STATUS_SUCCESS;
        }
        if (oid == 0x0001010Fu || oid == 0x01010103u) {
            req->DATA.SET_INFORMATION.BytesRead = len;
            return NDIS_STATUS_SUCCESS;
        }
        return NDIS_STATUS_SUCCESS;
    }
    if (req->RequestType != 0u) return NDIS_STATUS_NOT_SUPPORTED;

    ULONG oid = req->DATA.QUERY_INFORMATION.Oid;
    PVOID out = req->DATA.QUERY_INFORMATION.InformationBuffer;
    ULONG cap = req->DATA.QUERY_INFORMATION.InformationBufferLength;
    uint32_t u32 = 0; uint64_t u64 = 0;
    const void *src = &u32; ULONG sz = 4u;
    static const char vdesc[] = "Xiaomi Pad 7 Ultra MT6639 Wi-Fi 7";
    NDIS_STATISTICS_INFO si;

    switch (oid) {
    case 0x00010101u: src = g_supported_oids; sz = sizeof(g_supported_oids); break;
    case 0x00010102u: u32 = 0u; break; /* HardwareStatusReady */
    case 0x00010103u: case 0x00010104u: u32 = 0u; break; /* NdisMedium802_3 */
    case 0x00010106u: case 0x0001010Au: case 0x0001010Fu: case 0x00010113u: u32 = 1500u; break;
    case 0x00010107u: u32 = a->link_up ? (a->link_speed_mbps * 10000u) : 100000u; break; /* 100bps units */
    case 0x00010108u: case 0x00010109u: u32 = 256u * 1514u; break;
    case 0x0001010Bu: u32 = 1514u; break;
    case 0x0001010Cu: u32 = 0x0014C3u; break;
    case 0x0001010Du: src = vdesc; sz = sizeof(vdesc); break;
    case 0x0001010Eu: u32 = a->packet_filter; break;
    case 0x00010110u: u32 = 0x00010000u; break;
    case 0x00010111u: case 0x00010112u: u32 = 16u; break;
    case 0x00010114u: u32 = a->link_up ? 0u : 1u; break; /* 0=Connected, 1=Disconnected */
    case 0x00010115u: u32 = 1514u; break;
    case 0x00010116u: u32 = 0x0000002Du; break;
    case 0x00020101u: u64 = a->tx_pkts; src = &u64; sz = 8u; break;
    case 0x00020102u: u64 = a->rx_pkts; src = &u64; sz = 8u; break;
    case 0x00020103u: case 0x00020104u: case 0x00020105u: u32 = 0u; break;
    case 0x00020106u:
        memset(&si, 0, sizeof(si));
        si.Header.Type = 0x80u; si.Header.Revision = 1u; si.Header.Size = sizeof(si);
        si.SupportedStatistics = 0x000003FCu;
        si.ifHCInOctets = a->rx_octets; si.ifHCInUcastPkts = a->rx_pkts;
        si.ifHCOutOctets = a->tx_octets; si.ifHCOutUcastPkts = a->tx_pkts;
        src = &si; sz = sizeof(si); break;
    case 0x01010101u: case 0x01010102u: src = a->mac; sz = 6u; break;
    case 0x01010105u: u32 = 32u; break;
    default: return NDIS_STATUS_NOT_SUPPORTED;
    }
    if (cap < sz) {
        req->DATA.QUERY_INFORMATION.BytesNeeded = sz;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    if (out && sz) memcpy(out, src, sz);
    req->DATA.QUERY_INFORMATION.BytesWritten = sz;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS mp_initialize(NDIS_HANDLE mp_handle, NDIS_HANDLE drv_ctx, PVOID init_params)
{
    (void)drv_ctx; (void)init_params;
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*a), O1WIFI_POOL_TAG);
    if (!a) return NDIS_STATUS_RESOURCES;
    memset(a, 0, sizeof(*a));
    a->MiniportHandle = mp_handle;
    (void)KeQueryPerformanceCounter(&a->qpc_freq);
    a->mac[0] = 0x02u; a->mac[1] = 0x66u; a->mac[2] = 0x39u; a->mac[3] = 0x15u; a->mac[4] = 0x50u; a->mac[5] = 0x01u;
    /* Load real factory MAC from mt6639_nvram.bin BEFORE NdisMSetMiniportAttributes so NDIS/TCP/IP match HW */
    load_nvram_file(a);
    o1_strcpy_n(a->detail, sizeof(a->detail), "starting");
    KeInitializeSpinLock(&a->Lock);
    KeInitializeEvent(&a->WakeEvent, 1 /* SynchronizationEvent */, 0);
    a->tx_q = (TX_QUEUED_PKT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(TX_QUEUED_PKT) * TX_Q_SLOTS, O1WIFI_POOL_TAG);
    if (!a->tx_q) { if (a->nvram_buf) ExFreePoolWithTag(a->nvram_buf, O1WIFI_POOL_TAG); ExFreePoolWithTag(a, O1WIFI_POOL_TAG); return NDIS_STATUS_RESOURCES; }
    memset(a->tx_q, 0, sizeof(TX_QUEUED_PKT) * TX_Q_SLOTS);
    a->rx_tmp_va = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 4096u, O1WIFI_POOL_TAG);
    if (!a->rx_tmp_va) { if (a->nvram_buf) ExFreePoolWithTag(a->nvram_buf, O1WIFI_POOL_TAG); ExFreePoolWithTag(a->tx_q, O1WIFI_POOL_TAG); ExFreePoolWithTag(a, O1WIFI_POOL_TAG); return NDIS_STATUS_RESOURCES; }

    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    a->SharedSyncEvent = IoCreateSynchronizationEvent(&ev_name, &a->SharedSyncHandle);

    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES reg;
    memset(&reg, 0, sizeof(reg));
    reg.Header.Type = 0x9Eu; reg.Header.Revision = 1u; reg.Header.Size = sizeof(reg);
    reg.MiniportAdapterContext = a;
    reg.AttributeFlags = 0x00000024u; /* NDIS_MINIPORT_ATTRIBUTES_NDIS_WDM | SURPRISE_REMOVE_OK */
    reg.CheckForHangTimeInSeconds = 0;
    reg.InterfaceType = 0;
    NDIS_STATUS st = NdisMSetMiniportAttributes(mp_handle, &reg);
    if (st != NDIS_STATUS_SUCCESS) goto init_fail;

    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES gen;
    memset(&gen, 0, sizeof(gen));
    gen.Header.Type = 0x9Fu; gen.Header.Revision = 2u; gen.Header.Size = sizeof(gen);
    gen.MediaType = 0u; /* NdisMedium802_3 */
    gen.PhysicalMediumType = 14u; /* NdisPhysicalMedium802_3 */
    gen.MtuSize = 1500u;
    gen.MaxXmitLinkSpeed = 1200000000ULL; gen.XmitLinkSpeed = 0ULL;
    gen.MaxRcvLinkSpeed  = 1200000000ULL; gen.RcvLinkSpeed  = 0ULL;
    gen.MediaConnectState = 2u; /* Disconnected initially */
    gen.MediaDuplexState = 2u;
    gen.LookaheadSize = 1500u;
    gen.MacOptions = 0x0000002Du;
    gen.SupportedPacketFilters = 0x0000002Fu;
    gen.MaxMulticastListSize = 32u;
    gen.MacAddressLength = 6u;
    memcpy(gen.PermanentMacAddress, a->mac, 6u);
    memcpy(gen.CurrentMacAddress, a->mac, 6u);
    gen.AccessType = 2u;
    gen.DirectionType = 0u;
    gen.ConnectionType = 1u;
    gen.IfType = 6u;
    gen.IfConnectorPresent = 1;
    gen.SupportedStatistics = 0x000003FCu;
    gen.SupportedOidList = g_supported_oids;
    gen.SupportedOidListLength = sizeof(g_supported_oids);
    st = NdisMSetMiniportAttributes(mp_handle, &gen);
    if (st != NDIS_STATUS_SUCCESS) goto init_fail;

    NET_BUFFER_LIST_POOL_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.Header.Type = 0x80u; pp.Header.Revision = 1u; pp.Header.Size = sizeof(pp);
    pp.fAllocateNetBuffer = 1;
    pp.PoolTag = O1WIFI_POOL_TAG;
    a->RxNblPool = NdisAllocateNetBufferListPool(mp_handle, &pp);
    if (!a->RxNblPool) { st = NDIS_STATUS_RESOURCES; goto init_fail; }
    init_rx_slab(a);

    g_adapter = a;
    HANDLE th = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, wifi_worker_thread, a))) {
        a->ThreadHandle = th;
        (void)ObReferenceObjectByHandle(th, 0x001F03FFu, NULL, 0, &a->ThreadObj, NULL);
    }
    return NDIS_STATUS_SUCCESS;

init_fail:
    if (a->SharedSyncHandle) ZwClose(a->SharedSyncHandle);
    destroy_rx_slab(a);
    if (a->RxNblPool) NdisFreeNetBufferListPool(a->RxNblPool);
    if (a->rx_tmp_va) ExFreePoolWithTag(a->rx_tmp_va, O1WIFI_POOL_TAG);
    if (a->nvram_buf) ExFreePoolWithTag(a->nvram_buf, O1WIFI_POOL_TAG);
    if (a->tx_q) ExFreePoolWithTag(a->tx_q, O1WIFI_POOL_TAG);
    ExFreePoolWithTag(a, O1WIFI_POOL_TAG);
    return st;
}

static void mp_halt(NDIS_HANDLE ctx, ULONG action)
{
    (void)action;
    O1_WIFI_ADAPTER *a = (O1_WIFI_ADAPTER *)ctx;
    __atomic_store_n(&a->StopFlag, 1, __ATOMIC_RELEASE);
    KeSetEvent(&a->WakeEvent, 0, 0);
    if (a->ThreadObj) { KeWaitForSingleObject(a->ThreadObj, 0, 0, 0, NULL); ObDereferenceObject(a->ThreadObj); }
    rx_ba_reset_all(a);
    if (a->timer_res_set) { (void)ExSetTimerResolution(0u, 0); a->timer_res_set = 0; }

    /* Execute strict 6-step hardware teardown order before freeing DMA memory or unmapping MMIO:
     * 1) deauth/BSS deactivate  2) stop WFDMA  3) clear BME  4) WFSYS_SW_RST back to ROM 0x1D1E
     * 5) unmap MMIO  6) free DMA pool/EMI
     */
    uint8_t steps[8];
    uint32_t nsteps = o1_build_halt_plan(
        a->fw_ready, a->bss_active, a->pcie_up, a->bar0 != 0,
        (a->spmi != 0 || a->bar0 != 0) ? 1 : 0,
        (a->pool_va != NULL || a->emi_va != NULL) ? 1 : 0,
        steps);
    for (uint32_t i = 0u; i < nsteps; ++i) {
        if (steps[i] == (uint8_t)O1_HALT_STEP_DEAUTH_BSS) {
            uint8_t *rx_tmp = get_rx_tmp(a);
            send_deauth_polite(a);
            abort_ch_priv(a, rx_tmp);
            cmd_bss_deactivate(a, rx_tmp);
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_STOP_WFDMA) {
            (void)mt6639_wfdma_stop(a);
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_CLEAR_BME) {
            if (a->cfg) rmw32(a->cfg, 0x04u, 4u, 0u);
            a->bme_on = 0;
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_WFSYS_RST) {
            int rok = mt6639_wfsys_sw_rst(a);
            wlog_str("halt_done rom="); wlog_hex(a->last_rom);
            wlog_str(" ok="); wlog_hex((uint32_t)rok); wlog_str("\r\n");
            wlog_flush();
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_UNMAP_MMIO) {
            pcie_unmap_all(a);
        } else if (steps[i] == (uint8_t)O1_HALT_STEP_FREE_DMA) {
            if (a->emi_alloc_va) { MmFreeContiguousMemorySpecifyCache(a->emi_alloc_va, a->emi_alloc_sz, 0); a->emi_alloc_va = NULL; a->emi_va = NULL; }
            if (a->pool_alloc_va) { MmFreeContiguousMemorySpecifyCache(a->pool_alloc_va, a->pool_alloc_sz, 0); a->pool_alloc_va = NULL; a->pool_va = NULL; }
        }
    }

    o1_sec_zero(a->cur_ptk, sizeof(a->cur_ptk));
    o1_sec_zero(a->rekey_ptk, sizeof(a->rekey_ptk));
    o1_sec_zero(a->saved_pmk, sizeof(a->saved_pmk));
    if (a->ThreadHandle) ZwClose(a->ThreadHandle);
    if (a->SharedSyncHandle) ZwClose(a->SharedSyncHandle);
    destroy_rx_slab(a);
    if (a->RxNblPool) NdisFreeNetBufferListPool(a->RxNblPool);
    if (a->nvram_buf) ExFreePoolWithTag(a->nvram_buf, O1WIFI_POOL_TAG);
    if (a->rx_tmp_va) ExFreePoolWithTag(a->rx_tmp_va, O1WIFI_POOL_TAG);
    if (a->tx_q) ExFreePoolWithTag(a->tx_q, O1WIFI_POOL_TAG);
    if (g_adapter == a) g_adapter = NULL;
    ExFreePoolWithTag(a, O1WIFI_POOL_TAG);
}

static void mp_unload(DRIVER_OBJECT *drv)
{
    (void)drv;
    if (g_ctrl_dev_handle) { NdisDeregisterDeviceEx(g_ctrl_dev_handle); g_ctrl_dev_handle = NULL; }
    if (g_miniport_driver_handle) { NdisMDeregisterMiniportDriver(g_miniport_driver_handle); g_miniport_driver_handle = NULL; }
}

static const void * volatile g_o1wifi_reloc_anchor = (const void *)&mp_unload;

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    if (!g_o1wifi_reloc_anchor) return STATUS_UNSUCCESSFUL;
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS ch;
    memset(&ch, 0, sizeof(ch));
    ch.Header.Type = 0x8Au; ch.Header.Revision = 3u; ch.Header.Size = sizeof(ch);
    ch.MajorNdisVersion = 6u; ch.MinorNdisVersion = 30u;
    ch.MajorDriverVersion = 1u; ch.MinorDriverVersion = 0u;
    ch.SetOptionsHandler = mp_set_options;
    ch.InitializeHandlerEx = mp_initialize;
    ch.HaltHandlerEx = mp_halt;
    ch.UnloadHandler = mp_unload;
    ch.PauseHandler = mp_pause;
    ch.RestartHandler = mp_restart;
    ch.OidRequestHandler = mp_oid_request;
    ch.SendNetBufferListsHandler = mp_send_nbls;
    ch.ReturnNetBufferListsHandler = mp_return_nbls;
    ch.CancelSendHandler = mp_cancel_send;
    ch.CheckForHangHandlerEx = mp_check_for_hang;
    ch.ResetHandlerEx = mp_reset;
    ch.DevicePnPEventNotifyHandler = mp_pnp_event;
    ch.ShutdownHandlerEx = mp_shutdown;
    ch.CancelOidRequestHandler = mp_cancel_oid;

    NDIS_STATUS st = NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &ch, &g_miniport_driver_handle);
    if (st != NDIS_STATUS_SUCCESS) return st;

    /* Register user-mode control device \Device\O1Wifi / \DosDevices\O1Wifi */
    PVOID dispatch[28];
    memset(dispatch, 0, sizeof(dispatch));
    dispatch[IRP_MJ_CREATE] = ctrl_create_close;
    dispatch[IRP_MJ_CLOSE] = ctrl_create_close;
    dispatch[IRP_MJ_CLEANUP] = ctrl_create_close;
    dispatch[IRP_MJ_DEVICE_CONTROL] = ctrl_ioctl;

    UNICODE_STRING dev_name, sym_name;
    RtlInitUnicodeString(&dev_name, L"\\Device\\O1Wifi");
    RtlInitUnicodeString(&sym_name, L"\\DosDevices\\O1Wifi");
    NDIS_DEVICE_OBJECT_ATTRIBUTES da;
    memset(&da, 0, sizeof(da));
    da.Header.Type = 0xA5u; da.Header.Revision = 1u; da.Header.Size = sizeof(da);
    da.DeviceName = &dev_name;
    da.SymbolicName = &sym_name;
    da.MajorFunctions = dispatch;
    da.DefaultSDDLString = NULL;
    (void)NdisRegisterDeviceEx(g_miniport_driver_handle, &da, &g_ctrl_dev_obj, &g_ctrl_dev_handle);
    return NDIS_STATUS_SUCCESS;
}
#endif /* O1WIFI_WDI_MODE */

#endif /* !O1WIFI_HOST_TEST */
