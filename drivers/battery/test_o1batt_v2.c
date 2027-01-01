/*
 * test_o1batt_v2.c - Host unit tests for o1batt v1.0.0.8 (violin / O81A) core logic.
 *
 * Tests:
 *   1. SC6601A adc_live stale-VBAT fix + ADC_FREEZE (0x0F[5]) bracket + OVP(0x04)/VINDPM(0x33)/FLT reads
 *   2. SC6601A register write allowlist (0x04/0x0F/0x10/0x08/0x33/0x35 allowed; 0x3B/0x31/0x3C[7]/0xFC blocked)
 *      + VINDPM LUT verification against stock subpmic_sc6601a_driver.ko vindpm[]
 *   3. SC8585 5-reg allowlist + CHG_EN=0 hard safety fence (Master 0x6E & Slave 0x6F)
 *   4. USB-PD 14V OVP hardware interlock (5V without interlock, 9V<=9500mV with interlock, 12V/15V/20V ALWAYS blocked)
 *      + TCPC RX 0x30..0x33 + 0x34 header/PDO parser fix + UEFI ROLE=0x15 auto-exit
 *   5. O1BATT_BOARD_VIOLIN 1S2P dual-parallel bq27z561 combiner + emergency SC6601A fallback (1S)
 *   6. PRJ-060 NS-EL1 < 0x800 fence for GPIO_107 (0x0BC), GPIO_119 (0x0E4), I2C9 (0x190/0x194) + ABI layout checks
 */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "o1batt_ioctl.h"
#include "o1batt_core.h"
#include "o1batt_mipps.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg)); } \
} while (0)

typedef struct {
    uint8_t  addr;
    uint8_t  reg;
    uint8_t  val;
} MOCK_I2C_WRITE_EVENT;

typedef struct {
    uint8_t  regs[128][256];
    uint8_t  slave_present[128];

    uint32_t con;
    uint32_t tar;
    uint32_t enable;
    uint32_t hcnt;
    uint32_t lcnt;
    uint32_t raw_intr;
    uint32_t tx_abrt;

    int      have_reg;
    uint8_t  cur_reg;
    uint8_t  rx_fifo[64];
    uint32_t rx_head;
    uint32_t rx_tail;

    MOCK_I2C_WRITE_EVENT wlog[128];
    uint32_t wlog_cnt;
} MOCK_I2C;

static void mock_i2c_init(MOCK_I2C *m) {
    memset(m, 0, sizeof(*m));
    m->hcnt = DW_I2C_FS_HCNT_DEFAULT;
    m->lcnt = DW_I2C_FS_LCNT_DEFAULT;
}

static uint32_t mock_rd32(void *ctx, uint32_t off) {
    MOCK_I2C *m = (MOCK_I2C *)ctx;
    switch (off) {
    case DW_I2C_CON:            return m->con;
    case DW_I2C_TAR:            return m->tar;
    case DW_I2C_FS_SCL_HCNT:    return m->hcnt;
    case DW_I2C_FS_SCL_LCNT:    return m->lcnt;
    case DW_I2C_ENABLE:         return m->enable;
    case DW_I2C_ENABLE_STATUS:  return m->enable & 1U;
    case DW_I2C_RAW_INTR_STAT:  return m->raw_intr;
    case DW_I2C_TX_ABRT_SOURCE: return m->tx_abrt;
    case DW_I2C_CLR_INTR:
        m->raw_intr = 0U;
        m->tx_abrt  = 0U;
        return 0U;
    case DW_I2C_CLR_TX_ABRT:
        m->raw_intr &= ~DW_I2C_INTR_TX_ABRT;
        m->tx_abrt   = 0U;
        return 0U;
    case DW_I2C_STATUS: {
        uint32_t st = DW_I2C_STAT_TFNF | DW_I2C_STAT_TFE;
        if (m->rx_head != m->rx_tail) st |= DW_I2C_STAT_RFNE;
        return st;
    }
    case DW_I2C_DATA_CMD:
        if (m->rx_head != m->rx_tail) {
            uint8_t v = m->rx_fifo[m->rx_head];
            m->rx_head = (m->rx_head + 1U) & 63U;
            return (uint32_t)v;
        }
        return 0U;
    default:
        return 0U;
    }
}

static void mock_wr32(void *ctx, uint32_t off, uint32_t val) {
    MOCK_I2C *m = (MOCK_I2C *)ctx;
    switch (off) {
    case DW_I2C_CON:         m->con  = val; break;
    case DW_I2C_TAR:         m->tar  = val & 0x7FU; break;
    case DW_I2C_FS_SCL_HCNT: m->hcnt = val; break;
    case DW_I2C_FS_SCL_LCNT: m->lcnt = val; break;
    case DW_I2C_ENABLE:
        m->enable = val & 1U;
        if (m->enable == 0U) {
            m->have_reg = 0;
            m->rx_head  = 0U;
            m->rx_tail  = 0U;
        }
        break;
    case DW_I2C_DATA_CMD: {
        uint8_t slave = (uint8_t)(m->tar & 0x7FU);
        if (!m->slave_present[slave]) {
            m->raw_intr |= DW_I2C_INTR_TX_ABRT;
            m->tx_abrt   = 1U;
            break;
        }
        if ((val & DW_I2C_CMD_READ) != 0U) {
            uint8_t v = m->regs[slave][m->cur_reg];
            m->cur_reg = (uint8_t)(m->cur_reg + 1U);
            m->rx_fifo[m->rx_tail] = v;
            m->rx_tail = (m->rx_tail + 1U) & 63U;
        } else {
            uint8_t b = (uint8_t)(val & 0xFFU);
            if (!m->have_reg) {
                m->cur_reg  = b;
                m->have_reg = 1;
            } else {
                m->regs[slave][m->cur_reg] = b;
                if (m->wlog_cnt < 128U) {
                    m->wlog[m->wlog_cnt].addr = slave;
                    m->wlog[m->wlog_cnt].reg  = m->cur_reg;
                    m->wlog[m->wlog_cnt].val  = b;
                    m->wlog_cnt++;
                }
                m->cur_reg = (uint8_t)(m->cur_reg + 1U);
            }
        }
        if ((val & DW_I2C_CMD_STOP) != 0U) {
            m->raw_intr |= DW_I2C_INTR_STOP_DET;
            m->have_reg  = 0;
        }
        break;
    }
    default:
        break;
    }
}

static void mock_delay_us(void *ctx, uint32_t us) { (void)ctx; (void)us; }
static const O1BATT_MMIO_OPS g_mock_ops = { mock_rd32, mock_wr32, mock_delay_us };

static void bind_bus(O1BATT_I2C_BUS *bus, MOCK_I2C *m) {
    memset(bus, 0, sizeof(*bus));
    bus->ops        = &g_mock_ops;
    bus->i2c_ctx    = m;
    bus->poll_limit = 100U;
}

static void set_be16(MOCK_I2C *m, uint8_t slave, uint8_t reg, uint16_t v) {
    m->regs[slave][reg]      = (uint8_t)((v >> 8) & 0xFFU);
    m->regs[slave][reg + 1U] = (uint8_t)(v & 0xFFU);
}

static void set_le16(MOCK_I2C *m, uint8_t slave, uint8_t reg, uint16_t v) {
    m->regs[slave][reg]      = (uint8_t)(v & 0xFFU);
    m->regs[slave][reg + 1U] = (uint8_t)((v >> 8) & 0xFFU);
}

static void set_le32(MOCK_I2C *m, uint8_t slave, uint8_t reg, uint32_t v) {
    m->regs[slave][reg + 0U] = (uint8_t)(v & 0xFFU);
    m->regs[slave][reg + 1U] = (uint8_t)((v >> 8) & 0xFFU);
    m->regs[slave][reg + 2U] = (uint8_t)((v >> 16) & 0xFFU);
    m->regs[slave][reg + 3U] = (uint8_t)((v >> 24) & 0xFFU);
}

/* =========================================================================
 * Test 1: SC6601A adc_live Stale-VBAT Fix, ADC_FREEZE, OVP/VINDPM reads
 * ========================================================================= */
static void test_sc6601_adc_live_and_freeze(void) {
    MOCK_I2C m;
    O1BATT_I2C_BUS bus;
    O1BATT_SC6601A_SAMPLE s;

    mock_i2c_init(&m);
    bind_bus(&bus, &m);
    m.slave_present[SC6601A_ADDR] = 1U;
    m.regs[SC6601A_ADDR][SC6601A_REG_DEV_ID]        = 0x62U;
    m.regs[SC6601A_ADDR][SC6601A_REG_VAC_VBUS_OVP]  = 0x43U;
    m.regs[SC6601A_ADDR][SC6601A_REG_HK_CTRL2]      = 0x20U;
    m.regs[SC6601A_ADDR][SC6601A_REG_HK_INT_STAT]   = 0x4FU;
    m.regs[SC6601A_ADDR][SC6601A_REG_CHG_INT_STAT0] = 0x08U;
    m.regs[SC6601A_ADDR][SC6601A_REG_CHG_INT_STAT1] = 0x00U;
    m.regs[SC6601A_ADDR][SC6601A_REG_ADC_CTRL]      = 0x00U;
    m.regs[SC6601A_ADDR][SC6601A_REG_VINDPM]        = 0x06U;
    m.regs[SC6601A_ADDR][SC6601A_REG_IINDPM]        = 0x3AU;
    m.regs[SC6601A_ADDR][SC6601A_REG_ICHG]          = 0x3CU;
    m.regs[SC6601A_ADDR][SC6601A_REG_CHG_CTRL]      = 0x01U;
    set_le16(&m, SC6601A_ADDR, SC6601A_REG_CHG_FAULT, 0x0104U);
    set_be16(&m, SC6601A_ADDR, SC6601A_REG_VBUS_ADC, 1U);
    set_be16(&m, SC6601A_ADDR, SC6601A_REG_VBAT_ADC, 3180U);
    set_be16(&m, SC6601A_ADDR, SC6601A_REG_TDIE_ADC, 382U);

    CHECK(o1batt_sc6601_read_sample(&bus, &s) == O1BATT_I2C_OK, "Case A read_sample OK");
    CHECK(s.valid == 1U && s.online == 1U, "Case A: stale VBAT with ADC_EN=0 does NOT override HK=0x4F");
    CHECK(s.reg_ovp == 0x43U && s.reg_vindpm == 0x06U && s.chg_fault == 0x0104U, "Case A OVP/VINDPM/FLT read");
    CHECK(m.wlog_cnt == 0U, "Case A: ADC_EN=0 does not write ADC_FREEZE");

    m.regs[SC6601A_ADDR][SC6601A_REG_ADC_CTRL] = 0x80U;
    m.wlog_cnt = 0U;
    CHECK(o1batt_sc6601_read_sample(&bus, &s) == O1BATT_I2C_OK, "Case B read_sample OK");
    CHECK(s.online == 0U, "Case B: live ADC_EN=1 VBUS=3mV overrides stale HK to online=0");
    CHECK(m.wlog_cnt == 2U && m.wlog[0].val == 0xA0U && m.wlog[1].val == 0x80U, "Case B: freeze+unfreeze bracket");

    m.regs[SC6601A_ADDR][SC6601A_REG_CHG_INT_STAT0] = 0x01U;
    m.regs[SC6601A_ADDR][SC6601A_REG_CHG_INT_STAT1] = 0x65U;
    set_be16(&m, SC6601A_ADDR, SC6601A_REG_VBUS_ADC, 2400U); /* 9000 mV */
    set_be16(&m, SC6601A_ADDR, SC6601A_REG_IBUS_ADC, 1000U); /* 2500 mA */
    CHECK(o1batt_sc6601_read_sample(&bus, &s) == O1BATT_I2C_OK, "Case C 9V read_sample OK");
    CHECK(s.online == 1U && s.chg_phase == O1BATT_CHG_STAT_CC && s.vbus_mv == 9000U && s.ibus_ma == 2500U,
          "Case C: 9V/2.5A decoded accurately");
}

/* =========================================================================
 * Test 2: SC6601A Allowlist + VINDPM LUT + OVP14 Readback Verification
 * ========================================================================= */
static void test_sc6601_allowlist_and_ovp14(void) {
    MOCK_I2C m;
    O1BATT_I2C_BUS bus;
    uint32_t blocked = 0U;
    uint8_t rb = 0U;

    CHECK(o1batt_sc6601_encode_vindpm_idx(4600U) == 6U, "VINDPM 4600mV -> idx 6");
    CHECK(o1batt_sc6601_encode_vindpm_idx(8200U) == 10U, "VINDPM 8200mV -> idx 10 (0x0A)");
    CHECK((o1batt_sc6601_encode_vindpm_idx(8200U) & 0x10U) == 0U, "VINDPM clears F_VINDPM_DIS bit4");

    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_VAC_VBUS_OVP, 0xFFU) == 1, "0x04 full-byte allowed");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_VAC_VBUS_OVP, 0x0FU) == 0, "0x04 partial mask blocked");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_VINDPM, 0x1FU) == 1, "0x33 [4:0] allowed");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_VINDPM, 0xE0U) == 0, "0x33 [7:5] blocked");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_ICO_CTRL, 0x40U) == 1, "0x35 bit6 ICO_EN allowed");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_ICO_CTRL, 0x80U) == 0, "0x35 bit7 blocked");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_ADC_CTRL, 0xA0U) == 1, "0x0F ADC_EN|FREEZE allowed");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_HK_CTRL2, 0x20U) == 1, "0x08 VAC_PD allowed");

    /* Red lines remain strictly blocked */
    CHECK(o1batt_sc6601_reg_write_allowed(0x3BU, 0xFFU) == 0, "0x3B SHIP_MODE blocked");
    CHECK(o1batt_sc6601_reg_write_allowed(0x31U, 0xFFU) == 0, "0x31 VBAT_REG blocked");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_CHG_CTRL, 0x80U) == 0, "0x3C bit7 HIZ blocked");
    CHECK(o1batt_sc6601_reg_write_allowed(SC6601A_REG_CHG_CTRL, 0x02U) == 0, "0x3C bit1 OTG blocked");
    CHECK(o1batt_sc6601_reg_write_allowed(0xFCU, 0xFFU) == 0, "0xFC TEST_MODE blocked");

    mock_i2c_init(&m);
    bind_bus(&bus, &m);
    m.slave_present[SC6601A_ADDR] = 1U;
    m.regs[SC6601A_ADDR][SC6601A_REG_VAC_VBUS_OVP] = 0x00U;
    CHECK(o1batt_sc6601_set_ovp14_verified(&bus, &rb, &blocked) == O1BATT_I2C_OK && rb == 0x43U,
          "set_ovp14_verified programs and reads back 0x43");
    CHECK(blocked == 0U, "no guard trips for valid OVP14 write");
}

/* =========================================================================
 * Test 3: SC8585 5-Reg Allowlist & CHG_EN=0 Hard Safety Fence
 * ========================================================================= */
static void test_sc8585_safety_fence(void) {
    MOCK_I2C m;
    O1BATT_I2C_BUS bus;
    uint32_t blocked = 0U;

    mock_i2c_init(&m);
    bind_bus(&bus, &m);
    m.slave_present[SC8585_MASTER_ADDR] = 1U;
    m.slave_present[SC8585_SLAVE_ADDR]  = 1U;
    m.regs[SC8585_MASTER_ADDR][SC8585_REG_DEV_ID] = SC8585_DEV_ID_EXPECTED;

    CHECK(o1batt_sc8585_encode_ovpgate_only(0x00U) == 0x28U, "encode(0x00) == 0x28");
    CHECK((o1batt_sc8585_encode_ovpgate_only(0xFFU) & 0xB8U) == 0x28U, "encode(0xFF) strips CHG_EN & WPCGATE_EN");

    /* Verified 5-reg allowlist */
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_USB_OVP,     0x03U) == 1, "SC8585 0x03=0x03 allowed");
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_USB_OVP,     0x83U) == 0, "SC8585 0x03=0x83 rejected (bit7 dis)");
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_WPC_OVP,     0x0AU) == 1, "SC8585 0x04=0x0A allowed");
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_BUS_OUT_OVP, 0x2DU) == 1, "SC8585 0x05=0x2D allowed");
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_BUS_OUT_OVP, 0x03U) == 0, "SC8585 0x05=0x03 rejected");
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_MODE,        0x01U) == 1, "SC8585 0x0E=0x01 allowed");
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_CTRL1,       0x28U) == 1, "SC8585 0x0B=0x28 allowed");
    CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_CTRL1,       0xA8U) == 0, "SC8585 0x0B=0xA8 (CHG_EN=1) BLOCKED!");
    CHECK(o1batt_sc8585_reg_write_allowed(0x0CU,                  0x00U) == 0, "SC8585 non-allowlisted reg BLOCKED");

    CHECK(o1batt_sc8585_safe_write_u8(&bus, SC8585_REG_CTRL1, 0xA8U, &blocked) == O1BATT_I2C_ERR_GUARD,
          "safe_write_u8 rejects CHG_EN=1");
    CHECK(blocked == 1U && m.wlog_cnt == 0U, "no I2C write issued for blocked CHG_EN=1");
    CHECK(o1batt_sc8585_safe_write_addr_u8(&bus, 0x55U, SC8585_REG_CTRL1, 0x28U, &blocked) == O1BATT_I2C_ERR_GUARD,
          "wrong slave address rejected");
    CHECK(o1batt_sc8585_safe_write_u8(&bus, SC8585_REG_USB_OVP, 0x03U, &blocked) == O1BATT_I2C_OK &&
          m.regs[SC8585_MASTER_ADDR][SC8585_REG_USB_OVP] == 0x03U, "Master 0x03=0x03 written");
    CHECK(o1batt_sc8585_safe_write_addr_u8(&bus, SC8585_SLAVE_ADDR, SC8585_REG_CTRL1, 0x28U, &blocked) == O1BATT_I2C_OK,
          "Slave 0x6F CTRL1=0x28 written");
}

/* =========================================================================
 * Test 4: PD 14V OVP Interlock + TCPC RX 0x30..0x33/0x34 Fix + UEFI ROLE=0x15 Auto-Exit
 * ========================================================================= */
typedef struct { int calls; int last_enable; uint32_t last_board; } MOCK_OTG_CTX;
static void mock_otg_cb(void *ctx, uint32_t board_id, int enable) {
    MOCK_OTG_CTX *c = (MOCK_OTG_CTX *)ctx;
    c->calls++; c->last_board = board_id; c->last_enable = enable;
}

static void test_pd_9v_interlock_rx_and_uefi_exit(void) {
    MOCK_I2C m;
    O1BATT_I2C_BUS bus;
    O1BATT_PD_STATE pd;
    MOCK_OTG_CTX otg;

    /* 4a. PDO selector interlock test */
    {
        uint32_t pdos[4];
        uint32_t rdo = 0U, mv = 0U, ma = 0U;
        pdos[0] = ((5000U / 50U)  << 10) | (3000U / 10U);
        pdos[1] = ((9000U / 50U)  << 10) | (3000U / 10U);
        pdos[2] = ((15000U / 50U) << 10) | (3000U / 10U);
        pdos[3] = ((20000U / 50U) << 10) | (3250U / 10U);

        /* WITHOUT 14V OVP interlock: MUST pick 5V PDO#1 */
        CHECK(o1batt_pd_select_safe_rdo_ex(pdos, 4U, 3000U, 0U, &rdo, &mv, &ma) == 0, "no-interlock selects PDO");
        CHECK(mv == 5000U && ma == 3000U && ((rdo >> 28) == 1U), "no-interlock strictly caps at 5V");

        /* WITH 14V OVP interlock: picks 9V PDO#2 and STILL rejects 15V/20V */
        CHECK(o1batt_pd_select_safe_rdo_ex(pdos, 4U, 3000U, 1U, &rdo, &mv, &ma) == 0, "ovp14 interlock selects PDO");
        CHECK(mv == 9000U && ma == 3000U && ((rdo >> 28) == 2U), "ovp14 interlock selects Fixed 9V/3A PDO#2");

        /* 12V/15V/20V-only PDOs MUST be rejected EVEN WITH ovp14_verified==1! */
        pdos[0] = ((12000U / 50U) << 10) | (3000U / 10U);
        pdos[1] = ((15000U / 50U) << 10) | (3000U / 10U);
        pdos[2] = ((20000U / 50U) << 10) | (3000U / 10U);
        CHECK(o1batt_pd_select_safe_rdo_ex(pdos, 3U, 3000U, 1U, &rdo, &mv, &ma) < 0,
              "12V/15V/20V ALWAYS rejected even with ovp14_verified=1");
    }

    /* 4b. Silicon-verified TCPC RX 0x30..0x33 + 0x34 header/PDO parser */
    {
        uint16_t hdr = 0U;
        uint32_t out_pdos[7];
        uint8_t ndo = 0U;
        uint32_t pdo1 = ((5000U / 50U) << 10) | (3000U / 10U);
        uint32_t pdo2 = ((9000U / 50U) << 10) | (2500U / 10U);

        mock_i2c_init(&m);
        bind_bus(&bus, &m);
        m.slave_present[SC6601A_PD_ADDR] = 1U;
        /* RX_BYTE_CNT = 1(frame_type) + 2(hdr) + 8(2 PDOs) = 11 */
        m.regs[SC6601A_PD_ADDR][TCPC_REG_RX_BYTE_CNT]   = 11U;
        m.regs[SC6601A_PD_ADDR][TCPC_REG_RX_FRAME_TYPE] = 0x00U; /* SOP */
        set_le16(&m, SC6601A_PD_ADDR, TCPC_REG_RX_HDR, (uint16_t)((2U << 12) | 0x0041U)); /* NDO=2, SOURCE_CAP */
        set_le32(&m, SC6601A_PD_ADDR, TCPC_REG_RX_DATA + 0U, pdo1);
        set_le32(&m, SC6601A_PD_ADDR, TCPC_REG_RX_DATA + 4U, pdo2);

        CHECK(o1batt_pd_read_rx_msg(&bus, &hdr, out_pdos, &ndo) == O1BATT_I2C_OK, "read_rx_msg OK");
        CHECK((hdr & 0x1FU) == PD_DATA_SOURCE_CAP && ndo == 2U, "read_rx_msg decodes 0x32..0x33 header (NDO=2, SOURCE_CAP)");
        CHECK(out_pdos[0] == pdo1 && out_pdos[1] == pdo2, "read_rx_msg decodes 0x34.. RX_DATA PDOs");
    }

    /* 4c. UEFI booted plugged in with ROLE=0x15, CC=0x01 (Ra), PWR=0x0C, RXDET=0x21 -> MUST NOT set DP_PRESERVED! */
    {
        mock_i2c_init(&m);
        bind_bus(&bus, &m);
        memset(&pd, 0, sizeof(pd));
        memset(&otg, 0, sizeof(otg));
        m.slave_present[SC6601A_PD_ADDR] = 1U;
        set_le16(&m, SC6601A_PD_ADDR, TCPC_REG_VID, SC6601A_TCPC_VID);
        set_le16(&m, SC6601A_PD_ADDR, TCPC_REG_PID, SC6601A_TCPC_PID_BASE);
        m.regs[SC6601A_PD_ADDR][TCPC_REG_RX_DETECT]  = 0x21U;
        m.regs[SC6601A_PD_ADDR][TCPC_REG_ROLE_CTRL]  = 0x15U; /* UEFI forced Rp 1.5A! */
        m.regs[SC6601A_PD_ADDR][TCPC_REG_CC_STATUS]  = 0x01U; /* Ra on CC1, ConnectResult=0 */
        m.regs[SC6601A_PD_ADDR][TCPC_REG_PWR_STATUS] = 0x0CU; /* VBUS_PRESENT */

        pd.board_id    = O1BATT_BOARD_VIOLIN;
        pd.drp_mode    = O1BATT_DRP_AUTO;
        pd.max_sink_ma = O1BATT_MAX_SAFE_ICL_MA;

        CHECK(o1batt_pd_step(&bus, &pd, 4500U, 50U, 2982U, mock_otg_cb, &otg) == O1BATT_I2C_OK, "UEFI ROLE=0x15 pd_step OK");
        CHECK((pd.flags & O1BATT_PD_FLAG_DP_PRESERVED) == 0U, "UEFI ROLE=0x15+CC=0x01 MUST NOT trigger false DP_PRESERVED");
        CHECK(m.regs[SC6601A_PD_ADDR][TCPC_REG_ROLE_CTRL] == 0x0AU, "Auto-switches UEFI ROLE=0x15 -> Sink 0x0A when VBUS present");
        CHECK(otg.calls == 1 && otg.last_enable == 0, "UEFI OTG GPIOs cleared on ROLE=0x15 exit");
    }
}

/* =========================================================================
 * Test 5: O1BATT_BOARD_VIOLIN 1S2P Dual-Parallel Combiner + 1S Fallback
 * ========================================================================= */
static void test_violin_1s2p_combiner(void) {
    O1BATT_FG_SAMPLE fg_m, fg_s;
    O1BATT_SC6601A_SAMPLE sc;
    O1BATT_STATUS_INFO st;

    memset(&fg_m, 0, sizeof(fg_m));
    memset(&fg_s, 0, sizeof(fg_s));
    memset(&sc,   0, sizeof(sc));
    memset(&st,   0, sizeof(st));

    fg_m.valid = 1U; fg_m.voltage_mv = 3920U; fg_m.current_ma = 1200; fg_m.avg_current_ma = 1150;
    fg_m.soc_pct = 60U; fg_m.soh_pct = 98U; fg_m.rm_mah = 3180U; fg_m.fcc_mah = 5300U; fg_m.dc_mah = 5305U;
    fg_m.temp_dk = 3012U; fg_m.tte_min = 0xFFFFU; fg_m.ttf_min = 90U;

    fg_s.valid = 1U; fg_s.voltage_mv = 3900U; fg_s.current_ma = 1180; fg_s.avg_current_ma = 1140;
    fg_s.soc_pct = 62U; fg_s.soh_pct = 97U; fg_s.rm_mah = 3290U; fg_s.fcc_mah = 5300U; fg_s.dc_mah = 5305U;
    fg_s.temp_dk = 3022U; fg_s.tte_min = 0xFFFFU; fg_s.ttf_min = 85U;

    sc.valid = 1U; sc.online = 1U; sc.chg_phase = O1BATT_CHG_STAT_CC; sc.vbus_mv = 9000U; sc.ibus_ma = 2500U;
    sc.vbat_mv = 3910U; sc.die_temp_c = 55;

    o1batt_combine_telemetry(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, &st);
    CHECK(st.topology == O1BATT_TOPO_DUAL_PARALLEL && st.series_cells == 1U, "violin 1S2P topology");
    CHECK(st.current_ma == 2380 && st.design_mah == 10610U, "violin sums +2380mA net charging & 10610mAh");
    CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) ==
          (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING), "power_state ON_LINE | CHARGING");

    memset(&fg_m, 0, sizeof(fg_m));
    memset(&fg_s, 0, sizeof(fg_s));
    memset(&st,   0, sizeof(st));
    o1batt_combine_telemetry(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, &st);
    CHECK(st.series_cells == 1U && st.voltage_mv == 3910U, "violin SC6601A fallback uses 1S ratio");
}

/* =========================================================================
 * Test 6: PRJ-060 NS-EL1 Fence & ABI Layout
 * ========================================================================= */
static void test_prj060_and_abi(void) {
    CHECK(o1batt_prj060_offset_allowed(O1_PERI_IOM_GPIO107) == 1, "GPIO_107 0x0BC NS-safe");
    CHECK(o1batt_prj060_offset_allowed(O1_PERI_IOM_GPIO119) == 1, "GPIO_119 0x0E4 NS-safe");
    CHECK(o1batt_prj060_offset_allowed(O1_PERI_IOM_I2C9_SCL) == 1, "I2C9 SCL 0x190 NS-safe");
    CHECK(o1batt_prj060_offset_allowed(O1_PERI_IOM_I2C9_SDA) == 1, "I2C9 SDA 0x194 NS-safe");
    CHECK(o1batt_prj060_offset_allowed(0x0800U) == 0, "0x0800 TZ boundary BLOCKED");
    CHECK(sizeof(O1BATT_DIAG_INFO) == 108U, "O1BATT_DIAG_INFO size stable (108 bytes)");
}

/* =========================================================================
 * Test 7: MIPPS HMAC-SHA256, Wire VDO Packing & PD 3.0 APDO Decoder
 * ========================================================================= */
static void test_mipps_crypto_and_apdo(void) {
    static const uint8_t ref32[32] = {
        0xeb,0xc5,0x9e,0xa8, 0x75,0xed,0x2c,0xef, 0xeb,0xc0,0x76,0x50, 0xaa,0xf5,0xaa,0x62,
        0xa2,0xaa,0x76,0x34, 0x5e,0x43,0xe3,0xc3, 0x0f,0x05,0x81,0x68, 0xe3,0xed,0xe8,0x0e
    };
    const uint32_t rand_vdos[4] = { 0x11223344U, 0x55667788U, 0x99AABBCCU, 0xDDEEFF00U };
    const uint32_t rx_ok[4]     = { 0xEBC59EA8U, 0x75ED2CEFU, 0xEBC07650U, 0xAAF5AA62U };
    const uint32_t rx_bad[4]    = { 0xEBC59EA8U, 0x75ED2CEFU, 0xEBC07650U, 0xAAF5AA63U };
    uint8_t out32[32];
    uint32_t seed_vdos[4];
    uint32_t min_mv = 0U, max_mv = 0U, max_ma = 0U, is_pps = 0U;

    o1batt_mipps_compute_digest(0U, rand_vdos, 0x00001234U, out32);
    CHECK(memcmp(out32, ref32, 32U) == 0, "MIPPS HMAC-SHA256 matches Python hashlib reference");
    CHECK(o1batt_mipps_verify_adapter_digest(rx_ok, out32) == 1, "MIPPS adapter digest verify PASS");
    CHECK(o1batt_mipps_verify_adapter_digest(rx_bad, out32) == 0, "MIPPS adapter digest verify rejects 1-bit flip");

    o1batt_mipps_bytes_to_vdos(g_mipps_session_seeds[0], seed_vdos);
    CHECK(seed_vdos[0] == 0xD6E97705U && seed_vdos[3] == 0x8C7467B8U, "MIPPS session_seed[0] BE VDO packing");

    {
        uint32_t apdo_120w = (3U << 30) | (200U << 17) | (50U << 8) | 120U;
        uint32_t st = o1batt_pd_decode_pdo(apdo_120w, &min_mv, &max_mv, &max_ma, &is_pps);
        CHECK(st == 3U && is_pps == 1U && min_mv == 5000U && max_mv == 20000U && max_ma == 6000U,
              "PD 3.0 5-20V/6A 120W PPS APDO decoded accurately");
    }
}

/* =========================================================================
 * Test 8: Dual SC8585 Charge Pump + PPS/MIPPS Engine & Safety Interlocks
 * ========================================================================= */
static void test_cp_pps_engine(void) {
    /* 1. PPS RDO encoding (20mV / 50mA quantization) */
    {
        uint32_t rdo = o1batt_pd_encode_pps_rdo(7U, 16800U, 5000U);
        CHECK(((rdo >> 28) & 0x7U) == 7U, "PPS RDO obj_pos=7");
        CHECK(((rdo >> 9) & 0x7FFU) == 840U, "PPS RDO 16800mV -> 840 * 20mV");
        CHECK((rdo & 0x7FU) == 100U, "PPS RDO 5000mA -> 100 * 50mA");
    }

    /* 2. APDO selector for 2:1 (11V/6A) vs 4:1 (20V/6A MIPPS 120W & 20V/5A PD 100W) */
    {
        uint32_t pdos[7] = {
            0x0A01912CU, /* Fixed 5V/3A */
            0x0002D12CU, /* Fixed 9V/3A */
            0x0003C12CU, /* Fixed 12V/3A */
            0x0004B12CU, /* Fixed 15V/3A */
            0x00064145U, /* Fixed 20V/3.25A */
            (3U << 30) | (110U << 17) | (50U << 8) | 120U, /* PDO[6] PPS 5-11V/6A */
            (3U << 30) | (200U << 17) | (50U << 8) | 120U  /* PDO[7] PPS 5-20V/6A */
        };
        O1BATT_PPS_APDO apdo;
        CHECK(o1batt_pd_select_pps_apdo(pdos, 7U, 2U, &apdo) == 0 &&
              apdo.obj_pos == 6U && apdo.max_mv == 11000U && apdo.max_ma == 6000U,
              "2:1 mode selects PDO[6] 5-11V/6A APDO");
        CHECK(o1batt_pd_select_pps_apdo(pdos, 7U, 4U, &apdo) == 0 &&
              apdo.obj_pos == 7U && apdo.max_mv == 20000U && apdo.max_ma == 6000U,
              "4:1 mode selects PDO[7] 5-20V/6A 120W APDO");

        pdos[5] = (3U << 30) | (200U << 17) | (50U << 8) | 100U;
        CHECK(o1batt_pd_select_pps_apdo(pdos, 6U, 4U, &apdo) == 0 &&
              apdo.obj_pos == 6U && apdo.max_mv == 20000U && apdo.max_ma == 5000U,
              "4:1 mode selects PD 100W 5-20V/5A APDO");
    }

    /* 3. SC8585 allowlist + gated CHG_EN interlock */
    {
        MOCK_I2C m;
        O1BATT_I2C_BUS bus;
        uint32_t blocked = 0U;
        mock_i2c_init(&m);
        bind_bus(&bus, &m);
        m.slave_present[SC8585_MASTER_ADDR] = 1U;
        m.regs[SC8585_MASTER_ADDR][SC8585_REG_CTRL1] = SC8585_CTRL1_OVPGATE_ONLY;

        CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_CTRL1, SC8585_CTRL1_CP_ACTIVE) == 0,
              "Ungated SC8585 CTRL1 CHG_EN=1 still blocked");
        CHECK(o1batt_sc8585_reg_write_allowed(SC8585_REG_USB_OVP, SC8585_OVP_22V_VAL) == 1 &&
              o1batt_sc8585_reg_write_allowed(SC8585_REG_BUS_OUT_OVP, SC8585_BUS_OUT_OVP_4_1_VAL) == 1 &&
              o1batt_sc8585_reg_write_allowed(SC8585_REG_MODE, SC8585_MODE_4TO1_VAL) == 1,
              "SC8585 4:1 OVP/MODE registers allowed");

        CHECK(o1batt_sc8585_set_chg_en_gated(&bus, SC8585_MASTER_ADDR, 1U, 0U, &blocked) == O1BATT_I2C_ERR_GUARD &&
              blocked == 1U && m.regs[SC8585_MASTER_ADDR][SC8585_REG_CTRL1] == SC8585_CTRL1_OVPGATE_ONLY,
              "Gated SC8585 CHG_EN=1 blocked when interlock_ok=0");

        CHECK(o1batt_sc8585_set_chg_en_gated(&bus, SC8585_MASTER_ADDR, 1U, 1U, &blocked) == O1BATT_I2C_OK &&
              m.regs[SC8585_MASTER_ADDR][SC8585_REG_CTRL1] == SC8585_CTRL1_CP_ACTIVE,
              "Gated SC8585 CHG_EN=1 writes 0xA8 when interlock_ok=1");

        CHECK(o1batt_sc8585_set_chg_en_gated(&bus, SC8585_MASTER_ADDR, 0U, 0U, &blocked) == O1BATT_I2C_OK &&
              m.regs[SC8585_MASTER_ADDR][SC8585_REG_CTRL1] == SC8585_CTRL1_OVPGATE_ONLY,
              "Gated SC8585 CHG_EN=0 always restores 0x28");
    }

    /* 4. SC6601A 22V OVP verified write */
    {
        MOCK_I2C m;
        O1BATT_I2C_BUS bus;
        uint32_t blocked = 0U;
        uint8_t rb = 0U;
        mock_i2c_init(&m);
        bind_bus(&bus, &m);
        m.slave_present[SC6601A_ADDR] = 1U;
        m.regs[SC6601A_ADDR][SC6601A_REG_VAC_VBUS_OVP] = SC6601A_OVP_14V_VAL;
        CHECK(o1batt_sc6601_set_ovp22_verified(&bus, &rb, &blocked) == O1BATT_I2C_OK &&
              rb == SC6601A_OVP_22V_VAL &&
              m.regs[SC6601A_ADDR][SC6601A_REG_VAC_VBUS_OVP] == SC6601A_OVP_22V_VAL,
              "SC6601A 22V OVP write & readback verified");
    }

    /* 5. PPS closed-loop regulation (CC ramp, over-current drop, CV taper, VBAT full exit) */
    {
        uint32_t next_mv = 0U, next_ma = 0U;
        CHECK(o1batt_cp_compute_pps_step(4U, 4000U, 8500, 2200U,
                                         5000U, 20000U, 6000U, 5000U, 18000U, 16400U,
                                         &next_mv, &next_ma) == 1 &&
              next_mv > 16400U && (next_mv % 20U) == 0U && next_ma == 5000U,
              "PPS CC loop ramps voltage up on 20mV grid");

        CHECK(o1batt_cp_compute_pps_step(4U, 4000U, 20500, 5300U,
                                         5000U, 20000U, 6000U, 5000U, 18000U, 17200U,
                                         &next_mv, &next_ma) == 1 &&
              next_mv < 17200U,
              "PPS loop steps voltage down when IBUS/IBAT exceeds target");

        CHECK(o1batt_cp_compute_pps_step(4U, 4425U, 15000, 4000U,
                                         5000U, 20000U, 6000U, 5000U, 18000U, 18600U,
                                         &next_mv, &next_ma) == 1 &&
              next_mv < 18600U,
              "PPS CV taper reduces voltage when VBAT >= 4420mV");

        CHECK(o1batt_cp_compute_pps_step(4U, 4455U, 4500, 1200U,
                                         5000U, 20000U, 6000U, 5000U, 18000U, 18000U,
                                         &next_mv, &next_ma) == 0,
              "PPS loop requests exit when VBAT >= 4450mV");
    }

    /* 6. Auto-CP thermal/JEITA/VBAT safety gate + anti-oscillation hysteresis + soft derating */
    {
        uint32_t vbat_latch = 0U, therm_latch = 0U, derate = 0U;

        /* Normal entry allowed (even when SC6601A Buck is warm at 84C, since CP cools SC6601A) */
        CHECK(o1batt_cp_eval_safety_gate(0, 4000U, 3050U, O1BATT_JEITA_NORMAL, 45U, 84,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_NONE &&
              derate == 100U && vbat_latch == 0U && therm_latch == 0U,
              "Auto-CP entry allowed in normal JEITA with warm Buck (84C)");

        /* Soft thermal derating at 72C (65%) and 77C (50%) */
        CHECK(o1batt_cp_eval_safety_gate(1, 4100U, 3080U, O1BATT_JEITA_NORMAL, 73U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_NONE &&
              derate == 65U,
              "SC8585 Tdie >= 72C triggers 65% soft thermal derating");

        CHECK(o1batt_cp_eval_safety_gate(1, 4100U, 3080U, O1BATT_JEITA_NORMAL, 78U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_NONE &&
              derate == 50U,
              "SC8585 Tdie >= 77C triggers 50% soft thermal derating");

        /* Hard Tdie cutoff at 82C latches thermal hysteresis; blocked at 70C, resumes at <=65C */
        CHECK(o1batt_cp_eval_safety_gate(1, 4100U, 3080U, O1BATT_JEITA_NORMAL, 82U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_TDIE_HOT &&
              therm_latch == 1U,
              "SC8585 Tdie >= 82C triggers TDIE_HOT exit and sets thermal latch");

        CHECK(o1batt_cp_eval_safety_gate(0, 4100U, 3080U, O1BATT_JEITA_NORMAL, 70U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_TDIE_HOT &&
              therm_latch == 1U,
              "Thermal hysteresis blocks CP re-entry while Tdie (70C) > 65C");

        CHECK(o1batt_cp_eval_safety_gate(0, 4100U, 3080U, O1BATT_JEITA_NORMAL, 65U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_NONE &&
              therm_latch == 0U && derate == 100U,
              "Thermal hysteresis clears and allows re-entry once Tdie <= 65C");

        /* JEITA warm/hot exit + hysteresis (must cool <= 42C = 3152 dK) */
        CHECK(o1batt_cp_eval_safety_gate(1, 4100U, 3200U, O1BATT_JEITA_WARM, 45U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_JEITA &&
              therm_latch == 1U,
              "JEITA WARM (>45C) triggers immediate CP exit and thermal latch");

        CHECK(o1batt_cp_eval_safety_gate(0, 4100U, 3170U, O1BATT_JEITA_NORMAL, 45U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_JEITA &&
              therm_latch == 1U,
              "JEITA hysteresis blocks re-entry at 43.9C (>42.0C resume threshold)");

        CHECK(o1batt_cp_eval_safety_gate(0, 4100U, 3140U, O1BATT_JEITA_NORMAL, 45U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_NONE &&
              therm_latch == 0U,
              "JEITA hysteresis clears and allows re-entry once battery <= 42.0C");

        /* VBAT full exit (>=4450mV) + hysteresis (must drop <= 4200mV) */
        CHECK(o1batt_cp_eval_safety_gate(1, 4450U, 3050U, O1BATT_JEITA_NORMAL, 45U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_VBAT_FULL &&
              vbat_latch == 1U,
              "VBAT >= 4450mV triggers VBAT_FULL exit and latches");

        CHECK(o1batt_cp_eval_safety_gate(0, 4320U, 3050U, O1BATT_JEITA_NORMAL, 45U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_VBAT_FULL &&
              vbat_latch == 1U,
              "VBAT hysteresis blocks re-entry at 4320mV (>4200mV)");

        CHECK(o1batt_cp_eval_safety_gate(0, 4190U, 3050U, O1BATT_JEITA_NORMAL, 45U, 42,
                                         &vbat_latch, &therm_latch, &derate) == O1BATT_CP_EXIT_NONE &&
              vbat_latch == 0U,
              "VBAT hysteresis clears and allows re-entry once VBAT <= 4200mV");
    }
}

static void test_otg_hub_no_false_charging(void) {
    O1BATT_FG_SAMPLE fg_m, fg_s;
    O1BATT_SC6601A_SAMPLE sc;
    O1BATT_PD_STATE pd;
    O1BATT_STATUS_INFO st;

    memset(&fg_m, 0, sizeof(fg_m));
    memset(&fg_s, 0, sizeof(fg_s));
    memset(&sc,   0, sizeof(sc));
    memset(&pd,   0, sizeof(pd));

    fg_m.valid = 1U; fg_m.voltage_mv = 4150U; fg_m.current_ma = -450; fg_m.avg_current_ma = -450;
    fg_m.soc_pct = 82U; fg_m.soh_pct = 97U; fg_m.rm_mah = 3800U; fg_m.fcc_mah = 4650U; fg_m.dc_mah = 5305U; fg_m.temp_dk = 3010U;
    fg_s = fg_m;

    /* 1. Driver-enabled 5V OTG boost powering an unpowered USB Hub (VBUS=5V, sc.online=1) */
    sc.valid = 1U; sc.online = 1U; sc.vbus_mv = 5020U; sc.ibus_ma = 0U; sc.chg_phase = O1BATT_CHG_STAT_CC;
    pd.otg_boost_on = 1U; pd.power_role = O1BATT_PD_PR_SOURCE; pd.last_role_ctrl = 0x15U;
    pd.last_cc_status = 0x02U; /* Partner Rd on CC1, bit4=0 */
    pd.last_pwr_status = 0x1CU; /* VBUS_PRESENT + SOURCING_VBUS */
    uint32_t otg = o1batt_is_otg_sourcing(&pd, 1U);
    CHECK(otg == 1U, "USB Hub with OTG boost on is detected as otg_sourcing=1");
    o1batt_combine_telemetry_ex(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, otg, &st);
    CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == 0U &&
          (st.power_state & O1BATT_PWR_DISCHARGING) != 0U && st.sc_online == 0U,
          "USB Hub OTG sourcing NEVER reports ON_LINE or CHARGING");

    /* 2. UEFI-left OTG GPIO high (otg_boost_on==0) + Rd Hub + 5V VBUS */
    memset(&pd, 0, sizeof(pd));
    pd.last_role_ctrl = 0x15U; pd.last_cc_status = 0x02U; pd.last_pwr_status = 0x0CU;
    otg = o1batt_is_otg_sourcing(&pd, 1U);
    CHECK(otg == 1U, "UEFI-left OTG GPIO high with Rd Hub is detected as otg_sourcing=1");
    o1batt_combine_telemetry_ex(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, otg, &st);
    CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == 0U &&
          (st.power_state & O1BATT_PWR_DISCHARGING) != 0U,
          "UEFI-left OTG Hub NEVER reports ON_LINE or CHARGING");

    /* 3. Real USB-C charger with Partner Rp (CC bit4==1) overrides stale UEFI OTG GPIO */
    pd.last_cc_status = 0x13U; pd.last_pwr_status = 0x0CU;
    otg = o1batt_is_otg_sourcing(&pd, 1U);
    CHECK(otg == 0U, "Real USB-C charger (Partner Rp) is NEVER treated as otg_sourcing");
    fg_m.current_ma = 1200; fg_m.avg_current_ma = 1200; fg_s = fg_m;
    sc.ibus_ma = 1800U; sc.chg_phase = O1BATT_CHG_STAT_CC;
    o1batt_combine_telemetry_ex(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, otg, &st);
    CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING),
          "Real USB-C charger still reports ON_LINE | CHARGING");

    /* 4. Ghost 5V VBUS backfeed (unpowered hub, ibus=0, discharging -900mA, no chg phase) */
    fg_m.current_ma = -450; fg_m.avg_current_ma = -450; fg_s = fg_m;
    sc.online = 1U; sc.vbus_mv = 4900U; sc.ibus_ma = 0U; sc.chg_phase = O1BATT_CHG_STAT_NONE;
    o1batt_combine_telemetry_ex(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, 0U, &st);
    CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == 0U &&
          (st.power_state & O1BATT_PWR_DISCHARGING) != 0U,
          "Ghost 5V VBUS backfeed with 0mA IBUS and active discharge reports DISCHARGING");

    /* 5. Real 18V SC8585 CP fast charge (buck paused ibus=0, FG +3000mA) still reports ON_LINE | CHARGING */
    fg_m.current_ma = 1500; fg_m.avg_current_ma = 1500; fg_s = fg_m;
    sc.online = 1U; sc.vbus_mv = 18000U; sc.ibus_ma = 0U; sc.chg_phase = O1BATT_CHG_STAT_NONE;
    o1batt_combine_telemetry_ex(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, 0U, &st);
    CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING),
          "18V CP fast charge with buck paused still reports ON_LINE | CHARGING");

    /* 6. Real slow 5V/500mA charger under heavy load (ibus=450mA, FG -400mA, chg_phase=CC) still reports ON_LINE | CHARGING */
    fg_m.current_ma = -200; fg_m.avg_current_ma = -200; fg_s = fg_m;
    sc.online = 1U; sc.vbus_mv = 4950U; sc.ibus_ma = 450U; sc.chg_phase = O1BATT_CHG_STAT_CC;
    o1batt_combine_telemetry_ex(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, 0U, &st);
    CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING),
          "Real slow 5V/500mA charger under heavy load still reports ON_LINE | CHARGING");

    /* 7. Hub unplug transient: OTG transitions 1->0 while SC6601A still holds 5040mV/492mA -> ZERO charging flicker! */
    {
        uint32_t cd = 0U;
        uint32_t eff;
        fg_m.current_ma = -850; fg_m.avg_current_ma = -850; fg_s = fg_m;
        sc.online = 1U; sc.vbus_mv = 5040U; sc.ibus_ma = 492U; sc.chg_phase = O1BATT_CHG_STAT_CC;
        /* Poll 0: Hub still plugged in (otg=1) */
        eff = o1batt_eval_otg_effective(1U, 1U, 0x02U, 5040U, -1700, &cd);
        CHECK(eff == 1U && cd == 2U, "OTG active arms detach cooldown=2");
        /* Poll 1: Exact unplug poll (otg_now=0, prev_otg=1, stale sc=5040mV/492mA, no Rp) */
        eff = o1batt_eval_otg_effective(0U, 1U, 0x20U, 5040U, -1690, &cd);
        CHECK(eff == 1U && cd == 2U, "Exact Hub unplug poll suppresses stale 5V OTG boost sample");
        o1batt_combine_telemetry_ex(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, eff, &st);
        CHECK((st.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == 0U &&
              (st.power_state & O1BATT_PWR_DISCHARGING) != 0U,
              "Hub unplug poll NEVER flickers ON_LINE or CHARGING");
        /* Poll 2: Decaying VBUS capacitor at 4100mV still suppressed */
        eff = o1batt_eval_otg_effective(0U, 0U, 0x20U, 4100U, -1600, &cd);
        CHECK(eff == 1U && cd == 1U, "Decaying VBUS (4100mV) suppressed during cooldown");
        /* Poll 3: VBUS bled to 3mV -> cooldown clears immediately */
        eff = o1batt_eval_otg_effective(0U, 0U, 0x20U, 3U, -1550, &cd);
        CHECK(eff == 0U && cd == 0U, "Cooldown clears immediately once VBUS < 2000mV");
        /* Real charger plugged immediately after Hub unplug (CC Rp bit4=1) cancels cooldown instantly */
        cd = 2U;
        eff = o1batt_eval_otg_effective(0U, 1U, 0x13U, 5000U, -200, &cd);
        CHECK(eff == 0U && cd == 0U, "Real USB-C charger (Partner Rp) cancels Hub unplug cooldown immediately");
    }

    /* 8. SC6601A OTG buck isolate clears CHG_EN(0x3C[0]) + VAC_PD(0x08[5]) safely & restores on detach (upstream 5315039) */
    {
        MOCK_I2C m;
        O1BATT_I2C_BUS bus;
        uint32_t blocked = 0U;
        mock_i2c_init(&m);
        bind_bus(&bus, &m);
        m.slave_present[SC6601A_ADDR] = 1U;
        m.regs[SC6601A_ADDR][SC6601A_REG_CHG_CTRL] = 0x01U; /* CHG_EN=1 */
        m.regs[SC6601A_ADDR][SC6601A_REG_HK_CTRL2] = 0x20U; /* VAC_PD=1 */

        CHECK(o1batt_sc6601_set_otg_buck_isolate(&bus, 1, 0, &blocked) == O1BATT_I2C_OK, "OTG buck isolate ON OK");
        CHECK(blocked == 0U, "OTG buck isolate uses allowlisted regs only");
        CHECK((m.regs[SC6601A_ADDR][SC6601A_REG_CHG_CTRL] & 0x01U) == 0U, "OTG buck isolate clears CHG_EN=0");
        CHECK((m.regs[SC6601A_ADDR][SC6601A_REG_HK_CTRL2] & 0x20U) == 0U, "OTG buck isolate clears VAC_PD=0");

        CHECK(o1batt_sc6601_set_otg_buck_isolate(&bus, 0, 1, &blocked) == O1BATT_I2C_OK, "OTG buck restore OK");
        CHECK((m.regs[SC6601A_ADDR][SC6601A_REG_CHG_CTRL] & 0x01U) == 1U, "OTG buck restore sets CHG_EN=1");
        CHECK((m.regs[SC6601A_ADDR][SC6601A_REG_HK_CTRL2] & 0x20U) == 0x20U, "OTG buck restore sets VAC_PD=1");
    }
}

/* =========================================================================
 * Test 10: Dual-Parallel Single-FG Miss Scaling (No 40%->20% Drop) & CP Soft-Start No Flicker
 * ========================================================================= */
static void test_dual_fg_no_halving_and_cp_no_flicker(void) {
    O1BATT_FG_SAMPLE fg_m, fg_s, fg_bad;
    O1BATT_SC6601A_SAMPLE sc;
    O1BATT_STATUS_INFO st_both, st_s_only, st_m_only, st_dijun, st_cp, st_fb;

    memset(&fg_m,   0, sizeof(fg_m));
    memset(&fg_s,   0, sizeof(fg_s));
    memset(&fg_bad, 0, sizeof(fg_bad));
    memset(&sc,     0, sizeof(sc));

    fg_m.valid = 1U; fg_m.voltage_mv = 3820U; fg_m.current_ma = -250; fg_m.avg_current_ma = -240;
    fg_m.soc_pct = 40U; fg_m.soh_pct = 97U; fg_m.rm_mah = 1932U; fg_m.fcc_mah = 4845U; fg_m.dc_mah = 5305U;
    fg_m.temp_dk = 3052U; fg_m.tte_min = 460U; fg_m.ttf_min = 0xFFFFU;

    fg_s.valid = 1U; fg_s.voltage_mv = 3820U; fg_s.current_ma = -240; fg_s.avg_current_ma = -230;
    fg_s.soc_pct = 40U; fg_s.soh_pct = 97U; fg_s.rm_mah = 1930U; fg_s.fcc_mah = 4844U; fg_s.dc_mah = 5305U;
    fg_s.temp_dk = 3052U; fg_s.tte_min = 470U; fg_s.ttf_min = 0xFFFFU;

    /* Baseline: both FGs healthy */
    o1batt_combine_telemetry_v3(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, 0U, 0U, &st_both);
    /* Master transient NACK (I2C20 bus contention with SC8585), Slave healthy */
    o1batt_combine_telemetry_v3(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_bad, &fg_s, &sc, 0U, 0U, 0U, &st_s_only);
    CHECK(st_s_only.topology == O1BATT_TOPO_DUAL_PARALLEL &&
          st_s_only.remaining_mah == 3860U && st_s_only.full_charge_mah == 9688U && st_s_only.design_mah == 10610U &&
          st_s_only.current_ma == -480 && st_s_only.remaining_mwh >= (st_both.remaining_mwh - 50U),
          "Violin master FG transient miss scales slave x2 (no 40%->20% Windows capacity halving)");

    /* Slave transient NACK, Master healthy */
    o1batt_combine_telemetry_v3(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_bad, &sc, 0U, 0U, 0U, &st_m_only);
    CHECK(st_m_only.topology == O1BATT_TOPO_DUAL_PARALLEL &&
          st_m_only.remaining_mah == 3864U && st_m_only.design_mah == 10610U && st_m_only.current_ma == -500,
          "Violin slave FG transient miss scales master x2");

    /* Single-cell dijun must NOT scale x2 */
    o1batt_combine_telemetry_v3(O1BATT_BOARD_DIJUN, O1BATT_TOPO_DIJUN_1S, &fg_m, &fg_bad, &sc, 0U, 0U, 0U, &st_dijun);
    CHECK(st_dijun.topology == O1BATT_TOPO_DIJUN_1S &&
          st_dijun.remaining_mah == 1932U && st_dijun.design_mah == 5305U && st_dijun.current_ma == -250,
          "Single-cell dijun does NOT double capacity or current");

    /* Emergency SC6601A VBAT fallback on violin uses 10610mAh 1S2P capacity */
    sc.valid = 1U; sc.online = 0U; sc.vbat_mv = 3820U; sc.die_temp_c = 38;
    o1batt_combine_telemetry_v3(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_bad, &fg_bad, &sc, 0U, 0U, 0U, &st_fb);
    CHECK(st_fb.topology == O1BATT_TOPO_DUAL_PARALLEL && st_fb.design_mah == 10610U && st_fb.full_charge_mah == 10610U,
          "Violin VBAT emergency fallback preserves 10610mAh dual-pack denominator");

    /* CP soft-start first second: SC6601A Buck paused (online=0, vbus=3mV), FG momentarily -2300mA -> steady ON_LINE|CHARGING */
    fg_m.current_ma = -1150; fg_m.avg_current_ma = -1150;
    fg_s.current_ma = -1150; fg_s.avg_current_ma = -1150;
    sc.valid = 1U; sc.online = 0U; sc.vbus_mv = 3U; sc.ibus_ma = 5U; sc.chg_phase = O1BATT_CHG_STAT_NONE;
    o1batt_combine_telemetry_v3(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, 0U, 1U, &st_cp);
    CHECK((st_cp.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING) &&
          (st_cp.power_state & O1BATT_PWR_DISCHARGING) == 0U,
          "Active CP soft-start with paused Buck & negative pack current keeps ON_LINE|CHARGING (zero icon flicker)");

    /* OTG sourcing still takes strict precedence over cp_active */
    o1batt_combine_telemetry_v3(O1BATT_BOARD_VIOLIN, O1BATT_TOPO_DUAL_PARALLEL, &fg_m, &fg_s, &sc, 0U, 1U, 1U, &st_cp);
    CHECK((st_cp.power_state & (O1BATT_PWR_ON_LINE | O1BATT_PWR_CHARGING)) == 0U &&
          (st_cp.power_state & O1BATT_PWR_DISCHARGING) != 0U,
          "OTG sourcing overrides cp_active and reports DISCHARGING");
}

int main(void) {
    test_sc6601_adc_live_and_freeze();
    test_sc6601_allowlist_and_ovp14();
    test_sc8585_safety_fence();
    test_pd_9v_interlock_rx_and_uefi_exit();
    test_violin_1s2p_combiner();
    test_prj060_and_abi();
    test_mipps_crypto_and_apdo();
    test_cp_pps_engine();
    test_otg_hub_no_false_charging();
    test_dual_fg_no_halving_and_cp_no_flicker();

    printf("[HOST TESTS] passed=%d failed=%d\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
