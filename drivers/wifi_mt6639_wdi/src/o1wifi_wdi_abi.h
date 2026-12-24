/*
 * o1wifi_wdi_abi.h — Self-contained Freestanding Build 26100/26200 ARM64
 *                    WDI 1.1.12 Lower Edge ABI & Wire-Format Definitions
 *
 * Verified byte-for-byte against:
 *   1. Build 26200 ARM64 stock_p1\ndis.sys    (1,486,208 B, sha256 70121a79...)
 *   2. Build 26200 ARM64 stock_p1\wdiwifi.sys (1,025,536 B, sha256 92fd2c51...)
 *   3. Build 26100.6584 WDK dot11wdi.h, wditypes.hpp, WABIModel.xml,
 *      ndis.h, ndis/nbl.h, ndis/oidrequest.h, TLVGeneratorParser.lib.
 *
 * Zero WDF / Zero WDFLDR.SYS / Zero CRT dependency.
 * Pure C11 freestanding (compiles cleanly with clang -mgeneral-regs-only).
 */

#ifndef O1WIFI_WDI_ABI_H
#define O1WIFI_WDI_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. Core Windows / NDIS 6.50+ Scalar & Status Types (64-bit ARM64 & x64)
 * ========================================================================= */

typedef uint8_t  O1W_U8;
typedef uint16_t O1W_U16;
typedef uint32_t O1W_U32;
typedef int32_t  O1W_S32;
typedef uint64_t O1W_U64;
typedef uint8_t  O1W_BOOL;
typedef void    *O1W_HANDLE;
typedef O1W_U32  O1W_NDIS_STATUS;
typedef O1W_U32  O1W_NDIS_OID;

#define O1W_TRUE  ((O1W_BOOL)1)
#define O1W_FALSE ((O1W_BOOL)0)

/* Standard NDIS / NT Status Codes */
#define O1W_NDIS_STATUS_SUCCESS                   ((O1W_NDIS_STATUS)0x00000000U)
#define O1W_NDIS_STATUS_PENDING                   ((O1W_NDIS_STATUS)0x00000103U)
#define O1W_NDIS_STATUS_FAILURE                   ((O1W_NDIS_STATUS)0xC0000001U)
#define O1W_NDIS_STATUS_INVALID_PARAMETER         ((O1W_NDIS_STATUS)0xC000000DU)
#define O1W_NDIS_STATUS_BUFFER_TOO_SHORT          ((O1W_NDIS_STATUS)0xC0010016U)
#define O1W_NDIS_STATUS_INVALID_LENGTH            ((O1W_NDIS_STATUS)0xC0010014U)
#define O1W_NDIS_STATUS_INVALID_DATA              ((O1W_NDIS_STATUS)0xC0010015U)
#define O1W_NDIS_STATUS_INVALID_OID               ((O1W_NDIS_STATUS)0xC0010017U)
#define O1W_NDIS_STATUS_NOT_SUPPORTED             ((O1W_NDIS_STATUS)0xC00000BBU)
#define O1W_NDIS_STATUS_RESOURCES                 ((O1W_NDIS_STATUS)0xC000009AU)
#define O1W_NDIS_STATUS_MEDIA_DISCONNECTED        ((O1W_NDIS_STATUS)0xC001001FU)
#define O1W_NDIS_STATUS_BAD_VERSION               ((O1W_NDIS_STATUS)0xC0010004U)
#define O1W_NDIS_STATUS_ADAPTER_NOT_READY         ((O1W_NDIS_STATUS)0xC0010011U)
#define O1W_NDIS_STATUS_INVALID_STATE             ((O1W_NDIS_STATUS)0xC001001AU)
#define O1W_NDIS_STATUS_REQUEST_ABORTED           ((O1W_NDIS_STATUS)0xC001000CU)

/* NDIS Object Header */
typedef struct _O1W_NDIS_OBJECT_HEADER {
    O1W_U8  Type;
    O1W_U8  Revision;
    O1W_U16 Size;
} O1W_NDIS_OBJECT_HEADER;
_Static_assert(sizeof(O1W_NDIS_OBJECT_HEADER) == 4, "NDIS_OBJECT_HEADER == 4");

/* NDIS Object Types */
#define O1W_NDIS_OBJECT_TYPE_DEFAULT                          0x80U
#define O1W_NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS  0x8AU
#define O1W_NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REG_ATTRS       0x9EU
#define O1W_NDIS_OBJECT_TYPE_STATUS_INDICATION                0x98U
#define O1W_NDIS_OBJECT_TYPE_OID_REQUEST                      0x96U
#define O1W_NDIS_OBJECT_TYPE_MINIPORT_WDI_CHARACTERISTICS     0xC0U
#define O1W_NDIS_OBJECT_TYPE_MINIPORT_WDI_DATA_HANDLERS       0xC1U
#define O1W_NDIS_OBJECT_TYPE_WDI_DATA_API                     0xC2U
#define O1W_NDIS_OBJECT_TYPE_WDI_INIT_PARAMETERS              0xC3U

/* WDI Versions (dot11wdi.h) */
#define O1W_WDI_VERSION_1_0      0x00010000U
#define O1W_WDI_VERSION_1_0_1    0x00010001U
#define O1W_WDI_VERSION_1_0_10   0x0001000AU
#define O1W_WDI_VERSION_1_0_20   0x00010014U
#define O1W_WDI_VERSION_1_0_21   0x00010015U
#define O1W_WDI_VERSION_1_1_0    0x00010100U
#define O1W_WDI_VERSION_1_1_4    0x00010104U
#define O1W_WDI_VERSION_1_1_5    0x00010105U
#define O1W_WDI_VERSION_1_1_6    0x00010106U
#define O1W_WDI_VERSION_1_1_8    0x00010108U
#define O1W_WDI_VERSION_1_1_9    0x00010109U
#define O1W_WDI_VERSION_1_1_10   0x0001010AU
#define O1W_WDI_VERSION_1_1_12   0x0001010CU /* Build 26100/26200 stock wdiwifi.sys */
#define O1W_WDI_VERSION_LATEST   O1W_WDI_VERSION_1_1_12

/* Basic Kernel List / Unicode String */
typedef struct _O1W_LIST_ENTRY {
    struct _O1W_LIST_ENTRY *Flink;
    struct _O1W_LIST_ENTRY *Blink;
} O1W_LIST_ENTRY;
_Static_assert(sizeof(O1W_LIST_ENTRY) == 16, "LIST_ENTRY == 16");

typedef struct _O1W_UNICODE_STRING {
    O1W_U16  Length;
    O1W_U16  MaximumLength;
    O1W_U16 *Buffer;
} O1W_UNICODE_STRING;
_Static_assert(sizeof(O1W_UNICODE_STRING) == 16, "UNICODE_STRING == 16");

/* =========================================================================
 * 2. NDIS_OID_REQUEST, NDIS_STATUS_INDICATION, NET_BUFFER_LIST (Build 26100/26200)
 * ========================================================================= */

typedef enum _O1W_NDIS_REQUEST_TYPE {
    O1W_NdisRequestQueryInformation = 0,
    O1W_NdisRequestSetInformation   = 1,
    O1W_NdisRequestQueryStatistics  = 2,
    O1W_NdisRequestMethod           = 12,
} O1W_NDIS_REQUEST_TYPE;

typedef struct _O1W_NDIS_OID_REQUEST {
    O1W_NDIS_OBJECT_HEADER Header;        /* +0x00 */
    O1W_U32                RequestType;   /* +0x04 */
    O1W_U32                PortNumber;    /* +0x08 */
    O1W_U32                Timeout;       /* +0x0C */
    void                  *RequestId;     /* +0x10 */
    O1W_HANDLE             RequestHandle; /* +0x18 */
    union {
        O1W_NDIS_OID Oid;
        struct {
            O1W_NDIS_OID Oid;                     /* +0x20 */
            void        *InformationBuffer;       /* +0x28 */
            O1W_U32      InformationBufferLength; /* +0x30 */
            O1W_U32      BytesWritten;            /* +0x34 */
            O1W_U32      BytesNeeded;             /* +0x38 */
        } QUERY_INFORMATION;
        struct {
            O1W_NDIS_OID Oid;                     /* +0x20 */
            void        *InformationBuffer;       /* +0x28 */
            O1W_U32      InformationBufferLength; /* +0x30 */
            O1W_U32      BytesRead;               /* +0x34 */
            O1W_U32      BytesNeeded;             /* +0x38 */
        } SET_INFORMATION;
        struct {
            O1W_NDIS_OID Oid;                     /* +0x20 */
            void        *InformationBuffer;       /* +0x28 */
            O1W_U32      InputBufferLength;       /* +0x30 */
            O1W_U32      OutputBufferLength;      /* +0x34 */
            O1W_U32      MethodId;                /* +0x38 */
            O1W_U32      BytesWritten;            /* +0x3C */
            O1W_U32      BytesRead;               /* +0x40 */
            O1W_U32      BytesNeeded;             /* +0x44 */
        } METHOD_INFORMATION;
    } DATA;
    O1W_U8 NdisReserved[16 * 8];
    O1W_U8 MiniportReserved[2 * 8];
    O1W_U8 SourceReserved[2 * 8];
    O1W_U8 SupportedRevision;
    O1W_U8 Reserved1;
    O1W_U16 Reserved2;
} O1W_NDIS_OID_REQUEST;

_Static_assert(offsetof(O1W_NDIS_OID_REQUEST, DATA.METHOD_INFORMATION.Oid) == 0x20, "OID @ +0x20");
_Static_assert(offsetof(O1W_NDIS_OID_REQUEST, DATA.METHOD_INFORMATION.InformationBuffer) == 0x28, "Buf @ +0x28");
_Static_assert(offsetof(O1W_NDIS_OID_REQUEST, DATA.METHOD_INFORMATION.InputBufferLength) == 0x30, "InLen @ +0x30");
_Static_assert(offsetof(O1W_NDIS_OID_REQUEST, DATA.METHOD_INFORMATION.OutputBufferLength) == 0x34, "OutLen @ +0x34");
_Static_assert(offsetof(O1W_NDIS_OID_REQUEST, DATA.METHOD_INFORMATION.BytesWritten) == 0x3C, "Written @ +0x3C");
_Static_assert(offsetof(O1W_NDIS_OID_REQUEST, DATA.METHOD_INFORMATION.BytesRead) == 0x40, "Read @ +0x40");
_Static_assert(offsetof(O1W_NDIS_OID_REQUEST, DATA.METHOD_INFORMATION.BytesNeeded) == 0x44, "Needed @ +0x44");

/* NDIS_STATUS_INDICATION — verified against wdiwifi.sys!0x1400107d8..0x140010808 */
typedef struct _O1W_NDIS_STATUS_INDICATION {
    O1W_NDIS_OBJECT_HEADER Header;            /* +0x00 (Type=0x98, Rev=1, Size=112) */
    O1W_HANDLE             SourceHandle;      /* +0x08 */
    O1W_U32                PortNumber;        /* +0x10 */
    O1W_NDIS_STATUS        StatusCode;        /* +0x14 (+20) */
    O1W_U32                Flags;             /* +0x18 */
    O1W_HANDLE             DestinationHandle; /* +0x20 */
    void                  *RequestId;         /* +0x28 */
    void                  *StatusBuffer;      /* +0x30 (+48) */
    O1W_U32                StatusBufferSize;  /* +0x38 (+56) */
    O1W_U8                 Guid[16];          /* +0x3C */
    void                  *NdisReserved[4];   /* +0x50 */
} O1W_NDIS_STATUS_INDICATION;

_Static_assert(offsetof(O1W_NDIS_STATUS_INDICATION, StatusCode) == 20, "StatusCode @ +20");
_Static_assert(offsetof(O1W_NDIS_STATUS_INDICATION, StatusBuffer) == 48, "StatusBuffer @ +48");
_Static_assert(offsetof(O1W_NDIS_STATUS_INDICATION, StatusBufferSize) == 56, "StatusBufferSize @ +56");
_Static_assert(sizeof(O1W_NDIS_STATUS_INDICATION) == 112, "NDIS_STATUS_INDICATION == 112");

/*
 * NET_BUFFER_LIST (64-bit ARM64/x64, ndis/nbl.h)
 * CRITICAL: DECLSPEC_ALIGN(16) on NdisReserved/ProtocolReserved/MiniportReserved
 * places MiniportReserved[0] at exact offset +0x60 (96) — binary-verified in
 * Build 26200 wdiwifi.sys!0x140005f94 (`ldr x23, [x21, #96]`)!
 */
typedef struct _O1W_NET_BUFFER O1W_NET_BUFFER;

typedef struct _O1W_NET_BUFFER_LIST {
    struct _O1W_NET_BUFFER_LIST *Next;                /* +0x00 */
    O1W_NET_BUFFER              *FirstNetBuffer;      /* +0x08 */
    void                        *Context;             /* +0x10 */
    struct _O1W_NET_BUFFER_LIST *ParentNetBufferList; /* +0x18 */
    O1W_HANDLE                   NdisPoolHandle;      /* +0x20 */
    O1W_U64                      AlignPad28;          /* +0x28 (DECLSPEC_ALIGN(16)) */
    void                        *NdisReserved[2];     /* +0x30 */
    void                        *ProtocolReserved[4]; /* +0x40 */
    void                        *MiniportReserved[2]; /* +0x60 (96) -> [0] = PWDI_FRAME_METADATA */
    void                        *Scratch;             /* +0x70 */
    O1W_HANDLE                   SourceHandle;        /* +0x78 */
    O1W_U32                      NblFlags;            /* +0x80 */
    O1W_S32                      ChildRefCount;       /* +0x84 */
    O1W_U32                      Flags;               /* +0x88 */
    O1W_NDIS_STATUS              Status;              /* +0x8C */
    void                        *NetBufferListInfo[32]; /* +0x90 */
} O1W_NET_BUFFER_LIST;

_Static_assert(offsetof(O1W_NET_BUFFER_LIST, MiniportReserved) == 0x60, "NBL MiniportReserved[0] == +0x60 (96)");
_Static_assert(offsetof(O1W_NET_BUFFER_LIST, NetBufferListInfo) == 0x90, "NBL NetBufferListInfo == +0x90");

/* NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES (ndis.h) */
typedef struct _O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES {
    O1W_NDIS_OBJECT_HEADER Header;                    /* +0x00 (Type=0x9E, Rev=1, Size=32) */
    O1W_HANDLE             MiniportAdapterContext;    /* +0x08 */
    O1W_U32                AttributeFlags;            /* +0x10 */
    O1W_U32                CheckForHangTimeInSeconds; /* +0x14 */
    O1W_U32                InterfaceType;             /* +0x18 (NdisInterfaceInternal=0, PCIBus=5, PNPBus=15) */
} O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;

_Static_assert(sizeof(O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES) == 32, "REG_ATTRS == 32");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES, MiniportAdapterContext) == 8, "Ctx @ +8");

#define O1W_NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE             0x00000001U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_INTERMEDIATE_DRIVER         0x00000002U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_NDIS_WDM                    0x00000004U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_BUS_MASTER                  0x00000008U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_NO_HALT_ON_SUSPEND          0x00000010U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_SURPRISE_REMOVE_OK          0x00000020U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_NOT_CO_NDIS                 0x00000040U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_DO_NOT_BIND                 0x00000080U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_REGISTER_BUGCHECK_CALLBACK  0x00000100U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_NO_PAUSE_ON_SUSPEND         0x00000200U
#define O1W_NDIS_MINIPORT_ATTRIBUTES_CONTROLS_DEVICE_POWER       0x00000400U

/* =========================================================================
 * 3. WDI 1.1.12 Registration, Init, Control & Data Path Structs (dot11wdi.h)
 * ========================================================================= */

typedef O1W_U16 O1W_WDI_PORT_ID;
typedef O1W_U16 O1W_WDI_PEER_ID;
typedef O1W_U16 O1W_WDI_FRAME_ID;
typedef O1W_U8  O1W_WDI_EXTENDED_TID;
typedef O1W_HANDLE O1W_TAL_TXRX_HANDLE;

#define O1W_WDI_PORT_ID_ADAPTER            ((O1W_WDI_PORT_ID)0xFFFFU)
#define O1W_WDI_PORT_ANY                   ((O1W_WDI_PORT_ID)0xFFFFU)
#define O1W_WDI_PEER_ANY                   ((O1W_WDI_PEER_ID)0xFFFFU)
#define O1W_WDI_EXT_TID_NON_QOS            ((O1W_WDI_EXTENDED_TID)16U)
#define O1W_WDI_EXT_TID_UNKNOWN            ((O1W_WDI_EXTENDED_TID)0x1FU)
#define O1W_WDI_TRANSACTION_ID_UNSOLICIT   0U
#define O1W_WDI_QUANTUM_INVALID            0xFFFFFFFFU
#define O1W_WDI_TX_MAX_FRAME_COUNT_INVALID 0xFFU
#define O1W_WDI_TX_CREDIT_INVALID          0xFFFFU

typedef struct _O1W_WDI_MAC_ADDRESS {
    O1W_U8 Address[6];
} O1W_WDI_MAC_ADDRESS;
_Static_assert(sizeof(O1W_WDI_MAC_ADDRESS) == 6, "WDI_MAC_ADDRESS == 6");

typedef struct _O1W_WDI_MESSAGE_HEADER {
    O1W_WDI_PORT_ID PortId;        /* +0x00 */
    O1W_U16         Reserved;      /* +0x02 */
    O1W_NDIS_STATUS Status;        /* +0x04 */
    O1W_U32         TransactionId; /* +0x08 */
    O1W_U32         IhvSpecificId; /* +0x0C */
} O1W_WDI_MESSAGE_HEADER;
_Static_assert(sizeof(O1W_WDI_MESSAGE_HEADER) == 16, "WDI_MESSAGE_HEADER == 16");

/* WDI Operation Modes */
#define O1W_WDI_OPERATION_MODE_STA         0x01U
#define O1W_WDI_OPERATION_MODE_P2P_DEVICE  0x08U
#define O1W_WDI_OPERATION_MODE_P2P_CLIENT  0x10U
#define O1W_WDI_OPERATION_MODE_P2P_GO      0x20U

/* WDI Interconnect Types */
#define O1W_WDI_INTERCONNECT_MEMORY_MAPPED 0U
#define O1W_WDI_INTERCONNECT_MESSAGE_BASED 1U

/* WDI TX Frame Status */
typedef enum _O1W_WDI_TX_FRAME_STATUS {
    O1W_WdiTxFrameStatus_Ok                = 0,
    O1W_WdiTxFrameStatus_Discard           = 1,
    O1W_WdiTxFrameStatus_NoAck             = 2,
    O1W_WdiTxFrameStatus_TransferCancelled = 3,
    O1W_WdiTxFrameStatus_SendCancelled     = 4,
    O1W_WdiTxFrameStatus_SendPostponed     = 5,
    O1W_WdiTxFrameStatus_TransferFailed    = 128,
} O1W_WDI_TX_FRAME_STATUS;

/* WDI TX Pause Reason */
typedef enum _O1W_WDI_TX_PAUSE_REASON {
    O1W_WDI_TX_PAUSE_REASON_NULL        = 0x00000000U,
    O1W_WDI_TX_PAUSE_REASON_CREDIT      = 0x00000001U,
    O1W_WDI_TX_PAUSE_REASON_PEER_CREATE = 0x00000002U,
    O1W_WDI_TX_PAUSE_REASON_PS          = 0x00000004U,
} O1W_WDI_TX_PAUSE_REASON;

/* WDI RX Indication Level */
typedef enum _O1W_WDI_RX_INDICATION_LEVEL {
    O1W_WDI_RX_INDICATION_DISPATCH_GENERAL      = 0,
    O1W_WDI_RX_INDICATION_DISPATCH_FIRST_OF_DPC = 1,
    O1W_WDI_RX_INDICATION_FROM_RX_RESUME_FRAMES = 2,
    O1W_WDI_RX_INDICATION_PASSIVE               = 3,
} O1W_WDI_RX_INDICATION_LEVEL;

typedef enum _O1W_WDI_EXEMPTION_ACTION_TYPE {
    O1W_WDI_EXEMPT_NO_EXEMPTION                   = 0,
    O1W_WDI_EXEMPT_ALWAYS                         = 1,
    O1W_WDI_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE = 2,
} O1W_WDI_EXEMPTION_ACTION_TYPE;

typedef enum _O1W_WDI_FRAME_PAYLOAD_TYPE {
    O1W_WDI_FRAME_MSDU          = 0,
    O1W_WDI_FRAME_MSDU_FRAGMENT = 1,
} O1W_WDI_FRAME_PAYLOAD_TYPE;

typedef union _O1W_WDI_TXRX_MPDU_PN {
    O1W_U32 Pn24;
    O1W_U64 Pn48;
    O1W_U64 Pn128[2];
} O1W_WDI_TXRX_MPDU_PN;
_Static_assert(sizeof(O1W_WDI_TXRX_MPDU_PN) == 16, "WDI_TXRX_MPDU_PN == 16");

/* Naturally-aligned WDI datapath structs (declared BEFORE pshpack1 in dot11wdi.h) */
typedef struct _O1W_WDI_TX_COMPLETE_DATA {
    O1W_U16              SeqCtl;
    O1W_U8               PnLength;
    O1W_U8               RetryCount;
    O1W_U16              wPad;
    O1W_WDI_TXRX_MPDU_PN MpduPN;
    O1W_U64              ReplayIHVReserved0;
    O1W_U64              ReplayIHVReserved1;
} O1W_WDI_TX_COMPLETE_DATA;
_Static_assert(sizeof(O1W_WDI_TX_COMPLETE_DATA) == 40, "WDI_TX_COMPLETE_DATA == 40");
_Static_assert(offsetof(O1W_WDI_TX_COMPLETE_DATA, MpduPN) == 8, "MpduPN @ +8");

typedef struct _O1W_WDI_TX_METADATA {
    O1W_WDI_PORT_ID      PortID;              /* +0x00 */
    O1W_WDI_PEER_ID      PeerID;              /* +0x02 */
    O1W_WDI_EXTENDED_TID ExTID;               /* +0x04 */
    O1W_BOOL             IsUnicast;           /* +0x05 */
    O1W_BOOL             bAllowLegacyRates;   /* +0x06 */
    O1W_U16              Ethertype;           /* +0x08 */
    O1W_BOOL             bTxCompleteRequired; /* +0x0A */
    O1W_U8               PnLength;            /* +0x0B */
    O1W_U16              TxCost;              /* +0x0C */
    O1W_U32              ExemptionAction;     /* +0x10 */
    O1W_WDI_TXRX_MPDU_PN MpduPn;              /* +0x18 */
    O1W_U64              ReplayIHVReserved0;  /* +0x28 */
    O1W_U64              ReplayIHVReserved1;  /* +0x30 */
    O1W_U16              SeqCtl;              /* +0x38 */
    O1W_U16              wPad;                /* +0x3A */
} O1W_WDI_TX_METADATA;
_Static_assert(sizeof(O1W_WDI_TX_METADATA) == 64, "WDI_TX_METADATA == 64");
_Static_assert(offsetof(O1W_WDI_TX_METADATA, Ethertype) == 8, "Ethertype @ +8");
_Static_assert(offsetof(O1W_WDI_TX_METADATA, ExemptionAction) == 16, "ExemptionAction @ +16");
_Static_assert(offsetof(O1W_WDI_TX_METADATA, MpduPn) == 24, "MpduPn @ +24");
_Static_assert(offsetof(O1W_WDI_TX_METADATA, SeqCtl) == 56, "SeqCtl @ +56");

typedef struct _O1W_WDI_RX_METADATA {
    O1W_U32 PayloadType;
} O1W_WDI_RX_METADATA;
_Static_assert(sizeof(O1W_WDI_RX_METADATA) == 4, "WDI_RX_METADATA == 4");

typedef struct _O1W_WDI_FRAME_METADATA {
    O1W_LIST_ENTRY       Linkage; /* +0x00 */
    O1W_NET_BUFFER_LIST *pNBL;    /* +0x10 */
    O1W_WDI_FRAME_ID     FrameID; /* +0x18 */
    O1W_U16              wPad;    /* +0x1A */
    O1W_U32              dPad;    /* +0x1C */
    union {
        O1W_WDI_TX_METADATA txMetaData;
        O1W_WDI_RX_METADATA rxMetaData;
    } u;                          /* +0x20 */
} O1W_WDI_FRAME_METADATA;
_Static_assert(sizeof(O1W_WDI_FRAME_METADATA) == 96, "WDI_FRAME_METADATA == 96");
_Static_assert(offsetof(O1W_WDI_FRAME_METADATA, pNBL) == 16, "pNBL @ +16");
_Static_assert(offsetof(O1W_WDI_FRAME_METADATA, FrameID) == 24, "FrameID @ +24");
_Static_assert(offsetof(O1W_WDI_FRAME_METADATA, u) == 32, "u @ +32");

typedef struct _O1W_WDI_TXRX_PEER_CFG {
    O1W_U32 PeerQoSConfig;
} O1W_WDI_TXRX_PEER_CFG;

typedef struct _O1W_WDI_TXRX_CAPABILITIES {
    O1W_U32 InterconnectType;
    struct {
        O1W_BOOL TargetPriorityQueueing;
        O1W_U16  MaxScatterGatherElementsPerFrame;
        O1W_BOOL ExplicitSendCompleteFlagRequired;
        O1W_U8   bPad;
        O1W_U16  MinEffectiveSize;
        O1W_U16  FrameSizeGranularity;
    } TransmitCapabilities;
    struct {
        O1W_BOOL RxTxForwarding;
        O1W_U32  MaxThroughput;
    } ReceiveCapabilities;
} O1W_WDI_TXRX_CAPABILITIES;
_Static_assert(sizeof(O1W_WDI_TXRX_CAPABILITIES) == 24, "WDI_TXRX_CAPABILITIES == 24");

typedef struct _O1W_WDI_TXRX_TARGET_CONFIGURATION {
    O1W_WDI_TXRX_CAPABILITIES TxRxCapabilities;
    O1W_U8                    MaxNumPorts;
    O1W_U8                    MaxNumPeers;
} O1W_WDI_TXRX_TARGET_CONFIGURATION;
_Static_assert(sizeof(O1W_WDI_TXRX_TARGET_CONFIGURATION) == 28, "WDI_TXRX_TARGET_CONFIGURATION == 28");

typedef struct _O1W_TAL_TXRX_PARAMETERS {
    O1W_U16 MaxOutstandingTransfers;
} O1W_TAL_TXRX_PARAMETERS;
_Static_assert(sizeof(O1W_TAL_TXRX_PARAMETERS) == 2, "TAL_TXRX_PARAMETERS == 2");

/*
 * CRITICAL ABI FACT (binary-proven in dot11wdi.h line 557 AND Build 26200
 * wdiwifi.sys @ 0x140080eb0 / 0x1400825d8):
 *   NDIS_WDI_DATA_API and NDIS_MINIPORT_WDI_DATA_HANDLERS are inside
 *   `#include <pshpack1.h>`! Every function pointer starts at offset +4!
 */
#pragma pack(push, 1)

typedef void (*O1W_FN_TX_ABORT)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_NDIS_STATUS *);
typedef void (*O1W_FN_TX_TARGET_DESC_INIT)(O1W_TAL_TXRX_HANDLE, O1W_NET_BUFFER_LIST *, O1W_NDIS_STATUS *);
typedef void (*O1W_FN_TX_TARGET_DESC_DEINIT)(O1W_TAL_TXRX_HANDLE, O1W_NET_BUFFER_LIST *);
typedef void (*O1W_FN_TX_DATA_SEND)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_WDI_EXTENDED_TID, O1W_U16, O1W_U32, O1W_BOOL);
typedef void (*O1W_FN_TX_TAL_SEND)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_WDI_EXTENDED_TID, O1W_U16, O1W_U32, O1W_BOOL);
typedef void (*O1W_FN_TX_TAL_SEND_COMPLETE)(O1W_TAL_TXRX_HANDLE, O1W_NET_BUFFER_LIST *, O1W_U32);
typedef void (*O1W_FN_TX_TAL_QUEUE_IN_ORDER)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PEER_ID, O1W_U32);
typedef void (*O1W_FN_TX_PEER_BACKLOG)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_BOOL);
typedef void (*O1W_FN_TX_SUSPECT_FRAME_ABORT)(O1W_TAL_TXRX_HANDLE, O1W_U64, O1W_U16, O1W_NET_BUFFER_LIST **);

typedef void (*O1W_FN_RX_STOP)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_NDIS_STATUS *);
typedef void (*O1W_FN_RX_FLUSH)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID);
typedef void (*O1W_FN_RX_RESTART)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID);
typedef void (*O1W_FN_RX_GET_MPDUS)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PEER_ID, O1W_WDI_EXTENDED_TID, O1W_NET_BUFFER_LIST **);
typedef void (*O1W_FN_RX_RETURN_FRAMES)(O1W_TAL_TXRX_HANDLE, O1W_NET_BUFFER_LIST *);
typedef void (*O1W_FN_RX_RESUME)(O1W_TAL_TXRX_HANDLE);
typedef void (*O1W_FN_RX_THROTTLE)(O1W_TAL_TXRX_HANDLE, O1W_U32);
typedef void (*O1W_FN_RX_PPDU_RSSI)(O1W_TAL_TXRX_HANDLE, O1W_NET_BUFFER_LIST *, O1W_U8 *);

typedef O1W_NDIS_STATUS (*O1W_FN_TAL_TXRX_START)(O1W_TAL_TXRX_HANDLE, O1W_WDI_TXRX_TARGET_CONFIGURATION *, O1W_TAL_TXRX_PARAMETERS *);
typedef void (*O1W_FN_TAL_TXRX_STOP)(O1W_TAL_TXRX_HANDLE);
typedef void (*O1W_FN_TAL_TXRX_ADD_PORT)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_U32);
typedef void (*O1W_FN_TAL_TXRX_DELETE_PORT)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID);
typedef void (*O1W_FN_TAL_TXRX_SET_PORT_OPMODE)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_U32);
typedef void (*O1W_FN_TAL_TXRX_RESET_PORT)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID);
typedef void (*O1W_FN_TAL_TXRX_PEER_CONFIG)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_WDI_TXRX_PEER_CFG *);
typedef void (*O1W_FN_TAL_TXRX_PEER_DELETE_CONFIRM)(O1W_TAL_TXRX_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID);

typedef void (*O1W_FN_DATA_TX_DEQUEUE_IND)(O1W_HANDLE, O1W_U32, O1W_U8, O1W_U16, O1W_NET_BUFFER_LIST **);
typedef void (*O1W_FN_DATA_TX_TRANSFER_COMPLETE_IND)(O1W_HANDLE, O1W_U32, O1W_NET_BUFFER_LIST *);
typedef void (*O1W_FN_DATA_TX_SEND_COMPLETE_IND)(O1W_HANDLE, O1W_U32, O1W_U16, O1W_WDI_FRAME_ID *, O1W_WDI_TX_COMPLETE_DATA *);
typedef void (*O1W_FN_DATA_TX_QUERY_RA_TID_STATE)(O1W_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_WDI_EXTENDED_TID, O1W_NDIS_STATUS *, O1W_U16 *);
typedef void (*O1W_FN_DATA_TX_SEND_PAUSE_IND)(O1W_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_U32, O1W_U32);
typedef void (*O1W_FN_DATA_TX_SEND_RESTART_IND)(O1W_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_U32, O1W_U32);
typedef void (*O1W_FN_DATA_TX_RELEASE_FRAMES_IND)(O1W_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_U32, O1W_U8, O1W_U16, O1W_NET_BUFFER_LIST **);
typedef void (*O1W_FN_DATA_TX_INJECT_FRAME_IND)(O1W_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_WDI_EXTENDED_TID, O1W_NET_BUFFER_LIST *, O1W_BOOL, O1W_BOOL, O1W_U16, O1W_U32);
typedef void (*O1W_FN_DATA_TX_ABORT_CONFIRM)(O1W_HANDLE);
typedef void (*O1W_FN_DATA_RX_INORDER_DATA_IND)(O1W_HANDLE, O1W_U32, O1W_WDI_PEER_ID, O1W_WDI_EXTENDED_TID, void *, O1W_NDIS_STATUS *);
typedef void (*O1W_FN_DATA_RX_STOP_CONFIRM)(O1W_HANDLE);
typedef void (*O1W_FN_DATA_RX_FLUSH_CONFIRM)(O1W_HANDLE);
typedef void (*O1W_FN_DATA_PEER_CREATE_IND)(O1W_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_WDI_MAC_ADDRESS);
typedef void (*O1W_FN_DATA_PEER_DELETE_IND)(O1W_HANDLE, O1W_WDI_PORT_ID, O1W_WDI_PEER_ID, O1W_NDIS_STATUS *);
typedef O1W_WDI_FRAME_METADATA *(*O1W_FN_DATA_ALLOC_FRAME_META)(O1W_HANDLE);
typedef void (*O1W_FN_DATA_FREE_FRAME_META)(O1W_HANDLE, O1W_WDI_FRAME_METADATA *);
typedef void (*O1W_FN_DATA_TX_QUERY_SUSPECT)(O1W_HANDLE, O1W_U64, O1W_NET_BUFFER_LIST *, O1W_BOOL *, O1W_BOOL *, O1W_NDIS_STATUS *);

typedef struct _O1W_NDIS_WDI_DATA_API {
    O1W_NDIS_OBJECT_HEADER               Header; /* Type=0xC2, Rev=2, Size=140 (0x8C) */
    O1W_FN_DATA_TX_DEQUEUE_IND           TxDequeueIndication;
    O1W_FN_DATA_TX_TRANSFER_COMPLETE_IND TxTransferCompleteIndication;
    O1W_FN_DATA_TX_SEND_COMPLETE_IND     TxSendCompleteIndication;
    O1W_FN_DATA_TX_QUERY_RA_TID_STATE    TxQueryRATIDState;
    O1W_FN_DATA_TX_SEND_PAUSE_IND        TxSendPauseIndication;
    O1W_FN_DATA_TX_SEND_RESTART_IND      TxSendRestartIndication;
    O1W_FN_DATA_TX_RELEASE_FRAMES_IND    TxReleaseFrameIndication;
    O1W_FN_DATA_TX_INJECT_FRAME_IND      TxInjectFrameIndication;
    O1W_FN_DATA_TX_ABORT_CONFIRM         TxAbortConfirm;
    O1W_FN_DATA_RX_INORDER_DATA_IND      RxInorderDataIndication;
    O1W_FN_DATA_RX_STOP_CONFIRM          RxStopConfirm;
    O1W_FN_DATA_RX_FLUSH_CONFIRM         RxFlushConfirm;
    O1W_FN_DATA_PEER_CREATE_IND          PeerCreateIndication;
    O1W_FN_DATA_PEER_DELETE_IND          PeerDeleteIndication;
    O1W_FN_DATA_ALLOC_FRAME_META         AllocateWiFiFrameMetaData;
    O1W_FN_DATA_FREE_FRAME_META          FreeWiFiFrameMetaData;
    O1W_FN_DATA_TX_QUERY_SUSPECT         TxQuerySuspectFrameCompleteStatus;
} O1W_NDIS_WDI_DATA_API;

_Static_assert(sizeof(O1W_NDIS_WDI_DATA_API) == 140, "NDIS_WDI_DATA_API Rev2 == 140 (pack 1)");
_Static_assert(offsetof(O1W_NDIS_WDI_DATA_API, TxDequeueIndication) == 4, "TxDequeue @ +4");
_Static_assert(offsetof(O1W_NDIS_WDI_DATA_API, RxInorderDataIndication) == 76, "RxInorder @ +76");
_Static_assert(offsetof(O1W_NDIS_WDI_DATA_API, PeerCreateIndication) == 100, "PeerCreate @ +100");
_Static_assert(offsetof(O1W_NDIS_WDI_DATA_API, AllocateWiFiFrameMetaData) == 116, "AllocMeta @ +116");
_Static_assert(offsetof(O1W_NDIS_WDI_DATA_API, TxQuerySuspectFrameCompleteStatus) == 132, "Suspect @ +132");

typedef struct _O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS {
    O1W_NDIS_OBJECT_HEADER                Header; /* Type=0xC1, Rev=2, Size=204 (0xCC) */
    O1W_FN_TX_ABORT                       TxAbortHandler;
    O1W_FN_TX_TARGET_DESC_INIT            TxTargetDescInitHandler;
    O1W_FN_TX_TARGET_DESC_DEINIT          TxTargetDescDeInitHandler;
    O1W_FN_TX_DATA_SEND                   TxDataSendHandler;
    O1W_FN_TX_TAL_SEND                    TxTalSendHandler;
    O1W_FN_TX_TAL_SEND_COMPLETE           TxTalSendCompleteHandler;
    O1W_FN_TX_TAL_QUEUE_IN_ORDER          TxTalQueueInOrderHandler;
    O1W_FN_TX_PEER_BACKLOG                TxPeerBacklogHandler;
    O1W_FN_RX_STOP                        RxStopHandler;
    O1W_FN_RX_FLUSH                       RxFlushHandler;
    O1W_FN_RX_RESTART                     RxRestartHandler;
    O1W_FN_RX_GET_MPDUS                   RxGetMpdusHandler;
    O1W_FN_RX_RETURN_FRAMES               RxReturnFramesHandler;
    O1W_FN_RX_RESUME                      RxResumeHandler;
    O1W_FN_RX_THROTTLE                    RxThrottleHandler;
    O1W_FN_RX_PPDU_RSSI                   RxPpduRssiHandler;
    O1W_FN_TAL_TXRX_START                 TalTxRxStartHandler;
    O1W_FN_TAL_TXRX_STOP                  TalTxRxStopHandler;
    O1W_FN_TAL_TXRX_ADD_PORT              TalTxRxAddPortHandler;
    O1W_FN_TAL_TXRX_DELETE_PORT           TalTxRxDeletePortHandler;
    O1W_FN_TAL_TXRX_SET_PORT_OPMODE       TalTxRxSetPortOpModeHandler;
    O1W_FN_TAL_TXRX_RESET_PORT            TalTxRxResetPortHandler;
    O1W_FN_TAL_TXRX_PEER_CONFIG           TalTxRxPeerConfigHandler;
    O1W_FN_TAL_TXRX_PEER_DELETE_CONFIRM   TalTxRxPeerDeleteConfirmHandler;
    O1W_FN_TX_SUSPECT_FRAME_ABORT         TxSuspectFrameAbortHandler;
} O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS;

_Static_assert(sizeof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS) == 204, "WDI_DATA_HANDLERS Rev2 == 204 (pack 1)");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS, TxAbortHandler) == 4, "TxAbort @ +4");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS, RxGetMpdusHandler) == 92, "RxGetMpdus @ +92");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS, RxPpduRssiHandler) == 124, "RxPpduRssi @ +124");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS, TalTxRxStartHandler) == 132, "TalStart @ +132");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS, TxSuspectFrameAbortHandler) == 196, "Suspect @ +196");

/* Control-path OS & Miniport WDI structures (also inside pack(1) in dot11wdi.h; naturally aligned) */
typedef void (*O1W_FN_OPEN_ADAPTER_COMPLETE)(O1W_HANDLE, O1W_NDIS_STATUS);
typedef void (*O1W_FN_CLOSE_ADAPTER_COMPLETE)(O1W_HANDLE, O1W_NDIS_STATUS);
typedef void (*O1W_FN_UE_IDLE_CONFIRM)(O1W_HANDLE, O1W_U32);
typedef void (*O1W_FN_UE_IDLE_COMPLETE)(O1W_HANDLE);

typedef struct _O1W_NDIS_WDI_INIT_PARAMETERS {
    O1W_NDIS_OBJECT_HEADER        Header; /* Type=0xC3, Rev=1, Size=40 (0x28) */
    O1W_U32                       WdiVersion;
    O1W_FN_OPEN_ADAPTER_COMPLETE  OpenAdapterCompleteHandler;
    O1W_FN_CLOSE_ADAPTER_COMPLETE CloseAdapterCompleteHandler;
    O1W_FN_UE_IDLE_CONFIRM        UeIdleNotificationConfirm;
    O1W_FN_UE_IDLE_COMPLETE       UeIdleNotificationComplete;
} O1W_NDIS_WDI_INIT_PARAMETERS;
_Static_assert(sizeof(O1W_NDIS_WDI_INIT_PARAMETERS) == 40, "NDIS_WDI_INIT_PARAMETERS == 40");

typedef O1W_NDIS_STATUS (*O1W_FN_WDI_ALLOCATE_ADAPTER)(
    O1W_HANDLE, O1W_HANDLE, void *, O1W_NDIS_WDI_INIT_PARAMETERS *,
    O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES *);
typedef void (*O1W_FN_WDI_FREE_ADAPTER)(O1W_HANDLE);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_OPEN_ADAPTER)(O1W_HANDLE, void *);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_CLOSE_ADAPTER)(O1W_HANDLE);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_START_OP)(O1W_HANDLE);
typedef void (*O1W_FN_WDI_STOP_OP)(O1W_HANDLE);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_POST_PAUSE)(O1W_HANDLE, void *);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_POST_RESTART)(O1W_HANDLE, void *);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_HANG_DIAGNOSE)(O1W_HANDLE, O1W_U32, O1W_U32, O1W_U8 *, O1W_U32 *);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_TAL_TXRX_INIT)(
    O1W_HANDLE, O1W_HANDLE, O1W_NDIS_WDI_DATA_API *, O1W_TAL_TXRX_HANDLE *,
    O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS *, O1W_U32 *);
typedef void (*O1W_FN_WDI_TAL_TXRX_DEINIT)(O1W_TAL_TXRX_HANDLE);
typedef O1W_NDIS_STATUS (*O1W_FN_WDI_LE_IDLE)(O1W_HANDLE, O1W_BOOL);
typedef void (*O1W_FN_WDI_LE_CANCEL_IDLE)(O1W_HANDLE);

typedef struct _O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS {
    O1W_NDIS_OBJECT_HEADER     Header; /* Type=0xC0, Rev=1, Size=112 (0x70) */
    O1W_U32                    WdiVersion;
    O1W_FN_WDI_ALLOCATE_ADAPTER AllocateAdapterHandler;
    O1W_FN_WDI_FREE_ADAPTER     FreeAdapterHandler;
    O1W_FN_WDI_OPEN_ADAPTER     OpenAdapterHandler;
    O1W_FN_WDI_CLOSE_ADAPTER    CloseAdapterHandler;
    O1W_FN_WDI_START_OP         StartOperationHandler;
    O1W_FN_WDI_STOP_OP          StopOperationHandler;
    O1W_FN_WDI_POST_PAUSE       PostPauseHandler;
    O1W_FN_WDI_POST_RESTART     PostRestartHandler;
    O1W_FN_WDI_HANG_DIAGNOSE    HangDiagnoseHandler;
    O1W_FN_WDI_TAL_TXRX_INIT    TalTxRxInitializeHandler;
    O1W_FN_WDI_TAL_TXRX_DEINIT  TalTxRxDeinitializeHandler;
    O1W_FN_WDI_LE_IDLE          LeIdleNotificationHandler;
    O1W_FN_WDI_LE_CANCEL_IDLE   LeCancelIdleNotificationHandler;
} O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS;

_Static_assert(sizeof(O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS) == 112, "WDI_CHARACTERISTICS == 112");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS, WdiVersion) == 4, "WdiVersion @ +4");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS, TalTxRxInitializeHandler) == 80, "TalInit @ +80");

#pragma pack(pop)

/* NDIS_MINIPORT_DRIVER_CHARACTERISTICS (natural align; Rev 2 = 152B, Rev 3 = 160B) */
typedef struct _O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS {
    O1W_NDIS_OBJECT_HEADER Header; /* Type=0x8A, Rev=2 (152B) or Rev=3 (160B) */
    O1W_U8  MajorNdisVersion;      /* MUST be 6 */
    O1W_U8  MinorNdisVersion;      /* MUST be >= 50 (binary-verified wdiwifi.sys!0x140012c74) */
    O1W_U8  MajorDriverVersion;
    O1W_U8  MinorDriverVersion;
    O1W_U32 Flags;
    void   *SetOptionsHandler;
    void   *InitializeHandlerEx;
    void   *HaltHandlerEx;
    void   *UnloadHandler;
    void   *PauseHandler;
    void   *RestartHandler;
    void   *OidRequestHandler;
    void   *SendNetBufferListsHandler;
    void   *ReturnNetBufferListsHandler;
    void   *CancelSendHandler;
    void   *CheckForHangHandlerEx;
    void   *ResetHandlerEx;
    void   *DevicePnPEventNotifyHandler;
    void   *ShutdownHandlerEx;
    void   *CancelOidRequestHandler;
    void   *DirectOidRequestHandler;
    void   *CancelDirectOidRequestHandler;
    void   *SynchronousOidRequestHandler; /* Rev 3 (NDIS 6.80+) */
} O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS;

#define O1W_NDIS_SIZEOF_MINIPORT_DRIVER_CHARS_REV2 152U
#define O1W_NDIS_SIZEOF_MINIPORT_DRIVER_CHARS_REV3 160U
_Static_assert(sizeof(O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS) == 160, "MDRV_CHARS Rev3 == 160");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS, OidRequestHandler) == 64, "OidReq @ +64");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS, CancelOidRequestHandler) == 128, "CancelOid @ +128");
_Static_assert(offsetof(O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS, DirectOidRequestHandler) == 136, "DirectOid @ +136");

/* =========================================================================
 * 4. WDI Message IDs, OIDs & Status Indications (dot11wdi.h)
 * ========================================================================= */

#define O1W_WDI_OID_PREFIX        0xE4400000U
#define O1W_WDI_INDICATION_PREFIX 0x40050000U
#define O1W_WDI_OID(id)           (O1W_WDI_OID_PREFIX | ((O1W_U32)(id)))
#define O1W_WDI_IND(id)           (O1W_WDI_INDICATION_PREFIX | ((O1W_U32)(id)))

/* Message IDs */
#define O1W_WDI_MSG_TASK_OPEN                       1U
#define O1W_WDI_MSG_TASK_CLOSE                      2U
#define O1W_WDI_MSG_SET_HOST_DETECT_ERROR           3U
#define O1W_WDI_MSG_TASK_SCAN                       4U
#define O1W_WDI_MSG_TASK_CONNECT                    6U
#define O1W_WDI_MSG_TASK_DOT11_RESET                7U
#define O1W_WDI_MSG_TASK_DISCONNECT                 8U
#define O1W_WDI_MSG_TASK_SET_RADIO_STATE            11U
#define O1W_WDI_MSG_TASK_CREATE_PORT                12U
#define O1W_WDI_MSG_TASK_DELETE_PORT                13U
#define O1W_WDI_MSG_SET_POWER_STATE                 19U
#define O1W_WDI_MSG_IND_DISCONNECT_COMPLETE         21U
#define O1W_WDI_MSG_IND_SET_RADIO_STATE_COMPLETE    22U
#define O1W_WDI_MSG_SET_OPERATION_MODE              24U
#define O1W_WDI_MSG_SET_PRIVACY_EXEMPTION_LIST      28U
#define O1W_WDI_MSG_SET_ADD_CIPHER_KEYS             29U
#define O1W_WDI_MSG_SET_DELETE_CIPHER_KEYS          30U
#define O1W_WDI_MSG_SET_DEFAULT_KEY_ID              31U
#define O1W_WDI_MSG_SET_CONNECTION_QUALITY          32U
#define O1W_WDI_MSG_GET_STATISTICS                  34U
#define O1W_WDI_MSG_SET_RECEIVE_PACKET_FILTER       36U
#define O1W_WDI_MSG_GET_ADAPTER_CAPABILITIES        37U
#define O1W_WDI_MSG_GET_BSS_ENTRY_LIST              47U
#define O1W_WDI_MSG_IND_DISASSOCIATION              51U
#define O1W_WDI_MSG_IND_ROAMING_NEEDED              52U
#define O1W_WDI_MSG_IND_LINK_STATE_CHANGE           53U
#define O1W_WDI_MSG_IND_SCAN_COMPLETE               60U
#define O1W_WDI_MSG_IND_BSS_ENTRY_LIST              62U
#define O1W_WDI_MSG_IND_DOT11_RESET_COMPLETE        63U
#define O1W_WDI_MSG_IND_CONNECT_COMPLETE            64U
#define O1W_WDI_MSG_IND_RADIO_STATUS                67U
#define O1W_WDI_MSG_IND_CREATE_PORT_COMPLETE        68U
#define O1W_WDI_MSG_IND_DELETE_PORT_COMPLETE        69U
#define O1W_WDI_MSG_ABORT_TASK                      75U
#define O1W_WDI_MSG_IND_ASSOCIATION_RESULT          76U
#define O1W_WDI_MSG_SET_AUTO_POWER_SAVE             77U
#define O1W_WDI_MSG_GET_AUTO_POWER_SAVE             78U
#define O1W_WDI_MSG_SET_MULTICAST_LIST              81U
#define O1W_WDI_MSG_SET_ADAPTER_CONFIGURATION       85U
#define O1W_WDI_MSG_TASK_CHANGE_OPERATION_MODE      90U
#define O1W_WDI_MSG_IND_CHANGE_OP_MODE_COMPLETE     91U
#define O1W_WDI_MSG_IND_OPEN_COMPLETE               95U
#define O1W_WDI_MSG_IND_CLOSE_COMPLETE              96U
#define O1W_WDI_MSG_SET_FLUSH_BSS_ENTRY             97U
#define O1W_WDI_MSG_IND_SAE_AUTH_PARAMS_NEEDED      134U
#define O1W_WDI_MSG_SET_SAE_AUTH_PARAMS             135U
#define O1W_WDI_MSG_SET_LOCATION_PRIVACY            138U

/* OIDs */
#define O1W_OID_WDI_TASK_OPEN                     O1W_WDI_OID(O1W_WDI_MSG_TASK_OPEN)
#define O1W_OID_WDI_TASK_CLOSE                    O1W_WDI_OID(O1W_WDI_MSG_TASK_CLOSE)
#define O1W_OID_WDI_TASK_SCAN                     O1W_WDI_OID(O1W_WDI_MSG_TASK_SCAN)
#define O1W_OID_WDI_TASK_CONNECT                  O1W_WDI_OID(O1W_WDI_MSG_TASK_CONNECT)
#define O1W_OID_WDI_TASK_DOT11_RESET              O1W_WDI_OID(O1W_WDI_MSG_TASK_DOT11_RESET)
#define O1W_OID_WDI_TASK_DISCONNECT               O1W_WDI_OID(O1W_WDI_MSG_TASK_DISCONNECT)
#define O1W_OID_WDI_TASK_SET_RADIO_STATE          O1W_WDI_OID(O1W_WDI_MSG_TASK_SET_RADIO_STATE)
#define O1W_OID_WDI_TASK_CREATE_PORT              O1W_WDI_OID(O1W_WDI_MSG_TASK_CREATE_PORT)
#define O1W_OID_WDI_TASK_DELETE_PORT              O1W_WDI_OID(O1W_WDI_MSG_TASK_DELETE_PORT)
#define O1W_OID_WDI_SET_POWER_STATE               O1W_WDI_OID(O1W_WDI_MSG_SET_POWER_STATE)
#define O1W_OID_WDI_SET_OPERATION_MODE            O1W_WDI_OID(O1W_WDI_MSG_SET_OPERATION_MODE)
#define O1W_OID_WDI_SET_PRIVACY_EXEMPTION_LIST    O1W_WDI_OID(O1W_WDI_MSG_SET_PRIVACY_EXEMPTION_LIST)
#define O1W_OID_WDI_SET_ADD_CIPHER_KEYS           O1W_WDI_OID(O1W_WDI_MSG_SET_ADD_CIPHER_KEYS)
#define O1W_OID_WDI_SET_DELETE_CIPHER_KEYS        O1W_WDI_OID(O1W_WDI_MSG_SET_DELETE_CIPHER_KEYS)
#define O1W_OID_WDI_SET_DEFAULT_KEY_ID            O1W_WDI_OID(O1W_WDI_MSG_SET_DEFAULT_KEY_ID)
#define O1W_OID_WDI_SET_CONNECTION_QUALITY        O1W_WDI_OID(O1W_WDI_MSG_SET_CONNECTION_QUALITY)
#define O1W_OID_WDI_GET_STATISTICS                O1W_WDI_OID(O1W_WDI_MSG_GET_STATISTICS)
#define O1W_OID_WDI_SET_RECEIVE_PACKET_FILTER     O1W_WDI_OID(O1W_WDI_MSG_SET_RECEIVE_PACKET_FILTER)
#define O1W_OID_WDI_GET_ADAPTER_CAPABILITIES      O1W_WDI_OID(O1W_WDI_MSG_GET_ADAPTER_CAPABILITIES)
#define O1W_OID_WDI_GET_BSS_ENTRY_LIST            O1W_WDI_OID(O1W_WDI_MSG_GET_BSS_ENTRY_LIST)
#define O1W_OID_WDI_ABORT_TASK                    O1W_WDI_OID(O1W_WDI_MSG_ABORT_TASK)
#define O1W_OID_WDI_SET_AUTO_POWER_SAVE           O1W_WDI_OID(O1W_WDI_MSG_SET_AUTO_POWER_SAVE)
#define O1W_OID_WDI_GET_AUTO_POWER_SAVE           O1W_WDI_OID(O1W_WDI_MSG_GET_AUTO_POWER_SAVE)
#define O1W_OID_WDI_SET_MULTICAST_LIST            O1W_WDI_OID(O1W_WDI_MSG_SET_MULTICAST_LIST)
#define O1W_OID_WDI_SET_ADAPTER_CONFIGURATION     O1W_WDI_OID(O1W_WDI_MSG_SET_ADAPTER_CONFIGURATION)
#define O1W_OID_WDI_TASK_CHANGE_OPERATION_MODE    O1W_WDI_OID(O1W_WDI_MSG_TASK_CHANGE_OPERATION_MODE)
#define O1W_OID_WDI_SET_FLUSH_BSS_ENTRY           O1W_WDI_OID(O1W_WDI_MSG_SET_FLUSH_BSS_ENTRY)
#define O1W_OID_WDI_SET_SAE_AUTH_PARAMS           O1W_WDI_OID(O1W_WDI_MSG_SET_SAE_AUTH_PARAMS)
#define O1W_OID_WDI_SET_LOCATION_PRIVACY          O1W_WDI_OID(O1W_WDI_MSG_SET_LOCATION_PRIVACY)

/* Status Indications */
#define O1W_IND_WDI_OPEN_COMPLETE                 O1W_WDI_IND(O1W_WDI_MSG_IND_OPEN_COMPLETE)
#define O1W_IND_WDI_CLOSE_COMPLETE                O1W_WDI_IND(O1W_WDI_MSG_IND_CLOSE_COMPLETE)
#define O1W_IND_WDI_CREATE_PORT_COMPLETE          O1W_WDI_IND(O1W_WDI_MSG_IND_CREATE_PORT_COMPLETE)
#define O1W_IND_WDI_DELETE_PORT_COMPLETE          O1W_WDI_IND(O1W_WDI_MSG_IND_DELETE_PORT_COMPLETE)
#define O1W_IND_WDI_DOT11_RESET_COMPLETE          O1W_WDI_IND(O1W_WDI_MSG_IND_DOT11_RESET_COMPLETE)
#define O1W_IND_WDI_BSS_ENTRY_LIST                O1W_WDI_IND(O1W_WDI_MSG_IND_BSS_ENTRY_LIST)
#define O1W_IND_WDI_SCAN_COMPLETE                 O1W_WDI_IND(O1W_WDI_MSG_IND_SCAN_COMPLETE)
#define O1W_IND_WDI_ASSOCIATION_RESULT            O1W_WDI_IND(O1W_WDI_MSG_IND_ASSOCIATION_RESULT)
#define O1W_IND_WDI_CONNECT_COMPLETE              O1W_WDI_IND(O1W_WDI_MSG_IND_CONNECT_COMPLETE)
#define O1W_IND_WDI_DISCONNECT_COMPLETE           O1W_WDI_IND(O1W_WDI_MSG_IND_DISCONNECT_COMPLETE)
#define O1W_IND_WDI_DISASSOCIATION                O1W_WDI_IND(O1W_WDI_MSG_IND_DISASSOCIATION)
#define O1W_IND_WDI_LINK_STATE_CHANGE             O1W_WDI_IND(O1W_WDI_MSG_IND_LINK_STATE_CHANGE)
#define O1W_IND_WDI_SET_RADIO_STATE_COMPLETE      O1W_WDI_IND(O1W_WDI_MSG_IND_SET_RADIO_STATE_COMPLETE)
#define O1W_IND_WDI_RADIO_STATUS                  O1W_WDI_IND(O1W_WDI_MSG_IND_RADIO_STATUS)
#define O1W_IND_WDI_CHANGE_OP_MODE_COMPLETE       O1W_WDI_IND(O1W_WDI_MSG_IND_CHANGE_OP_MODE_COMPLETE)
#define O1W_IND_WDI_SAE_AUTH_PARAMS_NEEDED        O1W_WDI_IND(O1W_WDI_MSG_IND_SAE_AUTH_PARAMS_NEEDED)

/* =========================================================================
 * 5. WDI TLV IDs & Protocol Enumerations (wditypes.hpp + WABIModel.xml)
 * ========================================================================= */

#define O1W_TLV_STATUS                            0x0001U
#define O1W_TLV_BSSID                             0x0002U
#define O1W_TLV_SSID_LIST                         0x0003U
#define O1W_TLV_CHANNEL_LIST                      0x0004U
#define O1W_TLV_VENDOR_SPECIFIC_IE                0x0005U
#define O1W_TLV_SCAN_MODE                         0x0006U
#define O1W_TLV_SCAN_DWELL_TIME                   0x0007U
#define O1W_TLV_BSS_ENTRY                         0x0008U
#define O1W_TLV_PROBE_RESPONSE_FRAME              0x0009U
#define O1W_TLV_BEACON_FRAME                      0x000AU
#define O1W_TLV_BSS_ENTRY_SIGNAL_INFO             0x000BU
#define O1W_TLV_COMMUNICATION_CAPABILITIES        0x000EU
#define O1W_TLV_INTERFACE_CAPABILITIES            0x000FU
#define O1W_TLV_VIRTUALIZATION_CAPABILITIES       0x0010U
#define O1W_TLV_STATION_CAPABILITIES              0x0011U
#define O1W_TLV_COUNTRY_REGION_LIST               0x0012U
#define O1W_TLV_UNICAST_ALGORITHM_LIST            0x0013U
#define O1W_TLV_MULTICAST_DATA_ALGORITHM_LIST     0x0014U
#define O1W_TLV_MULTICAST_MGMT_ALGORITHM_LIST     0x0015U
#define O1W_TLV_AP_CAPABILITIES                   0x0016U
#define O1W_TLV_P2P_CAPABILITIES                  0x0017U
#define O1W_TLV_P2P_INTERFACE_ADDRESS_LIST        0x0018U
#define O1W_TLV_PHY_TYPE_LIST                     0x0019U
#define O1W_TLV_BAND_CAPABILITIES                 0x001AU
#define O1W_TLV_PHY_CAPABILITIES                  0x001BU
#define O1W_TLV_PHY_TX_POWER_LEVEL_LIST           0x001CU
#define O1W_TLV_PHY_DATA_RATE_LIST                0x001FU
#define O1W_TLV_COMMUNICATION_CONFIG_ATTRIBUTES   0x0020U
#define O1W_TLV_INTERFACE_ATTRIBUTES              0x0021U
#define O1W_TLV_STATION_ATTRIBUTES                0x0022U
#define O1W_TLV_AP_ATTRIBUTES                     0x0023U
#define O1W_TLV_VIRTUALIZATION_ATTRIBUTES         0x0024U
#define O1W_TLV_P2P_ATTRIBUTES                    0x0025U
#define O1W_TLV_PHY_INFO                          0x0026U
#define O1W_TLV_BAND_INFO                         0x0027U
#define O1W_TLV_CREATE_PORT_PARAMETERS            0x0028U
#define O1W_TLV_PORT_ATTRIBUTES                   0x0029U
#define O1W_TLV_DELETE_PORT_PARAMETERS            0x002AU
#define O1W_TLV_CANCEL_PARAMETERS                 0x002BU
#define O1W_TLV_BAND_CHANNEL                      0x002CU
#define O1W_TLV_ASSOCIATION_RESULT_PARAMETERS     0x002DU
#define O1W_TLV_ASSOCIATION_REQUEST_FRAME         0x002EU
#define O1W_TLV_ASSOCIATION_RESPONSE_FRAME        0x002FU
#define O1W_TLV_BEACON_PROBE_RESPONSE             0x0030U
#define O1W_TLV_ETHERTYPE_ENCAP_TABLE             0x0031U
#define O1W_TLV_CONNECT_PARAMETERS                0x0033U
#define O1W_TLV_CONNECT_BSS_ENTRY                 0x0034U
#define O1W_TLV_ASSOCIATION_RESULT                0x0035U
#define O1W_TLV_DISCONNECT_PARAMETERS             0x0036U
#define O1W_TLV_BANDID                            0x0039U
#define O1W_TLV_BSS_ENTRY_CHANNEL_INFO            0x003AU
#define O1W_TLV_SSID                              0x003BU
#define O1W_TLV_AUTH_ALGO_LIST                    0x003CU
#define O1W_TLV_MULTICAST_CIPHER_ALGO_LIST        0x003DU
#define O1W_TLV_UNICAST_CIPHER_ALGO_LIST          0x003EU
#define O1W_TLV_CONNECTION_SETTINGS               0x003FU
#define O1W_TLV_EXTRA_ASSOCIATION_REQUEST_IES     0x0040U
#define O1W_TLV_CHANNEL_INFO_LIST                 0x0041U
#define O1W_TLV_PM_CAPABILITIES                   0x0042U
#define O1W_TLV_POWER_STATE                       0x0044U
#define O1W_TLV_SET_AUTO_POWER_SAVE               0x0045U
#define O1W_TLV_PACKET_FILTER_PARAMETERS          0x0047U
#define O1W_TLV_PRIVACY_EXEMPTION_ENTRY           0x0048U
#define O1W_TLV_PEER_MAC_ADDRESS                  0x004CU
#define O1W_TLV_CIPHER_KEY_ID                     0x004DU
#define O1W_TLV_CIPHER_KEY_TYPE_INFO              0x004EU
#define O1W_TLV_CIPHER_KEY_RSC                    0x004FU
#define O1W_TLV_CIPHER_KEY_CCMP_KEY               0x0050U
#define O1W_TLV_CIPHER_KEY_BIP_KEY                0x0051U
#define O1W_TLV_SET_CIPHER_KEY_INFO               0x0052U
#define O1W_TLV_DELETE_CIPHER_KEY_INFO            0x0053U
#define O1W_TLV_DEFAULT_TX_KEY_ID_PARAMETERS      0x0054U
#define O1W_TLV_LINK_STATE_CHANGE_PARAMETERS      0x0056U
#define O1W_TLV_CIPHER_KEY_WEP_KEY                0x0058U
#define O1W_TLV_MULTICAST_LIST                    0x006AU
#define O1W_TLV_OPERATION_MODE                    0x0095U
#define O1W_TLV_CONFIGURED_MAC_ADDRESS            0x0099U
#define O1W_TLV_PMKID                             0x009FU
#define O1W_TLV_RADIO_STATE_PARAMETERS            0x00A0U
#define O1W_TLV_RADIO_STATE                       0x00A1U
#define O1W_TLV_DOT11_RESET_PARAMETERS            0x00A2U
#define O1W_TLV_CONNECTION_QUALITY_PARAMETERS     0x00A3U
#define O1W_TLV_MAC_STATISTICS                    0x00A6U
#define O1W_TLV_PHY_STATISTICS                    0x00A7U
#define O1W_TLV_GET_AUTO_POWER_SAVE               0x00B3U
#define O1W_TLV_DISASSOCIATION_PARAMETERS         0x00B4U
#define O1W_TLV_ADAPTER_RESUME_REQUIRED           0x00B7U
#define O1W_TLV_DATAPATH_ATTRIBUTES               0x00B8U
#define O1W_TLV_DATAPATH_CAPABILITIES             0x00B9U
#define O1W_TLV_BSS_ENTRY_AGE_INFO                0x00BAU
#define O1W_TLV_DISASSOCIATION_INDICATION_PARAMS  0x00BCU
#define O1W_TLV_LINK_QUALITY_BAR_MAP              0x00D8U
#define O1W_TLV_CREATE_PORT_MAC_ADDRESS           0x00D9U
#define O1W_TLV_FIRMWARE_VERSION                  0x00F4U
#define O1W_TLV_CHANNEL_WIDTH_LIST                0x00F5U
#define O1W_TLV_CIPHER_KEY_GCMP_KEY               0x012FU
#define O1W_TLV_SAE_INDICATION_TYPE               0x014BU
#define O1W_TLV_SAE_STATUS                        0x014CU
#define O1W_TLV_SAE_COMMIT_RESPONSE               0x014DU
#define O1W_TLV_SAE_CONFIRM_RESPONSE              0x014EU
#define O1W_TLV_SAE_REQUEST_TYPE                  0x014FU
#define O1W_TLV_SAE_COMMIT_REQUEST                0x0150U
#define O1W_TLV_SAE_CONFIRM_REQUEST               0x0151U
#define O1W_TLV_SAE_FINITE_CYCLIC_GROUP           0x0152U
#define O1W_TLV_SAE_SCALAR                        0x0153U
#define O1W_TLV_SAE_ELEMENT                       0x0154U
#define O1W_TLV_SAE_ANTI_CLOGGING_TOKEN           0x0155U
#define O1W_TLV_SAE_SEND_CONFIRM                  0x0156U
#define O1W_TLV_SAE_CONFIRM                       0x0157U
#define O1W_TLV_CIPHER_KEY_GCMP_256_KEY           0x0164U
#define O1W_TLV_CIPHER_KEY_BIP_GMAC_256_KEY       0x0165U

/* PHY Types (WDI_PHY_TYPE) */
#define O1W_PHY_TYPE_OFDM   4U  /* 802.11a */
#define O1W_PHY_TYPE_HRDSSS 5U  /* 802.11b */
#define O1W_PHY_TYPE_ERP    6U  /* 802.11g */
#define O1W_PHY_TYPE_HT     7U  /* 802.11n */
#define O1W_PHY_TYPE_VHT    8U  /* 802.11ac */
#define O1W_PHY_TYPE_HE     10U /* 802.11ax (Wi-Fi 6/6E) */
#define O1W_PHY_TYPE_EHT    11U /* 802.11be (Wi-Fi 7) */

/* Band IDs (WDI_BAND_ID) */
#define O1W_BAND_ID_2400    1U  /* 2.4 GHz */
#define O1W_BAND_ID_5000    2U  /* 5 GHz */
#define O1W_BAND_ID_6000    5U  /* 6 GHz (Wi-Fi 6E/7) */

/* Auth Algorithms (WDI_AUTH_ALGORITHM) */
#define O1W_AUTH_OPEN       1U
#define O1W_AUTH_SHARED_KEY 2U
#define O1W_AUTH_WPA        3U
#define O1W_AUTH_WPA_PSK    4U
#define O1W_AUTH_RSNA       6U
#define O1W_AUTH_RSNA_PSK   7U  /* WPA2-PSK */
#define O1W_AUTH_WPA3_SAE   9U  /* WPA3-Personal SAE */
#define O1W_AUTH_OWE        10U /* Enhanced Open */

/* Cipher Algorithms (WDI_CIPHER_ALGORITHM) */
#define O1W_CIPHER_NONE           0x00U
#define O1W_CIPHER_TKIP           0x02U
#define O1W_CIPHER_CCMP           0x04U /* AES-128-CCMP */
#define O1W_CIPHER_BIP            0x06U /* BIP-CMAC-128 (PMF) */
#define O1W_CIPHER_GCMP           0x08U /* AES-GCMP-128 */
#define O1W_CIPHER_GCMP_256       0x09U /* AES-GCMP-256 */
#define O1W_CIPHER_BIP_GMAC_256   0x0CU
#define O1W_CIPHER_RSN_USE_GROUP  0x100U

/* Cipher Key Types & Directions */
#define O1W_KEY_TYPE_PAIRWISE 1U
#define O1W_KEY_TYPE_GROUP    2U
#define O1W_KEY_TYPE_IGTK     3U
#define O1W_KEY_DIR_INBOUND   1U
#define O1W_KEY_DIR_OUTBOUND  2U
#define O1W_KEY_DIR_BOTH      3U

/* Association Status (WDI_ASSOC_STATUS) */
#define O1W_ASSOC_STATUS_SUCCESS                 0U
#define O1W_ASSOC_STATUS_FAILURE                 1U
#define O1W_ASSOC_STATUS_UNREACHABLE             2U
#define O1W_ASSOC_STATUS_RADIO_OFF               3U
#define O1W_ASSOC_STATUS_ABORTED                 5U
#define O1W_ASSOC_STATUS_DISASSOCIATED_BY_HOST   7U
#define O1W_ASSOC_STATUS_PEER_DEAUTHENTICATED    13U
#define O1W_ASSOC_STATUS_PEER_DISASSOCIATED      14U
#define O1W_ASSOC_STATUS_ASSOC_FAILED_BY_PEER    54U

/* DS Info & QoS */
#define O1W_DS_CHANGED          1U
#define O1W_DS_UNCHANGED        2U
#define O1W_DS_UNKNOWN          3U
#define O1W_QOS_PROTOCOL_WMM    0x01U

/* Data Rate Flags */
#define O1W_DATA_RATE_RX        0x02U
#define O1W_DATA_RATE_TX        0x04U

/* Scan Types & Triggers */
#define O1W_SCAN_TYPE_ACTIVE_ONLY  1U
#define O1W_SCAN_TYPE_PASSIVE_ONLY 2U
#define O1W_SCAN_TYPE_AUTO         3U

/* =========================================================================
 * 6. Packed Wire-Format TLV Structures (pack(1), verified vs WABIModel.xml
 *    and TLVGeneratorParser.lib!FindTlv + ParseSimpleContainer)
 * ========================================================================= */

#pragma pack(push, 1)

typedef struct _O1W_TLV_HDR {
    O1W_U16 Type;
    O1W_U16 Length;
} O1W_TLV_HDR;
_Static_assert(sizeof(O1W_TLV_HDR) == 4, "TLV header == 4");

/* WDI_TLV_INTERFACE_CAPABILITIES (0x0F) — WDI 1.1.8..1.1.12 (54 bytes!) */
typedef struct _O1W_WIRE_INTERFACE_CAPS_V1_1_8 {
    O1W_U32 MTUSize;
    O1W_U32 MaxMultiCastListSize;
    O1W_U16 BackFillSize;
    O1W_U8  Address[6];
    O1W_U32 MaxTxRate;
    O1W_U32 MaxRxRate;
    O1W_U8  HardwareRadioState;
    O1W_U8  SoftwareRadioState;
    O1W_U8  SupportPLR;
    O1W_U8  SupportFLR;
    O1W_U8  ActionFramesSupported;
    O1W_U8  NumRxStreams;
    O1W_U8  NumTxStreams;
    O1W_U8  NumChannels;
    O1W_U8  AntennaDiversity;
    O1W_U8  Support_eCSA;
    O1W_U8  MACAddressRandomization;
    O1W_U8  MACAddressRandomizationMask[6];
    O1W_U32 BluetoothCoexistenceSupport;
    O1W_U8  SupportsNonWdiOidRequests;
    O1W_U8  FastTransitionSupported;
    O1W_U8  MU_MIMOSupported;
    O1W_U8  CannotSupportMiracastSink;
    O1W_U8  BSSTransitionSupported;      /* v1.0.1+ */
    O1W_U8  IPDockingSupported;          /* v1.0.20+ */
    O1W_U8  SAEAuthenticationSupported;  /* v1.1.8+ */
    O1W_U8  MBOSupported;                /* v1.1.8+ */
    O1W_U8  BeaconReportsImplemented;    /* v1.1.8+ */
} O1W_WIRE_INTERFACE_CAPS_V1_1_8;
_Static_assert(sizeof(O1W_WIRE_INTERFACE_CAPS_V1_1_8) == 54, "InterfaceCaps v1.1.8+ == 54");

/* WDI_TLV_STATION_CAPABILITIES (0x11) — WDI 1.1.9..1.1.12 (50 bytes!) */
typedef struct _O1W_WIRE_STATION_CAPS_V1_1_9 {
    O1W_U32 ScanSSIDListSize;
    O1W_U32 DesiredBSSIDListSize;
    O1W_U32 DesiredSSIDListSize;
    O1W_U32 PrivacyExemptionListSize;
    O1W_U32 KeyMappingTableSize;
    O1W_U32 DefaultKeyTableSize;
    O1W_U32 WEPKeyValueMaxLength;
    O1W_U32 MaxNumPerSTA;
    O1W_U8  SupportedQOSFlags;
    O1W_U8  HostFIPSModeImplemented;
    O1W_U8  MFPCapable;
    O1W_U8  AutoPowerSaveMode;
    O1W_U8  BSSListCachemanagement;
    O1W_U8  ConnectBSSSelectionOverride;
    O1W_U32 uMaxNetworkOffloadListSize;
    O1W_U8  HESSIDConnectionSupported;
    O1W_U8  DisconnectedStandbySupported;
    O1W_U8  FTMAsInitiatorSupport;       /* v1.1.8+ */
    O1W_U32 FTMNumberOfSupportedTargets; /* v1.1.8+ */
    O1W_U8  HostWPA3FIPSModeEnabled;     /* v1.1.9+ */
} O1W_WIRE_STATION_CAPS_V1_1_9;
_Static_assert(sizeof(O1W_WIRE_STATION_CAPS_V1_1_9) == 50, "StationCaps v1.1.9+ == 50");

/* WDI_TLV_VIRTUALIZATION_CAPABILITIES (0x10) — 6 bytes */
typedef struct _O1W_WIRE_VIRTUALIZATION_CAPS {
    O1W_U8 ExtSTACount;
    O1W_U8 WiFiDirectGroupCount;
    O1W_U8 APCount;
    O1W_U8 SimultaneousGoCount;
    O1W_U8 SimultaneousMultiChannelOperationLimit;
    O1W_U8 SimultaneousSTAWFDClientCount;
} O1W_WIRE_VIRTUALIZATION_CAPS;
_Static_assert(sizeof(O1W_WIRE_VIRTUALIZATION_CAPS) == 6, "VirtualizationCaps == 6");

typedef struct _O1W_WIRE_AP_CAPS {
    O1W_U32 ScanSSIDListSize;
    O1W_U32 DesiredSSIDListSize;
    O1W_U32 PrivacyExemptionListSize;
    O1W_U32 AssociationTableSize;
    O1W_U32 KeyMappingTableSize;
    O1W_U32 DefaultKeyTableSize;
    O1W_U32 WEPKeyValueMaxLength;
    O1W_U8  HostFIPSModeImplemented;
} O1W_WIRE_AP_CAPS;
_Static_assert(sizeof(O1W_WIRE_AP_CAPS) == 29, "APCaps == 29");

typedef struct _O1W_WIRE_P2P_CAPS_V1_1 {
    O1W_U8  ConcurrentGOCount;
    O1W_U8  ConcurrentClientCount;
    O1W_U32 WPSVersionSupport;
    O1W_U8  ServiceDiscoverySupported;
    O1W_U8  ClientDiscoverabilitySupported;
    O1W_U8  InfrastructureManagementSupported;
    O1W_U32 MaxSecondaryDeviceTypeListSize;
    O1W_U32 DiscoveryFilterListSize;
    O1W_U8  GOClientTableSize;
    O1W_U8  MaxVendorSpecificExtensionIESize;
    O1W_U8  PassiveAvailabilityListenStateSupported;
    O1W_U8  OperatingChannelUpdatesSupported;
    O1W_U8  DeviceAddress[6];
    O1W_U32 ServiceNameDiscoveryBufferSize;
    O1W_U8  ListenStateDiscoverability;
    O1W_U32 MaxNumberOfSupportedChannels;
    O1W_U8  FlagsExt[5];
} O1W_WIRE_P2P_CAPS_V1_1;
_Static_assert(sizeof(O1W_WIRE_P2P_CAPS_V1_1) == 41, "P2PCaps v1.1 == 41");

/* WDI_TLV_DATAPATH_CAPABILITIES (0xB9) — 18 bytes */
typedef struct _O1W_WIRE_DATAPATH_CAPS {
    O1W_U32 InterconnectType;
    O1W_U8  MaxNumPeers;
    O1W_U8  TxTargetPriorityQueueing;
    O1W_U16 TxMaxScatterGatherElementsPerFrame;
    O1W_U8  TxExplicitSendCompleteFlagRequired;
    O1W_U16 TxMinEffectiveFrameSize;
    O1W_U16 TxFrameSizeGranularity;
    O1W_U8  RxTxForwarding;
    O1W_U32 RxMaxThroughput;
} O1W_WIRE_DATAPATH_CAPS;
_Static_assert(sizeof(O1W_WIRE_DATAPATH_CAPS) == 18, "DatapathCaps == 18");

/* WDI_TLV_BAND_CAPABILITIES (0x1A) — 5 bytes */
typedef struct _O1W_WIRE_BAND_CAPS {
    O1W_U32 BandID;
    O1W_U8  BandState;
} O1W_WIRE_BAND_CAPS;
_Static_assert(sizeof(O1W_WIRE_BAND_CAPS) == 5, "BandCaps == 5");

/* WDI_TLV_CHANNEL_LIST element (WDI_CHANNEL_MAPPING_ENTRY) — 8 bytes */
typedef struct _O1W_WIRE_CHANNEL_MAPPING {
    O1W_U32 ChannelNumber;
    O1W_U32 ChannelCenterFrequency; /* MHz */
} O1W_WIRE_CHANNEL_MAPPING;
_Static_assert(sizeof(O1W_WIRE_CHANNEL_MAPPING) == 8, "ChannelMapping == 8");

/* WDI_TLV_PHY_CAPABILITIES (0x1B) — 17 bytes */
typedef struct _O1W_WIRE_PHY_CAPS {
    O1W_U32 PhyType;
    O1W_U8  SupportsCFPoll;
    O1W_U32 MPDUMaxLength;
    O1W_U32 TemperatureClass;
    O1W_U32 DiversitySupport;
} O1W_WIRE_PHY_CAPS;
_Static_assert(sizeof(O1W_WIRE_PHY_CAPS) == 17, "PhyCaps == 17");

/* WDI_TLV_PHY_DATA_RATE_LIST element — 3 bytes */
typedef struct _O1W_WIRE_DATA_RATE_ENTRY {
    O1W_U8  DataRateFlag;
    O1W_U16 DataRateValue; /* units of 0.5 Mbps */
} O1W_WIRE_DATA_RATE_ENTRY;
_Static_assert(sizeof(O1W_WIRE_DATA_RATE_ENTRY) == 3, "DataRateEntry == 3");

/* WDI_TLV_UNICAST/MULTICAST_ALGORITHM_LIST element — 8 bytes */
typedef struct _O1W_WIRE_ALGO_PAIR {
    O1W_U32 AuthAlgorithm;
    O1W_U32 CipherAlgorithm;
} O1W_WIRE_ALGO_PAIR;
_Static_assert(sizeof(O1W_WIRE_ALGO_PAIR) == 8, "AlgoPair == 8");

/* WDI_TLV_CREATE_PORT_PARAMETERS (0x28) — 6 bytes */
typedef struct _O1W_WIRE_CREATE_PORT_PARAMS {
    O1W_U16 OpModeMask;
    O1W_U32 NdisPortNumber;
} O1W_WIRE_CREATE_PORT_PARAMS;
_Static_assert(sizeof(O1W_WIRE_CREATE_PORT_PARAMS) == 6, "CreatePortParams == 6");

/* WDI_TLV_PORT_ATTRIBUTES (0x29) — 8 bytes */
typedef struct _O1W_WIRE_PORT_ATTRIBUTES {
    O1W_U8  MacAddress[6];
    O1W_U16 PortNumber;
} O1W_WIRE_PORT_ATTRIBUTES;
_Static_assert(sizeof(O1W_WIRE_PORT_ATTRIBUTES) == 8, "PortAttributes == 8");

/* WDI_TLV_SCAN_MODE (0x06) — 10 bytes */
typedef struct _O1W_WIRE_SCAN_MODE {
    O1W_U8  ScanRepeatCount;
    O1W_U32 AllowedScanType;
    O1W_U8  LiveUpdatesNeeded;
    O1W_U32 ScanTrigger;
} O1W_WIRE_SCAN_MODE;
_Static_assert(sizeof(O1W_WIRE_SCAN_MODE) == 10, "ScanMode == 10");

/* WDI_TLV_SCAN_DWELL_TIME (0x07) — 12 bytes */
typedef struct _O1W_WIRE_SCAN_DWELL_TIME {
    O1W_U32 ActiveChannelDwellTime;
    O1W_U32 PassiveChannelDwellTime;
    O1W_U32 MaximumScanTime;
} O1W_WIRE_SCAN_DWELL_TIME;
_Static_assert(sizeof(O1W_WIRE_SCAN_DWELL_TIME) == 12, "ScanDwellTime == 12");

/* WDI_TLV_BSS_ENTRY_SIGNAL_INFO (0x0B) — 8 bytes */
typedef struct _O1W_WIRE_SIGNAL_INFO {
    O1W_S32 RSSI;        /* dBm, e.g. -55 */
    O1W_U32 LinkQuality; /* 0..100 */
} O1W_WIRE_SIGNAL_INFO;
_Static_assert(sizeof(O1W_WIRE_SIGNAL_INFO) == 8, "SignalInfo == 8");

/* WDI_TLV_BSS_ENTRY_CHANNEL_INFO (0x3A) — 8 bytes */
typedef struct _O1W_WIRE_BSS_CHANNEL_INFO {
    O1W_U32 ChannelNumber;
    O1W_U32 BandId;
} O1W_WIRE_BSS_CHANNEL_INFO;
_Static_assert(sizeof(O1W_WIRE_BSS_CHANNEL_INFO) == 8, "BssChannelInfo == 8");

/* WDI_TLV_BSS_ENTRY_AGE_INFO (0xBA) — 9 bytes */
typedef struct _O1W_WIRE_BSS_AGE_INFO {
    O1W_U64 HostTimeStamp;
    O1W_U8  CachedInformation;
} O1W_WIRE_BSS_AGE_INFO;
_Static_assert(sizeof(O1W_WIRE_BSS_AGE_INFO) == 9, "BssAgeInfo == 9");

/* WDI_TLV_CONNECTION_SETTINGS (0x3F) — v1.0.1+ (14 bytes; v1.0 = 13 bytes) */
typedef struct _O1W_WIRE_CONNECTION_SETTINGS {
    O1W_U8  RoamRequest;
    O1W_U8  HiddenNetwork;
    O1W_U8  ExcludeUnencrypted;
    O1W_U8  MFPEnabled;
    O1W_U8  HostFIPSModeEnabled;
    O1W_U32 RoamNeededReason;
    O1W_U32 RoamTrigger;
    O1W_U8  BSSTransitionSupported;
} O1W_WIRE_CONNECTION_SETTINGS;
_Static_assert(sizeof(O1W_WIRE_CONNECTION_SETTINGS) == 14, "ConnectionSettings == 14");

/* WDI_TLV_ASSOCIATION_RESULT_PARAMETERS (0x2D) — 44 bytes */
typedef struct _O1W_WIRE_ASSOC_RESULT_PARAMS {
    O1W_U32 AssociationStatus;
    O1W_U32 StatusCode;
    O1W_U8  ReAssociation;
    O1W_U32 AuthAlgorithm;
    O1W_U32 UnicastCipherAlgorithm;
    O1W_U32 MulticastDataCipherAlgorithm;
    O1W_U32 MulticastMgmtCipherAlgorithm;
    O1W_U8  FourAddressSupported;
    O1W_U8  PortAuthorized;
    O1W_U8  WMMQoSEnabled;
    O1W_U32 DSInfo;
    O1W_U32 AssociationComebackTime;
    O1W_U32 BandID;
    O1W_U32 IHVAssociationStatus;
} O1W_WIRE_ASSOC_RESULT_PARAMS;
_Static_assert(sizeof(O1W_WIRE_ASSOC_RESULT_PARAMS) == 44, "AssocResultParams == 44");

/* WDI_TLV_DISCONNECT_PARAMETERS (0x36) — 8 bytes */
typedef struct _O1W_WIRE_DISCONNECT_PARAMS {
    O1W_U8  MacAddress[6];
    O1W_U16 Disassociation80211Reason;
} O1W_WIRE_DISCONNECT_PARAMS;
_Static_assert(sizeof(O1W_WIRE_DISCONNECT_PARAMS) == 8, "DisconnectParams == 8");

/* WDI_TLV_DISASSOCIATION_INDICATION_PARAMETERS (0xBC) — 10 bytes */
typedef struct _O1W_WIRE_DISASSOC_IND_PARAMS {
    O1W_U8  MacAddress[6];
    O1W_U32 DisassociationWABIReason;
} O1W_WIRE_DISASSOC_IND_PARAMS;
_Static_assert(sizeof(O1W_WIRE_DISASSOC_IND_PARAMS) == 10, "DisassocIndParams == 10");

/* WDI_TLV_CIPHER_KEY_TYPE_INFO (0x4E) — 13 bytes */
typedef struct _O1W_WIRE_CIPHER_KEY_TYPE_INFO {
    O1W_U32 CipherAlgorithm;
    O1W_U32 Direction;
    O1W_U8  Static;
    O1W_U32 KeyType;
} O1W_WIRE_CIPHER_KEY_TYPE_INFO;
_Static_assert(sizeof(O1W_WIRE_CIPHER_KEY_TYPE_INFO) == 13, "CipherKeyTypeInfo == 13");

/* WDI_TLV_PRIVACY_EXEMPTION_ENTRY (0x48) — 10 bytes */
typedef struct _O1W_WIRE_PRIVACY_EXEMPTION {
    O1W_U16 EtherType;           /* Big-endian IEEE EtherType (e.g. 0x8E88 for 0x888E) */
    O1W_U32 ExemptionActionType; /* WDI_EXEMPTION_ACTION_TYPE */
    O1W_U32 ExemptionPacketType; /* WDI_EXEMPTION_PACKET_TYPE */
} O1W_WIRE_PRIVACY_EXEMPTION;
_Static_assert(sizeof(O1W_WIRE_PRIVACY_EXEMPTION) == 10, "PrivacyExemption == 10");

/* WDI_TLV_LINK_STATE_CHANGE_PARAMETERS (0x56) — 15 bytes */
typedef struct _O1W_WIRE_LINK_STATE_CHANGE {
    O1W_U8  PeerMACAddress[6];
    O1W_U32 TxLinkSpeed; /* kbps */
    O1W_U32 RxLinkSpeed; /* kbps */
    O1W_U8  LinkQuality; /* 0..100 */
} O1W_WIRE_LINK_STATE_CHANGE;
_Static_assert(sizeof(O1W_WIRE_LINK_STATE_CHANGE) == 15, "LinkStateChange == 15");

/* WDI_TLV_RADIO_STATE (0xA1) — 2 bytes */
typedef struct _O1W_WIRE_RADIO_STATUS {
    O1W_U8 HardwareState;
    O1W_U8 SoftwareState;
} O1W_WIRE_RADIO_STATUS;
_Static_assert(sizeof(O1W_WIRE_RADIO_STATUS) == 2, "RadioStatus == 2");

/* WDI_TLV_CANCEL_PARAMETERS (0x2B) — 10 bytes */
typedef struct _O1W_WIRE_CANCEL_PARAMS {
    O1W_U32 OriginalTaskOID;
    O1W_U32 OriginalTransactionId;
    O1W_U16 OriginalPortId;
} O1W_WIRE_CANCEL_PARAMS;
_Static_assert(sizeof(O1W_WIRE_CANCEL_PARAMS) == 10, "CancelParams == 10");

/* WDI_TLV_MAC_STATISTICS (0xA6) — 110 bytes */
typedef struct _O1W_WIRE_MAC_STATS {
    O1W_U8  MACAddress[6];
    O1W_U64 TransmittedFrameCount;
    O1W_U64 ReceivedFrameCount;
    O1W_U64 WEPExcludedCount;
    O1W_U64 TKIPLocalMICFailures;
    O1W_U64 TKIPReplays;
    O1W_U64 TKIPICVErrorCount;
    O1W_U64 CCMPFormatErrors;
    O1W_U64 CCMPReplays;
    O1W_U64 CCMPDecryptErrors;
    O1W_U64 WEPUndecryptableCount;
    O1W_U64 WEPICVErrorCount;
    O1W_U64 DecryptSuccessCount;
    O1W_U64 DecryptFailureCount;
} O1W_WIRE_MAC_STATS;
_Static_assert(sizeof(O1W_WIRE_MAC_STATS) == 110, "MacStats == 110");

/* WDI_TLV_PHY_STATISTICS (0xA7) — 148 bytes */
typedef struct _O1W_WIRE_PHY_STATS {
    O1W_U32 PhyType;
    O1W_U64 TransmittedFrameCount;
    O1W_U64 GroupTransmittedFrameCount;
    O1W_U64 FailedCount;
    O1W_U64 RetryCount;
    O1W_U64 MultipleRetryCount;
    O1W_U64 MaxTXLifetimeExceededCount;
    O1W_U64 TransmittedFragmentCount;
    O1W_U64 RTSSuccessCount;
    O1W_U64 RTSFailureCount;
    O1W_U64 ACKFailureCount;
    O1W_U64 ReceivedFrameCount;
    O1W_U64 GroupReceivedFrameCount;
    O1W_U64 PromiscuousReceivedFrameCount;
    O1W_U64 MaxRXLifetimeExceededCount;
    O1W_U64 FrameDuplicateCount;
    O1W_U64 ReceivedFragmentCount;
    O1W_U64 PromiscuousReceivedFragmentCount;
    O1W_U64 FCSErrorCount;
} O1W_WIRE_PHY_STATS;
_Static_assert(sizeof(O1W_WIRE_PHY_STATS) == 148, "PhyStats == 148");

#pragma pack(pop)

/* Helper: attach/fetch WDI_FRAME_METADATA via NBL->MiniportReserved[0] (+0x60) */
static inline O1W_WDI_FRAME_METADATA *o1w_nbl_get_meta(const O1W_NET_BUFFER_LIST *nbl)
{
    return nbl ? (O1W_WDI_FRAME_METADATA *)nbl->MiniportReserved[0] : (O1W_WDI_FRAME_METADATA *)0;
}

static inline void o1w_nbl_set_meta(O1W_NET_BUFFER_LIST *nbl, O1W_WDI_FRAME_METADATA *meta)
{
    if (nbl) {
        nbl->MiniportReserved[0] = (void *)meta;
    }
}

#ifdef __cplusplus
}
#endif

#endif /* O1WIFI_WDI_ABI_H */
