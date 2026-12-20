/*
 * o1wifi_ioctl.h — Shared IOCTL ABI between o1wifi.sys (kernel NDIS miniport)
 * and o1wifictl.exe / WiFi连接器.exe (user-mode desktop UI & CLI).
 */
#ifndef O1WIFI_IOCTL_H
#define O1WIFI_IOCTL_H

#include <stdint.h>

#define O1WIFI_DEVICE_PATH_W    L"\\\\.\\O1Wifi"

/* METHOD_BUFFERED, FILE_ANY_ACCESS, DeviceType=0x8021 */
#define IOCTL_O1WIFI_GET_STATUS     0x80212000u
#define IOCTL_O1WIFI_SCAN           0x80212004u
#define IOCTL_O1WIFI_GET_SCAN_LIST  0x80212008u
#define IOCTL_O1WIFI_CONNECT        0x8021200Cu
#define IOCTL_O1WIFI_DISCONNECT     0x80212010u

#define O1WIFI_STATE_IDLE           0u
#define O1WIFI_STATE_INIT           1u
#define O1WIFI_STATE_SCANNING       2u
#define O1WIFI_STATE_JOINING        3u
#define O1WIFI_STATE_AUTH           4u
#define O1WIFI_STATE_ASSOC          5u
#define O1WIFI_STATE_EAPOL          6u
#define O1WIFI_STATE_CONNECTED      7u
#define O1WIFI_STATE_FAILED         8u

#define O1WIFI_MAX_SCAN_ITEMS       48u

#pragma pack(push, 1)

typedef struct _O1WIFI_STATUS {
    uint32_t state;
    uint32_t link_up;
    uint32_t link_speed_mbps;
    uint32_t channel;
    int32_t  rssi;
    uint32_t encrypted;
    uint32_t scan_count;
    uint32_t rx_packets;
    uint32_t tx_packets;
    uint32_t fw_ready;
    uint32_t pcie_link_up;
    uint8_t  mac[6];
    uint8_t  bssid[6];
    uint8_t  ssid_len;
    uint8_t  reserved[3];
    char     ssid[33];     /* UTF-8 unmasked SSID for UI display */
    char     detail[96];   /* Diagnostic detail string */
} O1WIFI_STATUS;

typedef struct _O1WIFI_SCAN_ITEM {
    uint8_t  bssid[6];
    uint8_t  channel;
    int8_t   rssi;
    uint8_t  has_rsn;
    uint8_t  has_psk;
    uint8_t  has_sae;
    uint8_t  ssid_len;
    char     ssid[33];     /* UTF-8 unmasked SSID */
    uint8_t  pad[3];
} O1WIFI_SCAN_ITEM;

typedef struct _O1WIFI_SCAN_LIST {
    uint32_t count;
    O1WIFI_SCAN_ITEM items[O1WIFI_MAX_SCAN_ITEMS];
} O1WIFI_SCAN_LIST;

typedef struct _O1WIFI_CONNECT_REQ {
    uint32_t ssid_len;
    uint32_t psk_len;
    char     ssid[33];
    char     psk[65];
    uint8_t  pad[2];
} O1WIFI_CONNECT_REQ;

#pragma pack(pop)

#endif /* O1WIFI_IOCTL_H */
