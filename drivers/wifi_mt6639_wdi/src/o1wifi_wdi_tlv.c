/*
 * o1wifi_wdi_tlv.c — Freestanding Pure-C WDI 1.1.12 TLV Codec Implementation
 *
 * 0-SIMD, 0-CRT, 0-heap-alloc. Strictly bounds-checked against every
 * Build 26100/26200 WABIModel.xml / TLVGeneratorParser.lib rule.
 */

#include "o1wifi_wdi_tlv.h"

/* =========================================================================
 * Freestanding Byte Helpers (0 CRT / 0 NEON)
 * ========================================================================= */

static void wdi_zero(void *dst, O1W_U32 n)
{
    O1W_U8 *p = (O1W_U8 *)dst;
    O1W_U32 i;
    for (i = 0; i < n; i++) {
        p[i] = 0;
    }
}

static void wdi_copy(void *dst, const void *src, O1W_U32 n)
{
    O1W_U8 *d = (O1W_U8 *)dst;
    const O1W_U8 *s = (const O1W_U8 *)src;
    O1W_U32 i;
    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

static O1W_U32 wdi_strlen(const char *s)
{
    O1W_U32 n = 0;
    if (!s) {
        return 0;
    }
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static O1W_U16 rd_le16(const O1W_U8 *p)
{
    return (O1W_U16)((O1W_U16)p[0] | ((O1W_U16)p[1] << 8));
}

static O1W_U32 rd_le32(const O1W_U8 *p)
{
    return (O1W_U32)p[0]
         | ((O1W_U32)p[1] << 8)
         | ((O1W_U32)p[2] << 16)
         | ((O1W_U32)p[3] << 24);
}

static void wr_le16(O1W_U8 *p, O1W_U16 v)
{
    p[0] = (O1W_U8)(v & 0xFFU);
    p[1] = (O1W_U8)((v >> 8) & 0xFFU);
}

static void wr_le32(O1W_U8 *p, O1W_U32 v)
{
    p[0] = (O1W_U8)(v & 0xFFU);
    p[1] = (O1W_U8)((v >> 8) & 0xFFU);
    p[2] = (O1W_U8)((v >> 16) & 0xFFU);
    p[3] = (O1W_U8)((v >> 24) & 0xFFU);
}

static void wr_le64(O1W_U8 *p, O1W_U64 v)
{
    wr_le32(p, (O1W_U32)(v & 0xFFFFFFFFULL));
    wr_le32(p + 4, (O1W_U32)(v >> 32));
}

/* =========================================================================
 * 1. Core TLV Writer & Cursor
 * ========================================================================= */

void o1w_tlv_writer_init(O1W_TLV_WRITER *w, O1W_U8 *buf, O1W_U32 cap)
{
    w->buf = buf;
    w->cap = buf ? cap : 0U;
    w->pos = 0U;
    w->overflow = O1W_FALSE;
}

O1W_BOOL o1w_tlv_write_bytes(O1W_TLV_WRITER *w, const void *src, O1W_U32 len)
{
    if (!w) {
        return O1W_FALSE;
    }
    if (len > 0U && !src) {
        w->overflow = O1W_TRUE;
        return O1W_FALSE;
    }
    if (w->pos > 0xFFFFFFFFU - len) {
        w->overflow = O1W_TRUE;
        return O1W_FALSE;
    }
    if (w->buf && (w->pos + len) <= w->cap) {
        if (len > 0U) {
            wdi_copy(w->buf + w->pos, src, len);
        }
    } else {
        w->overflow = O1W_TRUE;
    }
    w->pos += len;
    return w->overflow ? O1W_FALSE : O1W_TRUE;
}

O1W_BOOL o1w_tlv_write_msg_hdr(O1W_TLV_WRITER *w, O1W_WDI_PORT_ID port_id,
                               O1W_NDIS_STATUS status, O1W_U32 tx_id, O1W_U32 ihv_id)
{
    O1W_U8 hdr[16];
    wr_le16(hdr + 0, port_id);
    wr_le16(hdr + 2, 0U);
    wr_le32(hdr + 4, status);
    wr_le32(hdr + 8, tx_id);
    wr_le32(hdr + 12, ihv_id);
    return o1w_tlv_write_bytes(w, hdr, 16U);
}

O1W_BOOL o1w_tlv_write_raw(O1W_TLV_WRITER *w, O1W_U16 type, const void *val, O1W_U32 len)
{
    O1W_U8 hdr[4];
    if (len > 0xFFFFU) {
        if (w) {
            w->overflow = O1W_TRUE;
        }
        return O1W_FALSE;
    }
    wr_le16(hdr + 0, type);
    wr_le16(hdr + 2, (O1W_U16)len);
    o1w_tlv_write_bytes(w, hdr, 4U);
    if (len > 0U) {
        o1w_tlv_write_bytes(w, val, len);
    }
    return w->overflow ? O1W_FALSE : O1W_TRUE;
}

O1W_BOOL o1w_tlv_write_u8(O1W_TLV_WRITER *w, O1W_U16 type, O1W_U8 val)
{
    return o1w_tlv_write_raw(w, type, &val, 1U);
}

O1W_BOOL o1w_tlv_write_u16(O1W_TLV_WRITER *w, O1W_U16 type, O1W_U16 val)
{
    O1W_U8 b[2];
    wr_le16(b, val);
    return o1w_tlv_write_raw(w, type, b, 2U);
}

O1W_BOOL o1w_tlv_write_u32(O1W_TLV_WRITER *w, O1W_U16 type, O1W_U32 val)
{
    O1W_U8 b[4];
    wr_le32(b, val);
    return o1w_tlv_write_raw(w, type, b, 4U);
}

O1W_BOOL o1w_tlv_begin_container(O1W_TLV_WRITER *w, O1W_U16 type, O1W_TLV_MARK *mark)
{
    O1W_U8 hdr[4];
    if (!w || !mark) {
        return O1W_FALSE;
    }
    mark->hdr_pos = w->pos;
    mark->type = type;
    wr_le16(hdr + 0, type);
    wr_le16(hdr + 2, 0U);
    return o1w_tlv_write_bytes(w, hdr, 4U);
}

O1W_BOOL o1w_tlv_end_container(O1W_TLV_WRITER *w, const O1W_TLV_MARK *mark)
{
    O1W_U32 body_len;
    if (!w || !mark || w->pos < mark->hdr_pos + 4U) {
        return O1W_FALSE;
    }
    body_len = w->pos - (mark->hdr_pos + 4U);
    if (body_len > 0xFFFFU) {
        w->overflow = O1W_TRUE;
        return O1W_FALSE;
    }
    if (w->buf && (mark->hdr_pos + 4U) <= w->cap) {
        wr_le16(w->buf + mark->hdr_pos + 0U, mark->type);
        wr_le16(w->buf + mark->hdr_pos + 2U, (O1W_U16)body_len);
    }
    return w->overflow ? O1W_FALSE : O1W_TRUE;
}

void o1w_tlv_cursor_init(O1W_TLV_CURSOR *c, const O1W_U8 *buf, O1W_U32 len)
{
    if (!c) {
        return;
    }
    c->cur = buf;
    c->end = (buf && len > 0U) ? (buf + len) : buf;
    c->malformed = O1W_FALSE;
}

O1W_BOOL o1w_tlv_next(O1W_TLV_CURSOR *c, O1W_U16 *type, const O1W_U8 **val, O1W_U16 *val_len)
{
    O1W_U32 rem;
    O1W_U16 t, l;
    if (!c || !c->cur || c->cur >= c->end) {
        return O1W_FALSE;
    }
    rem = (O1W_U32)(c->end - c->cur);
    if (rem < 4U) {
        c->malformed = O1W_TRUE;
        c->cur = c->end;
        return O1W_FALSE;
    }
    t = rd_le16(c->cur + 0U);
    l = rd_le16(c->cur + 2U);
    if ((O1W_U32)l > (rem - 4U)) {
        c->malformed = O1W_TRUE;
        c->cur = c->end;
        return O1W_FALSE;
    }
    if (type) {
        *type = t;
    }
    if (val) {
        *val = c->cur + 4U;
    }
    if (val_len) {
        *val_len = l;
    }
    /* Exact WDI rule (TLVGeneratorParser!FindTlv): zero padding between TLVs */
    c->cur += (O1W_U32)4U + (O1W_U32)l;
    return O1W_TRUE;
}

O1W_BOOL o1w_tlv_find(const O1W_U8 *buf, O1W_U32 len, O1W_U16 target_type,
                      const O1W_U8 **val, O1W_U16 *val_len)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;
    o1w_tlv_cursor_init(&c, buf, len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == target_type) {
            if (val) {
                *val = v;
            }
            if (val_len) {
                *val_len = l;
            }
            return O1W_TRUE;
        }
    }
    return O1W_FALSE;
}

/* =========================================================================
 * 2. High-Level Encoders (FromIhv)
 * ========================================================================= */

static void encode_phy_info(O1W_TLV_WRITER *w, O1W_U32 phy_type)
{
    static const O1W_U32 tx_pwr_levels[4] = { 10U, 30U, 60U, 100U }; /* mW */
    static const O1W_WIRE_DATA_RATE_ENTRY dsss_rates[4] = {
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 2U   }, /* 1 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 4U   }, /* 2 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 11U  }, /* 5.5 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 22U  }, /* 11 Mbps */
    };
    static const O1W_WIRE_DATA_RATE_ENTRY erp_rates[12] = {
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 2U   }, /* 1 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 4U   }, /* 2 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 11U  }, /* 5.5 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 22U  }, /* 11 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 12U  }, /* 6 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 18U  }, /* 9 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 24U  }, /* 12 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 36U  }, /* 18 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 48U  }, /* 24 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 72U  }, /* 36 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 96U  }, /* 48 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 108U }, /* 54 Mbps */
    };
    static const O1W_WIRE_DATA_RATE_ENTRY ofdm_rates[8] = {
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 12U  }, /* 6 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 18U  }, /* 9 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 24U  }, /* 12 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 36U  }, /* 18 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 48U  }, /* 24 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 72U  }, /* 36 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 96U  }, /* 48 Mbps */
        { O1W_DATA_RATE_RX | O1W_DATA_RATE_TX, 108U }, /* 54 Mbps */
    };
    O1W_TLV_MARK m;
    O1W_WIRE_PHY_CAPS pc;
    const O1W_WIRE_DATA_RATE_ENTRY *rates_ptr;
    O1W_U32 rates_bytes;

    wdi_zero(&pc, sizeof(pc));
    pc.PhyType          = phy_type;
    pc.SupportsCFPoll   = 0U;
    pc.MPDUMaxLength    = (phy_type >= O1W_PHY_TYPE_VHT) ? 11454U : 7935U;
    pc.TemperatureClass = 1U; /* dot11_temp_type_1 (commercial 0..40C) */
    pc.DiversitySupport = 1U; /* dot11_diversity_support_fixedlist */

    if (phy_type == O1W_PHY_TYPE_HRDSSS) {
        rates_ptr   = dsss_rates;
        rates_bytes = (O1W_U32)sizeof(dsss_rates);
    } else if (phy_type == O1W_PHY_TYPE_ERP) {
        rates_ptr   = erp_rates;
        rates_bytes = (O1W_U32)sizeof(erp_rates);
    } else {
        rates_ptr   = ofdm_rates;
        rates_bytes = (O1W_U32)sizeof(ofdm_rates);
    }

    o1w_tlv_begin_container(w, O1W_TLV_PHY_INFO, &m);
    o1w_tlv_write_raw(w, O1W_TLV_PHY_CAPABILITIES, &pc, (O1W_U32)sizeof(pc));
    o1w_tlv_write_raw(w, O1W_TLV_PHY_TX_POWER_LEVEL_LIST, tx_pwr_levels, (O1W_U32)sizeof(tx_pwr_levels));
    o1w_tlv_write_raw(w, O1W_TLV_PHY_DATA_RATE_LIST, rates_ptr, rates_bytes);
    o1w_tlv_end_container(w, &m);
}

static void encode_band_info_2g(O1W_TLV_WRITER *w, O1W_BOOL support_he_eht)
{
    static const O1W_WIRE_CHANNEL_MAPPING ch2g[13] = {
        { 1U, 2412U }, { 2U, 2417U }, { 3U, 2422U }, { 4U, 2427U },
        { 5U, 2432U }, { 6U, 2437U }, { 7U, 2442U }, { 8U, 2447U },
        { 9U, 2452U }, { 10U, 2457U }, { 11U, 2462U }, { 12U, 2467U },
        { 13U, 2472U },
    };
    static const O1W_U32 widths2g[2] = { 20U, 40U };
    O1W_U32 phys[5];
    O1W_U32 nphys = 0;
    O1W_WIRE_BAND_CAPS bc;
    O1W_TLV_MARK m;

    phys[nphys++] = O1W_PHY_TYPE_HRDSSS;
    phys[nphys++] = O1W_PHY_TYPE_ERP;
    phys[nphys++] = O1W_PHY_TYPE_HT;
    if (support_he_eht) {
        phys[nphys++] = O1W_PHY_TYPE_HE;
        phys[nphys++] = O1W_PHY_TYPE_EHT;
    }

    bc.BandID = O1W_BAND_ID_2400;
    bc.BandState = 1U;

    o1w_tlv_begin_container(w, O1W_TLV_BAND_INFO, &m);
    o1w_tlv_write_raw(w, O1W_TLV_BAND_CAPABILITIES, &bc, (O1W_U32)sizeof(bc));
    o1w_tlv_write_raw(w, O1W_TLV_PHY_TYPE_LIST, phys, nphys * 4U);
    o1w_tlv_write_raw(w, O1W_TLV_CHANNEL_LIST, ch2g, (O1W_U32)sizeof(ch2g));
    o1w_tlv_write_raw(w, O1W_TLV_CHANNEL_WIDTH_LIST, widths2g, (O1W_U32)sizeof(widths2g));
    o1w_tlv_end_container(w, &m);
}

static void encode_band_info_5g(O1W_TLV_WRITER *w, O1W_BOOL support_he_eht)
{
    static const O1W_WIRE_CHANNEL_MAPPING ch5g[24] = {
        { 36U, 5180U }, { 40U, 5200U }, { 44U, 5220U }, { 48U, 5240U },
        { 52U, 5260U }, { 56U, 5280U }, { 60U, 5300U }, { 64U, 5320U },
        { 100U, 5500U }, { 104U, 5520U }, { 108U, 5540U }, { 112U, 5560U },
        { 116U, 5580U }, { 120U, 5600U }, { 124U, 5620U }, { 128U, 5640U },
        { 132U, 5660U }, { 136U, 5680U }, { 140U, 5700U }, { 149U, 5745U },
        { 153U, 5765U }, { 157U, 5785U }, { 161U, 5805U }, { 165U, 5825U },
    };
    static const O1W_U32 widths5g[4] = { 20U, 40U, 80U, 160U };
    O1W_U32 phys[5];
    O1W_U32 nphys = 0;
    O1W_WIRE_BAND_CAPS bc;
    O1W_TLV_MARK m;

    phys[nphys++] = O1W_PHY_TYPE_OFDM;
    phys[nphys++] = O1W_PHY_TYPE_HT;
    phys[nphys++] = O1W_PHY_TYPE_VHT;
    if (support_he_eht) {
        phys[nphys++] = O1W_PHY_TYPE_HE;
        phys[nphys++] = O1W_PHY_TYPE_EHT;
    }

    bc.BandID = O1W_BAND_ID_5000;
    bc.BandState = 1U;

    o1w_tlv_begin_container(w, O1W_TLV_BAND_INFO, &m);
    o1w_tlv_write_raw(w, O1W_TLV_BAND_CAPABILITIES, &bc, (O1W_U32)sizeof(bc));
    o1w_tlv_write_raw(w, O1W_TLV_PHY_TYPE_LIST, phys, nphys * 4U);
    o1w_tlv_write_raw(w, O1W_TLV_CHANNEL_LIST, ch5g, (O1W_U32)sizeof(ch5g));
    o1w_tlv_write_raw(w, O1W_TLV_CHANNEL_WIDTH_LIST, widths5g, (O1W_U32)sizeof(widths5g));
    o1w_tlv_end_container(w, &m);
}

static void encode_band_info_6g(O1W_TLV_WRITER *w)
{
    /* Key 6 GHz PSC (Preferred Scanning Channels) for Wi-Fi 6E/7 */
    static const O1W_WIRE_CHANNEL_MAPPING ch6g[8] = {
        { 5U, 5975U }, { 21U, 6055U }, { 37U, 6135U }, { 53U, 6215U },
        { 69U, 6295U }, { 85U, 6375U }, { 101U, 6455U }, { 117U, 6535U },
    };
    static const O1W_U32 widths6g[4] = { 20U, 40U, 80U, 160U };
    static const O1W_U32 phys6g[2] = { O1W_PHY_TYPE_HE, O1W_PHY_TYPE_EHT };
    O1W_WIRE_BAND_CAPS bc;
    O1W_TLV_MARK m;

    bc.BandID = O1W_BAND_ID_6000;
    bc.BandState = 1U;

    o1w_tlv_begin_container(w, O1W_TLV_BAND_INFO, &m);
    o1w_tlv_write_raw(w, O1W_TLV_BAND_CAPABILITIES, &bc, (O1W_U32)sizeof(bc));
    o1w_tlv_write_raw(w, O1W_TLV_PHY_TYPE_LIST, phys6g, (O1W_U32)sizeof(phys6g));
    o1w_tlv_write_raw(w, O1W_TLV_CHANNEL_LIST, ch6g, (O1W_U32)sizeof(ch6g));
    o1w_tlv_write_raw(w, O1W_TLV_CHANNEL_WIDTH_LIST, widths6g, (O1W_U32)sizeof(widths6g));
    o1w_tlv_end_container(w, &m);
}

O1W_U32 o1w_tlv_encode_adapter_capabilities(
    O1W_U8 *buf, O1W_U32 cap, const O1W_WDI_MESSAGE_HEADER *req_hdr,
    const O1W_CAPABILITIES_CFG *cfg, O1W_U32 *bytes_needed)
{
    O1W_TLV_WRITER w;
    O1W_TLV_MARK m_comm, m_if, m_sta, m_ap, m_virt, m_p2p, m_dp;
    O1W_WIRE_INTERFACE_CAPS_V1_1_8 ic;
    O1W_WIRE_STATION_CAPS_V1_1_9 sc;
    O1W_WIRE_AP_CAPS apc;
    O1W_WIRE_VIRTUALIZATION_CAPS vc;
    O1W_WIRE_P2P_CAPS_V1_1 p2pc;
    O1W_WIRE_DATAPATH_CAPS dpc;
    O1W_WIRE_ALGO_PAIR ucast[12];
    O1W_WIRE_ALGO_PAIR mcast[12];
    O1W_WIRE_ALGO_PAIR mgmt[4];
    O1W_U32 nu = 0, nm = 0, nmg = 0;
    O1W_U32 peer_ver, ic_len, sc_len, p2p_len;
    O1W_U8 p2p_if_mac[6];
    const char *fw_str;
    O1W_U32 fw_len;
    static const O1W_U8 country[3] = { '0', '0', 0 };

    if (!cfg) {
        return 0U;
    }
    peer_ver = cfg->peer_wdi_version ? cfg->peer_wdi_version : O1W_WDI_VERSION_1_1_12;
    o1w_tlv_writer_init(&w, buf, cap);

    o1w_tlv_write_msg_hdr(
        &w,
        req_hdr ? req_hdr->PortId : O1W_WDI_PORT_ID_ADAPTER,
        O1W_NDIS_STATUS_SUCCESS,
        req_hdr ? req_hdr->TransactionId : 0U,
        req_hdr ? req_hdr->IhvSpecificId : 0U);

    /* 1. CommunicationAttributes (0x20) */
    o1w_tlv_begin_container(&w, O1W_TLV_COMMUNICATION_CONFIG_ATTRIBUTES, &m_comm);
    o1w_tlv_write_u32(&w, O1W_TLV_COMMUNICATION_CAPABILITIES, 8192U); /* MaxCommandSize */
    o1w_tlv_end_container(&w, &m_comm);

    /* 2. InterfaceAttributes (0x21) */
    wdi_zero(&ic, sizeof(ic));
    ic.MTUSize = 1500U;
    ic.MaxMultiCastListSize = 32U;
    ic.BackFillSize = 64U; /* headroom for MT6639 TXD / NDIS */
    wdi_copy(ic.Address, cfg->mac_addr, 6U);
    ic.MaxTxRate = cfg->max_tx_rate_kbps ? cfg->max_tx_rate_kbps : 1201000U;
    ic.MaxRxRate = cfg->max_rx_rate_kbps ? cfg->max_rx_rate_kbps : 1201000U;
    ic.HardwareRadioState = cfg->hw_radio_on ? 1U : 0U;
    ic.SoftwareRadioState = cfg->sw_radio_on ? 1U : 0U;
    ic.SupportPLR = 0U;
    ic.SupportFLR = 0U;
    ic.ActionFramesSupported = 0U;
    ic.NumRxStreams = cfg->num_rx_streams ? cfg->num_rx_streams : 2U;
    ic.NumTxStreams = cfg->num_tx_streams ? cfg->num_tx_streams : 2U;
    ic.NumChannels = 1U;
    ic.AntennaDiversity = 1U;
    ic.Support_eCSA = 0U;
    ic.MACAddressRandomization = 0U;
    ic.BluetoothCoexistenceSupport = 1U; /* PERFORMANCE_MAINTAINED */
    ic.SupportsNonWdiOidRequests = 0U;
    ic.FastTransitionSupported = 0U;
    ic.MU_MIMOSupported = 1U;
    ic.CannotSupportMiracastSink = 1U;
    ic.BSSTransitionSupported = 0U;
    ic.IPDockingSupported = 0U;
    ic.SAEAuthenticationSupported = cfg->support_wpa3_sae ? 1U : 0U;
    ic.MBOSupported = 0U;
    ic.BeaconReportsImplemented = 0U;

    /* Exact versioned wire length per WABIModel.xml */
    if (peer_ver >= O1W_WDI_VERSION_1_1_8) {
        ic_len = 54U;
    } else if (peer_ver >= O1W_WDI_VERSION_1_0_20) {
        ic_len = 51U;
    } else if (peer_ver >= O1W_WDI_VERSION_1_0_1) {
        ic_len = 50U;
    } else {
        ic_len = 49U;
    }

    fw_str = cfg->fw_version ? cfg->fw_version : "MT6639-O1-WDI-1.1.12";
    fw_len = wdi_strlen(fw_str) + 1U; /* include NUL for WDI_STRING_Z */

    o1w_tlv_begin_container(&w, O1W_TLV_INTERFACE_ATTRIBUTES, &m_if);
    o1w_tlv_write_raw(&w, O1W_TLV_INTERFACE_CAPABILITIES, &ic, ic_len);
    o1w_tlv_write_raw(&w, O1W_TLV_FIRMWARE_VERSION, fw_str, fw_len);
    o1w_tlv_end_container(&w, &m_if);

    /* 3. StationAttributes (0x22) */
    wdi_zero(&sc, sizeof(sc));
    sc.ScanSSIDListSize = O1W_MAX_SCAN_SSIDS;
    sc.DesiredBSSIDListSize = 8U;
    sc.DesiredSSIDListSize = 4U;
    sc.PrivacyExemptionListSize = O1W_MAX_PRIVACY_EXEMPT;
    sc.KeyMappingTableSize = 16U;
    sc.DefaultKeyTableSize = 4U;
    sc.WEPKeyValueMaxLength = 13U;
    sc.MaxNumPerSTA = 1U;
    sc.SupportedQOSFlags = O1W_QOS_PROTOCOL_WMM;
    sc.HostFIPSModeImplemented = 0U;
    sc.MFPCapable = cfg->support_wpa3_sae ? 1U : 0U;
    sc.AutoPowerSaveMode = 0U;
    sc.BSSListCachemanagement = 0U;
    sc.ConnectBSSSelectionOverride = 0U;
    sc.uMaxNetworkOffloadListSize = 0U;
    sc.HESSIDConnectionSupported = 0U;
    sc.DisconnectedStandbySupported = 0U;
    sc.FTMAsInitiatorSupport = 0U;
    sc.FTMNumberOfSupportedTargets = 0U;
    sc.HostWPA3FIPSModeEnabled = 0U;

    if (peer_ver >= O1W_WDI_VERSION_1_1_9) {
        sc_len = 50U;
    } else if (peer_ver >= O1W_WDI_VERSION_1_1_8) {
        sc_len = 49U;
    } else {
        sc_len = 44U;
    }

    /* Unicast & Multicast auth/cipher pairs */
    ucast[nu].AuthAlgorithm = O1W_AUTH_OPEN;     ucast[nu++].CipherAlgorithm = O1W_CIPHER_NONE;
    ucast[nu].AuthAlgorithm = O1W_AUTH_RSNA_PSK; ucast[nu++].CipherAlgorithm = O1W_CIPHER_CCMP;
    ucast[nu].AuthAlgorithm = O1W_AUTH_RSNA;     ucast[nu++].CipherAlgorithm = O1W_CIPHER_CCMP;
    ucast[nu].AuthAlgorithm = O1W_AUTH_WPA_PSK;  ucast[nu++].CipherAlgorithm = O1W_CIPHER_CCMP;
    if (cfg->support_wpa3_sae) {
        ucast[nu].AuthAlgorithm = O1W_AUTH_WPA3_SAE; ucast[nu++].CipherAlgorithm = O1W_CIPHER_CCMP;
        ucast[nu].AuthAlgorithm = O1W_AUTH_WPA3_SAE; ucast[nu++].CipherAlgorithm = O1W_CIPHER_GCMP;
        ucast[nu].AuthAlgorithm = O1W_AUTH_WPA3_SAE; ucast[nu++].CipherAlgorithm = O1W_CIPHER_GCMP_256;
        ucast[nu].AuthAlgorithm = O1W_AUTH_OWE;      ucast[nu++].CipherAlgorithm = O1W_CIPHER_CCMP;
    }

    mcast[nm].AuthAlgorithm = O1W_AUTH_OPEN;     mcast[nm++].CipherAlgorithm = O1W_CIPHER_NONE;
    mcast[nm].AuthAlgorithm = O1W_AUTH_RSNA_PSK; mcast[nm++].CipherAlgorithm = O1W_CIPHER_CCMP;
    mcast[nm].AuthAlgorithm = O1W_AUTH_RSNA_PSK; mcast[nm++].CipherAlgorithm = O1W_CIPHER_TKIP;
    mcast[nm].AuthAlgorithm = O1W_AUTH_RSNA;     mcast[nm++].CipherAlgorithm = O1W_CIPHER_CCMP;
    mcast[nm].AuthAlgorithm = O1W_AUTH_WPA_PSK;  mcast[nm++].CipherAlgorithm = O1W_CIPHER_CCMP;
    mcast[nm].AuthAlgorithm = O1W_AUTH_WPA_PSK;  mcast[nm++].CipherAlgorithm = O1W_CIPHER_TKIP;
    if (cfg->support_wpa3_sae) {
        mcast[nm].AuthAlgorithm = O1W_AUTH_WPA3_SAE; mcast[nm++].CipherAlgorithm = O1W_CIPHER_CCMP;
        mcast[nm].AuthAlgorithm = O1W_AUTH_WPA3_SAE; mcast[nm++].CipherAlgorithm = O1W_CIPHER_GCMP;
        mcast[nm].AuthAlgorithm = O1W_AUTH_WPA3_SAE; mcast[nm++].CipherAlgorithm = O1W_CIPHER_GCMP_256;
        mcast[nm].AuthAlgorithm = O1W_AUTH_OWE;      mcast[nm++].CipherAlgorithm = O1W_CIPHER_CCMP;
    }

    o1w_tlv_begin_container(&w, O1W_TLV_STATION_ATTRIBUTES, &m_sta);
    o1w_tlv_write_raw(&w, O1W_TLV_STATION_CAPABILITIES, &sc, sc_len);
    o1w_tlv_write_raw(&w, O1W_TLV_UNICAST_ALGORITHM_LIST, ucast, nu * (O1W_U32)sizeof(O1W_WIRE_ALGO_PAIR));
    o1w_tlv_write_raw(&w, O1W_TLV_MULTICAST_DATA_ALGORITHM_LIST, mcast, nm * (O1W_U32)sizeof(O1W_WIRE_ALGO_PAIR));
    if (cfg->support_wpa3_sae) {
        mgmt[nmg].AuthAlgorithm = O1W_AUTH_RSNA_PSK; mgmt[nmg++].CipherAlgorithm = O1W_CIPHER_BIP;
        mgmt[nmg].AuthAlgorithm = O1W_AUTH_WPA3_SAE; mgmt[nmg++].CipherAlgorithm = O1W_CIPHER_BIP;
        mgmt[nmg].AuthAlgorithm = O1W_AUTH_WPA3_SAE; mgmt[nmg++].CipherAlgorithm = O1W_CIPHER_BIP_GMAC_256;
        o1w_tlv_write_raw(&w, O1W_TLV_MULTICAST_MGMT_ALGORITHM_LIST, mgmt, nmg * (O1W_U32)sizeof(O1W_WIRE_ALGO_PAIR));
    }
    o1w_tlv_end_container(&w, &m_sta);

    /* 3b. APAttributes (0x23) — required by vwififlt.sys FilterAttach */
    wdi_zero(&apc, sizeof(apc));
    apc.ScanSSIDListSize                   = 8U;
    apc.DesiredSSIDListSize                = 4U;
    apc.PrivacyExemptionListSize           = 8U;
    apc.AssociationTableSize               = 8U;
    apc.KeyMappingTableSize                = 16U;
    apc.DefaultKeyTableSize                = 4U;
    apc.WEPKeyValueMaxLength               = 13U;
    apc.HostFIPSModeImplemented            = 0U;
    o1w_tlv_begin_container(&w, O1W_TLV_AP_ATTRIBUTES, &m_ap);
    o1w_tlv_write_raw(&w, O1W_TLV_AP_CAPABILITIES, &apc, (O1W_U32)sizeof(apc));
    o1w_tlv_write_raw(&w, O1W_TLV_UNICAST_ALGORITHM_LIST, ucast, nu * (O1W_U32)sizeof(O1W_WIRE_ALGO_PAIR));
    o1w_tlv_write_raw(&w, O1W_TLV_MULTICAST_DATA_ALGORITHM_LIST, mcast, nm * (O1W_U32)sizeof(O1W_WIRE_ALGO_PAIR));
    o1w_tlv_end_container(&w, &m_ap);

    /* 4. VirtualizationAttributes (0x24) — single STA port only (no AP / WFD Port 1 until STA verified) */
    wdi_zero(&vc, sizeof(vc));
    vc.ExtSTACount                            = 1U;
    vc.WiFiDirectGroupCount                   = 0U;
    vc.APCount                                = 0U;
    vc.SimultaneousGoCount                    = 0U;
    vc.SimultaneousMultiChannelOperationLimit = 1U;
    vc.SimultaneousSTAWFDClientCount          = 0U;
    o1w_tlv_begin_container(&w, O1W_TLV_VIRTUALIZATION_ATTRIBUTES, &m_virt);
    o1w_tlv_write_raw(&w, O1W_TLV_VIRTUALIZATION_CAPABILITIES, &vc, (O1W_U32)sizeof(vc));
    o1w_tlv_end_container(&w, &m_virt);

    /* 4b. P2PAttributes (0x25) — enables WFD OpMode bits (0x74) for vwififlt.sys & nwifi.sys */
    wdi_zero(&p2pc, sizeof(p2pc));
    p2pc.ConcurrentGOCount              = 1U;
    p2pc.ConcurrentClientCount          = 1U;
    p2pc.WPSVersionSupport              = 2U;
    p2pc.MaxSecondaryDeviceTypeListSize = 4U;
    p2pc.DiscoveryFilterListSize        = 4U;
    p2pc.GOClientTableSize              = 4U;
    p2pc.ServiceNameDiscoveryBufferSize = 256U;
    p2pc.MaxNumberOfSupportedChannels   = 37U;
    wdi_copy(p2pc.DeviceAddress, cfg->mac_addr, 6U);
    p2pc.DeviceAddress[0] |= 0x02U;
    p2pc.DeviceAddress[5] ^= 0x01U;
    wdi_copy(p2p_if_mac, cfg->mac_addr, 6U);
    p2p_if_mac[0] |= 0x02U;
    p2p_if_mac[5] ^= 0x02U;
    p2p_len = (peer_ver >= O1W_WDI_VERSION_1_1_8) ? 41U : 38U;
    o1w_tlv_begin_container(&w, O1W_TLV_P2P_ATTRIBUTES, &m_p2p);
    o1w_tlv_write_raw(&w, O1W_TLV_P2P_CAPABILITIES, &p2pc, p2p_len);
    o1w_tlv_write_raw(&w, O1W_TLV_P2P_INTERFACE_ADDRESS_LIST, p2p_if_mac, 6U);
    o1w_tlv_end_container(&w, &m_p2p);

    /* 5. DatapathAttributes (0xB8) — PCIe Memory-Mapped, Host Queueing, 802.3 native! */
    wdi_zero(&dpc, sizeof(dpc));
    dpc.InterconnectType = O1W_WDI_INTERCONNECT_MEMORY_MAPPED;
    dpc.MaxNumPeers = 8U;
    dpc.TxTargetPriorityQueueing = 0U; /* Host Queueing: WdiWiFi calls TxDataSendHandler */
    dpc.TxMaxScatterGatherElementsPerFrame = 8U;
    dpc.TxExplicitSendCompleteFlagRequired = 1U; /* Fast-path: SendComplete only when bTxCompleteRequired=1 */
    dpc.TxMinEffectiveFrameSize = 64U;
    dpc.TxFrameSizeGranularity = 64U;
    dpc.RxTxForwarding = 0U;
    dpc.RxMaxThroughput = 2400U; /* Mbps */
    o1w_tlv_begin_container(&w, O1W_TLV_DATAPATH_ATTRIBUTES, &m_dp);
    o1w_tlv_write_raw(&w, O1W_TLV_DATAPATH_CAPABILITIES, &dpc, (O1W_U32)sizeof(dpc));
    o1w_tlv_end_container(&w, &m_dp);

    /* 6. BandInfo (0x27) multi-container */
    encode_band_info_2g(&w, cfg->support_he_eht);
    if (cfg->support_5ghz) {
        encode_band_info_5g(&w, cfg->support_he_eht);
    }
    if (cfg->support_6ghz && cfg->support_he_eht) {
        encode_band_info_6g(&w);
    }

    /* 7. PhyInfo (0x26) multi-container */
    encode_phy_info(&w, O1W_PHY_TYPE_HRDSSS);
    encode_phy_info(&w, O1W_PHY_TYPE_ERP);
    encode_phy_info(&w, O1W_PHY_TYPE_OFDM);
    encode_phy_info(&w, O1W_PHY_TYPE_HT);
    if (cfg->support_5ghz) {
        encode_phy_info(&w, O1W_PHY_TYPE_VHT);
    }
    if (cfg->support_he_eht) {
        encode_phy_info(&w, O1W_PHY_TYPE_HE);
        encode_phy_info(&w, O1W_PHY_TYPE_EHT);
    }

    /* 8. CountryRegionList (0x12) */
    o1w_tlv_write_raw(&w, O1W_TLV_COUNTRY_REGION_LIST, country, 3U);

    if (bytes_needed) {
        *bytes_needed = w.pos;
    }
    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_create_port_complete(
    O1W_U8 *buf, O1W_U32 cap, O1W_U32 tx_id, O1W_NDIS_STATUS status,
    O1W_WDI_PORT_ID port_id, const O1W_U8 mac[6])
{
    O1W_TLV_WRITER w;
    O1W_WIRE_PORT_ATTRIBUTES pa;

    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, status, tx_id, 0U);
    if (status == O1W_NDIS_STATUS_SUCCESS && mac) {
        wdi_copy(pa.MacAddress, mac, 6U);
        pa.PortNumber = port_id;
        o1w_tlv_write_raw(&w, O1W_TLV_PORT_ATTRIBUTES, &pa, (O1W_U32)sizeof(pa));
    }
    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_bss_entry_list(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    const O1W_BSS_DESC *entries, O1W_U32 count)
{
    O1W_TLV_WRITER w;
    O1W_U32 i;

    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(&w, port_id, O1W_NDIS_STATUS_SUCCESS,
                          O1W_WDI_TRANSACTION_ID_UNSOLICIT, 0U);

    for (i = 0; i < count; i++) {
        const O1W_BSS_DESC *e = &entries[i];
        O1W_TLV_MARK m_bss;
        O1W_WIRE_SIGNAL_INFO sig;
        O1W_WIRE_BSS_CHANNEL_INFO ch;
        O1W_WIRE_BSS_AGE_INFO age;

        sig.RSSI = e->rssi_dbm;
        sig.LinkQuality = (e->link_quality <= 100U) ? e->link_quality : 100U;
        ch.ChannelNumber = e->channel;
        ch.BandId = e->band_id;
        age.HostTimeStamp = e->host_timestamp;
        age.CachedInformation = 0U;

        o1w_tlv_begin_container(&w, O1W_TLV_BSS_ENTRY, &m_bss);
        o1w_tlv_write_raw(&w, O1W_TLV_BSSID, e->bssid, 6U);
        if (e->frame_body && e->frame_body_len > 0U) {
            o1w_tlv_write_raw(
                &w,
                e->is_probe_response ? O1W_TLV_PROBE_RESPONSE_FRAME : O1W_TLV_BEACON_FRAME,
                e->frame_body, e->frame_body_len);
        }
        o1w_tlv_write_raw(&w, O1W_TLV_BSS_ENTRY_SIGNAL_INFO, &sig, (O1W_U32)sizeof(sig));
        o1w_tlv_write_raw(&w, O1W_TLV_BSS_ENTRY_CHANNEL_INFO, &ch, (O1W_U32)sizeof(ch));
        o1w_tlv_write_raw(&w, O1W_TLV_BSS_ENTRY_AGE_INFO, &age, (O1W_U32)sizeof(age));
        o1w_tlv_end_container(&w, &m_bss);
    }

    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_association_result(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id, O1W_U32 tx_id,
    const O1W_ASSOC_RESULT_DESC *desc)
{
    O1W_TLV_WRITER w;
    O1W_TLV_MARK m_ar;
    O1W_WIRE_ASSOC_RESULT_PARAMS arp;
    O1W_U32 active_phy;

    if (!desc) {
        return 0U;
    }

    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(&w, port_id, O1W_NDIS_STATUS_SUCCESS, tx_id, 0U);

    wdi_zero(&arp, sizeof(arp));
    arp.AssociationStatus            = desc->assoc_status;
    arp.StatusCode                   = desc->dot11_status_code;
    arp.ReAssociation                = desc->reassociation ? 1U : 0U;
    arp.AuthAlgorithm                = desc->auth_algo;
    arp.UnicastCipherAlgorithm       = desc->ucast_cipher;
    arp.MulticastDataCipherAlgorithm = desc->mcast_data_cipher;
    arp.MulticastMgmtCipherAlgorithm = desc->mcast_mgmt_cipher;
    arp.FourAddressSupported         = 0U;
    arp.PortAuthorized               = desc->port_authorized ? 1U : 0U;
    arp.WMMQoSEnabled                = desc->wmm_qos_enabled ? 1U : 0U;
    arp.DSInfo                       = O1W_DS_CHANGED;
    arp.AssociationComebackTime      = 0U;
    arp.BandID                       = desc->band_id;
    arp.IHVAssociationStatus         = 0U;

    active_phy = desc->active_phy_type ? desc->active_phy_type : O1W_PHY_TYPE_HE;

    o1w_tlv_begin_container(&w, O1W_TLV_ASSOCIATION_RESULT, &m_ar);
    o1w_tlv_write_raw(&w, O1W_TLV_BSSID, desc->bssid, 6U);
    o1w_tlv_write_raw(&w, O1W_TLV_ASSOCIATION_RESULT_PARAMETERS, &arp, (O1W_U32)sizeof(arp));
    if (desc->assoc_req_body && desc->assoc_req_len > 0U) {
        o1w_tlv_write_raw(&w, O1W_TLV_ASSOCIATION_REQUEST_FRAME,
                          desc->assoc_req_body, desc->assoc_req_len);
    }
    if (desc->assoc_resp_body && desc->assoc_resp_len > 0U) {
        o1w_tlv_write_raw(&w, O1W_TLV_ASSOCIATION_RESPONSE_FRAME,
                          desc->assoc_resp_body, desc->assoc_resp_len);
    }
    if (desc->beacon_body && desc->beacon_len > 0U) {
        o1w_tlv_write_raw(&w, O1W_TLV_BEACON_PROBE_RESPONSE,
                          desc->beacon_body, desc->beacon_len);
    }
    /* Mandatory for WDI_VERSION >= 1.1.4 per WABIModel.xml */
    o1w_tlv_write_raw(&w, O1W_TLV_PHY_TYPE_LIST, &active_phy, 4U);
    o1w_tlv_end_container(&w, &m_ar);

    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_link_state_change(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    const O1W_U8 peer_mac[6], O1W_U32 tx_kbps, O1W_U32 rx_kbps, O1W_U8 link_quality)
{
    O1W_TLV_WRITER w;
    O1W_WIRE_LINK_STATE_CHANGE lsc;

    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(&w, port_id, O1W_NDIS_STATUS_SUCCESS,
                          O1W_WDI_TRANSACTION_ID_UNSOLICIT, 0U);
    wdi_copy(lsc.PeerMACAddress, peer_mac, 6U);
    lsc.TxLinkSpeed = tx_kbps;
    lsc.RxLinkSpeed = rx_kbps;
    lsc.LinkQuality = (link_quality <= 100U) ? link_quality : 100U;
    o1w_tlv_write_raw(&w, O1W_TLV_LINK_STATE_CHANGE_PARAMETERS, &lsc, (O1W_U32)sizeof(lsc));
    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_disassociation(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    const O1W_U8 bssid[6], O1W_U32 wabi_reason, O1W_BOOL need_peer_cleanup)
{
    O1W_TLV_WRITER w;
    O1W_WIRE_DISASSOC_IND_PARAMS dp;

    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(&w, port_id, O1W_NDIS_STATUS_SUCCESS,
                          O1W_WDI_TRANSACTION_ID_UNSOLICIT, 0U);
    wdi_copy(dp.MacAddress, bssid, 6U);
    dp.DisassociationWABIReason = wabi_reason;
    o1w_tlv_write_raw(&w, O1W_TLV_DISASSOCIATION_INDICATION_PARAMS, &dp, (O1W_U32)sizeof(dp));
    o1w_tlv_write_u8(&w, O1W_TLV_DISASSOCIATION_PARAMETERS, need_peer_cleanup ? 1U : 0U);
    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_radio_status(
    O1W_U8 *buf, O1W_U32 cap, O1W_BOOL hw_on, O1W_BOOL sw_on)
{
    O1W_TLV_WRITER w;
    O1W_WIRE_RADIO_STATUS rs;

    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(&w, O1W_WDI_PORT_ID_ADAPTER, O1W_NDIS_STATUS_SUCCESS,
                          O1W_WDI_TRANSACTION_ID_UNSOLICIT, 0U);
    rs.HardwareState = hw_on ? 1U : 0U;
    rs.SoftwareState = sw_on ? 1U : 0U;
    o1w_tlv_write_raw(&w, O1W_TLV_RADIO_STATE, &rs, (O1W_U32)sizeof(rs));
    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_statistics(
    O1W_U8 *buf, O1W_U32 cap, const O1W_WDI_MESSAGE_HEADER *req_hdr,
    const O1W_WIRE_MAC_STATS *mac_stats, const O1W_WIRE_PHY_STATS *phy_stats,
    O1W_U32 phy_count, O1W_U32 *bytes_needed)
{
    O1W_TLV_WRITER w;
    O1W_U32 i;

    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(
        &w,
        req_hdr ? req_hdr->PortId : O1W_WDI_PORT_ID_ADAPTER,
        O1W_NDIS_STATUS_SUCCESS,
        req_hdr ? req_hdr->TransactionId : 0U,
        req_hdr ? req_hdr->IhvSpecificId : 0U);

    if (mac_stats) {
        o1w_tlv_write_raw(&w, O1W_TLV_MAC_STATISTICS, mac_stats, (O1W_U32)sizeof(*mac_stats));
    }
    if (phy_stats) {
        for (i = 0; i < phy_count; i++) {
            o1w_tlv_write_raw(&w, O1W_TLV_PHY_STATISTICS, &phy_stats[i], (O1W_U32)sizeof(phy_stats[i]));
        }
    }
    if (bytes_needed) {
        *bytes_needed = w.pos;
    }
    return w.overflow ? 0U : w.pos;
}

O1W_U32 o1w_tlv_encode_empty_indication(
    O1W_U8 *buf, O1W_U32 cap, O1W_WDI_PORT_ID port_id,
    O1W_NDIS_STATUS status, O1W_U32 tx_id)
{
    O1W_TLV_WRITER w;
    o1w_tlv_writer_init(&w, buf, cap);
    o1w_tlv_write_msg_hdr(&w, port_id, status, tx_id, 0U);
    return w.overflow ? 0U : w.pos;
}

/* =========================================================================
 * 3. High-Level Decoders (ToIhv)
 * ========================================================================= */

O1W_NDIS_STATUS o1w_tlv_decode_create_port(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_CREATE_PORT *out)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;
    O1W_BOOL got_params = O1W_FALSE;

    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    wdi_zero(out, sizeof(*out));
    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_CREATE_PORT_PARAMETERS) {
            if (l != 6U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            out->op_mode_mask = rd_le16(v + 0U);
            out->ndis_port_number = rd_le32(v + 2U);
            got_params = O1W_TRUE;
        } else if (t == O1W_TLV_CREATE_PORT_MAC_ADDRESS) {
            if (l != 6U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            wdi_copy(out->mac_addr, v, 6U);
            out->has_mac = O1W_TRUE;
        }
    }
    if (c.malformed || !got_params) {
        return O1W_NDIS_STATUS_INVALID_DATA;
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_delete_port(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_WDI_PORT_ID *port_id)
{
    const O1W_U8 *v = (const O1W_U8 *)0;
    O1W_U16 l = 0;
    if (!port_id) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    if (!o1w_tlv_find(tlv_buf, tlv_len, O1W_TLV_DELETE_PORT_PARAMETERS, &v, &l) || l != 2U) {
        return O1W_NDIS_STATUS_INVALID_DATA;
    }
    *port_id = rd_le16(v);
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_dot11_reset(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_BOOL *set_default_mib,
    O1W_BOOL *has_new_mac, O1W_U8 new_mac[6])
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;
    O1W_BOOL got_reset = O1W_FALSE;

    if (set_default_mib) {
        *set_default_mib = O1W_FALSE;
    }
    if (has_new_mac) {
        *has_new_mac = O1W_FALSE;
    }
    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_DOT11_RESET_PARAMETERS) {
            if (l != 1U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            if (set_default_mib) {
                *set_default_mib = v[0] ? O1W_TRUE : O1W_FALSE;
            }
            got_reset = O1W_TRUE;
        } else if (t == O1W_TLV_CONFIGURED_MAC_ADDRESS) {
            if (l != 6U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            if (has_new_mac) {
                *has_new_mac = O1W_TRUE;
            }
            if (new_mac) {
                wdi_copy(new_mac, v, 6U);
            }
        }
    }
    if (c.malformed || !got_reset) {
        return O1W_NDIS_STATUS_INVALID_DATA;
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_scan_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_SCAN *out)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;

    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    wdi_zero(out, sizeof(*out));
    out->allowed_scan_type = O1W_SCAN_TYPE_AUTO;

    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_BSSID) {
            if (l != 6U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            wdi_copy(out->bssid, v, 6U);
        } else if (t == O1W_TLV_SSID) {
            if (l > O1W_MAX_SSID_LEN) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            if (out->ssid_count < O1W_MAX_SCAN_SSIDS) {
                out->ssids[out->ssid_count].len = (O1W_U8)l;
                if (l > 0U) {
                    wdi_copy(out->ssids[out->ssid_count].bytes, v, l);
                }
                out->ssid_count++;
            }
        } else if (t == O1W_TLV_SCAN_MODE) {
            if (l != 10U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            out->allowed_scan_type = rd_le32(v + 1U);
            out->scan_trigger = rd_le32(v + 6U);
        } else if (t == O1W_TLV_SCAN_DWELL_TIME) {
            if (l != 12U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            out->active_dwell_ms = rd_le32(v + 0U);
            out->passive_dwell_ms = rd_le32(v + 4U);
            out->max_scan_time_ms = rd_le32(v + 8U);
        } else if (t == O1W_TLV_BAND_CHANNEL) {
            O1W_TLV_CURSOR sub;
            O1W_U16 st = 0, sl = 0;
            const O1W_U8 *sv = (const O1W_U8 *)0;
            O1W_U32 band = O1W_BAND_ID_2400;
            o1w_tlv_cursor_init(&sub, v, l);
            while (o1w_tlv_next(&sub, &st, &sv, &sl)) {
                if (st == O1W_TLV_BANDID && sl == 4U) {
                    band = rd_le32(sv);
                } else if (st == O1W_TLV_CHANNEL_INFO_LIST && (sl % 4U) == 0U) {
                    O1W_U32 j, n = sl / 4U;
                    for (j = 0; j < n && out->channel_count < O1W_MAX_SCAN_CHANNELS; j++) {
                        out->channels[out->channel_count] = rd_le32(sv + j * 4U);
                        out->channel_bands[out->channel_count] = band;
                        out->channel_count++;
                    }
                }
            }
            if (sub.malformed) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
        }
    }
    return c.malformed ? O1W_NDIS_STATUS_INVALID_DATA : O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_connect_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_CONNECT *out)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;
    O1W_BOOL got_cp = O1W_FALSE;

    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    wdi_zero(out, sizeof(*out));
    out->auth_algo = O1W_AUTH_OPEN;
    out->ucast_cipher = O1W_CIPHER_NONE;
    out->mcast_cipher = O1W_CIPHER_NONE;

    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_CONNECT_PARAMETERS) {
            O1W_TLV_CURSOR sub;
            O1W_U16 st = 0, sl = 0;
            const O1W_U8 *sv = (const O1W_U8 *)0;
            got_cp = O1W_TRUE;
            o1w_tlv_cursor_init(&sub, v, l);
            while (o1w_tlv_next(&sub, &st, &sv, &sl)) {
                if (st == O1W_TLV_CONNECTION_SETTINGS) {
                    if (sl < 13U) {
                        return O1W_NDIS_STATUS_INVALID_DATA;
                    }
                    out->roam_request        = sv[0] ? O1W_TRUE : O1W_FALSE;
                    out->hidden_network      = sv[1] ? O1W_TRUE : O1W_FALSE;
                    out->exclude_unencrypted = sv[2] ? O1W_TRUE : O1W_FALSE;
                    out->mfp_enabled         = sv[3] ? O1W_TRUE : O1W_FALSE;
                } else if (st == O1W_TLV_SSID && !out->has_ssid) {
                    if (sl > O1W_MAX_SSID_LEN) {
                        return O1W_NDIS_STATUS_INVALID_DATA;
                    }
                    out->ssid.len = (O1W_U8)sl;
                    if (sl > 0U) {
                        wdi_copy(out->ssid.bytes, sv, sl);
                    }
                    out->has_ssid = O1W_TRUE;
                } else if (st == O1W_TLV_AUTH_ALGO_LIST && sl >= 4U) {
                    out->auth_algo = rd_le32(sv);
                } else if (st == O1W_TLV_UNICAST_CIPHER_ALGO_LIST && sl >= 4U) {
                    out->ucast_cipher = rd_le32(sv);
                } else if (st == O1W_TLV_MULTICAST_CIPHER_ALGO_LIST && sl >= 4U) {
                    out->mcast_cipher = rd_le32(sv);
                } else if (st == O1W_TLV_EXTRA_ASSOCIATION_REQUEST_IES) {
                    O1W_U32 copy_len = (sl <= O1W_MAX_IE_BYTES) ? sl : O1W_MAX_IE_BYTES;
                    if (copy_len > 0U) {
                        wdi_copy(out->extra_ies, sv, copy_len);
                    }
                    out->extra_ie_len = copy_len;
                }
            }
            if (sub.malformed) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
        } else if (t == O1W_TLV_CONNECT_BSS_ENTRY) {
            if (out->bss_count < O1W_MAX_CONNECT_BSS) {
                O1W_PARSED_CONNECT_BSS *b = &out->bss_list[out->bss_count];
                O1W_TLV_CURSOR sub;
                O1W_U16 st = 0, sl = 0;
                const O1W_U8 *sv = (const O1W_U8 *)0;
                wdi_zero(b, sizeof(*b));
                o1w_tlv_cursor_init(&sub, v, l);
                while (o1w_tlv_next(&sub, &st, &sv, &sl)) {
                    if (st == O1W_TLV_BSSID && sl == 6U) {
                        wdi_copy(b->bssid, sv, 6U);
                    } else if (st == O1W_TLV_BSS_ENTRY_SIGNAL_INFO && sl == 8U) {
                        b->rssi_dbm = (O1W_S32)rd_le32(sv);
                    } else if (st == O1W_TLV_BSS_ENTRY_CHANNEL_INFO && sl == 8U) {
                        b->channel = rd_le32(sv + 0U);
                        b->band_id = rd_le32(sv + 4U);
                    } else if (st == O1W_TLV_PMKID && sl == 16U) {
                        wdi_copy(b->pmkid, sv, 16U);
                        b->has_pmkid = O1W_TRUE;
                    }
                }
                if (sub.malformed) {
                    return O1W_NDIS_STATUS_INVALID_DATA;
                }
                out->bss_count++;
            }
        }
    }
    if (c.malformed || !got_cp) {
        return O1W_NDIS_STATUS_INVALID_DATA;
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_disconnect_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_U8 bssid[6], O1W_U16 *reason_80211)
{
    const O1W_U8 *v = (const O1W_U8 *)0;
    O1W_U16 l = 0;
    if (!o1w_tlv_find(tlv_buf, tlv_len, O1W_TLV_DISCONNECT_PARAMETERS, &v, &l) || l != 8U) {
        return O1W_NDIS_STATUS_INVALID_DATA;
    }
    if (bssid) {
        wdi_copy(bssid, v, 6U);
    }
    if (reason_80211) {
        *reason_80211 = rd_le16(v + 6U);
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_add_cipher_keys(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_ADD_KEYS *out)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;

    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    wdi_zero(out, sizeof(*out));

    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_SET_CIPHER_KEY_INFO) {
            O1W_PARSED_CIPHER_KEY *k;
            O1W_TLV_CURSOR sub;
            O1W_U16 st = 0, sl = 0;
            const O1W_U8 *sv = (const O1W_U8 *)0;
            O1W_BOOL got_type = O1W_FALSE;

            if (out->count >= O1W_MAX_CIPHER_KEYS) {
                return O1W_NDIS_STATUS_RESOURCES;
            }
            k = &out->keys[out->count];
            wdi_zero(k, sizeof(*k));

            o1w_tlv_cursor_init(&sub, v, l);
            while (o1w_tlv_next(&sub, &st, &sv, &sl)) {
                if (st == O1W_TLV_PEER_MAC_ADDRESS) {
                    if (sl != 6U) {
                        return O1W_NDIS_STATUS_INVALID_DATA;
                    }
                    wdi_copy(k->peer_mac, sv, 6U);
                    k->has_peer_mac = O1W_TRUE;
                } else if (st == O1W_TLV_CIPHER_KEY_ID) {
                    if (sl != 4U) {
                        return O1W_NDIS_STATUS_INVALID_DATA;
                    }
                    k->key_id = rd_le32(sv);
                } else if (st == O1W_TLV_CIPHER_KEY_TYPE_INFO) {
                    if (sl != 13U) {
                        return O1W_NDIS_STATUS_INVALID_DATA;
                    }
                    k->cipher_algo = rd_le32(sv + 0U);
                    k->direction   = rd_le32(sv + 4U);
                    k->is_static   = sv[8];
                    k->key_type    = rd_le32(sv + 9U);
                    got_type = O1W_TRUE;
                } else if (st == O1W_TLV_CIPHER_KEY_RSC) {
                    if (sl != 6U) {
                        return O1W_NDIS_STATUS_INVALID_DATA;
                    }
                    wdi_copy(k->rsc, sv, 6U);
                } else if (st == O1W_TLV_CIPHER_KEY_CCMP_KEY
                        || st == O1W_TLV_CIPHER_KEY_GCMP_KEY
                        || st == O1W_TLV_CIPHER_KEY_GCMP_256_KEY
                        || st == O1W_TLV_CIPHER_KEY_BIP_KEY
                        || st == O1W_TLV_CIPHER_KEY_BIP_GMAC_256_KEY
                        || st == O1W_TLV_CIPHER_KEY_WEP_KEY) {
                    if (sl == 0U || sl > O1W_MAX_KEY_BYTES) {
                        return O1W_NDIS_STATUS_INVALID_DATA;
                    }
                    wdi_copy(k->key_bytes, sv, sl);
                    k->key_len = sl;
                }
            }
            if (sub.malformed || !got_type) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            out->count++;
        }
    }
    return c.malformed ? O1W_NDIS_STATUS_INVALID_DATA : O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_delete_cipher_keys(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_DELETE_KEYS *out)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;

    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    wdi_zero(out, sizeof(*out));

    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_DELETE_CIPHER_KEY_INFO) {
            O1W_PARSED_CIPHER_KEY *k;
            O1W_TLV_CURSOR sub;
            O1W_U16 st = 0, sl = 0;
            const O1W_U8 *sv = (const O1W_U8 *)0;
            O1W_BOOL got_type = O1W_FALSE;

            if (out->count >= O1W_MAX_CIPHER_KEYS) {
                return O1W_NDIS_STATUS_RESOURCES;
            }
            k = &out->keys[out->count];
            wdi_zero(k, sizeof(*k));

            o1w_tlv_cursor_init(&sub, v, l);
            while (o1w_tlv_next(&sub, &st, &sv, &sl)) {
                if (st == O1W_TLV_PEER_MAC_ADDRESS && sl == 6U) {
                    wdi_copy(k->peer_mac, sv, 6U);
                    k->has_peer_mac = O1W_TRUE;
                } else if (st == O1W_TLV_CIPHER_KEY_ID && sl == 4U) {
                    k->key_id = rd_le32(sv);
                } else if (st == O1W_TLV_CIPHER_KEY_TYPE_INFO && sl == 13U) {
                    k->cipher_algo = rd_le32(sv + 0U);
                    k->direction   = rd_le32(sv + 4U);
                    k->is_static   = sv[8];
                    k->key_type    = rd_le32(sv + 9U);
                    got_type = O1W_TRUE;
                }
            }
            if (sub.malformed || !got_type) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            out->count++;
        }
    }
    return c.malformed ? O1W_NDIS_STATUS_INVALID_DATA : O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_privacy_exemptions(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_PRIVACY_EXEMPT *out)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;

    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    wdi_zero(out, sizeof(*out));

    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_PRIVACY_EXEMPTION_ENTRY) {
            if (l != 10U) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
            if (out->count < O1W_MAX_PRIVACY_EXEMPT) {
                out->entries[out->count].ethertype_be = rd_le16(v + 0U);
                out->entries[out->count].action       = rd_le32(v + 2U);
                out->entries[out->count].packet_type  = rd_le32(v + 6U);
                out->count++;
            }
        }
    }
    return c.malformed ? O1W_NDIS_STATUS_INVALID_DATA : O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_abort_task(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_WIRE_CANCEL_PARAMS *out)
{
    const O1W_U8 *v = (const O1W_U8 *)0;
    O1W_U16 l = 0;
    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    if (!o1w_tlv_find(tlv_buf, tlv_len, O1W_TLV_CANCEL_PARAMETERS, &v, &l) || l != 10U) {
        return O1W_NDIS_STATUS_INVALID_DATA;
    }
    out->OriginalTaskOID       = rd_le32(v + 0U);
    out->OriginalTransactionId = rd_le32(v + 4U);
    out->OriginalPortId        = rd_le16(v + 8U);
    return O1W_NDIS_STATUS_SUCCESS;
}

O1W_NDIS_STATUS o1w_tlv_decode_sae_auth_params(
    const O1W_U8 *tlv_buf, O1W_U32 tlv_len, O1W_PARSED_SAE_PARAMS *out)
{
    O1W_TLV_CURSOR c;
    O1W_U16 t = 0, l = 0;
    const O1W_U8 *v = (const O1W_U8 *)0;
    O1W_BOOL got_bssid = O1W_FALSE, got_req = O1W_FALSE;

    if (!out) {
        return O1W_NDIS_STATUS_INVALID_PARAMETER;
    }
    wdi_zero(out, sizeof(*out));

    o1w_tlv_cursor_init(&c, tlv_buf, tlv_len);
    while (o1w_tlv_next(&c, &t, &v, &l)) {
        if (t == O1W_TLV_BSSID && l == 6U) {
            wdi_copy(out->bssid, v, 6U);
            got_bssid = O1W_TRUE;
        } else if (t == O1W_TLV_SAE_REQUEST_TYPE && l == 4U) {
            out->request_type = rd_le32(v);
            got_req = O1W_TRUE;
        } else if (t == O1W_TLV_SAE_STATUS && l == 4U) {
            out->sae_status = rd_le32(v);
        } else if (t == O1W_TLV_SAE_COMMIT_REQUEST) {
            O1W_TLV_CURSOR sub;
            O1W_U16 st = 0, sl = 0;
            const O1W_U8 *sv = (const O1W_U8 *)0;
            o1w_tlv_cursor_init(&sub, v, l);
            while (o1w_tlv_next(&sub, &st, &sv, &sl)) {
                if (st == O1W_TLV_SAE_FINITE_CYCLIC_GROUP && sl == 2U) {
                    out->group_id = rd_le16(sv);
                } else if (st == O1W_TLV_SAE_SCALAR && sl <= sizeof(out->scalar)) {
                    wdi_copy(out->scalar, sv, sl);
                    out->scalar_len = sl;
                } else if (st == O1W_TLV_SAE_ELEMENT && sl <= sizeof(out->element)) {
                    wdi_copy(out->element, sv, sl);
                    out->element_len = sl;
                }
            }
            if (sub.malformed) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
        } else if (t == O1W_TLV_SAE_CONFIRM_REQUEST) {
            O1W_TLV_CURSOR sub;
            O1W_U16 st = 0, sl = 0;
            const O1W_U8 *sv = (const O1W_U8 *)0;
            o1w_tlv_cursor_init(&sub, v, l);
            while (o1w_tlv_next(&sub, &st, &sv, &sl)) {
                if (st == O1W_TLV_SAE_SEND_CONFIRM && sl == 2U) {
                    out->send_confirm = rd_le16(sv);
                } else if (st == O1W_TLV_SAE_CONFIRM && sl <= sizeof(out->confirm)) {
                    wdi_copy(out->confirm, sv, sl);
                    out->confirm_len = sl;
                }
            }
            if (sub.malformed) {
                return O1W_NDIS_STATUS_INVALID_DATA;
            }
        }
    }
    if (c.malformed || !got_bssid || !got_req) {
        return O1W_NDIS_STATUS_INVALID_DATA;
    }
    return O1W_NDIS_STATUS_SUCCESS;
}

/* =========================================================================
 * 4. 802.11 Beacon Frame Body Builder (12B Fixed + Standard IEs)
 * ========================================================================= */

O1W_U32 o1w_build_beacon_body_ex(
    O1W_U8 *out, O1W_U32 cap, const O1W_U8 *ssid, O1W_U8 ssid_len,
    O1W_U8 channel, O1W_BOOL wpa2_rsn, O1W_BOOL wpa3_sae, O1W_U8 group_cipher, O1W_U64 tsf)
{
    static const O1W_U8 supp_rates[10] = {
        0x01U, 0x08U, 0x82U, 0x84U, 0x8BU, 0x96U, 0x24U, 0x30U, 0x48U, 0x6CU
    };
    static const O1W_U8 supp_rates_5g[10] = {
        0x01U, 0x08U, 0x8CU, 0x12U, 0x98U, 0x24U, 0xB0U, 0x48U, 0x60U, 0x6CU
    };
    /* Standard RSN IE: WPA2-PSK CCMP pairwise + AP's actual group cipher (TKIP=0x02 or CCMP=0x04) */
    O1W_U8 rsn_wpa2[22] = {
        0x30U, 0x14U, 0x01U, 0x00U,
        0x00U, 0x0FU, 0xACU, (O1W_U8)((group_cipher == 2U) ? 0x02U : 0x04U),
        0x01U, 0x00U, 0x00U, 0x0FU, 0xACU, 0x04U, /* Pairwise: CCMP */
        0x01U, 0x00U, 0x00U, 0x0FU, 0xACU, 0x02U, /* AKM: PSK */
        0x00U, 0x00U
    };
    /* Standard RSN IE: WPA3-SAE CCMP + PMF Required (AKM 00-0F-AC:08) */
    static const O1W_U8 rsn_wpa3[22] = {
        0x30U, 0x14U, 0x01U, 0x00U,
        0x00U, 0x0FU, 0xACU, 0x04U,
        0x01U, 0x00U, 0x00U, 0x0FU, 0xACU, 0x04U,
        0x01U, 0x00U, 0x00U, 0x0FU, 0xACU, 0x08U, /* AKM: SAE */
        0xC0U, 0x00U /* MFPC | MFPR */
    };
    O1W_U32 pos = 0U;
    O1W_U16 cap_info = 0x0421U; /* ESS | ShortPreamble | ShortSlot */
    O1W_U32 need;

    if (ssid_len > O1W_MAX_SSID_LEN) {
        return 0U;
    }
    if (wpa2_rsn || wpa3_sae) {
        cap_info |= 0x0010U; /* Privacy bit */
    }
    need = 12U + (2U + ssid_len) + 10U + 3U + ((wpa2_rsn || wpa3_sae) ? 22U : 0U);
    if (!out || cap < need) {
        return 0U;
    }
    wr_le64(out + pos, tsf); pos += 8U;
    wr_le16(out + pos, 100U); pos += 2U; /* Beacon Interval = 100 TU */
    wr_le16(out + pos, cap_info); pos += 2U;

    /* SSID IE (ID=0) */
    out[pos++] = 0x00U;
    out[pos++] = ssid_len;
    if (ssid_len > 0U && ssid) {
        wdi_copy(out + pos, ssid, ssid_len);
        pos += ssid_len;
    }

    /* Supported Rates IE (ID=1): 5 GHz OFDM vs 2.4 GHz DSSS/ERP */
    wdi_copy(out + pos, (channel > 14U) ? supp_rates_5g : supp_rates, 10U);
    pos += 10U;

    /* DS Parameter Set IE (ID=3) */
    out[pos++] = 0x03U;
    out[pos++] = 0x01U;
    out[pos++] = channel;

    if (wpa3_sae) {
        wdi_copy(out + pos, rsn_wpa3, 22U);
        pos += 22U;
    } else if (wpa2_rsn) {
        wdi_copy(out + pos, rsn_wpa2, 22U);
        pos += 22U;
    }
    return pos;
}

O1W_U32 o1w_build_beacon_body(
    O1W_U8 *out, O1W_U32 cap, const O1W_U8 *ssid, O1W_U8 ssid_len,
    O1W_U8 channel, O1W_BOOL wpa2_rsn, O1W_BOOL wpa3_sae, O1W_U64 tsf)
{
    return o1w_build_beacon_body_ex(out, cap, ssid, ssid_len, channel, wpa2_rsn, wpa3_sae, 4U, tsf);
}
