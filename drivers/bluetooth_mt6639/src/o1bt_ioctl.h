/*
 * o1bt_ioctl.h — Shared IOCTL & BTHX Extensible Transport ABI between
 *                o1bt.sys (XRING O1 MT6639 Bluetooth WDM driver) and
 *                o1btctl.exe / Windows Bluetooth stack (bthmini/bthport BTHX).
 *
 * Dual-device targets:
 *   - jinghu (Xiaomi Pad 7 Ultra / XRING O1 / MT6639 x12_dx3)
 *   - dijun  (Xiaomi 15S Pro     / XRING O1 / MT6639 x12_dx3)
 */
#ifndef O1BT_IOCTL_H
#define O1BT_IOCTL_H

#include <stdint.h>

#define O1BT_DEVICE_PATH_W          L"\\\\.\\O1Bt"
#define O1BT_NT_DEVICE_NAME_W       L"\\Device\\O1Bt"
#define O1BT_DOS_SYMLINK_NAME_W     L"\\DosDevices\\O1Bt"

/* -------------------------------------------------------------------------
 * Custom Control IOCTLs (DeviceType = 0x8022, METHOD_BUFFERED, FILE_ANY_ACCESS)
 * ------------------------------------------------------------------------- */
#define IOCTL_O1BT_GET_STATUS       0x80222000u
#define IOCTL_O1BT_POWER_ON         0x80222004u
#define IOCTL_O1BT_POWER_OFF        0x80222008u
#define IOCTL_O1BT_LOAD_FW          0x8022200Cu
#define IOCTL_O1BT_HCI_XFER         0x80222010u
#define IOCTL_O1BT_START_SCAN       0x80222014u
#define IOCTL_O1BT_STOP_SCAN        0x80222018u
#define IOCTL_O1BT_GET_DEVICES      0x8022201Cu
#define IOCTL_O1BT_SET_PAIRABLE     0x80222020u
#define IOCTL_O1BT_POLL_EVENT       0x80222024u
#define IOCTL_O1BT_COLD_CYCLE       0x80222028u /* Opt-in diag: full Android connv3 PMIC_EN cold-cycle + BT bringup */

/* -------------------------------------------------------------------------
 * Standard Windows Bluetooth Extensibility Transport (BTHX) DDI IOCTLs
 * Binary-verified against jinghu Build 26200.8037 ARM64 BthMini.SYS (METHOD_NEITHER=3)
 * ------------------------------------------------------------------------- */
#define IOCTL_BTHX_GET_VERSION          0x00410403u
#define IOCTL_BTHX_SET_VERSION          0x00410407u
#define IOCTL_BTHX_QUERY_CAPABILITIES   0x0041040Bu
#define IOCTL_BTHX_WRITE_HCI            0x0041040Fu
#define IOCTL_BTHX_READ_HCI             0x00410413u

#define BTHX_DDI_VERSION_1              0x00000001u
#define BTHX_SCO_SUPPORT_NONE           0u
#define BTHX_SCO_SUPPORT_HCI            1u
#define BTHX_SCO_SUPPORT_HCI_BYPASS     2u

/* HCI H4 UART Packet Indicator Types (Bluetooth Core Spec Vol 4 Part A) */
#define HCI_H4_TYPE_CMD             0x01u
#define HCI_H4_TYPE_ACL             0x02u
#define HCI_H4_TYPE_SCO             0x03u
#define HCI_H4_TYPE_EVT             0x04u
#define HCI_H4_TYPE_ISO             0x05u

/* Driver State Machine */
#define O1BT_STATE_OFF              0u
#define O1BT_STATE_CONNV3_ON        1u
#define O1BT_STATE_UART_READY       2u
#define O1BT_STATE_FW_LOADING       3u
#define O1BT_STATE_READY            4u
#define O1BT_STATE_SCANNING         5u
#define O1BT_STATE_PAIRABLE         6u
#define O1BT_STATE_ERROR            7u

/* Target Device IDs */
#define O1BT_TARGET_ID_JINGHU       1u
#define O1BT_TARGET_ID_DIJUN        2u

/* Scan Mode Flags */
#define O1BT_SCAN_MODE_BLE          0x01u
#define O1BT_SCAN_MODE_CLASSIC      0x02u
#define O1BT_SCAN_MODE_DUAL         0x03u

#define O1BT_MAX_HCI_PACKET_BYTES   1032u
#define O1BT_MAX_DISCOVERED_DEVS    32u

#pragma pack(push, 1)

typedef struct _O1BT_BTHX_VERSION {
    uint32_t Version; /* BTHX_DDI_VERSION_1 = 0x00000001u (bit 0) */
} O1BT_BTHX_VERSION;

typedef struct _O1BT_BTHX_CAPABILITIES {
    uint32_t MaxAclTransferInSize; /* Must be >= 259, <= 4096 (BthMini.SYS 0x14000e20c) */
    uint32_t ScoSupport;           /* Must be 2 (BTHX_SCO_SUPPORT_HCI_BYPASS) */
    uint32_t MaxScoChannels;       /* Must be 1 */
    uint8_t  IsDeviceIdleCapable;  /* BOOLEAN (0 = stay in D0) */
    uint8_t  IsDeviceWakeCapable;  /* BOOLEAN (0 = no D3 wake) */
    uint8_t  Reserved[2];          /* Pad to 16 bytes (exact BthMini.SYS output size) */
} O1BT_BTHX_CAPABILITIES;

typedef struct _O1BT_BTHX_HCI_RW_CONTEXT {
    uint32_t DataLen;
    uint8_t  Type; /* HCI_H4_TYPE_* */
    uint8_t  Data[1];
} O1BT_BTHX_HCI_RW_CONTEXT;

typedef struct _O1BT_STATUS {
    uint32_t abi_version;           /* 1 */
    uint32_t target_device;         /* O1BT_TARGET_ID_* */
    uint32_t state;                 /* O1BT_STATE_* */
    uint32_t connv3_powered;        /* Connsys v3 PMIC_EN + clk32k_o2 active */
    uint32_t connv3_shared_wifi;    /* 1 if Wi-Fi (GPIO_113) or pre-existing PMIC_EN detected */
    uint32_t uart_ready;            /* DW-APB UART3 (0xEC118000) clocked & initialized */
    uint32_t uart_baudrate;         /* Active UART baudrate (115200 -> 3M/4M/12M) */
    uint32_t uart_hw_flow;          /* 1 = Auto-RTS/CTS enabled */
    uint32_t fw_loaded;             /* 1 = BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin loaded */
    uint32_t fw_sections_loaded;    /* Number of MT6639 ROM/RAM sections downloaded */
    uint32_t bthx_active;           /* 1 = BTHX transport interface negotiated */
    uint32_t pairable;              /* 1 = SSP + Inquiry/Page scan enabled */
    uint32_t scan_active;           /* Active scan mode bitmask */
    uint32_t discovered_count;      /* Cached discovered devices */
    uint32_t tx_packets;
    uint32_t rx_packets;
    uint32_t rx_errors;
    uint32_t host_wake_level;       /* Live GPIO_037 (bt-gpio) level */
    uint16_t hci_revision;
    uint16_t lmp_subversion;
    uint16_t manufacturer_id;       /* 0x0046 = MediaTek */
    uint8_t  hci_version;
    uint8_t  bd_addr_valid;
    uint8_t  bd_addr[6];            /* Little-endian BD_ADDR (MSB at [5]) */
    uint8_t  reserved[2];
    char     fw_build_date[16];     /* From MT6639 binary header e.g. "20250825135912" */
    char     detail[96];
} O1BT_STATUS;

typedef struct _O1BT_HCI_XFER_REQ {
    uint8_t  pkt_type;              /* HCI_H4_TYPE_CMD / HCI_H4_TYPE_ACL */
    uint8_t  expect_evt;            /* 0x0E Command Complete, 0x0F Status, 0xE4 WMT, 0=any */
    uint16_t timeout_ms;            /* Default 1000 ms if 0 */
    uint32_t tx_len;                /* Payload bytes excluding H4 type byte */
    uint8_t  tx_data[512];
} O1BT_HCI_XFER_REQ;

typedef struct _O1BT_HCI_XFER_RESP {
    uint32_t status;                /* 0 = OK, else negative error code */
    uint8_t  pkt_type;              /* Usually HCI_H4_TYPE_EVT (0x04) */
    uint8_t  evt_code;              /* Event code (e.g., 0x0E, 0x0F, 0xE4) */
    uint16_t rx_len;                /* Payload bytes excluding H4 type byte */
    uint8_t  rx_data[512];
} O1BT_HCI_XFER_RESP;

typedef struct _O1BT_SCAN_REQ {
    uint32_t mode;                  /* O1BT_SCAN_MODE_* */
    uint32_t duration_ms;           /* 0 = continuous until STOP_SCAN */
    uint8_t  active_scan;           /* 1 = active LE scan, 0 = passive */
    uint8_t  filter_duplicates;     /* 1 = filter duplicates */
    uint8_t  reserved[2];
} O1BT_SCAN_REQ;

typedef struct _O1BT_DEVICE_ENTRY {
    uint8_t  addr[6];               /* BD_ADDR / BLE Address (LE byte order) */
    uint8_t  addr_type;             /* 0=Public, 1=Random, 0xFF=BR/EDR Classic */
    int8_t   rssi;                  /* dBm */
    uint8_t  cod[3];                /* Class of Device (Classic) or 0 */
    uint8_t  name_len;
    char     name[32];              /* UTF-8 Complete/Short Local Name from AD/EIR */
    uint32_t seen_count;
} O1BT_DEVICE_ENTRY;

typedef struct _O1BT_DEVICE_LIST {
    uint32_t count;
    O1BT_DEVICE_ENTRY items[O1BT_MAX_DISCOVERED_DEVS];
} O1BT_DEVICE_LIST;

typedef struct _O1BT_PAIRABLE_REQ {
    uint32_t enable;                /* 1 = enable SSP + Inquiry/Page scan, 0 = disable */
} O1BT_PAIRABLE_REQ;

#pragma pack(pop)

#endif /* O1BT_IOCTL_H */
