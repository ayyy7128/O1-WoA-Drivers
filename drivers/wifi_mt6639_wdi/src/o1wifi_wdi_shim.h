/*
 * o1wifi_wdi_shim.h — Modular WDI 1.1.12 Lower Edge Adapter Layer for MT6639 (o1wifi)
 *
 * Bridges Windows 11 Build 26100/26200 WdiWiFi.sys (Upper Edge) to MT6639
 * hardware (o1wifi.c v1.0.0.21+) via:
 *   - Control Path: NdisMRegisterWdiMiniportDriver + WDI 1.1.12 OID/TLV state machine
 *   - Data Path:    Native 802.3 pull-model TAL (preserving MT6639 HDR_T=1 offload)
 *   - Security:     WPA2-PSK 4-Way & WPA3-SAE handled by Windows WdiWiFi.sys + wlansvc;
 *                   driver passes EAPOL 0x888E plaintext (WDI_EXEMPT_ALWAYS) and
 *                   installs PTK/GTK/IGTK keys into MT6639 WTBL.
 *
 * Zero WDF / Zero CRT / Zero SIMD / Zero dynamic allocation.
 */

#ifndef O1WIFI_WDI_SHIM_H
#define O1WIFI_WDI_SHIM_H

#include "o1wifi_wdi_abi.h"
#include "o1wifi_wdi_tlv.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. Hardware Abstraction Callbacks (implemented by o1wifi.c or prototype)
 * ========================================================================= */

typedef struct _O1W_HW_OPS {
    O1W_NDIS_STATUS (*hw_open)(void *hw_ctx);
    void            (*hw_close)(void *hw_ctx);
    O1W_NDIS_STATUS (*hw_scan)(void *hw_ctx, O1W_WDI_PORT_ID port_id, O1W_U32 tx_id,
                               const O1W_PARSED_SCAN *scan);
    O1W_NDIS_STATUS (*hw_connect)(void *hw_ctx, O1W_WDI_PORT_ID port_id, O1W_U32 tx_id,
                                  const O1W_PARSED_CONNECT *conn);
    O1W_NDIS_STATUS (*hw_disconnect)(void *hw_ctx, O1W_WDI_PORT_ID port_id, O1W_U32 tx_id,
                                     const O1W_U8 bssid[6], O1W_U16 reason_80211);
    O1W_NDIS_STATUS (*hw_set_key)(void *hw_ctx, O1W_WDI_PORT_ID port_id,
                                  const O1W_PARSED_CIPHER_KEY *key);
    O1W_NDIS_STATUS (*hw_del_key)(void *hw_ctx, O1W_WDI_PORT_ID port_id,
                                  const O1W_PARSED_CIPHER_KEY *key);
    O1W_NDIS_STATUS (*hw_set_radio)(void *hw_ctx, O1W_BOOL sw_radio_on);
    O1W_NDIS_STATUS (*hw_set_power)(void *hw_ctx, O1W_U32 device_power_state);
    O1W_NDIS_STATUS (*hw_set_packet_filter)(void *hw_ctx, O1W_WDI_PORT_ID port_id, O1W_U32 filter);
    O1W_NDIS_STATUS (*hw_set_multicast)(void *hw_ctx, O1W_WDI_PORT_ID port_id,
                                        const O1W_U8 *macs, O1W_U32 count);
    O1W_NDIS_STATUS (*hw_set_sae_params)(void *hw_ctx, O1W_WDI_PORT_ID port_id,
                                         const O1W_PARSED_SAE_PARAMS *sae);
    O1W_NDIS_STATUS (*hw_tx_8023_nbl)(void *hw_ctx, O1W_WDI_PORT_ID port_id,
                                      O1W_WDI_PEER_ID peer_id, O1W_WDI_EXTENDED_TID ex_tid,
                                      O1W_NET_BUFFER_LIST *nbl, O1W_BOOL is_exempt_plaintext,
                                      O1W_U16 ethertype, O1W_WDI_FRAME_ID frame_id);
    void            (*hw_rx_return_nbl)(void *hw_ctx, O1W_NET_BUFFER_LIST *nbl);
    void            (*hw_indicate_status)(void *hw_ctx, O1W_NDIS_STATUS status_code,
                                          const void *buf, O1W_U32 len);
    void            (*hw_log)(void *hw_ctx, const char *msg);
    O1W_U64         (*hw_rxq_lock)(void *hw_ctx);
    void            (*hw_rxq_unlock)(void *hw_ctx, O1W_U64 token);
    O1W_NDIS_STATUS (*hw_reset)(void *hw_ctx, O1W_WDI_PORT_ID port_id);
} O1W_HW_OPS;

/* =========================================================================
 * 2. Shim State & Data Structures
 * ========================================================================= */

typedef enum _O1W_ADAPTER_STATE {
    O1W_STATE_UNINITIALIZED = 0,
    O1W_STATE_ALLOCATED     = 1,
    O1W_STATE_OPENED        = 2,
    O1W_STATE_STARTED       = 3,
    O1W_STATE_PAUSED        = 4,
    O1W_STATE_CLOSED        = 5,
} O1W_ADAPTER_STATE;

typedef enum _O1W_LINK_STATE {
    O1W_LINK_DISCONNECTED = 0,
    O1W_LINK_CONNECTING   = 1,
    O1W_LINK_ASSOCIATED   = 2,
    O1W_LINK_AUTHORIZED   = 3,
} O1W_LINK_STATE;

#define O1W_MAX_PORTS         4U
#define O1W_MAX_PEERS         4U
#define O1W_MAX_RX_QUEUE      256U
#define O1W_IND_SCRATCH_SIZE  8192U

typedef struct _O1W_PORT_STATE {
    O1W_BOOL        active;
    O1W_WDI_PORT_ID port_id;
    O1W_U32         ndis_port_number;
    O1W_U16         op_mode_mask;
    O1W_U32         current_op_mode;
    O1W_U8          mac_addr[6];
    O1W_U32         packet_filter;
    O1W_U32         default_key_id;
    O1W_LINK_STATE  link_state;
    O1W_U8          connected_bssid[6];
    O1W_WDI_PEER_ID active_peer_id;
    O1W_BOOL        peer_created;
    O1W_U32         auth_algo;
    O1W_U32         ucast_cipher;
    O1W_U32         mcast_cipher;
    O1W_BOOL        rx_stopped;
    O1W_PARSED_PRIVACY_EXEMPT exemptions;
    O1W_PARSED_CIPHER_KEY     keys[O1W_MAX_CIPHER_KEYS];
    O1W_U32                   key_count;
} O1W_PORT_STATE;

typedef struct _O1W_PENDING_TASK {
    O1W_BOOL        active;
    O1W_NDIS_OID    oid;
    O1W_WDI_PORT_ID port_id;
    O1W_U32         tx_id;
    O1W_U32         param_u32;
    O1W_U8          param_mac[6];
    O1W_BOOL        param_bool;
    O1W_PARSED_CREATE_PORT create_port;
    O1W_PARSED_SCAN        scan;
    O1W_PARSED_CONNECT     connect;
} O1W_PENDING_TASK;

typedef struct _O1W_SHIM {
    O1W_ADAPTER_STATE   state;
    O1W_HANDLE          ndis_adapter_handle;
    O1W_HANDLE          ndis_datapath_handle;
    O1W_U32             peer_wdi_version;
    O1W_CAPABILITIES_CFG caps;

    /* OS callbacks saved from AllocateAdapter / TalTxRxInitialize */
    O1W_NDIS_WDI_INIT_PARAMETERS init_params;
    O1W_NDIS_WDI_DATA_API        data_api;
    O1W_BOOL                     datapath_ready;
    O1W_BOOL                     tal_started;

    /* Hardware backend */
    const O1W_HW_OPS   *hw_ops;
    void               *hw_ctx;

    /* Radio & Power */
    O1W_BOOL            hw_radio_on;
    O1W_BOOL            sw_radio_on;
    O1W_U32             power_state; /* NdisDeviceStateD0 = 1 */
    O1W_BOOL            auto_power_save;

    /* Ports */
    O1W_PORT_STATE      ports[O1W_MAX_PORTS];

    /* Deferred M4 task completion (strict M1 -> M3 -> M4 order) */
    O1W_PENDING_TASK    pending_task;

    /* 802.3 RX pull-model staging queue */
    O1W_NET_BUFFER_LIST *rx_queue[O1W_MAX_RX_QUEUE];
    O1W_U8               rx_rssi[O1W_MAX_RX_QUEUE];
    O1W_WDI_PEER_ID      rx_peer[O1W_MAX_RX_QUEUE];
    O1W_WDI_EXTENDED_TID rx_tid[O1W_MAX_RX_QUEUE];
    O1W_U32              rx_q_head;
    O1W_U32              rx_q_tail;
    O1W_U32              rx_q_count;
    O1W_U8               last_rx_rssi;

    /* Statistics counters */
    O1W_U64             stat_tx_frames;
    O1W_U64             stat_tx_exempt_frames;
    O1W_U64             stat_rx_frames;
    O1W_U64             stat_rx_returned;
    O1W_U64             stat_oids_handled;
    O1W_U64             stat_oids_unsupported;
    O1W_U64             stat_indications_sent;

    /* Pre-allocated indication serialization scratch buffer (0 heap alloc) */
    O1W_U8              ind_buf[O1W_IND_SCRATCH_SIZE];
} O1W_SHIM;

/* =========================================================================
 * 3. Public Shim API
 * ========================================================================= */

void o1w_shim_init(O1W_SHIM *shim, const O1W_CAPABILITIES_CFG *caps,
                   const O1W_HW_OPS *hw_ops, void *hw_ctx);

/* Populate NDIS 6.50+ & WDI 1.1.12 driver characteristics for NdisMRegisterWdiMiniportDriver */
void o1w_shim_fill_driver_characteristics(
    O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS *mdrv,
    void *unload_fn, void *oid_req_fn, void *cancel_oid_fn,
    void *direct_oid_fn, void *cancel_direct_oid_fn,
    void *pnp_event_fn, void *shutdown_fn);

void o1w_shim_fill_wdi_characteristics(
    O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS *wdi,
    O1W_FN_WDI_ALLOCATE_ADAPTER alloc_fn, O1W_FN_WDI_FREE_ADAPTER free_fn,
    O1W_FN_WDI_OPEN_ADAPTER open_fn, O1W_FN_WDI_CLOSE_ADAPTER close_fn,
    O1W_FN_WDI_START_OP start_fn, O1W_FN_WDI_STOP_OP stop_fn,
    O1W_FN_WDI_POST_PAUSE pause_fn, O1W_FN_WDI_POST_RESTART restart_fn,
    O1W_FN_WDI_HANG_DIAGNOSE hang_fn,
    O1W_FN_WDI_TAL_TXRX_INIT tal_init_fn, O1W_FN_WDI_TAL_TXRX_DEINIT tal_deinit_fn);

/* Control-path lifecycle callbacks */
O1W_NDIS_STATUS o1w_shim_allocate_adapter(
    O1W_SHIM *shim, O1W_HANDLE ndis_adapter_handle,
    const O1W_NDIS_WDI_INIT_PARAMETERS *wdi_init_params,
    O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES *reg_attrs);

O1W_NDIS_STATUS o1w_shim_open_adapter(O1W_SHIM *shim);
O1W_NDIS_STATUS o1w_shim_start_operation(O1W_SHIM *shim);
void            o1w_shim_stop_operation(O1W_SHIM *shim);
O1W_NDIS_STATUS o1w_shim_close_adapter(O1W_SHIM *shim);
void            o1w_shim_free_adapter(O1W_SHIM *shim);
O1W_NDIS_STATUS o1w_shim_post_pause(O1W_SHIM *shim);
O1W_NDIS_STATUS o1w_shim_post_restart(O1W_SHIM *shim);

/* Main WDI OID handler (returns M3 status synchronously; call o1w_shim_run_pending_task after M3!) */
O1W_NDIS_STATUS o1w_shim_handle_oid(O1W_SHIM *shim, O1W_NDIS_OID_REQUEST *req);

/* Execute a specific M4 task snapshot (thread-safe; does not touch shim->pending_task) */
void o1w_shim_run_task(O1W_SHIM *shim, const O1W_PENDING_TASK *task);

/* Execute deferred M4 task completion (call strictly AFTER OID M3 completes!) */
void o1w_shim_run_pending_task(O1W_SHIM *shim);

/* Hardware async notifications -> WDI Indications */
void o1w_shim_notify_bss_list(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                              const O1W_BSS_DESC *entries, O1W_U32 count);
void o1w_shim_notify_scan_complete(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                   O1W_U32 tx_id, O1W_NDIS_STATUS status);
void o1w_shim_notify_assoc_complete(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                    O1W_U32 tx_id, const O1W_ASSOC_RESULT_DESC *desc,
                                    O1W_U32 tx_kbps, O1W_U32 rx_kbps, O1W_U8 link_quality);
void o1w_shim_notify_disconnect_complete(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                         O1W_U32 tx_id, O1W_NDIS_STATUS status);
void o1w_shim_notify_unsolicited_disassoc(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                          const O1W_U8 bssid[6], O1W_U32 wabi_reason);

/* Data-path TAL initialization & 802.3 RX push helper */
O1W_NDIS_STATUS o1w_shim_tal_txrx_initialize(
    O1W_SHIM *shim, O1W_HANDLE ndis_datapath_handle,
    const O1W_NDIS_WDI_DATA_API *data_api,
    O1W_TAL_TXRX_HANDLE *out_tal_ctx,
    O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS *out_handlers,
    O1W_U32 *out_extra_metadata_space);

void o1w_shim_tal_txrx_deinitialize(O1W_SHIM *shim);

/* Push an 802.3 Ethernet NBL received from MT6639 RXD HDR_T=1 into WdiWiFi.sys */
O1W_NDIS_STATUS o1w_shim_rx_deliver_nbl(
    O1W_SHIM *shim, O1W_WDI_PEER_ID peer_id, O1W_WDI_EXTENDED_TID ex_tid,
    O1W_NET_BUFFER_LIST *nbl, O1W_S32 rssi_dbm);

/* Helper: check whether an EtherType (host order, e.g. 0x888E) is privacy-exempt */
O1W_BOOL o1w_shim_is_frame_exempt(const O1W_PORT_STATE *port,
                                  const O1W_WDI_TX_METADATA *txm);

/*
 * MT6639 BT-WiFi Coex event (eid=0x91, payload b30) & cold-boot stall recovery helpers:
 *   - 0x00010100: byte[0]=0x00 (WF 5G full antenna/FDD not granted), byte[1]=0x01 (coex degraded)
 *   - 0x00010108: transitional (byte[0]=0x08 granted, byte[1]=0x01 clearing)
 *   - 0x00010008: normal FDD/2x2 (byte[0]=0x08, byte[1]=0x00)
 */
static inline O1W_BOOL o1w_coex_b30_is_degraded(O1W_U32 b30)
{
    return (((b30 & 0x0000FF00U) != 0U) && ((b30 & 0x000000FFU) == 0U)) ? O1W_TRUE : O1W_FALSE;
}

static inline O1W_BOOL o1w_coex_b30_is_normal(O1W_U32 b30)
{
    return (((b30 & 0x0000FF00U) == 0U) && ((b30 & 0x000000FFU) != 0U)) ? O1W_TRUE : O1W_FALSE;
}

static inline O1W_BOOL o1w_coex_should_refresh_bss(
    O1W_BOOL coex_degraded, O1W_BOOL refresh_done, O1W_U32 elapsed_ms,
    O1W_U32 dtx, O1W_U32 drx, O1W_U32 last_rxv0)
{
    return (coex_degraded && !refresh_done &&
            elapsed_ms >= 2000U && elapsed_ms <= 20000U &&
            dtx >= 6U && drx <= 8U && last_rxv0 <= 0x0FU) ? O1W_TRUE : O1W_FALSE;
}

static inline O1W_BOOL o1w_coex_should_recover_stall(
    O1W_BOOL coex_degraded, O1W_BOOL refresh_done, O1W_BOOL already_recovered,
    O1W_U32 elapsed_ms, O1W_U32 dtx, O1W_U32 drx, O1W_U32 last_rxv0, O1W_U32 ba_bar_cnt)
{
    return (coex_degraded && refresh_done && !already_recovered &&
            elapsed_ms >= 6000U && elapsed_ms <= 30000U &&
            dtx >= 12U && drx <= 8U && last_rxv0 <= 0x0FU && ba_bar_cnt == 0U) ? O1W_TRUE : O1W_FALSE;
}

#ifdef __cplusplus
}
#endif

#endif /* O1WIFI_WDI_SHIM_H */
