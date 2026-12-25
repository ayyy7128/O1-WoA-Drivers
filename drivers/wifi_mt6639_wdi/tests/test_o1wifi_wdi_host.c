/*
 * test_o1wifi_wdi_host.c — Native Windows x64 Freestanding Host Unit Tests (0 WSL)
 *
 * 10 comprehensive suites covering Build 26100/26200 WDI 1.1.12 Lower Edge ABI,
 * TLV wire serialization/deserialization, M1->M3->M4 task lifecycle, WPA2-PSK &
 * WPA3-SAE key/exemption handling, native 802.3 pull-model TAL datapath,
 * and malformed-input negative fuzzing.
 *
 * Links ONLY kernel32.dll (GetStdHandle, WriteFile, ExitProcess). Zero CRT.
 */

#include "o1wifi_wdi_shim.h"

/* Minimal Win32 kernel32 console imports */
__declspec(dllimport) void *__stdcall GetStdHandle(uint32_t nStdHandle);
__declspec(dllimport) int   __stdcall WriteFile(void *hFile, const void *lpBuf,
                                                uint32_t nBytes, uint32_t *lpWritten, void *lpOv);
__declspec(dllimport) void  __stdcall ExitProcess(uint32_t uExitCode);

#define STD_OUTPUT_HANDLE ((uint32_t)-11)

/* Freestanding compiler-lowered struct copy/zero helpers (0 CRT) */
void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}

void *memset(void *dst, int v, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) d[i] = (uint8_t)v;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];
    } else if (d > s) {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dst;
}

static void *g_stdout = (void *)0;
static uint32_t g_checks = 0;
static uint32_t g_fails = 0;

static void t_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (uint32_t i = 0; i < n; i++) p[i] = 0;
}

static void t_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint32_t i = 0; i < n; i++) d[i] = s[i];
}

static int t_memeq(const void *a, const void *b, uint32_t n)
{
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (uint32_t i = 0; i < n; i++) {
        if (pa[i] != pb[i]) return 0;
    }
    return 1;
}

static void t_puts(const char *s)
{
    uint32_t n = 0, w = 0;
    while (s[n]) n++;
    if (g_stdout && n) {
        WriteFile(g_stdout, s, n, &w, (void *)0);
    }
}

static void t_putu(uint32_t v)
{
    char buf[16];
    int i = 0;
    if (v == 0) { t_puts("0"); return; }
    while (v && i < 15) { buf[i++] = (char)('0' + (v % 10U)); v /= 10U; }
    while (i > 0) {
        char c[2] = { buf[--i], 0 };
        t_puts(c);
    }
}

static void t_puthex(uint32_t v)
{
    static const char hex[] = "0123456789ABCDEF";
    char buf[11];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        buf[2 + i] = hex[(v >> (28 - i * 4)) & 0xFU];
    }
    buf[10] = 0;
    t_puts(buf);
}

#define CHECK(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        g_fails++; \
        t_puts("  [FAIL] " msg "\r\n"); \
    } \
} while (0)

#define CHECK_EQ(a, b, msg) do { \
    uint32_t _va = (uint32_t)(a), _vb = (uint32_t)(b); \
    g_checks++; \
    if (_va != _vb) { \
        g_fails++; \
        t_puts("  [FAIL] " msg " got="); t_puthex(_va); \
        t_puts(" exp="); t_puthex(_vb); t_puts("\r\n"); \
    } \
} while (0)

/* =========================================================================
 * Mock WdiWiFi.sys Upper Edge & Hardware Harness (static to keep stack < 4KB)
 * ========================================================================= */

typedef struct _MOCK_IND {
    O1W_NDIS_STATUS code;
    O1W_U32         len;
    O1W_U8          data[2048];
} MOCK_IND;

typedef struct _MOCK_ENV {
    O1W_SHIM shim;
    O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS tal_handlers;
    O1W_TAL_TXRX_HANDLE tal_ctx;

    /* Event log */
    O1W_U32  ind_count;
    MOCK_IND inds[16];

    O1W_U32  hw_open_cnt;
    O1W_U32  hw_close_cnt;
    O1W_U32  hw_scan_cnt;
    O1W_U32  hw_connect_cnt;
    O1W_U32  hw_disconnect_cnt;
    O1W_U32  hw_set_key_cnt;
    O1W_U32  hw_del_key_cnt;
    O1W_U32  hw_sae_cnt;
    O1W_U32  hw_filter_val;
    O1W_U32  hw_mcast_cnt;
    O1W_U32  hw_power_val;
    O1W_PARSED_SCAN        last_scan;
    O1W_PARSED_CONNECT     last_connect;
    O1W_PARSED_CIPHER_KEY  last_keys[8];
    O1W_PARSED_SAE_PARAMS  last_sae;

    /* Mock WdiWiFi Data API state */
    O1W_U32  peer_create_cnt;
    O1W_U32  peer_delete_cnt;
    O1W_U32  tx_pause_cnt;
    O1W_U32  tx_restart_cnt;
    O1W_U32  tx_transfer_comp_cnt;
    O1W_U32  tx_send_comp_cnt;
    O1W_U32  hw_tx_cnt;
    O1W_U32  hw_tx_exempt_cnt;
    O1W_U32  meta_alloc_cnt;
    O1W_U32  meta_free_cnt;
    O1W_U32  rx_inorder_cnt;
    O1W_U32  rx_flush_confirm_cnt;
    O1W_U32  rx_returned_nbl_cnt;
    O1W_U8   last_rx_pulled_rssi;
    O1W_U32  event_order[32]; /* 1=PeerCreate, 2=TxRestart, 3=AssocRes, 4=ConnComp, 5=LinkState */
    O1W_U32  event_order_cnt;

    O1W_NET_BUFFER_LIST   *mock_tx_dequeue_head;
    O1W_WDI_FRAME_METADATA meta_pool[8];
    O1W_U32                meta_next;
} MOCK_ENV;

static MOCK_ENV g_env;
static O1W_U8   g_oid_buf[8192];
static O1W_U8   g_tmp_buf[4096];

static void rec_event(O1W_U32 ev)
{
    if (g_env.event_order_cnt < 32U) {
        g_env.event_order[g_env.event_order_cnt++] = ev;
    }
}

/* Mock HW ops */
static O1W_NDIS_STATUS m_hw_open(void *c) { (void)c; g_env.hw_open_cnt++; return O1W_NDIS_STATUS_SUCCESS; }
static void m_hw_close(void *c) { (void)c; g_env.hw_close_cnt++; }
static O1W_NDIS_STATUS m_hw_scan(void *c, O1W_WDI_PORT_ID pid, O1W_U32 tx, const O1W_PARSED_SCAN *sc)
{
    (void)c; (void)pid; (void)tx;
    g_env.hw_scan_cnt++;
    g_env.last_scan = *sc;
    return O1W_NDIS_STATUS_PENDING; /* test drives notify_bss_list + notify_scan_complete */
}
static O1W_NDIS_STATUS m_hw_connect(void *c, O1W_WDI_PORT_ID pid, O1W_U32 tx, const O1W_PARSED_CONNECT *co)
{
    (void)c; (void)pid; (void)tx;
    g_env.hw_connect_cnt++;
    g_env.last_connect = *co;
    return O1W_NDIS_STATUS_PENDING;
}
static O1W_NDIS_STATUS m_hw_disconnect(void *c, O1W_WDI_PORT_ID pid, O1W_U32 tx, const O1W_U8 b[6], O1W_U16 r)
{
    (void)c; (void)pid; (void)tx; (void)b; (void)r;
    g_env.hw_disconnect_cnt++;
    return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS m_hw_set_key(void *c, O1W_WDI_PORT_ID pid, const O1W_PARSED_CIPHER_KEY *k)
{
    (void)c; (void)pid;
    if (g_env.hw_set_key_cnt < 8U) {
        g_env.last_keys[g_env.hw_set_key_cnt] = *k;
    }
    g_env.hw_set_key_cnt++;
    return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS m_hw_del_key(void *c, O1W_WDI_PORT_ID pid, const O1W_PARSED_CIPHER_KEY *k)
{
    (void)c; (void)pid; (void)k;
    g_env.hw_del_key_cnt++;
    return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS m_hw_set_radio(void *c, O1W_BOOL on) { (void)c; (void)on; return O1W_NDIS_STATUS_SUCCESS; }
static O1W_NDIS_STATUS m_hw_set_power(void *c, O1W_U32 ps) { (void)c; g_env.hw_power_val = ps; return O1W_NDIS_STATUS_SUCCESS; }
static O1W_NDIS_STATUS m_hw_set_filter(void *c, O1W_WDI_PORT_ID pid, O1W_U32 f) { (void)c; (void)pid; g_env.hw_filter_val = f; return O1W_NDIS_STATUS_SUCCESS; }
static O1W_NDIS_STATUS m_hw_set_mcast(void *c, O1W_WDI_PORT_ID pid, const O1W_U8 *m, O1W_U32 cnt) { (void)c; (void)pid; (void)m; g_env.hw_mcast_cnt = cnt; return O1W_NDIS_STATUS_SUCCESS; }
static O1W_NDIS_STATUS m_hw_set_sae(void *c, O1W_WDI_PORT_ID pid, const O1W_PARSED_SAE_PARAMS *sae)
{
    (void)c; (void)pid;
    g_env.hw_sae_cnt++;
    g_env.last_sae = *sae;
    return O1W_NDIS_STATUS_SUCCESS;
}
static O1W_NDIS_STATUS m_hw_tx_8023(void *c, O1W_WDI_PORT_ID pid, O1W_WDI_PEER_ID peer, O1W_WDI_EXTENDED_TID tid,
                                    O1W_NET_BUFFER_LIST *nbl, O1W_BOOL ex, O1W_U16 et, O1W_WDI_FRAME_ID fid)
{
    (void)c; (void)pid; (void)peer; (void)tid; (void)nbl; (void)et; (void)fid;
    g_env.hw_tx_cnt++;
    if (ex) g_env.hw_tx_exempt_cnt++;
    return O1W_NDIS_STATUS_SUCCESS;
}
static void m_hw_rx_return(void *c, O1W_NET_BUFFER_LIST *nbl)
{
    (void)c; (void)nbl;
    g_env.rx_returned_nbl_cnt++;
}
static void m_hw_indicate(void *c, O1W_NDIS_STATUS code, const void *buf, O1W_U32 len)
{
    (void)c;
    if (code == O1W_IND_WDI_ASSOCIATION_RESULT) rec_event(3U);
    if (code == O1W_IND_WDI_CONNECT_COMPLETE)   rec_event(4U);
    if (code == O1W_IND_WDI_LINK_STATE_CHANGE)  rec_event(5U);
    if (g_env.ind_count < 16U) {
        MOCK_IND *slot = &g_env.inds[g_env.ind_count];
        slot->code = code;
        slot->len  = (len <= sizeof(slot->data)) ? len : (O1W_U32)sizeof(slot->data);
        t_copy(slot->data, buf, slot->len);
    }
    g_env.ind_count++;
}

static const O1W_HW_OPS g_mock_hw_ops = {
    m_hw_open, m_hw_close, m_hw_scan, m_hw_connect, m_hw_disconnect,
    m_hw_set_key, m_hw_del_key, m_hw_set_radio, m_hw_set_power,
    m_hw_set_filter, m_hw_set_mcast, m_hw_set_sae,
    m_hw_tx_8023, m_hw_rx_return, m_hw_indicate, (void (*)(void *, const char *))0
};

/* Mock WdiWiFi.sys Data API */
static void m_data_tx_dequeue(O1W_HANDLE h, O1W_U32 q, O1W_U8 maxf, O1W_U16 cred, O1W_NET_BUFFER_LIST **out)
{
    (void)h; (void)q; (void)maxf; (void)cred;
    *out = g_env.mock_tx_dequeue_head;
    g_env.mock_tx_dequeue_head = (O1W_NET_BUFFER_LIST *)0;
}
static void m_data_tx_xfer_comp(O1W_HANDLE h, O1W_U32 st, O1W_NET_BUFFER_LIST *nbl)
{
    (void)h; (void)st; (void)nbl;
    g_env.tx_transfer_comp_cnt++;
}
static void m_data_tx_send_comp(O1W_HANDLE h, O1W_U32 st, O1W_U16 n, O1W_WDI_FRAME_ID *ids, O1W_WDI_TX_COMPLETE_DATA *cd)
{
    (void)h; (void)st; (void)ids; (void)cd;
    g_env.tx_send_comp_cnt += n;
}
static void m_data_tx_pause(O1W_HANDLE h, O1W_WDI_PORT_ID pid, O1W_WDI_PEER_ID peer, O1W_U32 tm, O1W_U32 r)
{
    (void)h; (void)pid; (void)peer; (void)tm; (void)r;
    g_env.tx_pause_cnt++;
}
static void m_data_tx_restart(O1W_HANDLE h, O1W_WDI_PORT_ID pid, O1W_WDI_PEER_ID peer, O1W_U32 tm, O1W_U32 r)
{
    (void)h; (void)pid; (void)peer; (void)tm; (void)r;
    g_env.tx_restart_cnt++;
    rec_event(2U);
}
static void m_data_peer_create(O1W_HANDLE h, O1W_WDI_PORT_ID pid, O1W_WDI_PEER_ID peer, O1W_WDI_MAC_ADDRESS mac)
{
    (void)h; (void)pid; (void)peer; (void)mac;
    g_env.peer_create_cnt++;
    rec_event(1U);
}
static void m_data_peer_delete(O1W_HANDLE h, O1W_WDI_PORT_ID pid, O1W_WDI_PEER_ID peer, O1W_NDIS_STATUS *st)
{
    (void)h; (void)pid; (void)peer;
    g_env.peer_delete_cnt++;
    if (st) *st = O1W_NDIS_STATUS_SUCCESS;
}
static O1W_WDI_FRAME_METADATA *m_data_alloc_meta(O1W_HANDLE h)
{
    O1W_WDI_FRAME_METADATA *fm;
    (void)h;
    g_env.meta_alloc_cnt++;
    fm = &g_env.meta_pool[g_env.meta_next++ & 7U];
    t_zero(fm, (uint32_t)sizeof(*fm));
    return fm;
}
static void m_data_free_meta(O1W_HANDLE h, O1W_WDI_FRAME_METADATA *fm)
{
    (void)h; (void)fm;
    g_env.meta_free_cnt++;
}
static void m_data_rx_flush_confirm(O1W_HANDLE h)
{
    (void)h;
    g_env.rx_flush_confirm_cnt++;
}
/* Mimics real wdiwifi.sys!0x140005f38..0x140005fc8 RxInorderDataIndication! */
static void m_data_rx_inorder(O1W_HANDLE h, O1W_U32 lvl, O1W_WDI_PEER_ID peer, O1W_WDI_EXTENDED_TID tid,
                              void *throttle, O1W_NDIS_STATUS *st)
{
    O1W_NET_BUFFER_LIST *pulled = (O1W_NET_BUFFER_LIST *)0;
    O1W_U8 rssi = 0U;
    (void)h; (void)lvl; (void)throttle;
    g_env.rx_inorder_cnt++;
    g_env.tal_handlers.RxGetMpdusHandler(g_env.tal_ctx, peer, tid, &pulled);
    if (pulled) {
        g_env.tal_handlers.RxPpduRssiHandler(g_env.tal_ctx, pulled, &rssi);
        g_env.last_rx_pulled_rssi = rssi;
        /* Verify NBL+0x60 carries valid WDI_FRAME_METADATA pointing back to pulled */
        CHECK(o1w_nbl_get_meta(pulled) != (O1W_WDI_FRAME_METADATA *)0, "RX NBL+0x60 meta non-NULL");
        CHECK(o1w_nbl_get_meta(pulled)->pNBL == pulled, "RX meta->pNBL == pulled NBL");
        /* Simulate TCPIP returning the NBL back to WDI Lower Edge */
        g_env.tal_handlers.RxReturnFramesHandler(g_env.tal_ctx, pulled);
    }
    if (st) *st = O1W_NDIS_STATUS_SUCCESS;
}

static void reset_mock_env(O1W_U32 peer_ver)
{
    O1W_CAPABILITIES_CFG caps;
    O1W_NDIS_WDI_INIT_PARAMETERS init_p;
    O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES reg_a;
    O1W_NDIS_WDI_DATA_API dapi;
    O1W_U32 extra = 99U;

    t_zero(&g_env, (uint32_t)sizeof(g_env));
    t_zero(&caps, (uint32_t)sizeof(caps));
    caps.peer_wdi_version = peer_ver;
    caps.mac_addr[0] = 0x02U; caps.mac_addr[1] = 0x66U; caps.mac_addr[2] = 0x39U;
    caps.mac_addr[3] = 0xAAU; caps.mac_addr[4] = 0xBBU; caps.mac_addr[5] = 0xCCU;
    caps.hw_radio_on      = O1W_TRUE;
    caps.sw_radio_on      = O1W_TRUE;
    caps.support_5ghz     = O1W_TRUE;
    caps.support_6ghz     = O1W_TRUE;
    caps.support_he_eht   = O1W_TRUE;
    caps.support_wpa3_sae = O1W_TRUE;
    caps.max_tx_rate_kbps = 2402000U;
    caps.max_rx_rate_kbps = 2402000U;
    caps.num_tx_streams   = 2U;
    caps.num_rx_streams   = 2U;
    caps.fw_version       = "MT6639-O1-TEST-1.1.12";

    o1w_shim_init(&g_env.shim, &caps, &g_mock_hw_ops, &g_env);

    t_zero(&init_p, (uint32_t)sizeof(init_p));
    init_p.Header.Type     = O1W_NDIS_OBJECT_TYPE_WDI_INIT_PARAMETERS;
    init_p.Header.Revision = 1U;
    init_p.Header.Size     = (O1W_U16)sizeof(init_p);
    init_p.WdiVersion      = peer_ver;
    t_zero(&reg_a, (uint32_t)sizeof(reg_a));
    (void)o1w_shim_allocate_adapter(&g_env.shim, (O1W_HANDLE)(uintptr_t)0x1234, &init_p, &reg_a);

    t_zero(&dapi, (uint32_t)sizeof(dapi));
    dapi.Header.Type                  = O1W_NDIS_OBJECT_TYPE_WDI_DATA_API;
    dapi.Header.Revision              = 2U;
    dapi.Header.Size                  = (O1W_U16)sizeof(dapi);
    dapi.TxDequeueIndication          = m_data_tx_dequeue;
    dapi.TxTransferCompleteIndication = m_data_tx_xfer_comp;
    dapi.TxSendCompleteIndication     = m_data_tx_send_comp;
    dapi.TxSendPauseIndication        = m_data_tx_pause;
    dapi.TxSendRestartIndication      = m_data_tx_restart;
    dapi.RxInorderDataIndication      = m_data_rx_inorder;
    dapi.RxFlushConfirm               = m_data_rx_flush_confirm;
    dapi.PeerCreateIndication         = m_data_peer_create;
    dapi.PeerDeleteIndication         = m_data_peer_delete;
    dapi.AllocateWiFiFrameMetaData    = m_data_alloc_meta;
    dapi.FreeWiFiFrameMetaData        = m_data_free_meta;

    (void)o1w_shim_tal_txrx_initialize(&g_env.shim, (O1W_HANDLE)(uintptr_t)0x5678,
                                       &dapi, &g_env.tal_ctx, &g_env.tal_handlers, &extra);
    CHECK_EQ(extra, 0U, "TalTxRxInitialize extra_metadata == 0");
}

static O1W_NDIS_STATUS send_wdi_oid(O1W_NDIS_OID oid, O1W_U32 in_len, O1W_U32 out_len,
                                    O1W_U32 *written, O1W_U32 *needed)
{
    O1W_NDIS_OID_REQUEST req;
    O1W_NDIS_STATUS st;
    t_zero(&req, (uint32_t)sizeof(req));
    req.Header.Type = O1W_NDIS_OBJECT_TYPE_OID_REQUEST;
    req.Header.Revision = 2U;
    req.Header.Size = (O1W_U16)sizeof(req);
    req.RequestType = O1W_NdisRequestMethod;
    req.DATA.METHOD_INFORMATION.Oid                = oid;
    req.DATA.METHOD_INFORMATION.InformationBuffer  = g_oid_buf;
    req.DATA.METHOD_INFORMATION.InputBufferLength  = in_len;
    req.DATA.METHOD_INFORMATION.OutputBufferLength = out_len;
    st = o1w_shim_handle_oid(&g_env.shim, &req);
    if (written) *written = req.DATA.METHOD_INFORMATION.BytesWritten;
    if (needed)  *needed  = req.DATA.METHOD_INFORMATION.BytesNeeded;
    return st;
}

/* =========================================================================
 * Test Suites 1..10
 * ========================================================================= */

static void suite_1_abi_layout(void)
{
    t_puts("[Suite 1] Build 26100/26200 ARM64/x64 WDI 1.1.12 ABI Layout\r\n");
    CHECK_EQ(sizeof(O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS), 160U, "MDRV_CHARS Rev3 == 160");
    CHECK_EQ(sizeof(O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS), 112U, "WDI_CHARS == 112");
    CHECK_EQ(sizeof(O1W_NDIS_WDI_INIT_PARAMETERS), 40U, "WDI_INIT_PARAMS == 40");
    CHECK_EQ(sizeof(O1W_NDIS_WDI_DATA_API), 140U, "WDI_DATA_API Rev2 == 140 (pack 1)");
    CHECK_EQ(sizeof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS), 204U, "WDI_DATA_HANDLERS Rev2 == 204 (pack 1)");
    CHECK_EQ(offsetof(O1W_NDIS_WDI_DATA_API, TxDequeueIndication), 4U, "DATA_API.TxDequeue @ +4");
    CHECK_EQ(offsetof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS, RxGetMpdusHandler), 92U, "DH.RxGetMpdus @ +92");
    CHECK_EQ(offsetof(O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS, RxPpduRssiHandler), 124U, "DH.RxPpduRssi @ +124");
    CHECK_EQ(sizeof(O1W_WDI_FRAME_METADATA), 96U, "WDI_FRAME_METADATA == 96");
    CHECK_EQ(sizeof(O1W_WDI_TX_METADATA), 64U, "WDI_TX_METADATA == 64");
    CHECK_EQ(offsetof(O1W_NET_BUFFER_LIST, MiniportReserved), 0x60U, "NBL.MiniportReserved[0] @ +0x60");
    CHECK_EQ(offsetof(O1W_NDIS_STATUS_INDICATION, StatusCode), 20U, "StatusCode @ +20");
    CHECK_EQ(offsetof(O1W_NDIS_STATUS_INDICATION, StatusBuffer), 48U, "StatusBuffer @ +48");
    CHECK_EQ(offsetof(O1W_NDIS_STATUS_INDICATION, StatusBufferSize), 56U, "StatusBufferSize @ +56");
    CHECK_EQ(O1W_OID_WDI_GET_ADAPTER_CAPABILITIES, 0xE4400025U, "OID_WDI_GET_ADAPTER_CAPABILITIES");
    CHECK_EQ(O1W_IND_WDI_BSS_ENTRY_LIST, 0x4005003EU, "IND_WDI_BSS_ENTRY_LIST");
    CHECK_EQ(sizeof(O1W_WIRE_INTERFACE_CAPS_V1_1_8), 54U, "WIRE InterfaceCaps 1.1.8+ == 54");
    CHECK_EQ(sizeof(O1W_WIRE_STATION_CAPS_V1_1_9), 50U, "WIRE StationCaps 1.1.9+ == 50");
    CHECK_EQ(sizeof(O1W_WIRE_ASSOC_RESULT_PARAMS), 44U, "WIRE AssocResultParams == 44");
    CHECK_EQ(sizeof(O1W_WIRE_DATAPATH_CAPS), 18U, "WIRE DatapathCaps == 18");
    CHECK_EQ(sizeof(O1W_WIRE_LINK_STATE_CHANGE), 15U, "WIRE LinkStateChange == 15");
    CHECK_EQ(sizeof(O1W_WIRE_CIPHER_KEY_TYPE_INFO), 13U, "WIRE CipherKeyType == 13");
}

static void suite_2_registration_lifecycle(void)
{
    O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS mdrv;
    O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS wdi;
    t_puts("[Suite 2] Driver Registration & Adapter Lifecycle\r\n");

    o1w_shim_fill_driver_characteristics(&mdrv, (void *)1, (void *)2, (void *)3, 0, 0, (void *)4, (void *)5);
    CHECK_EQ(mdrv.Header.Type, 0x8AU, "MDRV Header.Type");
    CHECK_EQ(mdrv.Header.Revision, 2U, "MDRV Header.Rev");
    CHECK_EQ(mdrv.Header.Size, 152U, "MDRV Header.Size Rev2");
    CHECK_EQ(mdrv.MajorNdisVersion, 6U, "NDIS Major == 6");
    CHECK(mdrv.MinorNdisVersion >= 50U, "NDIS Minor >= 50 (wdiwifi.sys!0x140012c70)");

    o1w_shim_fill_wdi_characteristics(&wdi, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    CHECK_EQ(wdi.Header.Type, 0xC0U, "WDI Header.Type");
    CHECK_EQ(wdi.Header.Size, 112U, "WDI Header.Size");
    CHECK_EQ(wdi.WdiVersion, 0x0001010CU, "WdiVersion == 1.1.12");

    reset_mock_env(O1W_WDI_VERSION_1_1_12);
    CHECK_EQ(g_env.shim.state, O1W_STATE_ALLOCATED, "state == ALLOCATED");
    CHECK_EQ(o1w_shim_open_adapter(&g_env.shim), O1W_NDIS_STATUS_SUCCESS, "OpenAdapter");
    CHECK_EQ(o1w_shim_start_operation(&g_env.shim), O1W_NDIS_STATUS_SUCCESS, "StartOperation");
    CHECK_EQ(o1w_shim_post_pause(&g_env.shim), O1W_NDIS_STATUS_SUCCESS, "PostPause");
    CHECK_EQ(g_env.shim.state, O1W_STATE_PAUSED, "state == PAUSED");
    CHECK_EQ(o1w_shim_post_restart(&g_env.shim), O1W_NDIS_STATUS_SUCCESS, "PostRestart");
    CHECK_EQ(g_env.shim.state, O1W_STATE_STARTED, "state == STARTED");
    o1w_shim_stop_operation(&g_env.shim);
    CHECK_EQ(o1w_shim_close_adapter(&g_env.shim), O1W_NDIS_STATUS_SUCCESS, "CloseAdapter");
    CHECK_EQ(g_env.hw_close_cnt, 1U, "hw_close invoked");
    o1w_shim_free_adapter(&g_env.shim);
    CHECK_EQ(g_env.shim.state, O1W_STATE_UNINITIALIZED, "state == UNINITIALIZED");
}

static void suite_3_adapter_capabilities(void)
{
    O1W_TLV_WRITER w;
    O1W_U32 written = 0, needed = 0;
    O1W_NDIS_STATUS st;
    const O1W_U8 *v = 0, *sv = 0;
    O1W_U16 vl = 0, svl = 0;
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    O1W_U32 band_cnt = 0, phy_cnt = 0;

    t_puts("[Suite 3] OID_WDI_GET_ADAPTER_CAPABILITIES (1.1.12 & 1.0 fallback)\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);

    /* Probe with tiny buffer -> must return BUFFER_TOO_SHORT + exact BytesNeeded */
    o1w_tlv_writer_init(&w, g_oid_buf, 64U);
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 101U, 0U);
    st = send_wdi_oid(O1W_OID_WDI_GET_ADAPTER_CAPABILITIES, 16U, 64U, &written, &needed);
    CHECK_EQ(st, O1W_NDIS_STATUS_BUFFER_TOO_SHORT, "Caps small buf -> BUFFER_TOO_SHORT");
    CHECK(needed > 500U && needed < 4096U, "Caps BytesNeeded sane");

    /* Fetch full capabilities with exact needed size */
    o1w_tlv_writer_init(&w, g_oid_buf, needed);
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 101U, 0U);
    st = send_wdi_oid(O1W_OID_WDI_GET_ADAPTER_CAPABILITIES, 16U, needed, &written, &needed);
    CHECK_EQ(st, O1W_NDIS_STATUS_SUCCESS, "Caps full fetch SUCCESS");
    CHECK_EQ(written, needed, "Caps BytesWritten == BytesNeeded");

    /* Verify InterfaceAttributes -> InterfaceCaps (54B) + FirmwareVersion */
    CHECK(o1w_tlv_find(g_oid_buf + 16U, written - 16U, O1W_TLV_INTERFACE_ATTRIBUTES, &v, &vl), "Found InterfaceAttrs");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_INTERFACE_CAPABILITIES, &sv, &svl), "Found InterfaceCaps");
    CHECK_EQ(svl, 54U, "InterfaceCaps 1.1.12 == 54B");
    CHECK_EQ(sv[51], 1U, "SAEAuthenticationSupported == 1");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_FIRMWARE_VERSION, &sv, &svl) && svl > 5U, "Found FirmwareVersion");

    /* Verify StationAttributes -> StationCaps (50B) + Unicast/Multicast/Mgmt algos */
    CHECK(o1w_tlv_find(g_oid_buf + 16U, written - 16U, O1W_TLV_STATION_ATTRIBUTES, &v, &vl), "Found StationAttrs");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_STATION_CAPABILITIES, &sv, &svl), "Found StationCaps");
    CHECK_EQ(svl, 50U, "StationCaps 1.1.12 == 50B");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_UNICAST_ALGORITHM_LIST, &sv, &svl) && (svl % 8U) == 0U && svl >= 32U, "Unicast algos valid");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_MULTICAST_MGMT_ALGORITHM_LIST, &sv, &svl) && svl >= 16U, "Mgmt BIP algos valid");

    /* Verify DatapathAttributes -> DatapathCaps (18B, TargetPriorityQueueing=0) */
    CHECK(o1w_tlv_find(g_oid_buf + 16U, written - 16U, O1W_TLV_DATAPATH_ATTRIBUTES, &v, &vl), "Found DatapathAttrs");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_DATAPATH_CAPABILITIES, &sv, &svl), "Found DatapathCaps");
    CHECK_EQ(svl, 18U, "DatapathCaps == 18B");
    CHECK_EQ(sv[5], 0U, "TxTargetPriorityQueueing == 0 (Host Queueing)");

    /* Count BandInfo (3: 2.4/5/6GHz) and PhyInfo (7: b/g/a/n/ac/ax/be) */
    o1w_tlv_cursor_init(&c, g_oid_buf + 16U, written - 16U);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_BAND_INFO) band_cnt++;
        if (t == O1W_TLV_PHY_INFO)  phy_cnt++;
    }
    CHECK(!c.malformed, "Capabilities TLV stream well-formed");
    CHECK_EQ(band_cnt, 3U, "3 Bands (2.4/5/6 GHz)");
    CHECK_EQ(phy_cnt, 7U, "7 PHYs (b/g/a/n/ac/ax/be)");

    /* Version fallback test: WDI 1.0 peer -> InterfaceCaps=49B, StationCaps=44B */
    reset_mock_env(O1W_WDI_VERSION_1_0);
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 102U, 0U);
    st = send_wdi_oid(O1W_OID_WDI_GET_ADAPTER_CAPABILITIES, 16U, sizeof(g_oid_buf), &written, &needed);
    CHECK_EQ(st, O1W_NDIS_STATUS_SUCCESS, "WDI 1.0 Caps SUCCESS");
    CHECK(o1w_tlv_find(g_oid_buf + 16U, written - 16U, O1W_TLV_INTERFACE_ATTRIBUTES, &v, &vl), "1.0 IfAttrs");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_INTERFACE_CAPABILITIES, &sv, &svl) && svl == 49U, "1.0 InterfaceCaps == 49B");
    CHECK(o1w_tlv_find(g_oid_buf + 16U, written - 16U, O1W_TLV_STATION_ATTRIBUTES, &v, &vl), "1.0 StaAttrs");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_STATION_CAPABILITIES, &sv, &svl) && svl == 44U, "1.0 StationCaps == 44B");
}

static void suite_4_open_port_reset_lifecycle(void)
{
    O1W_TLV_WRITER w;
    O1W_WIRE_CREATE_PORT_PARAMS cpp;
    O1W_U32 written = 0, needed = 0;
    const O1W_U8 *v = 0;
    O1W_U16 vl = 0;
    O1W_WDI_MESSAGE_HEADER ind_hdr;
    static const O1W_U8 custom_mac[6] = { 0x02U, 0x11U, 0x22U, 0x33U, 0x44U, 0x55U };

    t_puts("[Suite 4] Task M1->M3->M4 Lifecycle (OPEN / CREATE_PORT / RESET / DELETE_PORT)\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);

    /* 1. TASK_OPEN */
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 200U, 0U);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_OPEN, 16U, 64U, &written, &needed), O1W_NDIS_STATUS_SUCCESS, "TASK_OPEN M3");
    CHECK_EQ(written, 16U, "TASK_OPEN M3 == 16B");
    CHECK_EQ(g_env.ind_count, 0U, "No M4 before M3 returns!");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.hw_open_cnt, 1U, "hw_open called");
    CHECK_EQ(g_env.ind_count, 1U, "OPEN_COMPLETE indicated");
    CHECK_EQ(g_env.inds[0].code, O1W_IND_WDI_OPEN_COMPLETE, "Ind == OPEN_COMPLETE");
    t_copy(&ind_hdr, g_env.inds[0].data, 16U);
    CHECK_EQ(ind_hdr.TransactionId, 200U, "OPEN_COMPLETE TxId matches");

    /* 2. TASK_CREATE_PORT */
    g_env.ind_count = 0U;
    cpp.OpModeMask = O1W_WDI_OPERATION_MODE_STA;
    cpp.NdisPortNumber = 1U;
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 201U, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_CREATE_PORT_PARAMETERS, &cpp, (O1W_U32)sizeof(cpp));
    o1w_tlv_write_raw(&w, O1W_TLV_CREATE_PORT_MAC_ADDRESS, custom_mac, 6U);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_CREATE_PORT, w.pos, 64U, &written, &needed), O1W_NDIS_STATUS_SUCCESS, "CREATE_PORT M3");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.ind_count, 1U, "CREATE_PORT_COMPLETE indicated");
    CHECK_EQ(g_env.inds[0].code, O1W_IND_WDI_CREATE_PORT_COMPLETE, "Ind == CREATE_PORT_COMPLETE");
    CHECK(o1w_tlv_find(g_env.inds[0].data + 16U, g_env.inds[0].len - 16U, O1W_TLV_PORT_ATTRIBUTES, &v, &vl), "Found PortAttributes");
    CHECK_EQ(vl, 8U, "PortAttributes == 8B");
    CHECK(t_memeq(v, custom_mac, 6U), "PortAttributes MAC matches");

    /* 3. TASK_DOT11_RESET */
    g_env.ind_count = 0U;
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 202U, 0U);
    o1w_tlv_write_u8(&w, O1W_TLV_DOT11_RESET_PARAMETERS, 1U);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_DOT11_RESET, w.pos, 64U, &written, &needed), O1W_NDIS_STATUS_SUCCESS, "DOT11_RESET M3");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.inds[0].code, O1W_IND_WDI_DOT11_RESET_COMPLETE, "Ind == DOT11_RESET_COMPLETE");

    /* 4. TASK_DELETE_PORT */
    g_env.ind_count = 0U;
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 203U, 0U);
    o1w_tlv_write_u16(&w, O1W_TLV_DELETE_PORT_PARAMETERS, 0U);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_DELETE_PORT, w.pos, 64U, &written, &needed), O1W_NDIS_STATUS_SUCCESS, "DELETE_PORT M3");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.inds[0].code, O1W_IND_WDI_DELETE_PORT_COMPLETE, "Ind == DELETE_PORT_COMPLETE");
    CHECK(!g_env.shim.ports[0].active, "Port 0 freed");
}

static void create_sta_port_helper(void)
{
    O1W_TLV_WRITER w;
    O1W_WIRE_CREATE_PORT_PARAMS cpp = { O1W_WDI_OPERATION_MODE_STA, 1U };
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 300U, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_CREATE_PORT_PARAMETERS, &cpp, (O1W_U32)sizeof(cpp));
    (void)send_wdi_oid(O1W_OID_WDI_TASK_CREATE_PORT, w.pos, 64U, 0, 0);
    o1w_shim_run_pending_task(&g_env.shim);
    g_env.ind_count = 0U;
    g_env.event_order_cnt = 0U;
}

static void suite_5_scan_and_bss_list(void)
{
    O1W_TLV_WRITER w;
    O1W_TLV_MARK m_bc;
    O1W_WIRE_SCAN_MODE sm;
    O1W_WIRE_SCAN_DWELL_TIME sdt;
    static const O1W_U8 bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    static const O1W_U32 ch5[2] = { 36U, 149U };
    O1W_U8 bcn1[128], bcn2[128];
    O1W_BSS_DESC bss[2];
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0, svl = 0;
    const O1W_U8 *v = 0, *sv = 0;
    O1W_U32 bss_found = 0U;

    t_puts("[Suite 5] OID_WDI_TASK_SCAN & WDI_INDICATION_BSS_ENTRY_LIST\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);
    create_sta_port_helper();

    sm.ScanRepeatCount = 1U; sm.AllowedScanType = O1W_SCAN_TYPE_ACTIVE_ONLY;
    sm.LiveUpdatesNeeded = 1U; sm.ScanTrigger = 1U;
    sdt.ActiveChannelDwellTime = 40U; sdt.PassiveChannelDwellTime = 110U; sdt.MaximumScanTime = 4000U;

    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 401U, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_BSSID, bcast, 6U);
    o1w_tlv_write_raw(&w, O1W_TLV_SSID, "", 0U); /* wildcard SSID */
    o1w_tlv_write_raw(&w, O1W_TLV_SSID, "Xiaomi15S_5G", 12U);
    o1w_tlv_write_raw(&w, O1W_TLV_SCAN_MODE, &sm, (O1W_U32)sizeof(sm));
    o1w_tlv_write_raw(&w, O1W_TLV_SCAN_DWELL_TIME, &sdt, (O1W_U32)sizeof(sdt));
    o1w_tlv_begin_container(&w, O1W_TLV_BAND_CHANNEL, &m_bc);
    o1w_tlv_write_u32(&w, O1W_TLV_BANDID, O1W_BAND_ID_5000);
    o1w_tlv_write_raw(&w, O1W_TLV_CHANNEL_INFO_LIST, ch5, (O1W_U32)sizeof(ch5));
    o1w_tlv_end_container(&w, &m_bc);

    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_SCAN, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "TASK_SCAN M3");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.hw_scan_cnt, 1U, "hw_scan invoked");
    CHECK_EQ(g_env.last_scan.ssid_count, 2U, "2 SSIDs decoded (wildcard + directed)");
    CHECK_EQ(g_env.last_scan.channel_count, 2U, "2 channels decoded (36, 149)");
    CHECK_EQ(g_env.last_scan.channels[1], 149U, "ch[1] == 149");
    CHECK_EQ(g_env.last_scan.active_dwell_ms, 40U, "active dwell == 40ms");

    /* Emit 2 BSS entries (Open 2.4G + WPA2/WPA3 5G) + SCAN_COMPLETE */
    t_zero(bss, (uint32_t)sizeof(bss));
    bss[0].bssid[0] = 0xAAU; bss[0].bssid[5] = 0x01U;
    bss[0].rssi_dbm = -48; bss[0].link_quality = 92U; bss[0].channel = 6U; bss[0].band_id = O1W_BAND_ID_2400;
    bss[0].frame_body = bcn1;
    bss[0].frame_body_len = o1w_build_beacon_body(bcn1, sizeof(bcn1), (const O1W_U8 *)"OpenLab", 7U, 6U, O1W_FALSE, O1W_FALSE, 1000ULL);

    bss[1].bssid[0] = 0xBBU; bss[1].bssid[5] = 0x02U;
    bss[1].rssi_dbm = -55; bss[1].link_quality = 85U; bss[1].channel = 149U; bss[1].band_id = O1W_BAND_ID_5000;
    bss[1].is_probe_response = O1W_TRUE;
    bss[1].frame_body = bcn2;
    bss[1].frame_body_len = o1w_build_beacon_body(bcn2, sizeof(bcn2), (const O1W_U8 *)"Xiaomi15S_5G", 12U, 149U, O1W_TRUE, O1W_TRUE, 2000ULL);

    o1w_shim_notify_bss_list(&g_env.shim, 0U, bss, 2U);
    o1w_shim_notify_scan_complete(&g_env.shim, 0U, 401U, O1W_NDIS_STATUS_SUCCESS);

    CHECK_EQ(g_env.ind_count, 2U, "BSS_ENTRY_LIST + SCAN_COMPLETE");
    CHECK_EQ(g_env.inds[0].code, O1W_IND_WDI_BSS_ENTRY_LIST, "Ind[0] == BSS_ENTRY_LIST");
    CHECK_EQ(g_env.inds[1].code, O1W_IND_WDI_SCAN_COMPLETE, "Ind[1] == SCAN_COMPLETE");

    o1w_tlv_cursor_init(&c, g_env.inds[0].data + 16U, g_env.inds[0].len - 16U);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_BSS_ENTRY) {
            CHECK(o1w_tlv_find(v, l, O1W_TLV_BSSID, &sv, &svl) && svl == 6U, "BSS has 6B BSSID");
            CHECK(o1w_tlv_find(v, l, O1W_TLV_BSS_ENTRY_SIGNAL_INFO, &sv, &svl) && svl == 8U, "BSS has 8B SignalInfo");
            CHECK(o1w_tlv_find(v, l, O1W_TLV_BSS_ENTRY_CHANNEL_INFO, &sv, &svl) && svl == 8U, "BSS has 8B ChannelInfo");
            bss_found++;
        }
    }
    CHECK(!c.malformed, "BSS_ENTRY_LIST TLV stream well-formed");
    CHECK_EQ(bss_found, 2U, "2 BSS_ENTRY containers decoded");
}

static void suite_6_connect_and_assoc_ordering(void)
{
    O1W_TLV_WRITER w;
    O1W_TLV_MARK m_cp, m_bss;
    O1W_WIRE_CONNECTION_SETTINGS cs;
    O1W_WIRE_SIGNAL_INFO sig = { -52, 88U };
    O1W_WIRE_BSS_CHANNEL_INFO ch = { 149U, O1W_BAND_ID_5000 };
    static const O1W_U8 ap_bssid[6] = { 0xD4U, 0x61U, 0x9DU, 0x10U, 0x20U, 0x30U };
    static const O1W_U8 fake_ie[8] = { 0x00, 0x04, 'T', 'e', 's', 't', 0x30, 0x00 };
    O1W_ASSOC_RESULT_DESC ard;
    const O1W_U8 *v = 0, *sv = 0;
    O1W_U16 vl = 0, svl = 0;

    t_puts("[Suite 6] OID_WDI_TASK_CONNECT -> PeerCreate -> AssocResult -> ConnectComplete -> LinkState\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);
    create_sta_port_helper();

    t_zero(&cs, (uint32_t)sizeof(cs));
    cs.ExcludeUnencrypted = 1U;
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 501U, 0U);
    o1w_tlv_begin_container(&w, O1W_TLV_CONNECT_PARAMETERS, &m_cp);
    o1w_tlv_write_raw(&w, O1W_TLV_CONNECTION_SETTINGS, &cs, (O1W_U32)sizeof(cs));
    o1w_tlv_write_raw(&w, O1W_TLV_SSID, "Xiaomi15S_5G", 12U);
    o1w_tlv_write_u32(&w, O1W_TLV_AUTH_ALGO_LIST, O1W_AUTH_RSNA_PSK);
    o1w_tlv_write_u32(&w, O1W_TLV_UNICAST_CIPHER_ALGO_LIST, O1W_CIPHER_CCMP);
    o1w_tlv_write_u32(&w, O1W_TLV_MULTICAST_CIPHER_ALGO_LIST, O1W_CIPHER_CCMP);
    o1w_tlv_end_container(&w, &m_cp);
    o1w_tlv_begin_container(&w, O1W_TLV_CONNECT_BSS_ENTRY, &m_bss);
    o1w_tlv_write_raw(&w, O1W_TLV_BSSID, ap_bssid, 6U);
    o1w_tlv_write_raw(&w, O1W_TLV_BSS_ENTRY_SIGNAL_INFO, &sig, (O1W_U32)sizeof(sig));
    o1w_tlv_write_raw(&w, O1W_TLV_BSS_ENTRY_CHANNEL_INFO, &ch, (O1W_U32)sizeof(ch));
    o1w_tlv_end_container(&w, &m_bss);

    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_CONNECT, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "TASK_CONNECT M3");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.hw_connect_cnt, 1U, "hw_connect called");
    CHECK_EQ(g_env.last_connect.auth_algo, O1W_AUTH_RSNA_PSK, "Connect Auth == RSNA_PSK");
    CHECK_EQ(g_env.last_connect.bss_count, 1U, "1 Preferred BSS");
    CHECK(t_memeq(g_env.last_connect.bss_list[0].bssid, ap_bssid, 6U), "Preferred BSSID matches");

    /* Hardware reports 802.11 Association success -> triggers exact WDI sequence */
    t_zero(&ard, (uint32_t)sizeof(ard));
    t_copy(ard.bssid, ap_bssid, 6U);
    ard.assoc_status      = O1W_ASSOC_STATUS_SUCCESS;
    ard.auth_algo         = O1W_AUTH_RSNA_PSK;
    ard.ucast_cipher      = O1W_CIPHER_CCMP;
    ard.mcast_data_cipher = O1W_CIPHER_CCMP;
    ard.port_authorized   = O1W_FALSE; /* WPA2-PSK: wlansvc runs 4-way handshake! */
    ard.wmm_qos_enabled   = O1W_TRUE;
    ard.band_id           = O1W_BAND_ID_5000;
    ard.active_phy_type   = O1W_PHY_TYPE_HE;
    ard.assoc_req_body    = fake_ie; ard.assoc_req_len  = 8U;
    ard.assoc_resp_body   = fake_ie; ard.assoc_resp_len = 8U;

    o1w_shim_notify_assoc_complete(&g_env.shim, 0U, 501U, &ard, 1201000U, 1201000U, 90U);

    /* Verify strict 5-step ordering: PeerCreate -> TxRestart -> AssocResult -> ConnectComplete -> LinkState */
    CHECK_EQ(g_env.event_order_cnt, 5U, "Exact 5-step connect sequence");
    CHECK_EQ(g_env.event_order[0], 1U, "Step 1: PeerCreateIndication");
    CHECK_EQ(g_env.event_order[1], 2U, "Step 2: TxSendRestartIndication");
    CHECK_EQ(g_env.event_order[2], 3U, "Step 3: WDI_INDICATION_ASSOCIATION_RESULT");
    CHECK_EQ(g_env.event_order[3], 4U, "Step 4: WDI_INDICATION_CONNECT_COMPLETE");
    CHECK_EQ(g_env.event_order[4], 5U, "Step 5: WDI_INDICATION_LINK_STATE_CHANGE");

    /* Verify mandatory WDI_TLV_PHY_TYPE_LIST (WDI 1.1.4+) inside ASSOCIATION_RESULT,
     * plus binary-proven wdiwifi.sys!0x1400180e9 rule: ASSOC_RESULT uses TransactionId=0 (unsolicited),
     * while CONNECT_COMPLETE uses task TransactionId=501! */
    {
        O1W_WDI_MESSAGE_HEADER ahdr, chdr;
        t_copy(&ahdr, g_env.inds[0].data, 16U);
        t_copy(&chdr, g_env.inds[1].data, 16U);
        CHECK_EQ(ahdr.PortId, 0U, "AssocResult PortId == 0");
        CHECK_EQ(ahdr.TransactionId, O1W_WDI_TRANSACTION_ID_UNSOLICIT, "AssocResult TransactionId == 0 (unsolicited)");
        CHECK_EQ(chdr.PortId, 0U, "ConnectComplete PortId == 0");
        CHECK_EQ(chdr.TransactionId, 501U, "ConnectComplete TransactionId == 501");
    }
    CHECK(o1w_tlv_find(g_env.inds[0].data + 16U, g_env.inds[0].len - 16U, O1W_TLV_ASSOCIATION_RESULT, &v, &vl), "Found AssocResult");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_ASSOCIATION_RESULT_PARAMETERS, &sv, &svl) && svl == 44U, "AssocResultParams == 44B");
    CHECK_EQ(sv[26], 0U, "PortAuthorized == 0 (awaiting 4-way)");
    CHECK(o1w_tlv_find(v, vl, O1W_TLV_PHY_TYPE_LIST, &sv, &svl) && svl == 4U, "Mandatory ActivePhyTypeList present");
    CHECK_EQ(g_env.shim.ports[0].link_state, O1W_LINK_ASSOCIATED, "Port state == ASSOCIATED");
}

static void suite_7_wpa2_wpa3_keys_and_exemptions(void)
{
    O1W_TLV_WRITER w;
    O1W_TLV_MARK m1, m2, m_sae;
    O1W_WIRE_PRIVACY_EXEMPTION pe;
    O1W_WIRE_CIPHER_KEY_TYPE_INFO kt;
    static const O1W_U8 ap_mac[6] = { 0xD4, 0x61, 0x9D, 0x10, 0x20, 0x30 };
    static const O1W_U8 ptk[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
    static const O1W_U8 gtk[16] = { 0xA1,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xB1,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8 };
    static const O1W_U8 rsc[6] = { 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static const O1W_U8 scalar[32] = { 0x55 };

    t_puts("[Suite 7] WPA2-PSK 4-Way Keys (PTK/GTK), Privacy Exemption (0x888E), & WPA3-SAE\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);
    create_sta_port_helper();

    /* 1. Privacy Exemption for EAPOL 0x888E (BE = 0x8E88) */
    pe.EtherType = 0x8E88U;
    pe.ExemptionActionType = O1W_WDI_EXEMPT_ALWAYS;
    pe.ExemptionPacketType = 3U; /* BOTH */
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 601U, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_PRIVACY_EXEMPTION_ENTRY, &pe, (O1W_U32)sizeof(pe));
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_SET_PRIVACY_EXEMPTION_LIST, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "SET_PRIVACY_EXEMPTION");
    CHECK_EQ(g_env.shim.ports[0].exemptions.count, 1U, "1 exemption stored");

    /* 2. Multi-container SET_ADD_CIPHER_KEYS: PTK + GTK */
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 602U, 0U);
    /* PTK */
    kt.CipherAlgorithm = O1W_CIPHER_CCMP; kt.Direction = O1W_KEY_DIR_BOTH; kt.Static = 0U; kt.KeyType = O1W_KEY_TYPE_PAIRWISE;
    o1w_tlv_begin_container(&w, O1W_TLV_SET_CIPHER_KEY_INFO, &m1);
    o1w_tlv_write_raw(&w, O1W_TLV_PEER_MAC_ADDRESS, ap_mac, 6U);
    o1w_tlv_write_u32(&w, O1W_TLV_CIPHER_KEY_ID, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_CIPHER_KEY_TYPE_INFO, &kt, (O1W_U32)sizeof(kt));
    o1w_tlv_write_raw(&w, O1W_TLV_CIPHER_KEY_RSC, rsc, 6U);
    o1w_tlv_write_raw(&w, O1W_TLV_CIPHER_KEY_CCMP_KEY, ptk, 16U);
    o1w_tlv_end_container(&w, &m1);
    /* GTK */
    kt.CipherAlgorithm = O1W_CIPHER_CCMP; kt.Direction = O1W_KEY_DIR_INBOUND; kt.Static = 0U; kt.KeyType = O1W_KEY_TYPE_GROUP;
    o1w_tlv_begin_container(&w, O1W_TLV_SET_CIPHER_KEY_INFO, &m2);
    o1w_tlv_write_u32(&w, O1W_TLV_CIPHER_KEY_ID, 1U);
    o1w_tlv_write_raw(&w, O1W_TLV_CIPHER_KEY_TYPE_INFO, &kt, (O1W_U32)sizeof(kt));
    o1w_tlv_write_raw(&w, O1W_TLV_CIPHER_KEY_CCMP_KEY, gtk, 16U);
    o1w_tlv_end_container(&w, &m2);

    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_SET_ADD_CIPHER_KEYS, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "SET_ADD_CIPHER_KEYS");
    CHECK_EQ(g_env.hw_set_key_cnt, 2U, "hw_set_key called for PTK + GTK");
    CHECK_EQ(g_env.last_keys[0].key_type, O1W_KEY_TYPE_PAIRWISE, "Key[0] == PAIRWISE");
    CHECK(t_memeq(g_env.last_keys[0].key_bytes, ptk, 16U), "PTK bytes exact");
    CHECK_EQ(g_env.last_keys[1].key_type, O1W_KEY_TYPE_GROUP, "Key[1] == GROUP");
    CHECK_EQ(g_env.last_keys[1].key_id, 1U, "GTK KeyId == 1");
    CHECK(t_memeq(g_env.last_keys[1].key_bytes, gtk, 16U), "GTK bytes exact");
    CHECK_EQ(g_env.shim.ports[0].link_state, O1W_LINK_AUTHORIZED, "Port transitioned to AUTHORIZED");

    /* 3. WPA3-SAE Commit Request */
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 603U, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_BSSID, ap_mac, 6U);
    o1w_tlv_write_u32(&w, O1W_TLV_SAE_REQUEST_TYPE, 0U); /* COMMIT_REQUEST */
    o1w_tlv_begin_container(&w, O1W_TLV_SAE_COMMIT_REQUEST, &m_sae);
    o1w_tlv_write_u16(&w, O1W_TLV_SAE_FINITE_CYCLIC_GROUP, 19U); /* NIST P-256 */
    o1w_tlv_write_raw(&w, O1W_TLV_SAE_SCALAR, scalar, 32U);
    o1w_tlv_write_raw(&w, O1W_TLV_SAE_ELEMENT, scalar, 32U);
    o1w_tlv_end_container(&w, &m_sae);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_SET_SAE_AUTH_PARAMS, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "SET_SAE_AUTH_PARAMS");
    CHECK_EQ(g_env.hw_sae_cnt, 1U, "hw_set_sae_params called");
    CHECK_EQ(g_env.last_sae.group_id, 19U, "SAE Group == 19 (P-256)");
    CHECK_EQ(g_env.last_sae.scalar_len, 32U, "SAE Scalar == 32B");
}

static void suite_8_native_8023_tal_datapath(void)
{
    O1W_NET_BUFFER_LIST nbl_eapol, nbl_ip, nbl_rx;
    O1W_WDI_FRAME_METADATA fm_eapol, fm_ip;
    O1W_WDI_TXRX_TARGET_CONFIGURATION tcfg;
    O1W_TAL_TXRX_PARAMETERS tparams;
    O1W_NDIS_STATUS st;

    t_puts("[Suite 8] Native 802.3 Pull-Model TX/RX TAL Datapath (NBL+0x60)\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);
    create_sta_port_helper();

    CHECK_EQ(g_env.tal_handlers.Header.Type, 0xC1U, "DATA_HANDLERS Type == 0xC1");
    CHECK_EQ(g_env.tal_handlers.Header.Revision, 2U, "DATA_HANDLERS Rev == 2");
    CHECK_EQ(g_env.tal_handlers.Header.Size, 204U, "DATA_HANDLERS Size == 204");

    t_zero(&tcfg, (uint32_t)sizeof(tcfg));
    t_zero(&tparams, (uint32_t)sizeof(tparams));
    CHECK_EQ(g_env.tal_handlers.TalTxRxStartHandler(g_env.tal_ctx, &tcfg, &tparams), O1W_NDIS_STATUS_SUCCESS, "TalTxRxStart");
    CHECK(tparams.MaxOutstandingTransfers >= 64U, "MaxOutstandingTransfers >= 64");

    /* TX: Chain of 2 pure-802.3 NBLs (EAPOL exempt + IPv4 encrypted) */
    t_zero(&nbl_eapol, (uint32_t)sizeof(nbl_eapol));
    t_zero(&nbl_ip, (uint32_t)sizeof(nbl_ip));
    t_zero(&fm_eapol, (uint32_t)sizeof(fm_eapol));
    t_zero(&fm_ip, (uint32_t)sizeof(fm_ip));

    fm_eapol.pNBL = &nbl_eapol;
    fm_eapol.FrameID = 10U;
    fm_eapol.u.txMetaData.Ethertype = 0x888EU;
    fm_eapol.u.txMetaData.ExemptionAction = O1W_WDI_EXEMPT_ALWAYS;
    fm_eapol.u.txMetaData.bTxCompleteRequired = O1W_TRUE;
    o1w_nbl_set_meta(&nbl_eapol, &fm_eapol);

    fm_ip.pNBL = &nbl_ip;
    fm_ip.FrameID = 11U;
    fm_ip.u.txMetaData.Ethertype = 0x0800U;
    fm_ip.u.txMetaData.ExemptionAction = O1W_WDI_EXEMPT_NO_EXEMPTION;
    fm_ip.u.txMetaData.bTxCompleteRequired = O1W_FALSE;
    o1w_nbl_set_meta(&nbl_ip, &fm_ip);

    nbl_eapol.Next = &nbl_ip;
    g_env.mock_tx_dequeue_head = &nbl_eapol;

    g_env.tal_handlers.TxDataSendHandler(g_env.tal_ctx, 0U, 1U, 0U, 2U, 0U, O1W_FALSE);
    CHECK_EQ(g_env.hw_tx_cnt, 2U, "2 802.3 frames transmitted");
    CHECK_EQ(g_env.hw_tx_exempt_cnt, 1U, "Only EAPOL frame exempt (plaintext)");
    CHECK_EQ(g_env.tx_transfer_comp_cnt, 2U, "2 TxTransferCompleteIndications");
    CHECK_EQ(g_env.tx_send_comp_cnt, 1U, "1 TxSendCompleteIndication (fast-path)");

    /* RX: Push an 802.3 NBL from MT6639 RXD HDR_T=1 -> WdiWiFi pulls & returns */
    t_zero(&nbl_rx, (uint32_t)sizeof(nbl_rx));
    st = o1w_shim_rx_deliver_nbl(&g_env.shim, 1U, 0U, &nbl_rx, -52);
    CHECK_EQ(st, O1W_NDIS_STATUS_SUCCESS, "rx_deliver_nbl SUCCESS");
    CHECK_EQ(g_env.rx_inorder_cnt, 1U, "RxInorderDataIndication fired");
    CHECK_EQ(g_env.last_rx_pulled_rssi, (O1W_U8)(-52 & 0xFF), "RxPpduRssi == -52 dBm (0xCC)");
    CHECK_EQ(g_env.meta_alloc_cnt, 1U, "AllocateWiFiFrameMetaData == 1");
    CHECK_EQ(g_env.meta_free_cnt, 1U, "FreeWiFiFrameMetaData == 1 (0 leak)");
    CHECK_EQ(g_env.rx_returned_nbl_cnt, 1U, "hw_rx_return_nbl == 1");
    CHECK(o1w_nbl_get_meta(&nbl_rx) == (O1W_WDI_FRAME_METADATA *)0, "NBL+0x60 cleared on return");

    /* RX Flush: TalTxRxResetPort MUST NOT call RxFlushConfirm; RxFlushHandler MUST call RxFlushConfirm! */
    g_env.tal_handlers.TalTxRxResetPortHandler(g_env.tal_ctx, 0U);
    CHECK_EQ(g_env.rx_flush_confirm_cnt, 0U, "TalTxRxResetPort does not spuriously call RxFlushConfirm");
    g_env.tal_handlers.RxFlushHandler(g_env.tal_ctx, 0U);
    CHECK_EQ(g_env.rx_flush_confirm_cnt, 1U, "RxFlushHandler invokes RxFlushConfirm");
}

static void suite_9_disconnect_radio_power_stats_abort(void)
{
    O1W_TLV_WRITER w;
    O1W_WIRE_DISCONNECT_PARAMS dp;
    O1W_WIRE_CANCEL_PARAMS cp;
    O1W_ASSOC_RESULT_DESC ard;
    static const O1W_U8 ap_mac[6] = { 0xD4, 0x61, 0x9D, 0x10, 0x20, 0x30 };
    O1W_U32 written = 0, needed = 0;
    const O1W_U8 *v = 0;
    O1W_U16 vl = 0;

    t_puts("[Suite 9] Disconnect, Unsolicited Disassoc, Radio Off, Power, Stats & Abort\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);
    create_sta_port_helper();

    /* Establish peer first */
    t_zero(&ard, (uint32_t)sizeof(ard));
    t_copy(ard.bssid, ap_mac, 6U);
    ard.assoc_status = O1W_ASSOC_STATUS_SUCCESS;
    ard.auth_algo = O1W_AUTH_OPEN;
    ard.active_phy_type = O1W_PHY_TYPE_VHT;
    o1w_shim_notify_assoc_complete(&g_env.shim, 0U, 700U, &ard, 866000U, 866000U, 80U);
    CHECK(g_env.shim.ports[0].peer_created, "Peer active");

    /* 1. TASK_DISCONNECT -> pauses TX + PeerDelete + DISCONNECT_COMPLETE */
    g_env.ind_count = 0U;
    t_copy(dp.MacAddress, ap_mac, 6U);
    dp.Disassociation80211Reason = 3U;
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 701U, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_DISCONNECT_PARAMETERS, &dp, (O1W_U32)sizeof(dp));
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_DISCONNECT, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "TASK_DISCONNECT M3");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.tx_pause_cnt, 1U, "TxSendPauseIndication called");
    CHECK_EQ(g_env.peer_delete_cnt, 1U, "PeerDeleteIndication called");
    CHECK_EQ(g_env.inds[0].code, O1W_IND_WDI_DISCONNECT_COMPLETE, "DISCONNECT_COMPLETE sent");

    /* 2. Unsolicited disassociation */
    g_env.ind_count = 0U;
    o1w_shim_notify_unsolicited_disassoc(&g_env.shim, 0U, ap_mac, O1W_ASSOC_STATUS_PEER_DEAUTHENTICATED);
    CHECK_EQ(g_env.inds[0].code, O1W_IND_WDI_DISASSOCIATION, "WDI_INDICATION_DISASSOCIATION sent");
    CHECK(o1w_tlv_find(g_env.inds[0].data + 16U, g_env.inds[0].len - 16U, O1W_TLV_DISASSOCIATION_INDICATION_PARAMS, &v, &vl) && vl == 10U, "DisassocParams == 10B");

    /* 3. Radio Off -> rejects Scan */
    g_env.ind_count = 0U;
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 702U, 0U);
    o1w_tlv_write_u8(&w, O1W_TLV_RADIO_STATE_PARAMETERS, 0U);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_SET_RADIO_STATE, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "SET_RADIO_STATE M3");
    o1w_shim_run_pending_task(&g_env.shim);
    CHECK_EQ(g_env.ind_count, 2U, "SET_RADIO_STATE_COMPLETE + RADIO_STATUS");
    CHECK(!g_env.shim.sw_radio_on, "sw_radio_on == FALSE");

    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 703U, 0U);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_SCAN, 16U, 64U, 0, 0), O1W_NDIS_STATUS_ADAPTER_NOT_READY, "Scan blocked when radio off");

    /* 4. Power State D3, Packet Filter, Multicast, Statistics */
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 704U, 0U);
    o1w_tlv_write_u32(&w, O1W_TLV_POWER_STATE, 4U); /* D3 */
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_SET_POWER_STATE, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "SET_POWER_STATE D3");
    CHECK_EQ(g_env.hw_power_val, 4U, "hw_power_val == D3");

    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 705U, 0U);
    o1w_tlv_write_u32(&w, O1W_TLV_PACKET_FILTER_PARAMETERS, 0x0BU);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_SET_RECEIVE_PACKET_FILTER, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "SET_PACKET_FILTER");
    CHECK_EQ(g_env.hw_filter_val, 0x0BU, "hw_filter_val == 0x0B");

    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, 0U, 0U, 706U, 0U);
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_GET_STATISTICS, 16U, sizeof(g_oid_buf), &written, &needed), O1W_NDIS_STATUS_SUCCESS, "GET_STATISTICS");
    CHECK(o1w_tlv_find(g_oid_buf + 16U, written - 16U, O1W_TLV_MAC_STATISTICS, &v, &vl) && vl == 110U, "MAC_STATS == 110B");
    CHECK(o1w_tlv_find(g_oid_buf + 16U, written - 16U, O1W_TLV_PHY_STATISTICS, &v, &vl) && vl == 148U, "PHY_STATS == 148B");

    /* 5. ABORT_TASK cancels matching pending task */
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 707U, 0U);
    (void)send_wdi_oid(O1W_OID_WDI_TASK_OPEN, 16U, 64U, 0, 0);
    CHECK(g_env.shim.pending_task.active, "Pending task armed");
    cp.OriginalTaskOID = O1W_OID_WDI_TASK_OPEN;
    cp.OriginalTransactionId = 707U;
    cp.OriginalPortId = O1W_WDI_PORT_ID_ADAPTER;
    o1w_tlv_writer_init(&w, g_oid_buf, sizeof(g_oid_buf));
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 708U, 0U);
    o1w_tlv_write_raw(&w, O1W_TLV_CANCEL_PARAMETERS, &cp, (O1W_U32)sizeof(cp));
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_ABORT_TASK, w.pos, 64U, 0, 0), O1W_NDIS_STATUS_SUCCESS, "ABORT_TASK");
    CHECK(!g_env.shim.pending_task.active, "Pending task cancelled by ABORT_TASK");
}

static void suite_10_negative_and_bounds_fuzzing(void)
{
    O1W_TLV_CURSOR c;
    O1W_TLV_WRITER w;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = 0;
    static const O1W_U8 trunc3[3] = { 0x02, 0x00, 0x06 };
    static const O1W_U8 oob_len[6] = { 0x02, 0x00, 0xFF, 0xFF, 0xAA, 0xBB };
    O1W_PARSED_CREATE_PORT cp;
    O1W_PARSED_ADD_KEYS ak;
    O1W_PARSED_PRIVACY_EXEMPT pe;

    t_puts("[Suite 10] Negative, Malformed TLV, Canary Overflow & Unknown OID Fuzzing\r\n");
    reset_mock_env(O1W_WDI_VERSION_1_1_12);

    /* 1. Truncated 3-byte TLV header */
    o1w_tlv_cursor_init(&c, trunc3, 3U);
    CHECK(!o1w_tlv_next(&c, &t, &v, &l), "3-byte truncated TLV rejected");
    CHECK(c.malformed, "malformed flag set on 3-byte TLV");

    /* 2. Oversized length 0xFFFF in 6-byte buffer */
    o1w_tlv_cursor_init(&c, oob_len, 6U);
    CHECK(!o1w_tlv_next(&c, &t, &v, &l), "0xFFFF length TLV rejected");
    CHECK(c.malformed, "malformed flag set on OOB length");

    /* 3. Writer overflow canary protection */
    t_zero(g_tmp_buf, 64U);
    g_tmp_buf[16] = 0x5AU; g_tmp_buf[17] = 0xA5U;
    o1w_tlv_writer_init(&w, g_tmp_buf, 16U);
    CHECK(!o1w_tlv_write_raw(&w, 0x0002U, "0123456789ABCDEF0123", 20U), "Overflow detected");
    CHECK(w.overflow, "writer overflow flag set");
    CHECK_EQ(w.pos, 24U, "exact required size tracked (24B)");
    CHECK_EQ(g_tmp_buf[16], 0x5AU, "Canary byte 16 untouched");
    CHECK_EQ(g_tmp_buf[17], 0xA5U, "Canary byte 17 untouched");

    /* 4. Wrong TLV payload lengths */
    o1w_tlv_writer_init(&w, g_tmp_buf, 64U);
    o1w_tlv_write_raw(&w, O1W_TLV_CREATE_PORT_PARAMETERS, "12345", 5U); /* expects 6B */
    CHECK_EQ(o1w_tlv_decode_create_port(g_tmp_buf, w.pos, &cp), O1W_NDIS_STATUS_INVALID_DATA, "5B CreatePort rejected");

    o1w_tlv_writer_init(&w, g_tmp_buf, 64U);
    o1w_tlv_write_raw(&w, O1W_TLV_PRIVACY_EXEMPTION_ENTRY, "123456789", 9U); /* expects 10B */
    CHECK_EQ(o1w_tlv_decode_privacy_exemptions(g_tmp_buf, w.pos, &pe), O1W_NDIS_STATUS_INVALID_DATA, "9B PrivacyExempt rejected");

    /* Key info missing CipherKeyTypeInfo -> INVALID_DATA */
    o1w_tlv_writer_init(&w, g_tmp_buf, 64U);
    {
        O1W_TLV_MARK m;
        o1w_tlv_begin_container(&w, O1W_TLV_SET_CIPHER_KEY_INFO, &m);
        o1w_tlv_write_u32(&w, O1W_TLV_CIPHER_KEY_ID, 0U);
        o1w_tlv_end_container(&w, &m);
    }
    CHECK_EQ(o1w_tlv_decode_add_cipher_keys(g_tmp_buf, w.pos, &ak), O1W_NDIS_STATUS_INVALID_DATA, "Key without TypeInfo rejected");

    /* 5. Unknown OID -> NOT_SUPPORTED */
    o1w_tlv_writer_init(&w, g_oid_buf, 64U);
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, 0U, 999U, 0U);
    CHECK_EQ(send_wdi_oid(0xE440FFFFU, 16U, 64U, 0, 0), O1W_NDIS_STATUS_NOT_SUPPORTED, "Unknown WDI OID -> NOT_SUPPORTED");

    /* 6. Short OID buffer (< 16B) -> BUFFER_TOO_SHORT */
    CHECK_EQ(send_wdi_oid(O1W_OID_WDI_TASK_OPEN, 8U, 8U, 0, 0), O1W_NDIS_STATUS_BUFFER_TOO_SHORT, "Short OID buf rejected");

    /* 7. Beacon RSN IE group cipher propagation (TKIP=0x02 vs CCMP=0x04) */
    {
        O1W_U8 bcn_tkip[160], bcn_ccmp[160];
        static const O1W_U8 test_ssid[6] = { 'H','O','M','E','A','P' };
        O1W_U32 lt = o1w_build_beacon_body_ex(bcn_tkip, sizeof(bcn_tkip), test_ssid, 6U, 6U, O1W_TRUE, O1W_FALSE, 2U, 0ULL);
        O1W_U32 lc = o1w_build_beacon_body_ex(bcn_ccmp, sizeof(bcn_ccmp), test_ssid, 6U, 6U, O1W_TRUE, O1W_FALSE, 4U, 0ULL);
        CHECK(lt >= 55U && lc == lt, "Beacon body lengths match");
        /* RSN IE starts at offset lt - 22; byte +7 is Group Cipher Suite Type */
        CHECK_EQ(bcn_tkip[lt - 22U], 0x30U, "TKIP beacon has RSN IE");
        CHECK_EQ(bcn_tkip[lt - 22U + 7U], 0x02U, "TKIP group cipher byte == 0x02");
        CHECK_EQ(bcn_ccmp[lc - 22U], 0x30U, "CCMP beacon has RSN IE");
        CHECK_EQ(bcn_ccmp[lc - 22U + 7U], 0x04U, "CCMP group cipher byte == 0x04");
    }
}

void mainCRTStartup(void)
{
    g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);
    t_puts("=== XRING O1 MT6639 WDI 1.1.12 Lower Edge Host Unit Tests (x64, 0 WSL) ===\r\n");

    suite_1_abi_layout();
    suite_2_registration_lifecycle();
    suite_3_adapter_capabilities();
    suite_4_open_port_reset_lifecycle();
    suite_5_scan_and_bss_list();
    suite_6_connect_and_assoc_ordering();
    suite_7_wpa2_wpa3_keys_and_exemptions();
    suite_8_native_8023_tal_datapath();
    suite_9_disconnect_radio_power_stats_abort();
    suite_10_negative_and_bounds_fuzzing();

    t_puts("=== SUMMARY: checks="); t_putu(g_checks);
    t_puts(" failures="); t_putu(g_fails);
    t_puts(g_fails == 0 ? " [ALL 10/10 SUITES PASS] ===\r\n" : " [FAILED] ===\r\n");
    ExitProcess(g_fails == 0 ? 0U : 1U);
}
