/*
 * o1dp_pd.h - Freestanding Pure C11 SC6601A TCPC (I2C6 @ 0x62) & USB-PD DP Alt-Mode Engine
 *
 * Verified strictly against jinghu stock binaries:
 *   - tcpc_sc660x.ko (VID 0x311C, PID 0x6600/0x6610, and all 4 mandatory Southchip quirks:
 *       1) TX_BYTE_CNT @ 0x51 = 6 + 4*NDO (+4 for CRC32!), single block write of 3+4*NDO bytes
 *       2) SET_MSG_HEADER writes 0x2E = 0x02 AND 2B LE to 0x52 = (pr<<8)|(dr<<5)
 *       3) get_cc DRP filter: if DRP && CONNECT_RESULT && (cc1+cc2)>=3, mask 1->0
 *       4) Exact init: 0x19=0x01, 0xA0=0x01, 0xE7=0x4E, 0xEC..ED={0x00,0x64}, 0x1A=0x0A,
 *          0x23=0x33, 0xA2=0x04, 0xA3..A4=0x014A, alerts W1C, masks 0x14=0x04, 0x12=0x067F,
 *          0x15=0x82, 0x99=0x02, 0x9B=0x20)
 *   - external_tcpc.ko (SVDM Discover Identity -> Discover SVIDs -> Discover Modes ->
 *       Enter Mode 0xFF01 -> DP Status Update -> DP Configure Pin C/D/E -> HPD state)
 *
 * Supports BOTH peer types:
 *   - Bus-powered Type-C monitor / Type-C-to-DP adapter (presents Rd -> tablet acts as Source+DFP)
 *   - Self-powered Type-C PD monitor (presents Rp -> tablet accepts 5V PDO, DR_Swaps to DFP, runs SVDM)
 */

#ifndef O1DP_PD_H
#define O1DP_PD_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O1PD_TCPC_BUS               6u
#define O1PD_TCPC_ADDR              0x62u
#define O1PD_SC6601A_VID            0x311Cu

/* Standard TCPCI registers */
#define O1PD_REG_VENDOR_ID          0x00u
#define O1PD_REG_PRODUCT_ID         0x02u
#define O1PD_REG_DEVICE_ID          0x04u
#define O1PD_REG_ALERT              0x10u
#define O1PD_REG_ALERT_MASK         0x12u
#define O1PD_REG_PWR_STATUS_MASK    0x14u
#define O1PD_REG_FLT_STATUS_MASK    0x15u
#define O1PD_REG_TCPC_CTRL          0x19u
#define O1PD_REG_ROLE_CTRL          0x1Au
#define O1PD_REG_PWR_CTRL           0x1Cu
#define O1PD_REG_CC_STATUS          0x1Du
#define O1PD_REG_PWR_STATUS         0x1Eu
#define O1PD_REG_FLT_STATUS         0x1Fu
#define O1PD_REG_COMMAND            0x23u
#define O1PD_REG_MSG_HDR_INFO       0x2Eu
#define O1PD_REG_RX_DETECT          0x2Fu
#define O1PD_REG_RX_BYTE_CNT        0x30u
#define O1PD_REG_RX_DATA            0x34u
#define O1PD_REG_TRANSMIT           0x50u
#define O1PD_REG_TX_BYTE_CNT        0x51u
#define O1PD_REG_SC_MSG_HDR_ROLE    0x52u /* Southchip Quirk #2: 2B LE (pr<<8)|(dr<<5) */

/* SC6601A vendor registers */
#define O1PD_REG_SC_VEND_CTRL       0x90u
#define O1PD_REG_SC_VEND_PWR        0x97u
#define O1PD_REG_SC_VEND_ALERT      0x98u
#define O1PD_REG_SC_VEND_ALERT_MSK  0x99u
#define O1PD_REG_SC_VEND_9B         0x9Bu
#define O1PD_REG_SC_SW_RESET        0xA0u
#define O1PD_REG_SC_VEND_A2         0xA2u
#define O1PD_REG_SC_DRP_DUTY        0xA3u
#define O1PD_REG_SC_CONT_TIME       0xE7u
#define O1PD_REG_SC_TX_DISCARD      0xECu

/* ALERT bits */
#define O1PD_ALERT_CC_STATUS        (1u << 0)
#define O1PD_ALERT_PWR_STATUS       (1u << 1)
#define O1PD_ALERT_RX_SOP           (1u << 2)
#define O1PD_ALERT_RX_HARD_RESET    (1u << 3)
#define O1PD_ALERT_TX_FAILED        (1u << 4)
#define O1PD_ALERT_TX_DISCARDED     (1u << 5)
#define O1PD_ALERT_TX_SUCCESS       (1u << 6)
#define O1PD_ALERT_FAULT            (1u << 9)
#define O1PD_ALERT_RX_BUF_OVF       (1u << 10)

/* Commands */
#define O1PD_CMD_ENABLE_VBUS_DET    0x33u
#define O1PD_CMD_LOOK4CONNECTION    0x99u

/* USB-PD Control Message Types (NDO == 0) */
#define O1PD_CTRL_GOODCRC           0x01u
#define O1PD_CTRL_ACCEPT            0x03u
#define O1PD_CTRL_REJECT            0x04u
#define O1PD_CTRL_PING              0x05u
#define O1PD_CTRL_PS_RDY            0x06u
#define O1PD_CTRL_GET_SRC_CAP       0x07u
#define O1PD_CTRL_GET_SNK_CAP       0x08u
#define O1PD_CTRL_DR_SWAP           0x09u
#define O1PD_CTRL_PR_SWAP           0x0Au
#define O1PD_CTRL_VCONN_SWAP        0x0Bu
#define O1PD_CTRL_WAIT              0x0Cu
#define O1PD_CTRL_SOFT_RESET        0x0Du

/* USB-PD Data Message Types (NDO >= 1) */
#define O1PD_DATA_SRC_CAP           0x01u
#define O1PD_DATA_REQUEST           0x02u
#define O1PD_DATA_SNK_CAP           0x04u
#define O1PD_DATA_VDM               0x0Fu

/* SVDM SVIDs & Commands */
#define O1PD_SVID_PD                0xFF00u
#define O1PD_SVID_DP                0xFF01u
#define O1PD_VDM_DISC_IDENT         0x01u
#define O1PD_VDM_DISC_SVID          0x02u
#define O1PD_VDM_DISC_MODES         0x03u
#define O1PD_VDM_ENTER_MODE         0x04u
#define O1PD_VDM_EXIT_MODE          0x05u
#define O1PD_VDM_ATTENTION          0x06u
#define O1PD_VDM_DP_STATUS          0x10u
#define O1PD_VDM_DP_CONFIG          0x11u

#define O1PD_VDM_CMDTYPE_REQ        0u
#define O1PD_VDM_CMDTYPE_ACK        1u
#define O1PD_VDM_CMDTYPE_NAK        2u
#define O1PD_VDM_CMDTYPE_BUSY       3u

/* DP Pin Assignments (live.dts local caps: C=0x04, D=0x08, E=0x10) */
#define O1PD_DP_PIN_C               0x04u /* 4-lane DP */
#define O1PD_DP_PIN_D               0x08u /* 2-lane DP + USB3 */
#define O1PD_DP_PIN_E               0x10u /* 4-lane DP (legacy) */
#define O1PD_DP_PIN_F               0x20u /* 2-lane DP + USB3 (legacy) */
#define O1PD_LOCAL_DP_PINS          (O1PD_DP_PIN_C | O1PD_DP_PIN_D | O1PD_DP_PIN_E)

typedef enum {
    O1PD_OK                 =  0,
    O1PD_ERR_ARG            = -1,
    O1PD_ERR_I2C            = -2,
    O1PD_ERR_BAD_ID         = -3,
    O1PD_ERR_NO_CONNECT     = -4,
    O1PD_ERR_TX_FAIL        = -5,
    O1PD_ERR_RX_TIMEOUT     = -6,
    O1PD_ERR_NO_DP_SVID     = -7,
    O1PD_ERR_NO_DP_MODE     = -8,
    O1PD_ERR_VDM_REJECTED   = -9,
    O1PD_ERR_DR_SWAP_FAIL   = -10,
} O1PdStatus;

typedef struct {
    void *ctx;
    int  (*i2c_rd_blk)(void *ctx, uint8_t bus, uint8_t addr7, uint8_t reg, uint8_t *buf, uint32_t len);
    int  (*i2c_wr_blk)(void *ctx, uint8_t bus, uint8_t addr7, uint8_t reg, const uint8_t *buf, uint32_t len);
    void (*delay_us)(void *ctx, uint32_t us);
} O1PdOps;

typedef struct {
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t device_id;
    uint8_t  cc_status;
    uint8_t  pwr_status;
    uint8_t  cc1;
    uint8_t  cc2;
    uint8_t  attached;
    uint8_t  orientation;     /* 0=CC1 normal, 1=CC2 flipped */
    uint8_t  power_role;      /* 0=Sink, 1=Source */
    uint8_t  data_role;       /* 0=UFP, 1=DFP */
    uint8_t  spec_rev;        /* 1=PD2.0, 2=PD3.0 */
    uint8_t  msg_id;          /* 0..7 */
    uint8_t  dp_obj_pos;      /* 1..6 */
    uint8_t  dp_pin;          /* 0x04(C), 0x08(D), 0x10(E) */
    uint8_t  dp_is_4lane;     /* 1=4-lane DP, 0=2-lane USB+DP */
    uint8_t  dp_hpd_high;     /* Peer DP Status VDO1 bit 7 */
    uint8_t  dp_hpd_irq;      /* Peer DP Status VDO1 bit 8 */
    uint8_t  dp_configured;   /* 1 after DP Configure ACK */
    uint32_t peer_id_hdr;
    uint32_t peer_dp_mode_vdo;
    uint32_t peer_dp_status_vdo;
    uint32_t tx_count;
    uint32_t rx_count;
} O1PdState;

/* ---- Low-level register helpers ---- */

static inline int o1pd_rd8(const O1PdOps *ops, uint8_t reg, uint8_t *val) {
    return ops->i2c_rd_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, reg, val, 1u);
}

static inline int o1pd_wr8(const O1PdOps *ops, uint8_t reg, uint8_t val) {
    return ops->i2c_wr_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, reg, &val, 1u);
}

static inline int o1pd_rd16(const O1PdOps *ops, uint8_t reg, uint16_t *val) {
    uint8_t b[2] = { 0, 0 };
    if (ops->i2c_rd_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, reg, b, 2u) != 0) return -1;
    *val = (uint16_t)(((uint16_t)b[1] << 8) | b[0]);
    return 0;
}

static inline int o1pd_wr16(const O1PdOps *ops, uint8_t reg, uint16_t val) {
    uint8_t b[2] = { (uint8_t)(val & 0xFFu), (uint8_t)(val >> 8) };
    return ops->i2c_wr_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, reg, b, 2u);
}

/* Southchip Quirk #2: write 0x2E = 0x02 AND 2B LE to 0x52 = (pr<<8)|(dr<<5) */
static inline int o1pd_set_msg_header(const O1PdOps *ops, O1PdState *st, uint8_t pr, uint8_t dr) {
    st->power_role = pr ? 1u : 0u;
    st->data_role  = dr ? 1u : 0u;
    if (o1pd_wr8(ops, O1PD_REG_MSG_HDR_INFO, 0x02u) != 0) return -1;
    uint16_t role16 = (uint16_t)(((uint16_t)st->power_role << 8) | ((uint16_t)st->data_role << 5));
    return o1pd_wr16(ops, O1PD_REG_SC_MSG_HDR_ROLE, role16);
}

/* ---- Probe & Init (SC6601A Quirk #4 verified from tcpc_sc660x.ko) ---- */

static inline O1PdStatus o1pd_probe(const O1PdOps *ops, O1PdState *st) {
    if (!ops || !st || !ops->i2c_rd_blk || !ops->i2c_wr_blk || !ops->delay_us) return O1PD_ERR_ARG;
    if (o1pd_rd16(ops, O1PD_REG_VENDOR_ID, &st->vendor_id) != 0 ||
        o1pd_rd16(ops, O1PD_REG_PRODUCT_ID, &st->product_id) != 0 ||
        o1pd_rd16(ops, O1PD_REG_DEVICE_ID, &st->device_id) != 0) {
        return O1PD_ERR_I2C;
    }
    if (st->vendor_id != O1PD_SC6601A_VID || ((st->product_id & (uint16_t)~0x0010u) != 0x6600u)) {
        return O1PD_ERR_BAD_ID;
    }
    (void)o1pd_rd8(ops, O1PD_REG_CC_STATUS, &st->cc_status);
    (void)o1pd_rd8(ops, O1PD_REG_PWR_STATUS, &st->pwr_status);
    return O1PD_OK;
}

static inline O1PdStatus o1pd_init_tcpc(const O1PdOps *ops, O1PdState *st, int sw_reset) {
    O1PdStatus rc = o1pd_probe(ops, st);
    if (rc != O1PD_OK) return rc;

    if (sw_reset) {
        if (o1pd_wr8(ops, O1PD_REG_TCPC_CTRL, 0x01u) != 0 ||
            o1pd_wr8(ops, O1PD_REG_SC_SW_RESET, 0x01u) != 0) {
            return O1PD_ERR_I2C;
        }
        ops->delay_us(ops->ctx, 2000u);
    }

    /* subpmic_pd_hw_init timing params */
    uint8_t disc[2] = { 0x00u, 0x64u };
    if (o1pd_wr8(ops, O1PD_REG_SC_CONT_TIME, 0x4Eu) != 0 ||
        ops->i2c_wr_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, O1PD_REG_SC_TX_DISCARD, disc, 2u) != 0) {
        return O1PD_ERR_I2C;
    }

    /* sc660x_tcpc_init exact sequence */
    if (o1pd_wr8(ops, O1PD_REG_ROLE_CTRL, 0x0Au) != 0 ||           /* Rd/Rd */
        o1pd_wr8(ops, O1PD_REG_COMMAND, O1PD_CMD_ENABLE_VBUS_DET) != 0 ||
        o1pd_wr8(ops, O1PD_REG_SC_VEND_A2, 0x04u) != 0 ||
        o1pd_wr16(ops, O1PD_REG_SC_DRP_DUTY, 0x014Au) != 0 ||
        o1pd_wr16(ops, O1PD_REG_ALERT, 0xFFFFu) != 0 ||
        o1pd_wr8(ops, O1PD_REG_SC_VEND_ALERT, 0xFFu) != 0 ||
        o1pd_wr8(ops, O1PD_REG_FLT_STATUS, 0xFFu) != 0 ||
        o1pd_wr8(ops, O1PD_REG_PWR_STATUS_MASK, 0x04u) != 0 ||
        o1pd_wr16(ops, O1PD_REG_ALERT_MASK, 0x067Fu) != 0 ||
        o1pd_wr8(ops, O1PD_REG_FLT_STATUS_MASK, 0x82u) != 0 ||
        o1pd_wr8(ops, O1PD_REG_SC_VEND_ALERT_MSK, 0x02u) != 0 ||
        o1pd_wr8(ops, O1PD_REG_SC_VEND_9B, 0x20u) != 0) {
        return O1PD_ERR_I2C;
    }
    ops->delay_us(ops->ctx, 1000u);
    st->spec_rev = 2u; /* Start with PD 3.0, mirror peer if PD 2.0 */
    st->msg_id   = 0u;
    return O1PD_OK;
}

/* Southchip Quirk #3: filter CC status during DRP */
static inline void o1pd_decode_cc(uint8_t role_ctrl, uint8_t cc_status, uint8_t *cc1_out, uint8_t *cc2_out) {
    uint8_t c1 = (uint8_t)(cc_status & 0x03u);
    uint8_t c2 = (uint8_t)((cc_status >> 2) & 0x03u);
    if ((role_ctrl & 0x40u) && (cc_status & 0x10u) && ((c1 + c2) >= 3u)) {
        if (c1 == 1u) c1 = 0u;
        if (c2 == 1u) c2 = 0u;
    }
    *cc1_out = c1;
    *cc2_out = c2;
}

/* Detect Type-C plug orientation & initial role (supports BOTH Rp Source monitors and Rd Sink monitors/adapters) */
static inline O1PdStatus o1pd_detect_connection(const O1PdOps *ops, O1PdState *st) {
    uint8_t cc = 0, pwr = 0, role = 0x0Au;
    if (o1pd_rd8(ops, O1PD_REG_CC_STATUS, &cc) != 0 ||
        o1pd_rd8(ops, O1PD_REG_PWR_STATUS, &pwr) != 0) {
        return O1PD_ERR_I2C;
    }
    uint8_t c1 = 0, c2 = 0;
    o1pd_decode_cc(role, cc, &c1, &c2);

    /* If nothing seen under Rd/Rd (e.g. bus-powered monitor / C-to-DP adapter presenting Rd), run DRP toggle */
    if (c1 == 0u && c2 == 0u) {
        role = 0x55u; /* DRP=1, Rp=1.5A, Rp/Rp */
        if (o1pd_wr8(ops, O1PD_REG_ROLE_CTRL, role) != 0 ||
            o1pd_wr8(ops, O1PD_REG_COMMAND, O1PD_CMD_LOOK4CONNECTION) != 0) {
            return O1PD_ERR_I2C;
        }
        int found = 0;
        for (uint32_t i = 0; i < 400u; ++i) {
            ops->delay_us(ops->ctx, 1000u);
            if (o1pd_rd8(ops, O1PD_REG_CC_STATUS, &cc) != 0) return O1PD_ERR_I2C;
            if ((cc & 0x20u) == 0u) { /* LOOKING4CONNECTION cleared */
                o1pd_decode_cc(role, cc, &c1, &c2);
                if (c1 != 0u || c2 != 0u) { found = 1; break; }
            }
        }
        if (!found) {
            st->cc_status = cc;
            st->attached = 0u;
            return O1PD_ERR_NO_CONNECT;
        }
        (void)o1pd_rd8(ops, O1PD_REG_PWR_STATUS, &pwr);
    }

    st->cc_status  = cc;
    st->pwr_status = pwr;
    st->cc1        = c1;
    st->cc2        = c2;
    st->attached   = 1u;

    /* Determine orientation & Source vs Sink role */
    int is_sink = (cc & 0x10u) ? 1 : 0; /* CONNECT_RESULT: 1=we present Rd (Sink), 0=we present Rp (Source) */
    if (is_sink) {
        st->orientation = (c2 != 0u && c1 == 0u) ? 1u : 0u;
        (void)o1pd_wr8(ops, O1PD_REG_ROLE_CTRL, 0x0Au); /* Lock Rd/Rd */
    } else {
        /* Source presenting Rp: peer Rd reads 2 (0b10); Ra reads 1 (0b01) */
        st->orientation = (c2 == 2u && c1 != 2u) ? 1u : 0u;
        (void)o1pd_wr8(ops, O1PD_REG_ROLE_CTRL, 0x15u); /* Lock Rp 1.5A */
    }

    if (o1pd_wr8(ops, O1PD_REG_TCPC_CTRL, st->orientation) != 0) return O1PD_ERR_I2C;
    if (o1pd_set_msg_header(ops, st, is_sink ? 0u : 1u, is_sink ? 0u : 1u) != 0) return O1PD_ERR_I2C;
    if (o1pd_wr16(ops, O1PD_REG_ALERT, 0xFFFFu) != 0) return O1PD_ERR_I2C;
    if (o1pd_wr8(ops, O1PD_REG_RX_DETECT, 0x21u) != 0) return O1PD_ERR_I2C; /* SOP + HardReset */
    return O1PD_OK;
}

/* ---- USB-PD SOP Packet TX & RX ---- */

static inline uint16_t o1pd_build_hdr(const O1PdState *st, uint8_t msg_type, uint8_t ndo) {
    return (uint16_t)((msg_type & 0x1Fu) |
                      ((uint16_t)(st->data_role & 1u) << 5) |
                      ((uint16_t)(st->spec_rev & 3u) << 6) |
                      ((uint16_t)(st->power_role & 1u) << 8) |
                      ((uint16_t)(st->msg_id & 7u) << 9) |
                      ((uint16_t)(ndo & 7u) << 12));
}

static inline O1PdStatus o1pd_tx_sop(const O1PdOps *ops, O1PdState *st, uint8_t msg_type,
                                     const uint32_t *vdos, uint8_t ndo)
{
    if (ndo > 7u) return O1PD_ERR_ARG;
    uint16_t hdr = o1pd_build_hdr(st, msg_type, ndo);
    st->msg_id = (uint8_t)((st->msg_id + 1u) & 7u);

    /* Southchip Quirk #1: TX_BYTE_CNT = 6 + 4*NDO (+4 for CRC32), single block write of 3+4*NDO bytes */
    uint8_t buf[3u + 7u * 4u];
    buf[0] = (uint8_t)(6u + 4u * ndo);
    buf[1] = (uint8_t)(hdr & 0xFFu);
    buf[2] = (uint8_t)(hdr >> 8);
    for (uint8_t i = 0; i < ndo; ++i) {
        uint32_t v = vdos[i];
        buf[3u + i * 4u + 0u] = (uint8_t)(v & 0xFFu);
        buf[3u + i * 4u + 1u] = (uint8_t)((v >> 8) & 0xFFu);
        buf[3u + i * 4u + 2u] = (uint8_t)((v >> 16) & 0xFFu);
        buf[3u + i * 4u + 3u] = (uint8_t)((v >> 24) & 0xFFu);
    }

    /* Clear stale TX alert bits before transmitting */
    (void)o1pd_wr16(ops, O1PD_REG_ALERT, (uint16_t)(O1PD_ALERT_TX_SUCCESS | O1PD_ALERT_TX_DISCARDED | O1PD_ALERT_TX_FAILED));
    if (ops->i2c_wr_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, O1PD_REG_TX_BYTE_CNT, buf, (uint32_t)(3u + 4u * ndo)) != 0) {
        return O1PD_ERR_I2C;
    }
    if (o1pd_wr8(ops, O1PD_REG_TRANSMIT, 0x30u) != 0) { /* retry=3, SOP=0 */
        return O1PD_ERR_I2C;
    }
    st->tx_count++;

    for (uint32_t i = 0; i < 60u; ++i) {
        uint16_t al = 0;
        if (o1pd_rd16(ops, O1PD_REG_ALERT, &al) != 0) return O1PD_ERR_I2C;
        if (al & O1PD_ALERT_TX_SUCCESS) {
            (void)o1pd_wr16(ops, O1PD_REG_ALERT, O1PD_ALERT_TX_SUCCESS);
            return O1PD_OK;
        }
        if (al & (O1PD_ALERT_TX_FAILED | O1PD_ALERT_TX_DISCARDED)) {
            (void)o1pd_wr16(ops, O1PD_REG_ALERT, (uint16_t)(al & (O1PD_ALERT_TX_FAILED | O1PD_ALERT_TX_DISCARDED)));
            return O1PD_ERR_TX_FAIL;
        }
        ops->delay_us(ops->ctx, 500u);
    }
    return O1PD_ERR_TX_FAIL;
}

typedef struct {
    uint16_t hdr;
    uint8_t  frame_type;
    uint8_t  msg_type;
    uint8_t  ndo;
    uint8_t  spec_rev;
    uint32_t vdos[7];
} O1PdMsg;

static inline O1PdStatus o1pd_rx_sop(const O1PdOps *ops, O1PdState *st, O1PdMsg *out, uint32_t timeout_ms) {
    uint32_t loops = timeout_ms * 2u;
    if (loops == 0u) loops = 1u;
    for (uint32_t i = 0; i < loops; ++i) {
        uint16_t al = 0;
        if (o1pd_rd16(ops, O1PD_REG_ALERT, &al) != 0) return O1PD_ERR_I2C;
        if (al & O1PD_ALERT_RX_HARD_RESET) {
            (void)o1pd_wr16(ops, O1PD_REG_ALERT, O1PD_ALERT_RX_HARD_RESET);
            st->msg_id = 0u;
            /* TCPCI clears RECEIVE_DETECT on Hard Reset: re-arm SOP + HardReset RX */
            (void)o1pd_wr8(ops, O1PD_REG_RX_DETECT, 0x21u);
        }
        if (al & O1PD_ALERT_RX_SOP) {
            uint8_t h4[4] = { 0 };
            if (ops->i2c_rd_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, O1PD_REG_RX_BYTE_CNT, h4, 4u) != 0) {
                return O1PD_ERR_I2C;
            }
            uint8_t cnt = h4[0];
            uint8_t payload[28];
            for (uint32_t k = 0; k < 28u; ++k) payload[k] = 0u;
            uint32_t plen = (cnt >= 4u) ? (uint32_t)(cnt - 3u) : 0u;
            if (plen > 28u) plen = 28u;
            if (plen > 0u) {
                if (ops->i2c_rd_blk(ops->ctx, O1PD_TCPC_BUS, O1PD_TCPC_ADDR, O1PD_REG_RX_DATA, payload, plen) != 0) {
                    return O1PD_ERR_I2C;
                }
            }
            /* Clear RX_SOP (+ RX_BUF_OVF if set) AFTER reading RX buffer */
            (void)o1pd_wr16(ops, O1PD_REG_ALERT, (uint16_t)(al & (O1PD_ALERT_RX_SOP | O1PD_ALERT_RX_BUF_OVF)));

            out->frame_type = h4[1];
            out->hdr        = (uint16_t)(((uint16_t)h4[3] << 8) | h4[2]);
            out->msg_type   = (uint8_t)(out->hdr & 0x1Fu);
            out->ndo        = (uint8_t)((out->hdr >> 12) & 7u);
            out->spec_rev   = (uint8_t)((out->hdr >> 6) & 3u);
            for (uint8_t j = 0; j < 7u; ++j) {
                if (j < out->ndo && (uint32_t)(j * 4u + 3u) < plen) {
                    out->vdos[j] = ((uint32_t)payload[j * 4u + 0u]) |
                                   ((uint32_t)payload[j * 4u + 1u] << 8) |
                                   ((uint32_t)payload[j * 4u + 2u] << 16) |
                                   ((uint32_t)payload[j * 4u + 3u] << 24);
                } else {
                    out->vdos[j] = 0u;
                }
            }
            if (out->spec_rev == 1u || out->spec_rev == 2u) {
                st->spec_rev = out->spec_rev;
            }
            st->rx_count++;
            if (out->frame_type == 0u) return O1PD_OK; /* SOP only */
        }
        ops->delay_us(ops->ctx, 500u);
    }
    return O1PD_ERR_RX_TIMEOUT;
}

/* ---- SVDM Helpers (matches external_tcpc.ko) ---- */

static inline uint32_t o1pd_svdm_hdr(const O1PdState *st, uint16_t svid, uint8_t obj_pos, uint8_t cmd_type, uint8_t cmd) {
    uint32_t ver = (st->spec_rev >= 2u) ? 0x2800u : 0x0000u; /* PD3.0 SVDM v2.1 vs PD2.0 v1.0 */
    return ((uint32_t)svid << 16) | 0x8000u | ver |
           (((uint32_t)obj_pos & 7u) << 8) |
           (((uint32_t)cmd_type & 3u) << 6) |
           ((uint32_t)cmd & 0x1Fu);
}

/* Hard Reset (TCPCI COMMAND/TRANSMIT: 0x50 = 0x05 sends Hard Reset signaling on CC) */
static inline O1PdStatus o1pd_tx_hard_reset(const O1PdOps *ops, O1PdState *st) {
    (void)o1pd_wr16(ops, O1PD_REG_ALERT, (uint16_t)(O1PD_ALERT_TX_SUCCESS | O1PD_ALERT_TX_DISCARDED | O1PD_ALERT_TX_FAILED));
    if (o1pd_wr8(ops, O1PD_REG_TRANSMIT, 0x05u) != 0) return O1PD_ERR_I2C;
    st->msg_id = 0u;
    for (uint32_t i = 0; i < 40u; ++i) {
        uint16_t al = 0;
        if (o1pd_rd16(ops, O1PD_REG_ALERT, &al) != 0) return O1PD_ERR_I2C;
        if (al & (O1PD_ALERT_TX_SUCCESS | O1PD_ALERT_TX_FAILED | O1PD_ALERT_TX_DISCARDED)) {
            (void)o1pd_wr16(ops, O1PD_REG_ALERT, (uint16_t)(al & (O1PD_ALERT_TX_SUCCESS | O1PD_ALERT_TX_FAILED | O1PD_ALERT_TX_DISCARDED)));
            break;
        }
        ops->delay_us(ops->ctx, 500u);
    }
    /* Per TCPCI Rev 2.0, Hard Reset clears RECEIVE_DETECT (0x2F) -> must re-arm SOP RX + MsgHdr */
    (void)o1pd_set_msg_header(ops, st, st->power_role, st->data_role);
    (void)o1pd_wr8(ops, O1PD_REG_RX_DETECT, 0x21u);
    return O1PD_OK;
}

/* Handle background peer protocol requests (SrcCap/Request/DR_Swap/PR_Swap/GetCap/VDM/Attention) */
static inline void o1pd_handle_bg_msg(const O1PdOps *ops, O1PdState *st, const O1PdMsg *m) {
    if (m->ndo == 0u) {
        if (m->msg_type == O1PD_CTRL_SOFT_RESET) {
            st->msg_id = 0u;
            (void)o1pd_tx_sop(ops, st, O1PD_CTRL_ACCEPT, NULL, 0u);
        } else if (m->msg_type == O1PD_CTRL_GET_SRC_CAP) {
            uint32_t pdo = 0x08019096u; /* Fixed 5V 1.5A Dual-Role Data */
            (void)o1pd_tx_sop(ops, st, O1PD_DATA_SRC_CAP, &pdo, 1u);
        } else if (m->msg_type == O1PD_CTRL_GET_SNK_CAP) {
            uint32_t pdo = 0x08019096u;
            (void)o1pd_tx_sop(ops, st, O1PD_DATA_SNK_CAP, &pdo, 1u);
        } else if (m->msg_type == O1PD_CTRL_DR_SWAP) {
            if (st->data_role == 0u) {
                (void)o1pd_tx_sop(ops, st, O1PD_CTRL_ACCEPT, NULL, 0u);
                (void)o1pd_set_msg_header(ops, st, st->power_role, 1u);
            } else {
                (void)o1pd_tx_sop(ops, st, O1PD_CTRL_REJECT, NULL, 0u);
            }
        } else if (m->msg_type == O1PD_CTRL_PR_SWAP || m->msg_type == O1PD_CTRL_VCONN_SWAP) {
            (void)o1pd_tx_sop(ops, st, O1PD_CTRL_REJECT, NULL, 0u);
        }
    } else if (m->msg_type == O1PD_DATA_SRC_CAP && st->power_role == 0u) {
        /* Accept PDO #1 (5V) cleanly */
        uint32_t rdo = (1u << 28) | (100u << 10) | 100u; /* ObjPos=1, 1.0A op/max */
        (void)o1pd_tx_sop(ops, st, O1PD_DATA_REQUEST, &rdo, 1u);
    } else if (m->msg_type == O1PD_DATA_REQUEST && st->power_role == 1u) {
        (void)o1pd_tx_sop(ops, st, O1PD_CTRL_ACCEPT, NULL, 0u);
        (void)o1pd_tx_sop(ops, st, O1PD_CTRL_PS_RDY, NULL, 0u);
    } else if (m->msg_type == O1PD_DATA_VDM && m->ndo >= 1u) {
        uint16_t svid  = (uint16_t)(m->vdos[0] >> 16);
        uint8_t  cmd   = (uint8_t)(m->vdos[0] & 0x1Fu);
        uint8_t  ctype = (uint8_t)((m->vdos[0] >> 6) & 3u);
        uint8_t  pos   = (uint8_t)((m->vdos[0] >> 8) & 7u);
        if (svid == O1PD_SVID_DP && cmd == O1PD_VDM_ATTENTION && m->ndo >= 2u) {
            st->peer_dp_status_vdo = m->vdos[1];
            st->dp_hpd_high = (m->vdos[1] & (1u << 7)) ? 1u : 0u;
            st->dp_hpd_irq  = (m->vdos[1] & (1u << 8)) ? 1u : 0u;
        } else if (ctype == O1PD_VDM_CMDTYPE_REQ) {
            /* Reply cleanly to peer-initiated SVDM requests so monitor doesn't stall before DR_Swap */
            if (svid == O1PD_SVID_PD && cmd == O1PD_VDM_DISC_IDENT) {
                uint32_t ack[4] = {
                    o1pd_svdm_hdr(st, O1PD_SVID_PD, 0u, O1PD_VDM_CMDTYPE_ACK, O1PD_VDM_DISC_IDENT),
                    0xD4002717u, /* Host+Dev+Modal+Xiaomi VID 0x2717 */
                    0x00000000u,
                    0x00000000u,
                };
                (void)o1pd_tx_sop(ops, st, O1PD_DATA_VDM, ack, 4u);
            } else {
                uint32_t nak = o1pd_svdm_hdr(st, svid, pos, O1PD_VDM_CMDTYPE_NAK, cmd);
                (void)o1pd_tx_sop(ops, st, O1PD_DATA_VDM, &nak, 1u);
            }
        }
    }
}

static inline O1PdStatus o1pd_svdm_transact(
    const O1PdOps *ops, O1PdState *st, uint16_t svid, uint8_t obj_pos, uint8_t cmd,
    const uint32_t *extra_vdos, uint8_t extra_cnt, O1PdMsg *reply_out)
{
    uint32_t tx[7];
    tx[0] = o1pd_svdm_hdr(st, svid, obj_pos, O1PD_VDM_CMDTYPE_REQ, cmd);
    for (uint8_t i = 0; i < extra_cnt && i < 6u; ++i) tx[1u + i] = extra_vdos[i];

    for (uint32_t attempt = 0; attempt < 3u; ++attempt) {
        O1PdStatus rc = o1pd_tx_sop(ops, st, O1PD_DATA_VDM, tx, (uint8_t)(1u + extra_cnt));
        if (rc != O1PD_OK) { ops->delay_us(ops->ctx, 5000u); continue; }

        for (uint32_t rx_tries = 0; rx_tries < 8u; ++rx_tries) {
            O1PdMsg m;
            rc = o1pd_rx_sop(ops, st, &m, 80u);
            if (rc != O1PD_OK) break;
            if (m.msg_type == O1PD_DATA_VDM && m.ndo >= 1u) {
                uint16_t r_svid = (uint16_t)(m.vdos[0] >> 16);
                uint8_t  r_cmd  = (uint8_t)(m.vdos[0] & 0x1Fu);
                uint8_t  r_type = (uint8_t)((m.vdos[0] >> 6) & 3u);
                if (r_svid == svid && r_cmd == cmd) {
                    if (r_type == O1PD_VDM_CMDTYPE_ACK) {
                        if (reply_out) *reply_out = m;
                        return O1PD_OK;
                    }
                    if (r_type == O1PD_VDM_CMDTYPE_BUSY) {
                        ops->delay_us(ops->ctx, 25000u);
                        break; /* retry */
                    }
                    return O1PD_ERR_VDM_REJECTED;
                }
            }
            o1pd_handle_bg_msg(ops, st, &m);
        }
    }
    return O1PD_ERR_RX_TIMEOUT;
}

/* Select DP Pin Assignment following external_tcpc.ko priority */
static inline uint8_t o1pd_select_dp_pin(uint32_t mode_vdo, uint32_t status_vdo, int prefer_4lane) {
    uint8_t peer_pins = (mode_vdo & (1u << 6)) ? (uint8_t)((mode_vdo >> 8) & 0xFFu)
                                               : (uint8_t)((mode_vdo >> 16) & 0xFFu);
    if (peer_pins == 0u) peer_pins = (uint8_t)(((mode_vdo >> 8) | (mode_vdo >> 16)) & 0xFFu);
    uint8_t common = (uint8_t)(peer_pins & O1PD_LOCAL_DP_PINS);
    if (common == 0u) common = peer_pins;

    int multifunc = (status_vdo & (1u << 4)) ? 1 : 0;
    if (!multifunc || prefer_4lane) {
        if (common & O1PD_DP_PIN_C) return O1PD_DP_PIN_C;
        if (common & O1PD_DP_PIN_E) return O1PD_DP_PIN_E;
    }
    if (common & O1PD_DP_PIN_D) return O1PD_DP_PIN_D;
    if (common & O1PD_DP_PIN_C) return O1PD_DP_PIN_C;
    if (common & O1PD_DP_PIN_E) return O1PD_DP_PIN_E;
    if (common & O1PD_DP_PIN_F) return O1PD_DP_PIN_F;
    return O1PD_DP_PIN_C;
}

/* Full Explicit Contract + DR_Swap (if Sink) + DP Alt-Mode SVDM Negotiation */
static inline O1PdStatus o1pd_negotiate_dp_altmode(const O1PdOps *ops, O1PdState *st, int prefer_4lane) {
    O1PdStatus rc = o1pd_detect_connection(ops, st);
    if (rc != O1PD_OK) return rc;

    /* Phase 1: Establish explicit USB-PD power contract */
    if (st->power_role == 1u) {
        /* Tablet is Source + DFP: offer 5V 1.5A PDO */
        uint32_t src_pdo = 0x08019096u;
        for (uint32_t attempt = 0; attempt < 5u; ++attempt) {
            if (o1pd_tx_sop(ops, st, O1PD_DATA_SRC_CAP, &src_pdo, 1u) == O1PD_OK) {
                O1PdMsg m;
                if (o1pd_rx_sop(ops, st, &m, 120u) == O1PD_OK) {
                    if (m.msg_type == O1PD_DATA_REQUEST && m.ndo >= 1u) {
                        (void)o1pd_tx_sop(ops, st, O1PD_CTRL_ACCEPT, NULL, 0u);
                        (void)o1pd_tx_sop(ops, st, O1PD_CTRL_PS_RDY, NULL, 0u);
                        break;
                    }
                    o1pd_handle_bg_msg(ops, st, &m);
                }
            }
            ops->delay_us(ops->ctx, 50000u);
        }
    } else {
        /* Tablet is Sink + UFP: wait for monitor's Source_Capabilities -> Request 5V -> Accept -> PS_RDY.
         * If monitor was already plugged before Windows booted and stopped advertising, poke with
         * Get_Source_Cap first, and if still silent send Hard_Reset to wake its PD engine! */
        int contract_ok = 0;
        int got_src_cap = 0;
        for (uint32_t i = 0; i < 16u && !contract_ok; ++i) {
            O1PdMsg m;
            if (o1pd_rx_sop(ops, st, &m, 150u) != O1PD_OK) {
                if (i == 1u) {
                    (void)o1pd_tx_sop(ops, st, O1PD_CTRL_GET_SRC_CAP, NULL, 0u);
                } else if (i == 4u && !got_src_cap) {
                    (void)o1pd_tx_hard_reset(ops, st);
                    ops->delay_us(ops->ctx, 250000u);
                }
                continue;
            }
            if (m.msg_type == O1PD_DATA_SRC_CAP && m.ndo >= 1u) {
                got_src_cap = 1;
                uint32_t rdo = (1u << 28) | (100u << 10) | 100u; /* PDO #1 5V 1A */
                (void)o1pd_tx_sop(ops, st, O1PD_DATA_REQUEST, &rdo, 1u);
            } else if (m.msg_type == O1PD_CTRL_PS_RDY && m.ndo == 0u) {
                contract_ok = 1;
            } else {
                o1pd_handle_bg_msg(ops, st, &m);
            }
        }
        /* Ensure we are Data Role = DFP before initiating SVDM */
        if (st->data_role == 0u) {
            int dr_ok = 0;
            for (uint32_t attempt = 0; attempt < 3u && !dr_ok; ++attempt) {
                if (o1pd_tx_sop(ops, st, O1PD_CTRL_DR_SWAP, NULL, 0u) == O1PD_OK) {
                    for (uint32_t k = 0; k < 5u; ++k) {
                        O1PdMsg m;
                        if (o1pd_rx_sop(ops, st, &m, 80u) != O1PD_OK) break;
                        if (m.ndo == 0u && m.msg_type == O1PD_CTRL_ACCEPT) {
                            (void)o1pd_set_msg_header(ops, st, st->power_role, 1u);
                            dr_ok = 1;
                            break;
                        }
                        if (m.ndo == 0u && m.msg_type == O1PD_CTRL_REJECT) break;
                        o1pd_handle_bg_msg(ops, st, &m);
                    }
                }
            }
            if (!dr_ok && st->data_role == 0u) {
                /* Some monitors reject DR_Swap only if they already sent DR_Swap; still verify data_role */
                return O1PD_ERR_DR_SWAP_FAIL;
            }
        }
    }

    /* Phase 2: SVDM Discover Identity (SVID 0xFF00, cmd 0x01) */
    O1PdMsg rep;
    rc = o1pd_svdm_transact(ops, st, O1PD_SVID_PD, 0u, O1PD_VDM_DISC_IDENT, NULL, 0u, &rep);
    if (rc != O1PD_OK) return rc;
    st->peer_id_hdr = (rep.ndo >= 2u) ? rep.vdos[1] : 0u;

    /* Phase 3: SVDM Discover SVIDs (SVID 0xFF00, cmd 0x02) -> find 0xFF01 */
    rc = o1pd_svdm_transact(ops, st, O1PD_SVID_PD, 0u, O1PD_VDM_DISC_SVID, NULL, 0u, &rep);
    if (rc != O1PD_OK) return rc;
    int has_dp = 0;
    for (uint8_t i = 1u; i < rep.ndo; ++i) {
        uint16_t hi = (uint16_t)(rep.vdos[i] >> 16);
        uint16_t lo = (uint16_t)(rep.vdos[i] & 0xFFFFu);
        if (hi == O1PD_SVID_DP || lo == O1PD_SVID_DP) { has_dp = 1; break; }
    }
    if (!has_dp) return O1PD_ERR_NO_DP_SVID;

    /* Phase 4: SVDM Discover Modes (SVID 0xFF01, cmd 0x03) -> pick UFP_D DP v1.3 mode */
    rc = o1pd_svdm_transact(ops, st, O1PD_SVID_DP, 0u, O1PD_VDM_DISC_MODES, NULL, 0u, &rep);
    if (rc != O1PD_OK) return rc;
    uint8_t obj_pos = 0u;
    uint32_t chosen_vdo = 0u;
    for (uint8_t i = 1u; i < rep.ndo; ++i) {
        uint32_t v = rep.vdos[i];
        if ((v & 0x02u) && ((v >> 2) & 0x01u)) { /* UFP_D capable & DP v1.3 */
            obj_pos = i;
            chosen_vdo = v;
            break;
        }
    }
    if (obj_pos == 0u && rep.ndo >= 2u) { obj_pos = 1u; chosen_vdo = rep.vdos[1]; }
    if (obj_pos == 0u) return O1PD_ERR_NO_DP_MODE;
    st->dp_obj_pos = obj_pos;
    st->peer_dp_mode_vdo = chosen_vdo;

    /* Phase 5: SVDM Enter Mode (SVID 0xFF01, cmd 0x04, obj_pos) */
    rc = o1pd_svdm_transact(ops, st, O1PD_SVID_DP, obj_pos, O1PD_VDM_ENTER_MODE, NULL, 0u, &rep);
    if (rc != O1PD_OK) return rc;

    /* Phase 6: DP Status Update (SVID 0xFF01, cmd 0x10, VDO1 = 0x01 DFP_D connected) */
    uint32_t dfp_status = 0x00000001u;
    rc = o1pd_svdm_transact(ops, st, O1PD_SVID_DP, obj_pos, O1PD_VDM_DP_STATUS, &dfp_status, 1u, &rep);
    if (rc != O1PD_OK) return rc;
    st->peer_dp_status_vdo = (rep.ndo >= 2u) ? rep.vdos[1] : 0u;
    st->dp_hpd_high = (st->peer_dp_status_vdo & (1u << 7)) ? 1u : 0u;
    st->dp_hpd_irq  = (st->peer_dp_status_vdo & (1u << 8)) ? 1u : 0u;

    /* Phase 7: DP Configure (SVID 0xFF01, cmd 0x11, VDO1 = (pin << 8) | 0x06) */
    uint8_t pin = o1pd_select_dp_pin(st->peer_dp_mode_vdo, st->peer_dp_status_vdo, prefer_4lane);
    uint32_t cfg_vdo = ((uint32_t)pin << 8) | 0x06u; /* DP v1.3 (0x04) | UFP_D (0x02) */
    rc = o1pd_svdm_transact(ops, st, O1PD_SVID_DP, obj_pos, O1PD_VDM_DP_CONFIG, &cfg_vdo, 1u, &rep);
    if (rc != O1PD_OK) return rc;

    st->dp_pin        = pin;
    st->dp_is_4lane   = (pin == O1PD_DP_PIN_C || pin == O1PD_DP_PIN_E) ? 1u : 0u;
    st->dp_configured = 1u;

    /* Briefly drain any follow-up Attention (HPD High) message if HPD wasn't already set in DP Status ACK */
    if (!st->dp_hpd_high) {
        for (uint32_t w = 0; w < 4u && !st->dp_hpd_high; ++w) {
            O1PdMsg m;
            if (o1pd_rx_sop(ops, st, &m, 80u) != O1PD_OK) break;
            o1pd_handle_bg_msg(ops, st, &m);
        }
    }
    return O1PD_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* O1DP_PD_H */
