/*
 * o1wifi_wdi_shim.c — Modular WDI 1.1.12 Lower Edge Adapter Layer Implementation
 *
 * Pure C11 freestanding, 0-SIMD, 0-CRT, 0-WDF, 0-heap-alloc.
 */

#include "o1wifi_wdi_shim.h"

/* =========================================================================
 * Freestanding Helpers
 * ========================================================================= */

static void shim_zero(void *dst, O1W_U32 n)
{
    O1W_U8 *p = (O1W_U8 *)dst;
    O1W_U32 i;
    for (i = 0; i < n; i++) {
        p[i] = 0;
    }
}

static void shim_copy(void *dst, const void *src, O1W_U32 n)
{
    O1W_U8 *d = (O1W_U8 *)dst;
    const O1W_U8 *s = (const O1W_U8 *)src;
    O1W_U32 i;
    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

static O1W_U32 shim_rd32(const O1W_U8 *p)
{
    return (O1W_U32)p[0] | ((O1W_U32)p[1] << 8) | ((O1W_U32)p[2] << 16) | ((O1W_U32)p[3] << 24);
}

static void shim_log(O1W_SHIM *s, const char *msg)
{
    if (s && s->hw_ops && s->hw_ops->hw_log) {
        s->hw_ops->hw_log(s->hw_ctx, msg);
    }
}

static O1W_U64 shim_rxq_lock(O1W_SHIM *s)
{
    if (s && s->hw_ops && s->hw_ops->hw_rxq_lock) {
        return s->hw_ops->hw_rxq_lock(s->hw_ctx);
    }
    return 0ULL;
}

static void shim_rxq_unlock(O1W_SHIM *s, O1W_U64 tok)
{
    if (s && s->hw_ops && s->hw_ops->hw_rxq_unlock) {
        s->hw_ops->hw_rxq_unlock(s->hw_ctx, tok);
    }
}

static void shim_indicate(O1W_SHIM *s, O1W_NDIS_STATUS code, const void *buf, O1W_U32 len)
{
    if (!s || !buf || len < sizeof(O1W_WDI_MESSAGE_HEADER)) {
        return;
    }
    s->stat_indications_sent++;
    if (s->hw_ops && s->hw_ops->hw_indicate_status) {
        s->hw_ops->hw_indicate_status(s->hw_ctx, code, buf, len);
    }
}

static O1W_PORT_STATE *find_port(O1W_SHIM *s, O1W_WDI_PORT_ID port_id)
{
    O1W_U32 i;
    if (!s) {
        return (O1W_PORT_STATE *)0;
    }
    for (i = 0; i < O1W_MAX_PORTS; i++) {
        if (s->ports[i].active && s->ports[i].port_id == port_id) {
            return &s->ports[i];
        }
    }
    return (O1W_PORT_STATE *)0;
}

static O1W_PORT_STATE *alloc_port(O1W_SHIM *s)
{
    O1W_U32 i;
    for (i = 0; i < O1W_MAX_PORTS; i++) {
        if (!s->ports[i].active) {
            shim_zero(&s->ports[i], (O1W_U32)sizeof(s->ports[i]));
            s->ports[i].active = O1W_TRUE;
            s->ports[i].port_id = (O1W_WDI_PORT_ID)i;
            s->ports[i].active_peer_id = O1W_WDI_PEER_ANY;
            return &s->ports[i];
        }
    }
    return (O1W_PORT_STATE *)0;
}

static void teardown_peer(O1W_SHIM *s, O1W_PORT_STATE *port)
{
    if (!s || !port || !port->peer_created) {
        return;
    }
    if (s->datapath_ready) {
        if (s->data_api.TxSendPauseIndication) {
            s->data_api.TxSendPauseIndication(
                s->ndis_datapath_handle, port->port_id, port->active_peer_id,
                0xFFFFFFFFU, O1W_WDI_TX_PAUSE_REASON_PEER_CREATE);
        }
        if (s->data_api.PeerDeleteIndication) {
            O1W_NDIS_STATUS st = O1W_NDIS_STATUS_SUCCESS;
            s->data_api.PeerDeleteIndication(
                s->ndis_datapath_handle, port->port_id, port->active_peer_id, &st);
        }
    }
    port->peer_created = O1W_FALSE;
    port->active_peer_id = O1W_WDI_PEER_ANY;
    port->link_state = O1W_LINK_DISCONNECTED;
    shim_zero(port->connected_bssid, 6U);
}

/* =========================================================================
 * 1. Initialization & Driver Characteristics Helpers
 * ========================================================================= */

void o1w_shim_init(O1W_SHIM *shim, const O1W_CAPABILITIES_CFG *caps,
                   const O1W_HW_OPS *hw_ops, void *hw_ctx)
{
    if (!shim) {
        return;
    }
    shim_zero(shim, (O1W_U32)sizeof(*shim));
    shim->state = O1W_STATE_UNINITIALIZED;
    shim->peer_wdi_version = O1W_WDI_VERSION_1_1_12;
    shim->hw_ops = hw_ops;
    shim->hw_ctx = hw_ctx;
    shim->hw_radio_on = O1W_TRUE;
    shim->sw_radio_on = O1W_TRUE;
    shim->power_state = 1U; /* NdisDeviceStateD0 */
    if (caps) {
        shim->caps = *caps;
        shim->hw_radio_on = caps->hw_radio_on;
        shim->sw_radio_on = caps->sw_radio_on;
        if (caps->peer_wdi_version) {
            shim->peer_wdi_version = caps->peer_wdi_version;
        }
    }
}

void o1w_shim_fill_driver_characteristics(
    O1W_NDIS_MINIPORT_DRIVER_CHARACTERISTICS *mdrv,
    void *unload_fn, void *oid_req_fn, void *cancel_oid_fn,
    void *direct_oid_fn, void *cancel_direct_oid_fn,
    void *pnp_event_fn, void *shutdown_fn)
{
    if (!mdrv) {
        return;
    }
    shim_zero(mdrv, (O1W_U32)sizeof(*mdrv));
    mdrv->Header.Type     = O1W_NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    mdrv->Header.Revision = 2U;
    mdrv->Header.Size     = (O1W_U16)O1W_NDIS_SIZEOF_MINIPORT_DRIVER_CHARS_REV2;
    /* Verified in wdiwifi.sys!0x140012c70: MUST be NDIS >= 6.50 */
    mdrv->MajorNdisVersion             = 6U;
    mdrv->MinorNdisVersion             = 50U;
    mdrv->MajorDriverVersion           = 1U;
    mdrv->MinorDriverVersion           = 1U;
    mdrv->Flags                        = 0U;
    mdrv->UnloadHandler                = unload_fn;
    mdrv->OidRequestHandler            = oid_req_fn;
    mdrv->CancelOidRequestHandler      = cancel_oid_fn;
    mdrv->DirectOidRequestHandler      = direct_oid_fn;
    mdrv->CancelDirectOidRequestHandler = cancel_direct_oid_fn;
    mdrv->DevicePnPEventNotifyHandler  = pnp_event_fn;
    mdrv->ShutdownHandlerEx            = shutdown_fn;
}

void o1w_shim_fill_wdi_characteristics(
    O1W_NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS *wdi,
    O1W_FN_WDI_ALLOCATE_ADAPTER alloc_fn, O1W_FN_WDI_FREE_ADAPTER free_fn,
    O1W_FN_WDI_OPEN_ADAPTER open_fn, O1W_FN_WDI_CLOSE_ADAPTER close_fn,
    O1W_FN_WDI_START_OP start_fn, O1W_FN_WDI_STOP_OP stop_fn,
    O1W_FN_WDI_POST_PAUSE pause_fn, O1W_FN_WDI_POST_RESTART restart_fn,
    O1W_FN_WDI_HANG_DIAGNOSE hang_fn,
    O1W_FN_WDI_TAL_TXRX_INIT tal_init_fn, O1W_FN_WDI_TAL_TXRX_DEINIT tal_deinit_fn)
{
    if (!wdi) {
        return;
    }
    shim_zero(wdi, (O1W_U32)sizeof(*wdi));
    wdi->Header.Type                = O1W_NDIS_OBJECT_TYPE_MINIPORT_WDI_CHARACTERISTICS;
    wdi->Header.Revision            = 1U;
    wdi->Header.Size                = (O1W_U16)sizeof(*wdi); /* 112 */
    wdi->WdiVersion                 = O1W_WDI_VERSION_1_1_12;
    wdi->AllocateAdapterHandler     = alloc_fn;
    wdi->FreeAdapterHandler         = free_fn;
    wdi->OpenAdapterHandler         = open_fn;
    wdi->CloseAdapterHandler        = close_fn;
    wdi->StartOperationHandler      = start_fn;
    wdi->StopOperationHandler       = stop_fn;
    wdi->PostPauseHandler           = pause_fn;
    wdi->PostRestartHandler         = restart_fn;
    wdi->HangDiagnoseHandler        = hang_fn;
    wdi->TalTxRxInitializeHandler   = tal_init_fn;
    wdi->TalTxRxDeinitializeHandler = tal_deinit_fn;
}

/* =========================================================================
 * 2. Control-Path Adapter Lifecycle
 * ========================================================================= */

O1W_NDIS_STATUS o1w_shim_allocate_adapter(
    O1W_SHIM *shim, O1W_HANDLE ndis_adapter_handle,
    const O1W_NDIS_WDI_INIT_PARAMETERS *wdi_init_params,
    O1W_NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES *reg_attrs)
{
    if (!shim || !wdi_init_params || !reg_attrs) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    shim->ndis_adapter_handle = ndis_adapter_handle;
    shim->init_params = *wdi_init_params;
    if (wdi_init_params->WdiVersion >= O1W_WDI_VERSION_1_0 &&
        wdi_init_params->WdiVersion < O1W_WDI_VERSION_1_1_12) {
        shim->peer_wdi_version = wdi_init_params->WdiVersion;
    } else {
        shim->peer_wdi_version = O1W_WDI_VERSION_1_1_12;
    }
    shim->caps.peer_wdi_version = shim->peer_wdi_version;

    reg_attrs->Header.Type               = O1W_NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REG_ATTRS;
    reg_attrs->Header.Revision           = 1U;
    reg_attrs->Header.Size               = (O1W_U16)sizeof(*reg_attrs);
    reg_attrs->MiniportAdapterContext    = (O1W_HANDLE)shim;
    reg_attrs->AttributeFlags            = O1W_NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE
                                         | O1W_NDIS_MINIPORT_ATTRIBUTES_SURPRISE_REMOVE_OK
                                         | O1W_NDIS_MINIPORT_ATTRIBUTES_NO_HALT_ON_SUSPEND
                                         | O1W_NDIS_MINIPORT_ATTRIBUTES_NO_PAUSE_ON_SUSPEND;
    reg_attrs->CheckForHangTimeInSeconds = 0U;
    reg_attrs->InterfaceType             = 15U; /* PNPBus (matches ACPI\XRNG6639) */

    shim->state = O1W_STATE_ALLOCATED;
    shim_log(shim, "wdi: AllocateAdapter OK");
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_shim_open_adapter(O1W_SHIM *shim)
{
    if (!shim) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    shim->state = O1W_STATE_OPENED;
    shim_log(shim, "wdi: OpenAdapter -> Complete");
    if (shim->init_params.OpenAdapterCompleteHandler) {
        shim->init_params.OpenAdapterCompleteHandler(shim->ndis_adapter_handle, O1W_NDIS_STATUS_SUCCESS);
    }
    shim_log(shim, "wdi: OpenAdapterComplete done");
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_shim_start_operation(O1W_SHIM *shim)
{
    if (!shim) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    shim->state = O1W_STATE_STARTED;
    shim_log(shim, "wdi: StartOperation OK");
    return O1W_NDIS_STATUS_SUCCESS;
}

void o1w_shim_stop_operation(O1W_SHIM *shim)
{
    O1W_U32 i;
    if (!shim) {
        return;
    }
    for (i = 0; i < O1W_MAX_PORTS; i++) {
        if (shim->ports[i].active) {
            teardown_peer(shim, &shim->ports[i]);
        }
    }
    shim->state = O1W_STATE_OPENED;
    shim_log(shim, "wdi: StopOperation");
}

O1W_NDIS_STATUS o1w_shim_close_adapter(O1W_SHIM *shim)
{
    if (!shim) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    if (shim->hw_ops && shim->hw_ops->hw_close) {
        shim->hw_ops->hw_close(shim->hw_ctx);
    }
    shim->state = O1W_STATE_CLOSED;
    shim_log(shim, "wdi: CloseAdapter -> Complete");
    if (shim->init_params.CloseAdapterCompleteHandler) {
        shim->init_params.CloseAdapterCompleteHandler(shim->ndis_adapter_handle, O1W_NDIS_STATUS_SUCCESS);
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

void o1w_shim_free_adapter(O1W_SHIM *shim)
{
    if (!shim) {
        return;
    }
    shim->state = O1W_STATE_UNINITIALIZED;
    shim_log(shim, "wdi: FreeAdapter");
}

O1W_NDIS_STATUS o1w_shim_post_pause(O1W_SHIM *shim)
{
    if (!shim) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    shim->state = O1W_STATE_PAUSED;
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_shim_post_restart(O1W_SHIM *shim)
{
    if (!shim) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    shim->state = O1W_STATE_STARTED;
    return O1W_NDIS_STATUS_SUCCESS;
}

/* =========================================================================
 * 3. WDI 1.1.12 OID Dispatcher (M1 -> M3; defers M4 via pending_task)
 * ========================================================================= */

static void write_m3_header(O1W_U8 *buf, const O1W_WDI_MESSAGE_HEADER *req_hdr, O1W_NDIS_STATUS st)
{
    O1W_TLV_WRITER w;
    o1w_tlv_writer_init(&w, buf, 16U);
    o1w_tlv_write_msg_hdr(&w, req_hdr->PortId, st, req_hdr->TransactionId, req_hdr->IhvSpecificId);
}

O1W_NDIS_STATUS o1w_shim_handle_oid(O1W_SHIM *shim, O1W_NDIS_OID_REQUEST *req)
{
    O1W_NDIS_OID oid;
    O1W_U8 *buf;
    O1W_U32 in_len, out_len;
    O1W_WDI_MESSAGE_HEADER req_hdr;
    const O1W_U8 *tlv_in;
    O1W_U32 tlv_in_len;
    O1W_U32 bytes_written = 0U;
    O1W_U32 bytes_needed = 0U;
    O1W_NDIS_STATUS st = O1W_NDIS_STATUS_SUCCESS;

    if (!shim || !req) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }

    /* Extract OID, buffer, and lengths for Method (standard WDI) or Query/Set */
    if (req->RequestType == O1W_NdisRequestMethod) {
        oid     = req->DATA.METHOD_INFORMATION.Oid;
        buf     = (O1W_U8 *)req->DATA.METHOD_INFORMATION.InformationBuffer;
        in_len  = req->DATA.METHOD_INFORMATION.InputBufferLength;
        out_len = req->DATA.METHOD_INFORMATION.OutputBufferLength;
        req->DATA.METHOD_INFORMATION.BytesWritten = 0U;
        req->DATA.METHOD_INFORMATION.BytesRead    = 0U;
        req->DATA.METHOD_INFORMATION.BytesNeeded  = 0U;
    } else if (req->RequestType == O1W_NdisRequestQueryInformation) {
        oid     = req->DATA.QUERY_INFORMATION.Oid;
        buf     = (O1W_U8 *)req->DATA.QUERY_INFORMATION.InformationBuffer;
        in_len  = req->DATA.QUERY_INFORMATION.InformationBufferLength;
        out_len = in_len;
        req->DATA.QUERY_INFORMATION.BytesWritten = 0U;
        req->DATA.QUERY_INFORMATION.BytesNeeded  = 0U;
    } else if (req->RequestType == O1W_NdisRequestSetInformation) {
        oid     = req->DATA.SET_INFORMATION.Oid;
        buf     = (O1W_U8 *)req->DATA.SET_INFORMATION.InformationBuffer;
        in_len  = req->DATA.SET_INFORMATION.InformationBufferLength;
        out_len = in_len;
        req->DATA.SET_INFORMATION.BytesRead   = 0U;
        req->DATA.SET_INFORMATION.BytesNeeded = 0U;
    } else {
        return O1W_NDIS_STATUS_NOT_SUPPORTED;
    }

    if (!buf || in_len < sizeof(O1W_WDI_MESSAGE_HEADER) || out_len < sizeof(O1W_WDI_MESSAGE_HEADER)) {
        bytes_needed = (O1W_U32)sizeof(O1W_WDI_MESSAGE_HEADER);
        st = O1W_NDIS_STATUS_BUFFER_TOO_SHORT;
        goto finish;
    }

    shim_copy(&req_hdr, buf, (O1W_U32)sizeof(req_hdr));
    tlv_in = buf + sizeof(O1W_WDI_MESSAGE_HEADER);
    tlv_in_len = in_len - (O1W_U32)sizeof(O1W_WDI_MESSAGE_HEADER);
    shim->stat_oids_handled++;

    switch (oid) {
    /* ----- GET_ADAPTER_CAPABILITIES (Property) ----- */
    case O1W_OID_WDI_GET_ADAPTER_CAPABILITIES: {
        O1W_U32 written;
        shim->caps.hw_radio_on = shim->hw_radio_on;
        shim->caps.sw_radio_on = shim->sw_radio_on;
        written = o1w_tlv_encode_adapter_capabilities(buf, out_len, &req_hdr, &shim->caps, &bytes_needed);
        if (written == 0U) {
            st = O1W_NDIS_STATUS_BUFFER_TOO_SHORT;
        } else {
            bytes_written = written;
            st = O1W_NDIS_STATUS_SUCCESS;
        }
        break;
    }

    /* ----- TASK_OPEN ----- */
    case O1W_OID_WDI_TASK_OPEN:
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active  = O1W_TRUE;
        shim->pending_task.oid     = oid;
        shim->pending_task.port_id = req_hdr.PortId;
        shim->pending_task.tx_id   = req_hdr.TransactionId;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;

    /* ----- TASK_CLOSE ----- */
    case O1W_OID_WDI_TASK_CLOSE:
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active  = O1W_TRUE;
        shim->pending_task.oid     = oid;
        shim->pending_task.port_id = req_hdr.PortId;
        shim->pending_task.tx_id   = req_hdr.TransactionId;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;

    /* ----- TASK_CREATE_PORT ----- */
    case O1W_OID_WDI_TASK_CREATE_PORT: {
        O1W_PARSED_CREATE_PORT cp;
        st = o1w_tlv_decode_create_port(tlv_in, tlv_in_len, &cp);
        if (st != O1W_NDIS_STATUS_SUCCESS) {
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active      = O1W_TRUE;
        shim->pending_task.oid         = oid;
        shim->pending_task.port_id     = req_hdr.PortId;
        shim->pending_task.tx_id       = req_hdr.TransactionId;
        shim->pending_task.create_port = cp;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- TASK_DELETE_PORT ----- */
    case O1W_OID_WDI_TASK_DELETE_PORT: {
        O1W_WDI_PORT_ID pid = 0U;
        st = o1w_tlv_decode_delete_port(tlv_in, tlv_in_len, &pid);
        if (st != O1W_NDIS_STATUS_SUCCESS) {
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active    = O1W_TRUE;
        shim->pending_task.oid       = oid;
        shim->pending_task.port_id   = req_hdr.PortId;
        shim->pending_task.tx_id     = req_hdr.TransactionId;
        shim->pending_task.param_u32 = pid;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- TASK_DOT11_RESET ----- */
    case O1W_OID_WDI_TASK_DOT11_RESET: {
        O1W_BOOL set_def = O1W_FALSE, has_mac = O1W_FALSE;
        O1W_U8 mac[6];
        shim_zero(mac, 6U);
        st = o1w_tlv_decode_dot11_reset(tlv_in, tlv_in_len, &set_def, &has_mac, mac);
        if (st != O1W_NDIS_STATUS_SUCCESS) {
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active     = O1W_TRUE;
        shim->pending_task.oid        = oid;
        shim->pending_task.port_id    = req_hdr.PortId;
        shim->pending_task.tx_id      = req_hdr.TransactionId;
        shim->pending_task.param_bool = set_def;
        shim->pending_task.param_u32  = has_mac ? 1U : 0U;
        shim_copy(shim->pending_task.param_mac, mac, 6U);
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- TASK_SCAN ----- */
    case O1W_OID_WDI_TASK_SCAN: {
        O1W_PARSED_SCAN scan;
        if (!shim->hw_radio_on || !shim->sw_radio_on) {
            st = O1W_NDIS_STATUS_ADAPTER_NOT_READY;
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        st = o1w_tlv_decode_scan_params(tlv_in, tlv_in_len, &scan);
        if (st != O1W_NDIS_STATUS_SUCCESS) {
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active  = O1W_TRUE;
        shim->pending_task.oid     = oid;
        shim->pending_task.port_id = req_hdr.PortId;
        shim->pending_task.tx_id   = req_hdr.TransactionId;
        shim->pending_task.scan    = scan;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- TASK_CONNECT ----- */
    case O1W_OID_WDI_TASK_CONNECT: {
        O1W_PARSED_CONNECT conn;
        O1W_PORT_STATE *port = find_port(shim, req_hdr.PortId);
        if (!port || !shim->hw_radio_on || !shim->sw_radio_on) {
            st = O1W_NDIS_STATUS_ADAPTER_NOT_READY;
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        st = o1w_tlv_decode_connect_params(tlv_in, tlv_in_len, &conn);
        if (st != O1W_NDIS_STATUS_SUCCESS) {
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        port->link_state   = O1W_LINK_CONNECTING;
        port->auth_algo    = conn.auth_algo;
        port->ucast_cipher = conn.ucast_cipher;
        port->mcast_cipher = conn.mcast_cipher;
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active  = O1W_TRUE;
        shim->pending_task.oid     = oid;
        shim->pending_task.port_id = req_hdr.PortId;
        shim->pending_task.tx_id   = req_hdr.TransactionId;
        shim->pending_task.connect = conn;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- TASK_DISCONNECT ----- */
    case O1W_OID_WDI_TASK_DISCONNECT: {
        O1W_U8 bssid[6];
        O1W_U16 reason = 3U;
        shim_zero(bssid, 6U);
        st = o1w_tlv_decode_disconnect_params(tlv_in, tlv_in_len, bssid, &reason);
        if (st != O1W_NDIS_STATUS_SUCCESS) {
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active    = O1W_TRUE;
        shim->pending_task.oid       = oid;
        shim->pending_task.port_id   = req_hdr.PortId;
        shim->pending_task.tx_id     = req_hdr.TransactionId;
        shim->pending_task.param_u32 = reason;
        shim_copy(shim->pending_task.param_mac, bssid, 6U);
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- TASK_SET_RADIO_STATE ----- */
    case O1W_OID_WDI_TASK_SET_RADIO_STATE: {
        const O1W_U8 *v = (const O1W_U8 *)0;
        O1W_U16 vl = 0U;
        if (!o1w_tlv_find(tlv_in, tlv_in_len, O1W_TLV_RADIO_STATE_PARAMETERS, &v, &vl) || vl != 1U) {
            st = O1W_NDIS_STATUS_INVALID_DATA;
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active     = O1W_TRUE;
        shim->pending_task.oid        = oid;
        shim->pending_task.port_id    = req_hdr.PortId;
        shim->pending_task.tx_id      = req_hdr.TransactionId;
        shim->pending_task.param_bool = v[0] ? O1W_TRUE : O1W_FALSE;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- TASK_CHANGE_OPERATION_MODE ----- */
    case O1W_OID_WDI_TASK_CHANGE_OPERATION_MODE: {
        const O1W_U8 *v = (const O1W_U8 *)0;
        O1W_U16 vl = 0U;
        O1W_U32 mode = O1W_WDI_OPERATION_MODE_STA;
        if (o1w_tlv_find(tlv_in, tlv_in_len, O1W_TLV_OPERATION_MODE, &v, &vl) && vl == 4U) {
            mode = shim_rd32(v);
        }
        shim_zero(&shim->pending_task, (O1W_U32)sizeof(shim->pending_task));
        shim->pending_task.active    = O1W_TRUE;
        shim->pending_task.oid       = oid;
        shim->pending_task.port_id   = req_hdr.PortId;
        shim->pending_task.tx_id     = req_hdr.TransactionId;
        shim->pending_task.param_u32 = mode;
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_ADD_CIPHER_KEYS (WPA2/WPA3 PTK/GTK/IGTK install!) ----- */
    case O1W_OID_WDI_SET_ADD_CIPHER_KEYS: {
        O1W_PORT_STATE *port = find_port(shim, req_hdr.PortId);
        O1W_PARSED_ADD_KEYS parsed;
        O1W_U32 i;
        if (!port) {
            st = O1W_NDIS_STATUS_INVALID_PARAMETER;
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        st = o1w_tlv_decode_add_cipher_keys(tlv_in, tlv_in_len, &parsed);
        if (st == O1W_NDIS_STATUS_SUCCESS) {
            for (i = 0; i < parsed.count; i++) {
                if (shim->hw_ops && shim->hw_ops->hw_set_key) {
                    st = shim->hw_ops->hw_set_key(shim->hw_ctx, port->port_id, &parsed.keys[i]);
                    if (st != O1W_NDIS_STATUS_SUCCESS) {
                        break;
                    }
                }
                if (port->key_count < O1W_MAX_CIPHER_KEYS) {
                    port->keys[port->key_count++] = parsed.keys[i];
                }
                if (parsed.keys[i].key_type == O1W_KEY_TYPE_PAIRWISE) {
                    port->link_state = O1W_LINK_AUTHORIZED;
                }
            }
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_DELETE_CIPHER_KEYS ----- */
    case O1W_OID_WDI_SET_DELETE_CIPHER_KEYS: {
        O1W_PORT_STATE *port = find_port(shim, req_hdr.PortId);
        O1W_PARSED_DELETE_KEYS parsed;
        O1W_U32 i;
        if (!port) {
            st = O1W_NDIS_STATUS_INVALID_PARAMETER;
            write_m3_header(buf, &req_hdr, st);
            bytes_written = 16U;
            break;
        }
        st = o1w_tlv_decode_delete_cipher_keys(tlv_in, tlv_in_len, &parsed);
        if (st == O1W_NDIS_STATUS_SUCCESS) {
            for (i = 0; i < parsed.count; i++) {
                if (shim->hw_ops && shim->hw_ops->hw_del_key) {
                    shim->hw_ops->hw_del_key(shim->hw_ctx, port->port_id, &parsed.keys[i]);
                }
            }
            port->key_count = 0U;
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_DEFAULT_KEY_ID ----- */
    case O1W_OID_WDI_SET_DEFAULT_KEY_ID: {
        O1W_PORT_STATE *port = find_port(shim, req_hdr.PortId);
        const O1W_U8 *v = (const O1W_U8 *)0;
        O1W_U16 vl = 0U;
        if (!port || !o1w_tlv_find(tlv_in, tlv_in_len, O1W_TLV_DEFAULT_TX_KEY_ID_PARAMETERS, &v, &vl) || vl != 4U) {
            st = O1W_NDIS_STATUS_INVALID_DATA;
        } else {
            port->default_key_id = shim_rd32(v);
            st = O1W_NDIS_STATUS_SUCCESS;
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_PRIVACY_EXEMPTION_LIST (EAPOL 0x888E!) ----- */
    case O1W_OID_WDI_SET_PRIVACY_EXEMPTION_LIST: {
        O1W_PORT_STATE *port = find_port(shim, req_hdr.PortId);
        if (!port) {
            st = O1W_NDIS_STATUS_INVALID_PARAMETER;
        } else {
            st = o1w_tlv_decode_privacy_exemptions(tlv_in, tlv_in_len, &port->exemptions);
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_RECEIVE_PACKET_FILTER ----- */
    case O1W_OID_WDI_SET_RECEIVE_PACKET_FILTER: {
        O1W_PORT_STATE *port = find_port(shim, req_hdr.PortId);
        const O1W_U8 *v = (const O1W_U8 *)0;
        O1W_U16 vl = 0U;
        if (!o1w_tlv_find(tlv_in, tlv_in_len, O1W_TLV_PACKET_FILTER_PARAMETERS, &v, &vl) || vl != 4U) {
            st = O1W_NDIS_STATUS_INVALID_DATA;
        } else {
            O1W_U32 filt = shim_rd32(v);
            if (port) {
                port->packet_filter = filt;
            }
            if (shim->hw_ops && shim->hw_ops->hw_set_packet_filter) {
                st = shim->hw_ops->hw_set_packet_filter(shim->hw_ctx, req_hdr.PortId, filt);
            }
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_MULTICAST_LIST ----- */
    case O1W_OID_WDI_SET_MULTICAST_LIST: {
        const O1W_U8 *v = (const O1W_U8 *)0;
        O1W_U16 vl = 0U;
        if (o1w_tlv_find(tlv_in, tlv_in_len, O1W_TLV_MULTICAST_LIST, &v, &vl)) {
            if ((vl % 6U) != 0U) {
                st = O1W_NDIS_STATUS_INVALID_DATA;
            } else if (shim->hw_ops && shim->hw_ops->hw_set_multicast) {
                st = shim->hw_ops->hw_set_multicast(shim->hw_ctx, req_hdr.PortId, v, vl / 6U);
            }
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_POWER_STATE ----- */
    case O1W_OID_WDI_SET_POWER_STATE: {
        const O1W_U8 *v = (const O1W_U8 *)0;
        O1W_U16 vl = 0U;
        if (!o1w_tlv_find(tlv_in, tlv_in_len, O1W_TLV_POWER_STATE, &v, &vl) || vl != 4U) {
            st = O1W_NDIS_STATUS_INVALID_DATA;
        } else {
            shim->power_state = shim_rd32(v);
            if (shim->hw_ops && shim->hw_ops->hw_set_power) {
                st = shim->hw_ops->hw_set_power(shim->hw_ctx, shim->power_state);
            }
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- SET_ADAPTER_CONFIGURATION / CONNECTION_QUALITY / FLUSH / OPS ----- */
    case O1W_OID_WDI_SET_ADAPTER_CONFIGURATION:
    case O1W_OID_WDI_SET_CONNECTION_QUALITY:
    case O1W_OID_WDI_SET_OPERATION_MODE:
    case O1W_OID_WDI_SET_FLUSH_BSS_ENTRY:
    case O1W_OID_WDI_GET_BSS_ENTRY_LIST:
    case O1W_OID_WDI_SET_LOCATION_PRIVACY:
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;

    case O1W_OID_WDI_SET_AUTO_POWER_SAVE: {
        const O1W_U8 *v = (const O1W_U8 *)0;
        O1W_U16 vl = 0U;
        if (o1w_tlv_find(tlv_in, tlv_in_len, O1W_TLV_SET_AUTO_POWER_SAVE, &v, &vl) && vl == 1U) {
            shim->auto_power_save = v[0] ? O1W_TRUE : O1W_FALSE;
        }
        write_m3_header(buf, &req_hdr, O1W_NDIS_STATUS_SUCCESS);
        bytes_written = 16U;
        break;
    }

    case O1W_OID_WDI_GET_AUTO_POWER_SAVE: {
        O1W_TLV_WRITER w;
        o1w_tlv_writer_init(&w, buf, out_len);
        o1w_tlv_write_msg_hdr(&w, req_hdr.PortId, O1W_NDIS_STATUS_SUCCESS,
                              req_hdr.TransactionId, req_hdr.IhvSpecificId);
        o1w_tlv_write_u8(&w, O1W_TLV_GET_AUTO_POWER_SAVE, shim->auto_power_save ? 1U : 0U);
        if (w.overflow) {
            bytes_needed = w.pos;
            st = O1W_NDIS_STATUS_BUFFER_TOO_SHORT;
        } else {
            bytes_written = w.pos;
        }
        break;
    }

    /* ----- GET_STATISTICS ----- */
    case O1W_OID_WDI_GET_STATISTICS: {
        O1W_WIRE_MAC_STATS ms;
        O1W_WIRE_PHY_STATS ps;
        O1W_U32 written;
        shim_zero(&ms, (O1W_U32)sizeof(ms));
        shim_zero(&ps, (O1W_U32)sizeof(ps));
        shim_copy(ms.MACAddress, shim->caps.mac_addr, 6U);
        ms.TransmittedFrameCount = shim->stat_tx_frames;
        ms.ReceivedFrameCount    = shim->stat_rx_frames;
        ps.PhyType               = shim->caps.support_he_eht ? O1W_PHY_TYPE_HE : O1W_PHY_TYPE_VHT;
        ps.TransmittedFrameCount = shim->stat_tx_frames;
        ps.ReceivedFrameCount    = shim->stat_rx_frames;
        written = o1w_tlv_encode_statistics(buf, out_len, &req_hdr, &ms, &ps, 1U, &bytes_needed);
        if (written == 0U) {
            st = O1W_NDIS_STATUS_BUFFER_TOO_SHORT;
        } else {
            bytes_written = written;
        }
        break;
    }

    /* ----- SET_SAE_AUTH_PARAMS (WPA3-SAE) ----- */
    case O1W_OID_WDI_SET_SAE_AUTH_PARAMS: {
        O1W_PARSED_SAE_PARAMS sae;
        st = o1w_tlv_decode_sae_auth_params(tlv_in, tlv_in_len, &sae);
        if (st == O1W_NDIS_STATUS_SUCCESS && shim->hw_ops && shim->hw_ops->hw_set_sae_params) {
            st = shim->hw_ops->hw_set_sae_params(shim->hw_ctx, req_hdr.PortId, &sae);
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    /* ----- ABORT_TASK ----- */
    case O1W_OID_WDI_ABORT_TASK: {
        O1W_WIRE_CANCEL_PARAMS cp;
        st = o1w_tlv_decode_abort_task(tlv_in, tlv_in_len, &cp);
        if (st == O1W_NDIS_STATUS_SUCCESS && shim->pending_task.active &&
            shim->pending_task.tx_id == cp.OriginalTransactionId) {
            shim->pending_task.active = O1W_FALSE;
        }
        write_m3_header(buf, &req_hdr, st);
        bytes_written = 16U;
        break;
    }

    default:
        shim->stat_oids_unsupported++;
        st = O1W_NDIS_STATUS_NOT_SUPPORTED;
        break;
    }

finish:
    if (req->RequestType == O1W_NdisRequestMethod) {
        req->DATA.METHOD_INFORMATION.BytesWritten = bytes_written;
        req->DATA.METHOD_INFORMATION.BytesRead    = (st == O1W_NDIS_STATUS_SUCCESS) ? in_len : 0U;
        req->DATA.METHOD_INFORMATION.BytesNeeded  = bytes_needed;
    } else if (req->RequestType == O1W_NdisRequestQueryInformation) {
        req->DATA.QUERY_INFORMATION.BytesWritten = bytes_written;
        req->DATA.QUERY_INFORMATION.BytesNeeded  = bytes_needed;
    } else if (req->RequestType == O1W_NdisRequestSetInformation) {
        req->DATA.SET_INFORMATION.BytesRead   = (st == O1W_NDIS_STATUS_SUCCESS) ? in_len : 0U;
        req->DATA.SET_INFORMATION.BytesNeeded = bytes_needed;
    }
    return st;
}

/* =========================================================================
 * 4. Deferred M4 Task Runner (strictly after M3 OID completion!)
 * ========================================================================= */

void o1w_shim_run_task(O1W_SHIM *shim, const O1W_PENDING_TASK *ptask)
{
    O1W_PENDING_TASK task;
    O1W_U32 len;

    if (!shim || !ptask || !ptask->active) {
        return;
    }
    task = *ptask;

    switch (task.oid) {
    case O1W_OID_WDI_TASK_OPEN: {
        O1W_NDIS_STATUS st = O1W_NDIS_STATUS_SUCCESS;
        if (shim->hw_ops && shim->hw_ops->hw_open) {
            st = shim->hw_ops->hw_open(shim->hw_ctx);
        }
        len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                              task.port_id, st, task.tx_id);
        shim_indicate(shim, O1W_IND_WDI_OPEN_COMPLETE, shim->ind_buf, len);
        break;
    }

    case O1W_OID_WDI_TASK_CLOSE: {
        if (shim->hw_ops && shim->hw_ops->hw_close) {
            shim->hw_ops->hw_close(shim->hw_ctx);
        }
        len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                              task.port_id, O1W_NDIS_STATUS_SUCCESS, task.tx_id);
        shim_indicate(shim, O1W_IND_WDI_CLOSE_COMPLETE, shim->ind_buf, len);
        break;
    }

    case O1W_OID_WDI_TASK_CREATE_PORT: {
        O1W_PORT_STATE *port = alloc_port(shim);
        if (!port) {
            len = o1w_tlv_encode_create_port_complete(
                shim->ind_buf, O1W_IND_SCRATCH_SIZE, task.tx_id,
                O1W_NDIS_STATUS_RESOURCES, 0U, (const O1W_U8 *)0);
        } else {
            port->op_mode_mask     = task.create_port.op_mode_mask;
            port->ndis_port_number = task.create_port.ndis_port_number;
            port->current_op_mode  = (task.create_port.op_mode_mask & O1W_WDI_OPERATION_MODE_STA)
                                     ? O1W_WDI_OPERATION_MODE_STA
                                     : (task.create_port.op_mode_mask ? task.create_port.op_mode_mask : O1W_WDI_OPERATION_MODE_STA);
            if (task.create_port.has_mac) {
                shim_copy(port->mac_addr, task.create_port.mac_addr, 6U);
            } else {
                shim_copy(port->mac_addr, shim->caps.mac_addr, 6U);
                if (port->port_id > 0U) {
                    port->mac_addr[0] |= 0x02U;
                    port->mac_addr[5] ^= (O1W_U8)port->port_id;
                }
            }
            len = o1w_tlv_encode_create_port_complete(
                shim->ind_buf, O1W_IND_SCRATCH_SIZE, task.tx_id,
                O1W_NDIS_STATUS_SUCCESS, port->port_id, port->mac_addr);
        }
        shim_indicate(shim, O1W_IND_WDI_CREATE_PORT_COMPLETE, shim->ind_buf, len);
        break;
    }

    case O1W_OID_WDI_TASK_DELETE_PORT: {
        O1W_PORT_STATE *port = find_port(shim, (O1W_WDI_PORT_ID)task.param_u32);
        O1W_NDIS_STATUS st = O1W_NDIS_STATUS_SUCCESS;
        if (port) {
            teardown_peer(shim, port);
            port->active = O1W_FALSE;
        } else {
            st = O1W_NDIS_STATUS_INVALID_PARAMETER;
        }
        len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                              task.port_id, st, task.tx_id);
        shim_indicate(shim, O1W_IND_WDI_DELETE_PORT_COMPLETE, shim->ind_buf, len);
        break;
    }

    case O1W_OID_WDI_TASK_DOT11_RESET: {
        O1W_PORT_STATE *port = find_port(shim, task.port_id);
        if (port) {
            teardown_peer(shim, port);
            port->key_count = 0U;
            if (task.param_bool) {
                port->default_key_id = 0U;
                port->exemptions.count = 0U;
            }
            if (task.param_u32) {
                shim_copy(port->mac_addr, task.param_mac, 6U);
            }
        }
        len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                              task.port_id, O1W_NDIS_STATUS_SUCCESS, task.tx_id);
        shim_indicate(shim, O1W_IND_WDI_DOT11_RESET_COMPLETE, shim->ind_buf, len);
        break;
    }

    case O1W_OID_WDI_TASK_SCAN: {
        if (shim->hw_ops && shim->hw_ops->hw_scan) {
            O1W_NDIS_STATUS st = shim->hw_ops->hw_scan(shim->hw_ctx, task.port_id, task.tx_id, &task.scan);
            if (st != O1W_NDIS_STATUS_PENDING) {
                o1w_shim_notify_scan_complete(shim, task.port_id, task.tx_id, st);
            }
        } else {
            o1w_shim_notify_scan_complete(shim, task.port_id, task.tx_id, O1W_NDIS_STATUS_SUCCESS);
        }
        break;
    }

    case O1W_OID_WDI_TASK_CONNECT: {
        if (shim->hw_ops && shim->hw_ops->hw_connect) {
            O1W_NDIS_STATUS st = shim->hw_ops->hw_connect(shim->hw_ctx, task.port_id, task.tx_id, &task.connect);
            if (st != O1W_NDIS_STATUS_PENDING && st != O1W_NDIS_STATUS_SUCCESS) {
                len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                                      task.port_id, st, task.tx_id);
                shim_indicate(shim, O1W_IND_WDI_CONNECT_COMPLETE, shim->ind_buf, len);
            }
        } else {
            len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                                  task.port_id, O1W_NDIS_STATUS_FAILURE, task.tx_id);
            shim_indicate(shim, O1W_IND_WDI_CONNECT_COMPLETE, shim->ind_buf, len);
        }
        break;
    }

    case O1W_OID_WDI_TASK_DISCONNECT: {
        if (shim->hw_ops && shim->hw_ops->hw_disconnect) {
            O1W_NDIS_STATUS st = shim->hw_ops->hw_disconnect(
                shim->hw_ctx, task.port_id, task.tx_id, task.param_mac, (O1W_U16)task.param_u32);
            if (st != O1W_NDIS_STATUS_PENDING) {
                o1w_shim_notify_disconnect_complete(shim, task.port_id, task.tx_id, st);
            }
        } else {
            o1w_shim_notify_disconnect_complete(shim, task.port_id, task.tx_id, O1W_NDIS_STATUS_SUCCESS);
        }
        break;
    }

    case O1W_OID_WDI_TASK_SET_RADIO_STATE: {
        O1W_NDIS_STATUS st = O1W_NDIS_STATUS_SUCCESS;
        shim->sw_radio_on = task.param_bool;
        if (shim->hw_ops && shim->hw_ops->hw_set_radio) {
            st = shim->hw_ops->hw_set_radio(shim->hw_ctx, shim->sw_radio_on);
        }
        len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                              task.port_id, st, task.tx_id);
        shim_indicate(shim, O1W_IND_WDI_SET_RADIO_STATE_COMPLETE, shim->ind_buf, len);
        len = o1w_tlv_encode_radio_status(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                          shim->hw_radio_on, shim->sw_radio_on);
        shim_indicate(shim, O1W_IND_WDI_RADIO_STATUS, shim->ind_buf, len);
        break;
    }

    case O1W_OID_WDI_TASK_CHANGE_OPERATION_MODE: {
        O1W_PORT_STATE *port = find_port(shim, task.port_id);
        if (port) {
            port->current_op_mode = task.param_u32;
        }
        len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                              task.port_id, O1W_NDIS_STATUS_SUCCESS, task.tx_id);
        shim_indicate(shim, O1W_IND_WDI_CHANGE_OP_MODE_COMPLETE, shim->ind_buf, len);
        break;
    }

    default:
        break;
    }
}

void o1w_shim_run_pending_task(O1W_SHIM *shim)
{
    O1W_PENDING_TASK task;
    if (!shim || !shim->pending_task.active) {
        return;
    }
    task = shim->pending_task;
    shim->pending_task.active = O1W_FALSE;
    o1w_shim_run_task(shim, &task);
}

/* =========================================================================
 * 5. Hardware Async Notification -> WDI Indication Helpers
 * ========================================================================= */

void o1w_shim_notify_bss_list(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                              const O1W_BSS_DESC *entries, O1W_U32 count)
{
    O1W_U32 len;
    if (!shim || !entries || count == 0U) {
        return;
    }
    len = o1w_tlv_encode_bss_entry_list(shim->ind_buf, O1W_IND_SCRATCH_SIZE, port_id, entries, count);
    if (len > 0U) {
        shim_indicate(shim, O1W_IND_WDI_BSS_ENTRY_LIST, shim->ind_buf, len);
    }
}

void o1w_shim_notify_scan_complete(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                   O1W_U32 tx_id, O1W_NDIS_STATUS status)
{
    O1W_U32 len;
    if (!shim) {
        return;
    }
    len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE, port_id, status, tx_id);
    shim_indicate(shim, O1W_IND_WDI_SCAN_COMPLETE, shim->ind_buf, len);
}

void o1w_shim_notify_assoc_complete(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                    O1W_U32 tx_id, const O1W_ASSOC_RESULT_DESC *desc,
                                    O1W_U32 tx_kbps, O1W_U32 rx_kbps, O1W_U8 link_quality)
{
    O1W_PORT_STATE *port;
    O1W_U32 len;
    O1W_NDIS_STATUS conn_st;

    if (!shim || !desc) {
        return;
    }
    port = find_port(shim, port_id);

    /*
     * CRITICAL WDI ORDERING:
     *   1. On Assoc Success: PeerCreateIndication + TxSendRestartIndication
     *      (so WdiWiFi.sys opens the 802.3 TX/RX pipe BEFORE 4-way EAPOL starts!)
     *   2. WDI_INDICATION_ASSOCIATION_RESULT
     *   3. WDI_INDICATION_CONNECT_COMPLETE (triggers wlansvc 4-way handshake for WPA2/3!)
     *   4. WDI_INDICATION_LINK_STATE_CHANGE (updates Windows taskbar speed/signal bars)
     */
    if (desc->assoc_status == O1W_ASSOC_STATUS_SUCCESS && port) {
        O1W_WDI_MAC_ADDRESS peer_mac;
        shim_copy(peer_mac.Address, desc->bssid, 6U);
        shim_copy(port->connected_bssid, desc->bssid, 6U);
        port->active_peer_id = 1U;
        port->link_state = desc->port_authorized ? O1W_LINK_AUTHORIZED : O1W_LINK_ASSOCIATED;

        if (shim->datapath_ready && !port->peer_created) {
            if (shim->data_api.PeerCreateIndication) {
                shim->data_api.PeerCreateIndication(
                    shim->ndis_datapath_handle, port->port_id, port->active_peer_id, peer_mac);
            }
            if (shim->data_api.TxSendRestartIndication) {
                shim->data_api.TxSendRestartIndication(
                    shim->ndis_datapath_handle, port->port_id, port->active_peer_id,
                    0xFFFFFFFFU, O1W_WDI_TX_PAUSE_REASON_PEER_CREATE);
            }
            port->peer_created = O1W_TRUE;
        }
        conn_st = O1W_NDIS_STATUS_SUCCESS;
    } else {
        if (port) {
            port->link_state = O1W_LINK_DISCONNECTED;
        }
        conn_st = O1W_NDIS_STATUS_FAILURE;
    }

    /* WDI_INDICATION_ASSOCIATION_RESULT (0x4C) is registered with TransactionId=0 (unsolicited) in wdiwifi.sys!0x1400180e9 */
    len = o1w_tlv_encode_association_result(shim->ind_buf, O1W_IND_SCRATCH_SIZE, port_id,
                                            O1W_WDI_TRANSACTION_ID_UNSOLICIT, desc);
    if (len > 0U) {
        shim_indicate(shim, O1W_IND_WDI_ASSOCIATION_RESULT, shim->ind_buf, len);
    }

    len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE, port_id, conn_st, tx_id);
    shim_indicate(shim, O1W_IND_WDI_CONNECT_COMPLETE, shim->ind_buf, len);

    if (conn_st == O1W_NDIS_STATUS_SUCCESS) {
        len = o1w_tlv_encode_link_state_change(
            shim->ind_buf, O1W_IND_SCRATCH_SIZE, port_id, desc->bssid,
            tx_kbps, rx_kbps, link_quality);
        if (len > 0U) {
            shim_indicate(shim, O1W_IND_WDI_LINK_STATE_CHANGE, shim->ind_buf, len);
        }
    }
}

void o1w_shim_notify_disconnect_complete(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                         O1W_U32 tx_id, O1W_NDIS_STATUS status)
{
    O1W_PORT_STATE *port;
    O1W_U32 len;
    if (!shim) {
        return;
    }
    port = find_port(shim, port_id);
    if (port) {
        teardown_peer(shim, port);
    }
    len = o1w_tlv_encode_empty_indication(shim->ind_buf, O1W_IND_SCRATCH_SIZE, port_id, status, tx_id);
    shim_indicate(shim, O1W_IND_WDI_DISCONNECT_COMPLETE, shim->ind_buf, len);
}

void o1w_shim_notify_unsolicited_disassoc(O1W_SHIM *shim, O1W_WDI_PORT_ID port_id,
                                          const O1W_U8 bssid[6], O1W_U32 wabi_reason)
{
    O1W_PORT_STATE *port;
    O1W_U32 len;
    if (!shim || !bssid) {
        return;
    }
    port = find_port(shim, port_id);
    if (port) {
        teardown_peer(shim, port);
    }
    len = o1w_tlv_encode_disassociation(shim->ind_buf, O1W_IND_SCRATCH_SIZE,
                                        port_id, bssid, wabi_reason, O1W_TRUE);
    if (len > 0U) {
        shim_indicate(shim, O1W_IND_WDI_DISASSOCIATION, shim->ind_buf, len);
    }
}

/* =========================================================================
 * 6. Native 802.3 Pull-Model WDI Data Path (TAL Handlers)
 * ========================================================================= */

O1W_BOOL o1w_shim_is_frame_exempt(const O1W_PORT_STATE *port,
                                  const O1W_WDI_TX_METADATA *txm)
{
    O1W_U32 i;
    O1W_U16 et_be;
    if (!txm) {
        return O1W_FALSE;
    }
    if (txm->ExemptionAction == O1W_WDI_EXEMPT_ALWAYS) {
        return O1W_TRUE;
    }
    if (txm->ExemptionAction == O1W_WDI_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE) {
        if (!port || port->link_state != O1W_LINK_AUTHORIZED) {
            return O1W_TRUE;
        }
    }
    /* EAPOL 0x888E (host or BE) is always exempt during 4-way handshake */
    if (txm->Ethertype == 0x888EU || txm->Ethertype == 0x8E88U) {
        if (!port || port->link_state != O1W_LINK_AUTHORIZED) {
            return O1W_TRUE;
        }
    }
    if (port) {
        et_be = (O1W_U16)(((txm->Ethertype & 0xFFU) << 8) | ((txm->Ethertype >> 8) & 0xFFU));
        for (i = 0; i < port->exemptions.count; i++) {
            if (port->exemptions.entries[i].ethertype_be == et_be ||
                port->exemptions.entries[i].ethertype_be == txm->Ethertype) {
                if (port->exemptions.entries[i].action == O1W_WDI_EXEMPT_ALWAYS) {
                    return O1W_TRUE;
                }
            }
        }
    }
    return O1W_FALSE;
}

static void tal_tx_abort(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID port_id,
                         O1W_WDI_PEER_ID peer_id, O1W_NDIS_STATUS *status)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    (void)port_id; (void)peer_id;
    if (s) {
        shim_log(s, "wdi: TxAbort OK");
    }
    if (status) {
        *status = O1W_NDIS_STATUS_SUCCESS;
    }
}

static void tal_tx_target_desc_init(O1W_TAL_TXRX_HANDLE ctx, O1W_NET_BUFFER_LIST *nbl,
                                    O1W_NDIS_STATUS *status)
{
    (void)ctx; (void)nbl;
    if (status) {
        *status = O1W_NDIS_STATUS_SUCCESS;
    }
}

static void tal_tx_target_desc_deinit(O1W_TAL_TXRX_HANDLE ctx, O1W_NET_BUFFER_LIST *nbl)
{
    (void)ctx; (void)nbl;
}

static void tal_tx_data_send(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID port_id,
                             O1W_WDI_PEER_ID peer_id, O1W_WDI_EXTENDED_TID ex_tid,
                             O1W_U16 num_queue_frames, O1W_U32 num_active_frames,
                             O1W_BOOL robustness)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    O1W_NET_BUFFER_LIST *head = (O1W_NET_BUFFER_LIST *)0;
    O1W_NET_BUFFER_LIST *cur;
    O1W_PORT_STATE *port;
    O1W_U8 max_frames;

    (void)num_active_frames; (void)robustness;
    if (!s || !s->datapath_ready || !s->data_api.TxDequeueIndication) {
        return;
    }
    port = find_port(s, port_id);
    max_frames = (num_queue_frames > 0U && num_queue_frames < 32U) ? (O1W_U8)num_queue_frames : 32U;

    s->data_api.TxDequeueIndication(
        s->ndis_datapath_handle, O1W_WDI_QUANTUM_INVALID, max_frames,
        O1W_WDI_TX_CREDIT_INVALID, &head);

    cur = head;
    while (cur) {
        O1W_NET_BUFFER_LIST *next = cur->Next;
        O1W_WDI_FRAME_METADATA *fm = o1w_nbl_get_meta(cur);
        O1W_BOOL exempt = O1W_FALSE;
        O1W_U16 ethertype = 0U;
        O1W_WDI_FRAME_ID frame_id = 0U;
        O1W_BOOL need_send_comp = O1W_FALSE;
        O1W_WDI_TX_FRAME_STATUS tx_st = O1W_WdiTxFrameStatus_Ok;

        cur->Next = (O1W_NET_BUFFER_LIST *)0;
        if (fm) {
            exempt = o1w_shim_is_frame_exempt(port, &fm->u.txMetaData);
            ethertype = fm->u.txMetaData.Ethertype;
            frame_id = fm->FrameID;
            need_send_comp = fm->u.txMetaData.bTxCompleteRequired;
        }
        s->stat_tx_frames++;
        if (exempt) {
            s->stat_tx_exempt_frames++;
        }
        if (s->hw_ops && s->hw_ops->hw_tx_8023_nbl) {
            O1W_NDIS_STATUS hst = s->hw_ops->hw_tx_8023_nbl(
                s->hw_ctx, port_id, peer_id, ex_tid, cur, exempt, ethertype, frame_id);
            if (hst != O1W_NDIS_STATUS_SUCCESS) {
                tx_st = O1W_WdiTxFrameStatus_TransferFailed;
            }
        }
        if (s->data_api.TxTransferCompleteIndication) {
            s->data_api.TxTransferCompleteIndication(s->ndis_datapath_handle, tx_st, cur);
        }
        if (need_send_comp && s->data_api.TxSendCompleteIndication) {
            O1W_WDI_FRAME_ID fid = frame_id;
            s->data_api.TxSendCompleteIndication(
                s->ndis_datapath_handle, tx_st, 1U, &fid, (O1W_WDI_TX_COMPLETE_DATA *)0);
        }
        cur = next;
    }
}

static void tal_tx_tal_send(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID port_id,
                            O1W_WDI_PEER_ID peer_id, O1W_WDI_EXTENDED_TID ex_tid,
                            O1W_U16 num_q, O1W_U32 num_a, O1W_BOOL rob)
{
    tal_tx_data_send(ctx, port_id, peer_id, ex_tid, num_q, num_a, rob);
}

static void tal_tx_tal_send_complete(O1W_TAL_TXRX_HANDLE ctx, O1W_NET_BUFFER_LIST *nbl, O1W_U32 st)
{
    (void)ctx; (void)nbl; (void)st;
}

static void tal_tx_queue_in_order(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PEER_ID peer_id, O1W_U32 tid_mask)
{
    (void)ctx; (void)peer_id; (void)tid_mask;
}

static void tal_tx_peer_backlog(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID port_id,
                                O1W_WDI_PEER_ID peer_id, O1W_BOOL backlogged)
{
    (void)ctx; (void)port_id; (void)peer_id; (void)backlogged;
}

static void tal_tx_suspect_abort(O1W_TAL_TXRX_HANDLE ctx, O1W_U64 suspect_ctx,
                                 O1W_U16 num_frames, O1W_NET_BUFFER_LIST **list)
{
    (void)ctx; (void)suspect_ctx; (void)num_frames; (void)list;
}

static void tal_rx_stop(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID port_id, O1W_NDIS_STATUS *status)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    O1W_PORT_STATE *port = find_port(s, port_id);
    if (port) {
        port->rx_stopped = O1W_TRUE;
    }
    if (s) {
        shim_log(s, "wdi: RxStop OK");
    }
    if (status) {
        *status = O1W_NDIS_STATUS_SUCCESS;
    }
}

static void flush_rx_queue_internal(O1W_SHIM *s)
{
    O1W_NET_BUFFER_LIST *head = (O1W_NET_BUFFER_LIST *)0;
    O1W_NET_BUFFER_LIST *tail = (O1W_NET_BUFFER_LIST *)0;
    O1W_NET_BUFFER_LIST *cur;
    O1W_U64 tok;
    if (!s) {
        return;
    }
    tok = shim_rxq_lock(s);
    while (s->rx_q_count > 0U) {
        O1W_NET_BUFFER_LIST *nbl = s->rx_queue[s->rx_q_head];
        s->rx_q_head = (s->rx_q_head + 1U) % O1W_MAX_RX_QUEUE;
        s->rx_q_count--;
        nbl->Next = (O1W_NET_BUFFER_LIST *)0;
        if (!head) {
            head = nbl;
            tail = nbl;
        } else {
            tail->Next = nbl;
            tail = nbl;
        }
    }
    shim_rxq_unlock(s, tok);

    cur = head;
    while (cur) {
        O1W_NET_BUFFER_LIST *next = cur->Next;
        O1W_WDI_FRAME_METADATA *fm = o1w_nbl_get_meta(cur);
        cur->Next = (O1W_NET_BUFFER_LIST *)0;
        if (fm && s->data_api.FreeWiFiFrameMetaData) {
            s->data_api.FreeWiFiFrameMetaData(s->ndis_datapath_handle, fm);
        }
        o1w_nbl_set_meta(cur, (O1W_WDI_FRAME_METADATA *)0);
        if (s->hw_ops && s->hw_ops->hw_rx_return_nbl) {
            s->hw_ops->hw_rx_return_nbl(s->hw_ctx, cur);
        }
        cur = next;
    }
}

static void tal_rx_flush(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID port_id)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    (void)port_id;
    if (!s) {
        return;
    }
    flush_rx_queue_internal(s);
    shim_log(s, "wdi: RxFlush -> Confirm");
    /* CRITICAL (binary-proven in wdiwifi.sys!0x140031b74 & 0x140033b40):
     * CRxMgr::RxFlush enters FLUSH_PENDING (state=4) before calling RxFlushHandler
     * and waits forever for RxFlushConfirm to transition 4->0 and unblock the job queue! */
    if (s->datapath_ready && s->data_api.RxFlushConfirm) {
        s->data_api.RxFlushConfirm(s->ndis_datapath_handle);
    }
}

static void tal_rx_restart(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID port_id)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    O1W_PORT_STATE *port = find_port(s, port_id);
    if (port) {
        port->rx_stopped = O1W_FALSE;
    }
    if (s) {
        shim_log(s, "wdi: RxRestart OK");
    }
}

static void tal_rx_get_mpdus(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PEER_ID peer_id,
                             O1W_WDI_EXTENDED_TID ex_tid, O1W_NET_BUFFER_LIST **out_nbl)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    O1W_NET_BUFFER_LIST *head = (O1W_NET_BUFFER_LIST *)0;
    O1W_NET_BUFFER_LIST *tail = (O1W_NET_BUFFER_LIST *)0;
    O1W_U32 remaining = 0U;
    O1W_U64 tok;

    if (!out_nbl) {
        return;
    }
    *out_nbl = (O1W_NET_BUFFER_LIST *)0;
    if (!s) {
        return;
    }

    tok = shim_rxq_lock(s);
    remaining = s->rx_q_count;
    while (remaining > 0U) {
        O1W_U32 idx = s->rx_q_head;
        O1W_NET_BUFFER_LIST *nbl = s->rx_queue[idx];
        O1W_WDI_PEER_ID p = s->rx_peer[idx];
        O1W_WDI_EXTENDED_TID t = s->rx_tid[idx];
        O1W_U8 rssi = s->rx_rssi[idx];
        s->rx_q_head = (s->rx_q_head + 1U) % O1W_MAX_RX_QUEUE;
        s->rx_q_count--;
        remaining--;

        if ((peer_id == O1W_WDI_PEER_ANY || p == peer_id) &&
            (ex_tid == O1W_WDI_EXT_TID_UNKNOWN || t == ex_tid)) {
            nbl->Next = (O1W_NET_BUFFER_LIST *)0;
            if (!head) {
                head = nbl;
                tail = nbl;
            } else {
                tail->Next = nbl;
                tail = nbl;
            }
            s->last_rx_rssi = rssi;
        } else {
            /* Re-enqueue non-matching peer/tid */
            s->rx_queue[s->rx_q_tail] = nbl;
            s->rx_peer[s->rx_q_tail]  = p;
            s->rx_tid[s->rx_q_tail]   = t;
            s->rx_rssi[s->rx_q_tail]  = rssi;
            s->rx_q_tail = (s->rx_q_tail + 1U) % O1W_MAX_RX_QUEUE;
            s->rx_q_count++;
        }
    }
    shim_rxq_unlock(s, tok);
    *out_nbl = head;
}

static void tal_rx_return_frames(O1W_TAL_TXRX_HANDLE ctx, O1W_NET_BUFFER_LIST *nbl)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    O1W_NET_BUFFER_LIST *cur = nbl;
    if (!s) {
        return;
    }
    while (cur) {
        O1W_NET_BUFFER_LIST *next = cur->Next;
        O1W_WDI_FRAME_METADATA *fm = o1w_nbl_get_meta(cur);
        cur->Next = (O1W_NET_BUFFER_LIST *)0;
        if (fm && s->data_api.FreeWiFiFrameMetaData) {
            s->data_api.FreeWiFiFrameMetaData(s->ndis_datapath_handle, fm);
        }
        o1w_nbl_set_meta(cur, (O1W_WDI_FRAME_METADATA *)0);
        s->stat_rx_returned++;
        if (s->hw_ops && s->hw_ops->hw_rx_return_nbl) {
            s->hw_ops->hw_rx_return_nbl(s->hw_ctx, cur);
        }
        cur = next;
    }
}

static void tal_rx_resume(O1W_TAL_TXRX_HANDLE ctx) { (void)ctx; }
static void tal_rx_throttle(O1W_TAL_TXRX_HANDLE ctx, O1W_U32 lvl) { (void)ctx; (void)lvl; }

static void tal_rx_ppdu_rssi(O1W_TAL_TXRX_HANDLE ctx, O1W_NET_BUFFER_LIST *nbl, O1W_U8 *out_rssi)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    (void)nbl;
    if (out_rssi) {
        *out_rssi = s ? s->last_rx_rssi : (O1W_U8)0xC9U; /* -55 dBm default */
    }
}

static O1W_NDIS_STATUS tal_txrx_start(
    O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_TXRX_TARGET_CONFIGURATION *cfg,
    O1W_TAL_TXRX_PARAMETERS *params)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    (void)cfg;
    if (params) {
        params->MaxOutstandingTransfers = 256U;
    }
    if (s) {
        s->tal_started = O1W_TRUE;
        shim_log(s, "wdi: TalTxRxStart OK");
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

static void tal_txrx_stop(O1W_TAL_TXRX_HANDLE ctx)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    if (s) {
        s->tal_started = O1W_FALSE;
        shim_log(s, "wdi: TalTxRxStop");
    }
}

static void tal_txrx_add_port(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID pid, O1W_U32 op)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    (void)pid; (void)op;
    if (s) {
        shim_log(s, "wdi: TalTxRxAddPort");
    }
}
static void tal_txrx_del_port(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID pid)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    (void)pid;
    if (s) {
        shim_log(s, "wdi: TalTxRxDeletePort");
    }
}
static void tal_txrx_set_opmode(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID pid, O1W_U32 op)
{
    (void)ctx; (void)pid; (void)op;
}
static void tal_txrx_reset_port(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID pid)
{
    O1W_SHIM *s = (O1W_SHIM *)ctx;
    (void)pid;
    if (s) {
        shim_log(s, "wdi: TalTxRxResetPort");
    }
    flush_rx_queue_internal(s);
}
static void tal_txrx_peer_config(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID pid,
                                 O1W_WDI_PEER_ID peer_id, O1W_WDI_TXRX_PEER_CFG *cfg)
{
    (void)ctx; (void)pid; (void)peer_id; (void)cfg;
}
static void tal_txrx_peer_delete_confirm(O1W_TAL_TXRX_HANDLE ctx, O1W_WDI_PORT_ID pid,
                                         O1W_WDI_PEER_ID peer_id)
{
    (void)ctx; (void)pid; (void)peer_id;
}

O1W_NDIS_STATUS o1w_shim_tal_txrx_initialize(
    O1W_SHIM *shim, O1W_HANDLE ndis_datapath_handle,
    const O1W_NDIS_WDI_DATA_API *data_api,
    O1W_TAL_TXRX_HANDLE *out_tal_ctx,
    O1W_NDIS_MINIPORT_WDI_DATA_HANDLERS *out_handlers,
    O1W_U32 *out_extra_metadata_space)
{
    if (!shim || !data_api || !out_tal_ctx || !out_handlers || !out_extra_metadata_space) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    shim->ndis_datapath_handle = ndis_datapath_handle;
    shim_zero(&shim->data_api, (O1W_U32)sizeof(shim->data_api));
    {
        O1W_U32 copy_sz = data_api->Header.Size;
        if (copy_sz > sizeof(shim->data_api)) {
            copy_sz = (O1W_U32)sizeof(shim->data_api);
        }
        shim_copy(&shim->data_api, data_api, copy_sz);
    }
    shim->datapath_ready = O1W_TRUE;

    /* Fill Rev 2 NDIS_MINIPORT_WDI_DATA_HANDLERS (204 B, pack(1) — verified vs wdiwifi.sys!0x140080eb0) */
    shim_zero(out_handlers, (O1W_U32)sizeof(*out_handlers));
    out_handlers->Header.Type                     = O1W_NDIS_OBJECT_TYPE_MINIPORT_WDI_DATA_HANDLERS;
    out_handlers->Header.Revision                 = 2U;
    out_handlers->Header.Size                     = (O1W_U16)sizeof(*out_handlers); /* 204 */
    out_handlers->TxAbortHandler                  = tal_tx_abort;
    out_handlers->TxTargetDescInitHandler         = tal_tx_target_desc_init;
    out_handlers->TxTargetDescDeInitHandler       = tal_tx_target_desc_deinit;
    out_handlers->TxDataSendHandler               = tal_tx_data_send;
    out_handlers->TxTalSendHandler                = tal_tx_tal_send;
    out_handlers->TxTalSendCompleteHandler        = tal_tx_tal_send_complete;
    out_handlers->TxTalQueueInOrderHandler        = tal_tx_queue_in_order;
    out_handlers->TxPeerBacklogHandler            = tal_tx_peer_backlog;
    out_handlers->RxStopHandler                   = tal_rx_stop;
    out_handlers->RxFlushHandler                  = tal_rx_flush;
    out_handlers->RxRestartHandler                = tal_rx_restart;
    out_handlers->RxGetMpdusHandler               = tal_rx_get_mpdus;
    out_handlers->RxReturnFramesHandler           = tal_rx_return_frames;
    out_handlers->RxResumeHandler                 = tal_rx_resume;
    out_handlers->RxThrottleHandler               = tal_rx_throttle;
    out_handlers->RxPpduRssiHandler               = tal_rx_ppdu_rssi;
    out_handlers->TalTxRxStartHandler             = tal_txrx_start;
    out_handlers->TalTxRxStopHandler              = tal_txrx_stop;
    out_handlers->TalTxRxAddPortHandler           = tal_txrx_add_port;
    out_handlers->TalTxRxDeletePortHandler        = tal_txrx_del_port;
    out_handlers->TalTxRxSetPortOpModeHandler     = tal_txrx_set_opmode;
    out_handlers->TalTxRxResetPortHandler         = tal_txrx_reset_port;
    out_handlers->TalTxRxPeerConfigHandler        = tal_txrx_peer_config;
    out_handlers->TalTxRxPeerDeleteConfirmHandler = tal_txrx_peer_delete_confirm;
    out_handlers->TxSuspectFrameAbortHandler      = tal_tx_suspect_abort;

    *out_tal_ctx = (O1W_TAL_TXRX_HANDLE)shim;
    *out_extra_metadata_space = 0U;
    shim_log(shim, "wdi: TalTxRxInitialize OK (Rev2, 204B, native 802.3)");
    return O1W_NDIS_STATUS_SUCCESS;
}

void o1w_shim_tal_txrx_deinitialize(O1W_SHIM *shim)
{
    if (!shim) {
        return;
    }
    flush_rx_queue_internal(shim);
    shim->datapath_ready = O1W_FALSE;
    shim->tal_started = O1W_FALSE;
}

O1W_NDIS_STATUS o1w_shim_rx_deliver_nbl(
    O1W_SHIM *shim, O1W_WDI_PEER_ID peer_id, O1W_WDI_EXTENDED_TID ex_tid,
    O1W_NET_BUFFER_LIST *nbl, O1W_S32 rssi_dbm)
{
    O1W_WDI_FRAME_METADATA *fm;
    O1W_NDIS_STATUS st = O1W_NDIS_STATUS_SUCCESS;
    O1W_U64 tok;

    if (!shim || !nbl || !shim->datapath_ready) {
        return O1W_NDIS_STATUS_ADAPTER_NOT_READY;
    }
    if (!shim->data_api.AllocateWiFiFrameMetaData || !shim->data_api.RxInorderDataIndication) {
        return O1W_NDIS_STATUS_NOT_SUPPORTED;
    }

    fm = shim->data_api.AllocateWiFiFrameMetaData(shim->ndis_datapath_handle);
    if (!fm) {
        return O1W_NDIS_STATUS_RESOURCES;
    }
    fm->pNBL = nbl;
    fm->u.rxMetaData.PayloadType = O1W_WDI_FRAME_MSDU;
    /* Attach WDI_FRAME_METADATA to NBL->MiniportReserved[0] (+0x60) */
    o1w_nbl_set_meta(nbl, fm);

    tok = shim_rxq_lock(shim);
    if (shim->rx_q_count >= O1W_MAX_RX_QUEUE) {
        shim_rxq_unlock(shim, tok);
        o1w_nbl_set_meta(nbl, (O1W_WDI_FRAME_METADATA *)0);
        if (shim->data_api.FreeWiFiFrameMetaData) {
            shim->data_api.FreeWiFiFrameMetaData(shim->ndis_datapath_handle, fm);
        }
        return O1W_NDIS_STATUS_RESOURCES;
    }
    shim->rx_queue[shim->rx_q_tail] = nbl;
    shim->rx_peer[shim->rx_q_tail]  = peer_id;
    shim->rx_tid[shim->rx_q_tail]   = ex_tid;
    shim->rx_rssi[shim->rx_q_tail]  = (O1W_U8)(rssi_dbm & 0xFF);
    shim->rx_q_tail = (shim->rx_q_tail + 1U) % O1W_MAX_RX_QUEUE;
    shim->rx_q_count++;
    shim->stat_rx_frames++;
    shim_rxq_unlock(shim, tok);

    shim->data_api.RxInorderDataIndication(
        shim->ndis_datapath_handle, O1W_WDI_RX_INDICATION_PASSIVE,
        peer_id, ex_tid, (void *)0, &st);
    return st;
}
