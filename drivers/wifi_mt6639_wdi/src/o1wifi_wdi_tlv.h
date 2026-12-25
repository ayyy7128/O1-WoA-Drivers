/*
 * o1wifi_wdi_tlv.h — Freestanding Pure-C WDI 1.1.12 TLV Codec
 *
 * Wire rules binary-verified against Build 26100.6584 TLVGeneratorParser.lib:
 *   - Every TLV header: [UINT16 Type LE][UINT16 Length LE], tightly packed
 *     with ZERO alignment padding between TLVs (next = ptr + 4 + Length).
 *   - Every SimpleContainer / PropertyGroup payload: tightly packed (pack(1))
 *     little-endian fields in exact WABIModel.xml declaration order.
 *   - Every AggregateContainer payload: concatenation of child TLVs.
 *   - Zero heap allocations; all encoding writes into caller-supplied buffers
 *     with exact overflow/required-size reporting.
 */

#ifndef O1WIFI_WDI_TLV_H
#define O1WIFI_WDI_TLV_H

#include "o1wifi_wdi_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. Streaming TLV Writer & Bounds-Checked Cursor
 * ========================================================================= */

typedef struct _O1W_TLV_WRITER {
    O1W_U8  *buf;
    O1W_U32  cap;
    O1W_U32  pos;
    O1W_BOOL overflow;
} O1W_TLV_WRITER;

typedef struct _O1W_TLV_MARK {
    O1W_U32 hdr_pos;
    O1W_U16 type;
} O1W_TLV_MARK;

typedef struct _O1W_TLV_CURSOR {
    const O1W_U8 *cur;
    const O1W_U8 *end;
    O1W_BOOL      malformed;
} O1W_TLV_CURSOR;

void     o1w_tlv_writer_init(O1W_TLV_WRITER *w, O1W_U8 *buf, O1W_U32 cap);
O1W_BOOL o1w_tlv_write_bytes(O1W_TLV_WRITER *w, const void *src, O1W_U32 len);
O1W_BOOL o1w_tlv_write_msg_hdr(O1W_TLV_WRITER *w, O1W_WDI_PORT_ID port_id,
                               O1W_NDIS_STATUS status, O1W_U32 tx_id, O1W_U32 ihv_id);
O1W_BOOL o1w_tlv_write_raw(O1W_TLV_WRITER *w, O1W_U16 type, const void *val, O1W_U32 len);
O1W_BOOL o1w_tlv_write_u8(O1W_TLV_WRITER *w, O1W_U16 type, O1W_U8 val);
O1W_BOOL o1w_tlv_write_u16(O1W_TLV_WRITER *w, O1W_U16 type, O1W_U16 val);
O1W_BOOL o1w_tlv_write_u32(O1W_TLV_WRITER *w, O1W_U16 type, O1W_U32 val);
O1W_BOOL o1w_tlv_begin_container(O1W_TLV_WRITER *w, O1W_U16 type, O1W_TLV_MARK *mark);
O1W_BOOL o1w_tlv_end_container(O1W_TLV_WRITER *w, const O1W_TLV_MARK *mark);

void     o1w_tlv_cursor_init(O1W_TLV_CURSOR *c, const O1W_U8 *buf, O1W_U32 len);
O1W_BOOL o1w_tlv_next(O1W_TLV_CURSOR *c, O1W_U16 *type, const O1W_U8 **val, O1W_U16 *val_len);
O1W_BOOL o1w_tlv_find(const O1W_U8 *buf, O1W_U32 len, O1W_U16 target_type,
                      const O1W_U8 **val, O1W_U16 *val_len);

/* =========================================================================
 * 2. Parsed / Encodable High-Level WDI Parameter Structs
 * ========================================================================= */

#define O1W_MAX_SSID_LEN          32U
#define O1W_MAX_SCAN_SSIDS        16U
#define O1W_MAX_SCAN_CHANNELS     64U
#define O1W_MAX_CONNECT_BSS       8U
#define O1W_MAX_CIPHER_KEYS       8U
#define O1W_MAX_PRIVACY_EXEMPT    16U
#define O1W_MAX_KEY_BYTES         32U
#define O1W_MAX_IE_BYTES          512U
#define O1W_MAX_FRAME_BODY_BYTES  512U

typedef struct _O1W_SSID {
    O1W_U8 len;
    O1W_U8 bytes[O1W_MAX_SSID_LEN];
} O1W_SSID;

typedef struct _O1W_CAPABILITIES_CFG {
    O1W_U32  peer_wdi_version;       /* Negotiated WDI version (default WDI_VERSION_1_1_12) */
    O1W_U8   mac_addr[6];
    O1W_BOOL hw_radio_on;
    O1W_BOOL sw_radio_on;
    O1W_BOOL support_5ghz;
    O1W_BOOL support_6ghz;
    O1W_BOOL support_he_eht;         /* Wi-Fi 6 (11ax) + Wi-Fi 7 (11be) PHYs */
    O1W_BOOL support_wpa3_sae;       /* WPA3-SAE + PMF (BIP) */
    O1W_U32  max_tx_rate_kbps;       /* e.g. 2402000 for 2x2 160MHz 11ax / 11be */
    O1W_U32  max_rx_rate_kbps;
    O1W_U8   num_tx_streams;         /* 2 for MT6639 2x2 */
    O1W_U8   num_rx_streams;         /* 2 for MT6639 2x2 */
    const char *fw_version;          /* ASCII firmware string */
} O1W_CAPABILITIES_CFG;

typedef struct _O1W_BSS_DESC {
    O1W_U8   bssid[6];
    O1W_S32  rssi_dbm;
    O1W_U32  link_quality;           /* 0..100 */
    O1W_U32  channel;
    O1W_U32  band_id;                /* O1W_BAND_ID_2400 / 5000 / 6000 */
    O1W_U64  host_timestamp;
    O1W_BOOL is_probe_response;
    const O1W_U8 *frame_body;        /* 802.11 Beacon/ProbeResp body (after 24B MAC hdr) */
    O1W_U32  frame_body_len;
} O1W_BSS_DESC;

typedef struct _O1W_ASSOC_RESULT_DESC {
    O1W_U8   bssid[6];
    O1W_U32  assoc_status;           /* O1W_ASSOC_STATUS_* */
    O1W_U32  dot11_status_code;      /* IEEE 802.11 status code (0 = success) */
    O1W_BOOL reassociation;
    O1W_U32  auth_algo;              /* O1W_AUTH_* */
    O1W_U32  ucast_cipher;           /* O1W_CIPHER_* */
    O1W_U32  mcast_data_cipher;      /* O1W_CIPHER_* */
    O1W_U32  mcast_mgmt_cipher;      /* O1W_CIPHER_* */
    O1W_BOOL port_authorized;        /* TRUE for Open, FALSE for WPA2/3 until 4-way keys */
    O1W_BOOL wmm_qos_enabled;
    O1W_U32  band_id;
    O1W_U32  active_phy_type;        /* O1W_PHY_TYPE_HT / VHT / HE / EHT */
    const O1W_U8 *assoc_req_body;
    O1W_U32  assoc_req_len;
    const O1W_U8 *assoc_resp_body;
    O1W_U32  assoc_resp_len;
    const O1W_U8 *beacon_body;
    O1W_U32  beacon_len;
} O1W_ASSOC_RESULT_DESC;

typedef struct _O1W_PARSED_CREATE_PORT {
    O1W_U16  op_mode_mask;
    O1W_U32  ndis_port_number;
    O1W_BOOL has_mac;
    O1W_U8   mac_addr[6];
} O1W_PARSED_CREATE_PORT;

typedef struct _O1W_PARSED_SCAN {
    O1W_U8   bssid[6];
    O1W_U32  ssid_count;
    O1W_SSID ssids[O1W_MAX_SCAN_SSIDS];
    O1W_U32  allowed_scan_type;
    O1W_U32  scan_trigger;
    O1W_U32  active_dwell_ms;
    O1W_U32  passive_dwell_ms;
    O1W_U32  max_scan_time_ms;
    O1W_U32  channel_count;
    O1W_U32  channels[O1W_MAX_SCAN_CHANNELS];
    O1W_U32  channel_bands[O1W_MAX_SCAN_CHANNELS];
} O1W_PARSED_SCAN;

typedef struct _O1W_PARSED_CONNECT_BSS {
    O1W_U8   bssid[6];
    O1W_S32  rssi_dbm;
    O1W_U32  channel;
    O1W_U32  band_id;
    O1W_BOOL has_pmkid;
    O1W_U8   pmkid[16];
} O1W_PARSED_CONNECT_BSS;

typedef struct _O1W_PARSED_CONNECT {
    O1W_SSID ssid;
    O1W_BOOL has_ssid;
    O1W_BOOL roam_request;
    O1W_BOOL hidden_network;
    O1W_BOOL exclude_unencrypted;
    O1W_BOOL mfp_enabled;
    O1W_U32  auth_algo;
    O1W_U32  ucast_cipher;
    O1W_U32  mcast_cipher;
    O1W_U32  extra_ie_len;
    O1W_U8   extra_ies[O1W_MAX_IE_BYTES];
    O1W_U32  bss_count;
    O1W_PARSED_CONNECT_BSS bss_list[O1W_MAX_CONNECT_BSS];
} O1W_PARSED_CONNECT;

typedef struct _O1W_PARSED_CIPHER_KEY {
    O1W_BOOL has_peer_mac;
    O1W_U8   peer_mac[6];
    O1W_U32  key_id;
    O1W_U32  cipher_algo;
    O1W_U32  direction;
    O1W_U8   is_static;
    O1W_U32  key_type;               /* PAIRWISE / GROUP / IGTK */
    O1W_U8   rsc[6];
    O1W_U32  key_len;
    O1W_U8   key_bytes[O1W_MAX_KEY_BYTES];
} O1W_PARSED_CIPHER_KEY;

typedef struct _O1W_PARSED_ADD_KEYS {
    O1W_U32               count;
    O1W_PARSED_CIPHER_KEY keys[O1W_MAX_CIPHER_KEYS];
} O1W_PARSED_ADD_KEYS;

typedef struct _O1W_PARSED_DELETE_KEYS {
    O1W_U32               count;
    O1W_PARSED_CIPHER_KEY keys[O1W_MAX_CIPHER_KEYS];
} O1W_PARSED_DELETE_KEYS;

typedef struct _O1W_PARSED_PRIVACY_EXEMPT {
    O1W_U32 count;
    struct {
        O1W_U16 ethertype_be;
        O1W_U32 action;
        O1W_U32 packet_type;
    } entries[O1W_MAX_PRIVACY_EXEMPT];
} O1W_PARSED_PRIVACY_EXEMPT;

typedef struct _O1W_PARSED_SAE_PARAMS {
    O1W_U8   bssid[6];
    O1W_U32  request_type;           /* WDI_SAE_REQUEST_TYPE */
    O1W_U32  sae_status;             /* WDI_SAE_STATUS */
    O1W_U16  group_id;               /* FiniteCyclicGroup (e.g. 19) */
    O1W_U16  send_confirm;
    O1W_U32  scalar_len;
    O1W_U8   scalar[64];
    O1W_U32  element_len;
    O1W_U8   element[128];
    O1W_U32  confirm_len;
    O1W_U8   confirm[64];
} O1W_PARSED_SAE_PARAMS;

/* =========================================================================
 * 3. Encoder & Decoder Function Prototypes
 * ========================================================================= */

/* Encoders (write full WDI message = 16B WDI_MESSAGE_HEADER + TLVs) */
O1W_U32 o1w_tlv_encode_adapter_capabilities(
    O1W_U8 *buf, O1W_U32 cap, const O1W_WDI_MESSAGE_HEADER *req_hdr,
    const O1W_CAPABILITIES_CFG *cfg, O1W_U32 *bytes_needed);

O1W_U32 o1w_tlv_encode_create_port_complete(
    O1W_U8 *buf, O1W_U32 cap, O1W_U32 tx_id, O1W_NDIS_STATUS status,
    O1W_WDI_PORT_ID port_id, const O1W_U8 mac[6]);

O1W_U32 o1w_tlv_encode_bss_entry_list(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    const O1W_BSS_DESC *entries, O1W_U32 count);

O1W_U32 o1w_tlv_encode_association_result(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id, O1W_U32 tx_id,
    const O1W_ASSOC_RESULT_DESC *desc);

O1W_U32 o1w_tlv_encode_link_state_change(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    const O1W_U8 peer_mac[6], O1W_U32 tx_kbps, O1W_U32 rx_kbps, O1W_U8 link_quality);

O1W_U32 o1w_tlv_encode_disassociation(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    const O1W_U8 bssid[6], O1W_U32 wabi_reason, O1W_BOOL need_peer_cleanup);

O1W_U32 o1w_tlv_encode_radio_status(
    O1W_U8 *buf, O1W_U32 cap, O1W_BOOL hw_on, O1W_BOOL sw_on);

O1W_U32 o1w_tlv_encode_statistics(
    O1W_U8 *buf, O1W_U32 cap, const O1W_WDI_MESSAGE_HEADER *req_hdr,
    const O1W_WIRE_MAC_STATS *mac_stats, const O1W_WIRE_PHY_STATS *phy_stats,
    O1W_U32 phy_count, O1W_U32 *bytes_needed);

O1W_U32 o1w_tlv_encode_empty_indication(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    O1W_NDIS_STATUS status, O1W_U32 tx_id);

/* Decoders (parse TLV stream starting AFTER 16B WDI_MESSAGE_HEADER) */
O1W_NDIS_STATUS o1w_tlv_decode_create_port(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_CREATE_PORT *out);

O1W_NDIS_STATUS o1w_tlv_decode_delete_port(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_WDI_PORT_ID *port_id);

O1W_NDIS_STATUS o1w_tlv_decode_dot11_reset(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_BOOL *set_default_mib,
    O1W_BOOL *has_new_mac, O1W_U8 new_mac[6]);

O1W_NDIS_STATUS o1w_tlv_decode_scan_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_SCAN *out);

O1W_NDIS_STATUS o1w_tlv_decode_connect_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_CONNECT *out);

O1W_NDIS_STATUS o1w_tlv_decode_disconnect_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_U8 bssid[6], O1W_U16 *reason_80211);

O1W_NDIS_STATUS o1w_tlv_decode_add_cipher_keys(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_ADD_KEYS *out);

O1W_NDIS_STATUS o1w_tlv_decode_delete_cipher_keys(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_DELETE_KEYS *out);

O1W_NDIS_STATUS o1w_tlv_decode_privacy_exemptions(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_PRIVACY_EXEMPT *out);

O1W_NDIS_STATUS o1w_tlv_decode_abort_task(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_WIRE_CANCEL_PARAMS *out);

O1W_NDIS_STATUS o1w_tlv_decode_sae_auth_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_SAE_PARAMS *out);

/* Helper: synthesize valid 802.11 Beacon body (12B fixed + SSID + Rates + DS + optional RSN IE) */
O1W_U32 o1w_build_beacon_body_ex(
    O1W_U8 *out, O1W_U32 cap, const O1W_U8 *ssid, O1W_U8 ssid_len,
    O1W_U8 channel, O1W_BOOL wpa2_rsn, O1W_BOOL wpa3_sae, O1W_U8 group_cipher, O1W_U64 tsf);

O1W_U32 o1w_build_beacon_body(
    O1W_U8 *out, O1W_U32 cap, const O1W_U8 *ssid, O1W_U8 ssid_len,
    O1W_U8 channel, O1W_BOOL wpa2_rsn, O1W_BOOL wpa3_sae, O1W_U64 tsf);

#ifdef __cplusplus
}
#endif

#endif /* O1WIFI_WDI_TLV_H */
