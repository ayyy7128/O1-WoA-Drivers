/*
 * test_o1bt_host.c — Freestanding Windows x64 Host Unit Test Suite for o1bt.c
 *
 * Tests:
 *   1. PRJ-060 <+0x800 guard on PERI_CRG / PERI_IOM / PERIR_IOC
 *   2. Connsys v3 coexistence with active o1wifi.sys (GPIO_113 untouched, GPIO_115 & SPMI 0x1001 preserved)
 *   3. Connsys v3 cold boot + Gate 5 safe power-off (GPIO_114 reset only)
 *   4. DW-APB UART3 clock gate (PERI_CRG +0x010/+0x018 bits 18 & 20) & baud divisors (115200..12M)
 *   5. MT6639 9-section firmware container parser (valid + negative boundary cases)
 *   6. HCI H4 streaming parser (garbage resync, byte fragmentation, EVT/ACL/CMD/ISO, oversize reject)
 *   7. End-to-end simulated MT6639 UART WMT baud switch + FW download + HCI_Reset + Read_BD_ADDR +
 *      SSP pairable + BLE Adv & Classic EIR discovery + AD name parsing & dedup
 */

#define O1BT_HOST_TEST 1
#include "../src/o1bt.c"

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;

#define STD_OUTPUT_HANDLE ((DWORD)-11)

__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite, DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) void   ExitProcess(uint32_t uExitCode);

void *memset(void *dst, int c, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)c;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

static HANDLE g_out = NULL;
static uint32_t g_pass = 0u;
static uint32_t g_fail = 0u;

static void out_str(const char *s)
{
    size_t n = 0;
    while (s[n]) ++n;
    DWORD w = 0;
    WriteFile(g_out, s, (DWORD)n, &w, NULL);
}

static void out_u32(uint32_t v)
{
    char buf[16];
    int n = 0;
    if (v == 0u) buf[n++] = '0';
    else { while (v > 0u) { buf[n++] = (char)('0' + (v % 10u)); v /= 10u; } }
    char rev[16];
    for (int i = 0; i < n; ++i) rev[i] = buf[n - 1 - i];
    rev[n] = '\0';
    out_str(rev);
}

static int c_streq(const char *a, const char *b)
{
    while (*a && *b) { if (*a != *b) return 0; ++a; ++b; }
    return (*a == '\0' && *b == '\0');
}

#define EXPECT(cond, msg) do { \
    if (!(cond)) { \
        out_str("[FAIL] "); out_str(msg); out_str("\r\n"); \
        g_fail++; \
        return; \
    } \
} while (0)

#define PASS_CASE(name) do { \
    out_str("[PASS] "); out_str(name); out_str("\r\n"); \
    g_pass++; \
} while (0)

/* =========================================================================
 * Mock XRING O1 Hardware + Simulated MT6639 Bluetooth Controller over UART3
 * ========================================================================= */

#define MOCK_RX_CAP 8192u

typedef struct _MOCK_HW {
    uint32_t crg_clkgt1_ro;
    uint32_t crg_rst2_ro;
    uint32_t crg_clkdiv3;
    uint32_t iom[0x200];
    uint32_t ioc[0x200];
    uint32_t gpio4_ddr;
    uint32_t gpio4_out;
    uint32_t gpio1_in;
    uint32_t wf_rst_writes;
    uint32_t pmic_en_low_writes;
    uint32_t bt_rst_low_writes;
    uint32_t bt_rst_high_writes;

    uint8_t  spmi_clk32k;
    uint32_t spmi_clk32k_clear_writes;
    int      lock_depth;
    uint32_t lock_calls;
    uint32_t unlock_calls;

    /* DW-APB UART3 state */
    uint32_t uart_lcr;
    uint32_t uart_dll;
    uint32_t uart_dlh;
    uint32_t uart_dlf;
    uint32_t uart_mcr;
    uint32_t uart_fcr;
    uint32_t uart_srr_count;

    /* Simulated MT6639 BT UART H4 controller */
    O1BT_H4_PARSER ctrl_parser;
    uint8_t  rx_fifo[MOCK_RX_CAP];
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t rx_count;
    uint32_t wmt_dwnld_cmds;
    uint32_t wmt_baud_switches;
    uint32_t wmt_func_on_cmds;
    uint32_t hci_resets;
    uint8_t  ssp_enabled;
    uint8_t  scan_enable_bits;
} MOCK_HW;

static void mock_rx_push(MOCK_HW *m, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        if (m->rx_count >= MOCK_RX_CAP) break;
        m->rx_fifo[m->rx_tail] = data[i];
        m->rx_tail = (m->rx_tail + 1u) % MOCK_RX_CAP;
        m->rx_count++;
    }
}

static void mock_push_wmt_evt(MOCK_HW *m, uint8_t wmt_op, uint8_t status)
{
    uint8_t evt[8] = {
        HCI_H4_TYPE_EVT, HCI_EVT_MTK_WMT, 0x05u,
        0x02u, wmt_op, 0x01u, 0x00u, status
    };
    mock_rx_push(m, evt, sizeof(evt));
}

static void mock_push_cmd_complete(MOCK_HW *m, uint16_t opcode, const uint8_t *ret_params, uint8_t rlen)
{
    uint8_t evt[64];
    evt[0] = HCI_H4_TYPE_EVT;
    evt[1] = HCI_EVT_CMD_COMPLETE;
    evt[2] = (uint8_t)(3u + rlen);
    evt[3] = 0x01u; /* num_hci_cmd_pkts */
    o1bt_put_le16(evt + 4u, opcode);
    if (rlen > 0u && ret_params) o1bt_memcpy(evt + 6u, ret_params, rlen);
    mock_rx_push(m, evt, (size_t)(6u + rlen));
}

static void mock_push_cmd_status(MOCK_HW *m, uint16_t opcode, uint8_t status)
{
    uint8_t evt[7];
    evt[0] = HCI_H4_TYPE_EVT;
    evt[1] = HCI_EVT_CMD_STATUS;
    evt[2] = 0x04u;
    evt[3] = status;
    evt[4] = 0x01u;
    o1bt_put_le16(evt + 5u, opcode);
    mock_rx_push(m, evt, sizeof(evt));
}

static void mock_push_ble_focus_pen_adv(MOCK_HW *m)
{
    /* LE Meta Event (0x3E), subevent 0x02 (Adv Report), 1 report:
     * addr = FF:17:C0:EE:61:70 (LE: 70 61 EE C0 17 FF), name = "Xiaomi Focus Pen", RSSI = -42 */
    static const uint8_t name_ad[] = {
        17u, 0x09u, 'X','i','a','o','m','i',' ','F','o','c','u','s',' ','P','e','n'
    };
    uint8_t evt[64];
    size_t p = 0u;
    evt[p++] = HCI_H4_TYPE_EVT;
    evt[p++] = HCI_EVT_LE_META;
    evt[p++] = (uint8_t)(2u + 10u + sizeof(name_ad));
    evt[p++] = HCI_LE_SUBEVT_ADV_REPORT;
    evt[p++] = 1u; /* num_reports */
    evt[p++] = 0u; /* ADV_IND */
    evt[p++] = 1u; /* random addr */
    evt[p++] = 0xFFu; evt[p++] = 0x17u; evt[p++] = 0xC0u;
    evt[p++] = 0xEEu; evt[p++] = 0x61u; evt[p++] = 0x70u;
    evt[p++] = (uint8_t)sizeof(name_ad);
    o1bt_memcpy(evt + p, name_ad, sizeof(name_ad));
    p += sizeof(name_ad);
    evt[p++] = (uint8_t)(int8_t)-42;
    mock_rx_push(m, evt, p);
}

static void mock_push_classic_eir(MOCK_HW *m)
{
    /* Extended Inquiry Result (0x2F): addr = 11:22:33:44:55:66, CoD = 0x240404, RSSI = -55, name = "Xiaomi Buds 5" */
    static const uint8_t eir[] = {
        14u, 0x09u, 'X','i','a','o','m','i',' ','B','u','d','s',' ','5'
    };
    uint8_t evt[64];
    size_t p = 0u;
    evt[p++] = HCI_H4_TYPE_EVT;
    evt[p++] = HCI_EVT_EXT_INQUIRY_RESULT;
    evt[p++] = (uint8_t)(15u + sizeof(eir));
    evt[p++] = 1u; /* num_resp */
    evt[p++] = 0x66u; evt[p++] = 0x55u; evt[p++] = 0x44u;
    evt[p++] = 0x33u; evt[p++] = 0x22u; evt[p++] = 0x11u;
    evt[p++] = 0x01u; /* page_scan */
    evt[p++] = 0x00u; /* rsv */
    evt[p++] = 0x04u; evt[p++] = 0x04u; evt[p++] = 0x24u; /* CoD */
    evt[p++] = 0x00u; evt[p++] = 0x00u; /* clk_off */
    evt[p++] = (uint8_t)(int8_t)-55;
    o1bt_memcpy(evt + p, eir, sizeof(eir));
    p += sizeof(eir);
    mock_rx_push(m, evt, p);
}

static void mock_mt6639_handle_tx_byte(MOCK_HW *m, uint8_t b)
{
    /* MT6639 1-byte 0xFF wakeup outside an H4 packet */
    if (m->ctrl_parser.state == 0u && b == 0xFFu) {
        static const uint8_t w_evt[9] = { 0x04u, 0xE4u, 0x06u, 0x02u, 0x03u, 0x02u, 0x00u, 0x00u, 0x03u };
        mock_rx_push(m, w_evt, sizeof(w_evt));
        return;
    }

    O1BT_H4_PACKET pkt;
    if (o1bt_h4_feed_byte(&m->ctrl_parser, b, &pkt) != 1) return;

    /* Connac3 H4 ACL (0x02) WMT patch data chunks */
    if (pkt.pkt_type == HCI_H4_TYPE_ACL && pkt.payload_len >= 9u &&
        pkt.payload[0] == 0x6Fu && pkt.payload[1] == 0xFCu && pkt.payload[5] == MTK_WMT_OP_PATCH_DWNLD) {
        m->wmt_dwnld_cmds++;
        mock_push_wmt_evt(m, MTK_WMT_OP_PATCH_DWNLD, 0u);
        return;
    }

    if (pkt.pkt_type != HCI_H4_TYPE_CMD || pkt.payload_len < 3u) return;

    uint16_t op = o1bt_le16(pkt.payload);
    if (op == HCI_OP_MTK_WMT && pkt.payload_len >= 8u) {
        uint8_t wmt_op = pkt.payload[4];
        if (wmt_op == MTK_WMT_OP_UART_CONF) {
            if (pkt.payload_len >= 9u && pkt.payload[7] == 0x01u) m->wmt_baud_switches++;
            mock_push_wmt_evt(m, wmt_op, 0u);
        } else if (wmt_op == MTK_WMT_OP_PATCH_DWNLD) {
            m->wmt_dwnld_cmds++;
            /* fw_state==0 section header -> reply 0 (PATCH_NEED_DOWNLOAD per btmtk_main.h L71!) */
            mock_push_wmt_evt(m, wmt_op, 0u);
        } else if (wmt_op == MTK_WMT_OP_FUNC_CTRL) {
            m->wmt_func_on_cmds++;
            mock_push_wmt_evt(m, wmt_op, 0u);
        } else {
            mock_push_wmt_evt(m, wmt_op, 0u);
        }
    } else if (op == HCI_OP_RESET) {
        m->hci_resets++;
        uint8_t ok = 0u;
        mock_push_cmd_complete(m, op, &ok, 1u);
    } else if (op == HCI_OP_READ_LOCAL_VER) {
        /* status=0, hci_ver=0x0D(BT5.4), hci_rev=0x6639, lmp_ver=0x0D, mfg=0x0046(MTK), lmp_sub=0x2508 */
        uint8_t r[9] = { 0x00u, 0x0Du, 0x39u, 0x66u, 0x0Du, 0x46u, 0x00u, 0x08u, 0x25u };
        mock_push_cmd_complete(m, op, r, 9u);
    } else if (op == HCI_OP_READ_BD_ADDR) {
        uint8_t r[7] = { 0x00u, 0xFFu, 0x17u, 0xC0u, 0xEEu, 0x61u, 0x70u };
        mock_push_cmd_complete(m, op, r, 7u);
    } else if (op == HCI_OP_WRITE_SSP_MODE && pkt.payload_len >= 4u) {
        m->ssp_enabled = pkt.payload[3];
        uint8_t ok = 0u;
        mock_push_cmd_complete(m, op, &ok, 1u);
    } else if (op == HCI_OP_WRITE_SCAN_ENABLE && pkt.payload_len >= 4u) {
        m->scan_enable_bits = pkt.payload[3];
        uint8_t ok = 0u;
        mock_push_cmd_complete(m, op, &ok, 1u);
    } else if (op == HCI_OP_LE_SET_SCAN_ENABLE && pkt.payload_len >= 5u) {
        uint8_t ok = 0u;
        mock_push_cmd_complete(m, op, &ok, 1u);
        if (pkt.payload[3] == 1u) {
            mock_push_ble_focus_pen_adv(m);
            mock_push_ble_focus_pen_adv(m); /* duplicate to test dedup & seen_count */
        }
    } else if (op == HCI_OP_INQUIRY) {
        mock_push_cmd_status(m, op, 0u);
        mock_push_classic_eir(m);
    } else {
        uint8_t ok = 0u;
        mock_push_cmd_complete(m, op, &ok, 1u);
    }
}

static uint32_t mock_rd32(void *ctx, O1BT_MMIO_BLK blk, uint32_t off)
{
    MOCK_HW *m = (MOCK_HW *)ctx;
    if (blk == O1BT_BLK_PERI_CRG) {
        if (off == O1BT_CRG_CLKGT1_RO) return m->crg_clkgt1_ro;
        if (off == O1BT_CRG_RST2_RO)   return m->crg_rst2_ro;
        if (off == O1BT_CRG_CLKDIV3)   return m->crg_clkdiv3;
        return 0u;
    }
    if (blk == O1BT_BLK_PERI_IOM)  return (off < 0x800u) ? m->iom[off >> 2] : 0u;
    if (blk == O1BT_BLK_PERIR_IOC) return (off < 0x800u) ? m->ioc[off >> 2] : 0u;
    if (blk == O1BT_BLK_GPIO4) {
        if (off == O1BT_DW_GPIO_DDR) return m->gpio4_ddr;
        if (off == O1BT_DW_GPIO_EXT) return m->gpio4_out;
        return 0u;
    }
    if (blk == O1BT_BLK_GPIO1) {
        if (off == O1BT_DW_GPIO_EXT) return m->gpio1_in;
        return 0u;
    }
    if (blk == O1BT_BLK_UART3) {
        if (off == DW_UART_RBR && !(m->uart_lcr & DW_UART_LCR_DLAB)) {
            if (m->rx_count == 0u) return 0u;
            uint8_t b = m->rx_fifo[m->rx_head];
            m->rx_head = (m->rx_head + 1u) % MOCK_RX_CAP;
            m->rx_count--;
            return b;
        }
        if (off == DW_UART_LSR) {
            return DW_UART_LSR_THRE | DW_UART_LSR_TEMT | (m->rx_count > 0u ? DW_UART_LSR_DR : 0u);
        }
        if (off == DW_UART_USR) {
            return DW_UART_USR_TFNF | (m->rx_count > 0u ? DW_UART_USR_RFNE : 0u);
        }
        if (off == DW_UART_LCR) return m->uart_lcr;
        if (off == DW_UART_MCR) return m->uart_mcr;
    }
    return 0u;
}

static void mock_wr32(void *ctx, O1BT_MMIO_BLK blk, uint32_t off, uint32_t val)
{
    MOCK_HW *m = (MOCK_HW *)ctx;
    if (blk == O1BT_BLK_PERI_CRG) {
        if (off == O1BT_CRG_CLKGT1_W1S) m->crg_clkgt1_ro |= val;
        if (off == O1BT_CRG_RST2_W1S)   m->crg_rst2_ro   |= val;
        if (off == O1BT_CRG_CLKDIV3)    m->crg_clkdiv3    = val;
        return;
    }
    if (blk == O1BT_BLK_PERI_IOM && off < 0x800u)  { m->iom[off >> 2] = val; return; }
    if (blk == O1BT_BLK_PERIR_IOC && off < 0x800u) { m->ioc[off >> 2] = val; return; }
    if (blk == O1BT_BLK_GPIO4) {
        if (off == O1BT_DW_GPIO_DDR) {
            if ((val & 1u) != (m->gpio4_ddr & 1u)) m->wf_rst_writes++;
            m->gpio4_ddr = val;
        } else if (off == O1BT_DW_GPIO_DR0) {
            uint32_t mask = (val >> 16) & 0xFFFFu;
            uint32_t data = val & 0xFFFFu;
            if (mask & (1u << O1BT_GPIO4_WF_RST_BIT)) m->wf_rst_writes++;
            if ((mask & (1u << O1BT_GPIO4_PMIC_EN_BIT)) && !(data & (1u << O1BT_GPIO4_PMIC_EN_BIT))) {
                m->pmic_en_low_writes++;
            }
            if (mask & (1u << O1BT_GPIO4_BT_RST_BIT)) {
                if (data & (1u << O1BT_GPIO4_BT_RST_BIT)) m->bt_rst_high_writes++;
                else m->bt_rst_low_writes++;
            }
            m->gpio4_out = (m->gpio4_out & ~mask) | (data & mask);
        }
        return;
    }
    if (blk == O1BT_BLK_UART3) {
        if (off == DW_UART_LCR) { m->uart_lcr = val; return; }
        if (off == DW_UART_DLL && (m->uart_lcr & DW_UART_LCR_DLAB)) { m->uart_dll = val & 0xFFu; return; }
        if (off == DW_UART_DLH && (m->uart_lcr & DW_UART_LCR_DLAB)) { m->uart_dlh = val & 0xFFu; return; }
        if (off == DW_UART_DLF) { m->uart_dlf = val & 0x0Fu; return; }
        if (off == DW_UART_MCR) { m->uart_mcr = val; return; }
        if (off == DW_UART_FCR) { m->uart_fcr = val; return; }
        if (off == DW_UART_SRR) { m->uart_srr_count++; return; }
        if (off == DW_UART_THR && !(m->uart_lcr & DW_UART_LCR_DLAB)) {
            mock_mt6639_handle_tx_byte(m, (uint8_t)(val & 0xFFu));
        }
    }
}

static int mock_spmi_xfer(void *ctx, uint16_t reg, uint8_t *val, int write)
{
    MOCK_HW *m = (MOCK_HW *)ctx;
    if (m->lock_depth != 1) return -99; /* MUST hold O1SpmiFfaSync! */
    if (reg == O1BT_SPMI_REG_CLK32K_O2) {
        if (write) {
            if ((m->spmi_clk32k & 1u) && ((*val & 1u) == 0u)) m->spmi_clk32k_clear_writes++;
            m->spmi_clk32k = *val;
        } else {
            *val = m->spmi_clk32k;
        }
        return 0;
    }
    return -1;
}

static void mock_lock(void *ctx)   { MOCK_HW *m = (MOCK_HW *)ctx; m->lock_depth++; m->lock_calls++; }
static void mock_unlock(void *ctx) { MOCK_HW *m = (MOCK_HW *)ctx; m->lock_depth--; m->unlock_calls++; }
static void mock_delay(void *ctx, uint32_t t) { (void)ctx; (void)t; }

static void init_mock_ops(MOCK_HW *m, O1BT_HW_OPS *ops)
{
    o1bt_memzero(m, sizeof(*m));
    o1bt_memzero(ops, sizeof(*ops));
    ops->ctx           = m;
    ops->rd32          = mock_rd32;
    ops->wr32          = mock_wr32;
    ops->spmi_xfer     = mock_spmi_xfer;
    ops->lock_shared   = mock_lock;
    ops->unlock_shared = mock_unlock;
    ops->delay_us      = mock_delay;
    ops->delay_ms      = mock_delay;
}

/* =========================================================================
 * Unit Test Cases
 * ========================================================================= */

static MOCK_HW g_mock;
static O1BT_CORE g_core;

static void test_prj060_guard(void)
{
    MOCK_HW *m = &g_mock;
    O1BT_HW_OPS ops;
    init_mock_ops(m, &ops);

    EXPECT(o1bt_is_prj060_safe(O1BT_BLK_PERI_CRG, 0x010u) == 1, "PERI_CRG +0x010 allowed");
    EXPECT(o1bt_is_prj060_safe(O1BT_BLK_PERI_CRG, 0x7FCu) == 1, "PERI_CRG +0x7FC allowed");
    EXPECT(o1bt_is_prj060_safe(O1BT_BLK_PERI_CRG, 0x800u) == 0, "PERI_CRG +0x800 blocked");
    EXPECT(o1bt_is_prj060_safe(O1BT_BLK_PERI_IOM, 0x804u) == 0, "PERI_IOM +0x804 blocked");
    EXPECT(o1bt_is_prj060_safe(O1BT_BLK_PERIR_IOC, 0xFFCu) == 0, "PERIR_IOC +0xFFC blocked");
    EXPECT(o1bt_safe_wr32(&ops, O1BT_BLK_PERI_CRG, 0x800u, 1u) == -60, "safe_wr32 blocks >=0x800");
    EXPECT(o1bt_safe_rd32(&ops, O1BT_BLK_PERI_CRG, 0x800u) == 0xDEAD0600u, "safe_rd32 blocks >=0x800");
    PASS_CASE("test_prj060_guard");
}

static void test_connv3_coexistence_with_wifi(void)
{
    MOCK_HW *m = &g_mock;
    O1BT_HW_OPS ops;
    O1BT_CONNV3_STATE cs;
    init_mock_ops(m, &ops);
    o1bt_memzero(&cs, sizeof(cs));

    /* Precondition: o1wifi.sys already powered Connsys v3 (WF_RST=1, PMIC_EN=1, clk32k=0x05) */
    m->gpio4_ddr   = (1u << O1BT_GPIO4_WF_RST_BIT) | (1u << O1BT_GPIO4_PMIC_EN_BIT);
    m->gpio4_out   = (1u << O1BT_GPIO4_WF_RST_BIT) | (1u << O1BT_GPIO4_PMIC_EN_BIT);
    m->spmi_clk32k = 0x05u;

    EXPECT(o1bt_connv3_power_on(&ops, &cs) == 0, "power_on succeeds with Wi-Fi active");
    EXPECT(cs.shared_already_on == 1u, "shared_already_on detected");
    EXPECT(cs.wifi_active_observed == 1u, "WF_RST observed");
    EXPECT(m->wf_rst_writes == 0u, "WF_RST_N (GPIO_113) NEVER written");
    EXPECT(m->bt_rst_low_writes == 1u && m->bt_rst_high_writes == 1u, "BT_RST_N pulsed cleanly");
    EXPECT(m->lock_calls == 1u && m->unlock_calls == 1u && m->lock_depth == 0, "O1SpmiFfaSync balanced on power_on");

    EXPECT(o1bt_connv3_power_off(&ops, &cs) == 0, "power_off succeeds");
    EXPECT(m->wf_rst_writes == 0u, "WF_RST_N still NEVER written");
    EXPECT(m->pmic_en_low_writes == 0u, "GPIO_115 NEVER pulled low");
    EXPECT((m->gpio4_out & (1u << O1BT_GPIO4_PMIC_EN_BIT)) != 0u, "GPIO_115 stays HIGH");
    EXPECT((m->gpio4_out & (1u << O1BT_GPIO4_BT_RST_BIT)) == 0u, "GPIO_114 held LOW");
    EXPECT(m->spmi_clk32k == 0x05u && m->spmi_clk32k_clear_writes == 0u, "SPMI 0x1001 bit0 preserved");
    EXPECT(m->lock_calls == 2u && m->unlock_calls == 2u && m->lock_depth == 0, "O1SpmiFfaSync balanced on power_off");
    PASS_CASE("test_connv3_coexistence_with_wifi");
}

static void test_connv3_cold_boot_and_safe_off(void)
{
    MOCK_HW *m = &g_mock;
    O1BT_HW_OPS ops;
    O1BT_CONNV3_STATE cs;
    init_mock_ops(m, &ops);
    o1bt_memzero(&cs, sizeof(cs));

    /* Precondition: cold boot (neither Wi-Fi nor BT powered yet) */
    m->spmi_clk32k = 0x04u;
    EXPECT(o1bt_connv3_power_on(&ops, &cs) == 0, "cold boot power_on succeeds");
    EXPECT(cs.shared_already_on == 0u, "cold boot detected");
    EXPECT((m->gpio4_out & (1u << O1BT_GPIO4_PMIC_EN_BIT)) != 0u, "GPIO_115 driven HIGH");
    EXPECT((m->spmi_clk32k & 1u) == 1u && cs.clk32k_enabled_by_bt == 1u, "SPMI 0x1001 bit0 enabled under lock");
    EXPECT(m->wf_rst_writes == 0u, "WF_RST_N NEVER written");

    /* Gate 5 red line: even on BT power-off after cold boot, NEVER drop GPIO_115 or clear 0x1001 bit0 */
    EXPECT(o1bt_connv3_power_off(&ops, &cs) == 0, "cold boot power_off succeeds");
    EXPECT(m->pmic_en_low_writes == 0u, "GPIO_115 preserved on power-off");
    EXPECT(m->spmi_clk32k_clear_writes == 0u && (m->spmi_clk32k & 1u) == 1u, "SPMI 0x1001 bit0 preserved on power-off");
    EXPECT((m->gpio4_out & (1u << O1BT_GPIO4_BT_RST_BIT)) == 0u, "BT_RST_N held LOW");
    PASS_CASE("test_connv3_cold_boot_and_safe_off");
}

static void test_uart3_clocks_and_baud_divisors(void)
{
    MOCK_HW *m = &g_mock;
    O1BT_HW_OPS ops;
    init_mock_ops(m, &ops);

    uint32_t actual = 0u;
    EXPECT(o1bt_uart3_init(&ops, O1BT_UART_INIT_BAUD, 0, &actual) == 0, "uart3_init succeeds");
    EXPECT((m->crg_clkgt1_ro & O1BT_CRG_UART3_MASK) == O1BT_CRG_UART3_MASK, "PERI_CRG UART3 bits 18 & 20 enabled");
    EXPECT((m->crg_rst2_ro & O1BT_CRG_RST2_UART3_N_BIT) == O1BT_CRG_RST2_UART3_N_BIT, "PERI_CRG RST2 bit 21 deasserted");
    EXPECT((m->iom[O1BT_IOM_GPIO128 >> 2] & 7u) == 1u && (m->iom[O1BT_IOM_GPIO131 >> 2] & 7u) == 1u, "PAD_GPIO_128..131 set to UART3_4 func=1");
    EXPECT(m->uart_srr_count == 1u, "UART3 soft reset issued");
    EXPECT(m->uart_dll == 0x81u && m->uart_dlh == 0u && m->uart_dlf == 8u, "115200 divisor DLL=0x81 DLF=8");
    EXPECT(actual >= 115000u && actual <= 115500u, "115200 actual baud within 0.3%");
    EXPECT(m->uart_mcr == (DW_UART_MCR_DTR | DW_UART_MCR_RTS), "115200 initial flow control disabled (DTR|RTS)");

    /* Phase-1 3 Mbps: pure integer DLL=5, DLF=0 (0.52% error, zero fractional dependency) */
    EXPECT(o1bt_uart3_set_baud(&ops, O1BT_UART_HS_BAUD_3M, 1, &actual) == 0, "3M baud set");
    EXPECT(m->uart_dll == 5u && m->uart_dlh == 0u && m->uart_dlf == 0u, "3M uses pure integer DLL=5 DLF=0");
    EXPECT(actual >= 2980000u && actual <= 3020000u, "3M actual baud within 0.7%");

    /* DTS 12 Mbps target: DLL=1, DLF=4 (0.52% error) */
    EXPECT(o1bt_uart3_set_baud(&ops, O1BT_UART_HS_BAUD_12M, 1, &actual) == 0, "12M baud set");
    EXPECT(m->uart_dll == 1u && m->uart_dlh == 0u && m->uart_dlf == 4u, "12M uses DLL=1 DLF=4");
    EXPECT(actual >= 11900000u && actual <= 12100000u, "12M actual baud within 0.8%");
    PASS_CASE("test_uart3_clocks_and_baud_divisors");
}

static size_t build_synthetic_mt6639_fw(uint8_t *buf, size_t cap)
{
    /* Mirrors real BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin: 9 sections (2 ROM + 6 RAM + 1 Info TLV) */
    o1bt_memzero(buf, cap);
    const char *date = "20250825135912";
    for (size_t i = 0; date[i]; ++i) buf[i] = (uint8_t)date[i];
    buf[0x10] = 'A'; buf[0x11] = 'L'; buf[0x12] = 'P'; buf[0x13] = 'S';
    o1bt_put_le32(buf + 0x2Cu, 9u);

    uint32_t data_off = 0x2A0u; /* 0x60 + 9 * 0x40 */
    for (uint32_t i = 0; i < 9u; ++i) {
        uint8_t *e = buf + 0x60u + i * 0x40u;
        uint32_t stype = (i < 2u) ? MTK_FW_SEC_TYPE_ROM_PATCH :
                         (i < 8u) ? MTK_FW_SEC_TYPE_RAM_FW : MTK_FW_SEC_TYPE_INFO_TLV;
        uint32_t ssz   = (i < 8u) ? 512u : 84u;
        uint32_t dlsz  = (i < 8u) ? 512u : 0u;
        uint32_t daddr = (i < 8u) ? (0x00080000u + i * 0x10000u) : 0u;
        o1bt_put_le32(e + 0x00u, stype);
        o1bt_put_le32(e + 0x04u, data_off);
        o1bt_put_le32(e + 0x08u, ssz);
        o1bt_put_le32(e + 0x0Cu, daddr);
        o1bt_put_le32(e + 0x10u, dlsz);
        o1bt_put_le32(e + 0x14u, 0x00000001u);
        for (uint32_t k = 0; k < ssz; ++k) buf[data_off + k] = (uint8_t)((i * 31u + k) & 0xFFu);
        data_off += ssz;
    }
    return data_off;
}

static void test_mt6639_fw_parser(void)
{
    static uint8_t fw[8192];
    size_t fw_len = build_synthetic_mt6639_fw(fw, sizeof(fw));
    O1BT_FW_INFO fi;

    EXPECT(o1bt_parse_mt6639_fw(fw, fw_len, &fi) == 0, "valid 9-section MT6639 FW parses");
    EXPECT(c_streq(fi.build_date, "20250825135912"), "build_date parsed");
    EXPECT(c_streq(fi.platform, "ALPS"), "platform ALPS parsed");
    EXPECT(fi.section_count == 9u, "section_count == 9");
    EXPECT(fi.downloadable_count == 8u, "downloadable_count == 8 (info TLV skipped)");
    EXPECT(fi.total_dl_bytes == 8u * 512u, "total_dl_bytes == 4096");
    EXPECT(fi.sections[8].downloadable == 0u, "section[8] info TLV skipped");

    /* Negative boundary tests */
    EXPECT(o1bt_parse_mt6639_fw(fw, 32u, &fi) < 0, "truncated header rejected");
    EXPECT(o1bt_parse_mt6639_fw(fw, fw_len - 1u, &fi) < 0, "truncated section payload rejected");
    fw[0x2Cu] = 0u;
    EXPECT(o1bt_parse_mt6639_fw(fw, fw_len, &fi) < 0, "0 sections rejected");
    fw[0x2Cu] = 20u;
    EXPECT(o1bt_parse_mt6639_fw(fw, fw_len, &fi) < 0, ">16 sections rejected");
    PASS_CASE("test_mt6639_fw_parser");
}

static void test_h4_streaming_parser(void)
{
    O1BT_H4_PARSER p;
    O1BT_H4_PACKET pkt;
    o1bt_memzero(&p, sizeof(p));

    /* Feed 3 garbage bytes -> must count 3 errors & stay resynced */
    EXPECT(o1bt_h4_feed_byte(&p, 0x00u, &pkt) == -1, "garbage 0x00 rejected");
    EXPECT(o1bt_h4_feed_byte(&p, 0xFFu, &pkt) == -1, "garbage 0xFF rejected");
    EXPECT(o1bt_h4_feed_byte(&p, 0x77u, &pkt) == -1, "garbage 0x77 rejected");
    EXPECT(p.error_count == 3u, "3 resync errors counted");

    /* Feed fragmented HCI Command Complete Event for HCI_Reset */
    const uint8_t evt_frame[] = { 0x04u, 0x0Eu, 0x04u, 0x01u, 0x03u, 0x0Cu, 0x00u };
    for (size_t i = 0; i + 1u < sizeof(evt_frame); ++i) {
        EXPECT(o1bt_h4_feed_byte(&p, evt_frame[i], &pkt) == 0, "partial EVT returns 0");
    }
    EXPECT(o1bt_h4_feed_byte(&p, evt_frame[sizeof(evt_frame) - 1u], &pkt) == 1, "complete EVT returns 1");
    EXPECT(pkt.pkt_type == HCI_H4_TYPE_EVT && pkt.payload_len == 6u, "EVT type & len");
    EXPECT(o1bt_le16(pkt.payload + 3u) == HCI_OP_RESET && pkt.payload[5] == 0x00u, "EVT payload exact");

    /* Feed ACL frame (4B header + 5B payload) */
    const uint8_t acl_frame[] = { 0x02u, 0x40u, 0x20u, 0x05u, 0x00u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xEEu };
    int rc = 0;
    for (size_t i = 0; i < sizeof(acl_frame); ++i) rc = o1bt_h4_feed_byte(&p, acl_frame[i], &pkt);
    EXPECT(rc == 1 && pkt.pkt_type == HCI_H4_TYPE_ACL && pkt.payload_len == 9u && pkt.payload[8] == 0xEEu, "ACL parsed");

    /* Feed zero-length EVT */
    const uint8_t zevt[] = { 0x04u, 0x13u, 0x00u };
    for (size_t i = 0; i < sizeof(zevt); ++i) rc = o1bt_h4_feed_byte(&p, zevt[i], &pkt);
    EXPECT(rc == 1 && pkt.payload_len == 2u, "zero-length EVT parsed");

    /* Feed oversized ACL (dlen=2000 > O1BT_MAX_HCI_PACKET_BYTES) -> must reject & reset cleanly */
    const uint8_t big_acl[] = { 0x02u, 0x01u, 0x00u, 0xD0u, 0x07u };
    for (size_t i = 0; i < sizeof(big_acl); ++i) rc = o1bt_h4_feed_byte(&p, big_acl[i], &pkt);
    EXPECT(rc == -1 && p.state == 0u && p.error_count == 4u, "oversized ACL rejected & resynced");
    PASS_CASE("test_h4_streaming_parser");
}

static void test_full_mt6639_uart_wmt_hci_discovery(void)
{
    MOCK_HW *m = &g_mock;
    O1BT_CORE *core = &g_core;
    o1bt_memzero(core, sizeof(*core));
    init_mock_ops(m, &core->ops);

    static uint8_t fw[8192];
    size_t fw_len = build_synthetic_mt6639_fw(fw, sizeof(fw));

    EXPECT(o1bt_connv3_power_on(&core->ops, &core->connv3) == 0, "connv3 power on");
    EXPECT(o1bt_uart3_init(&core->ops, O1BT_UART_INIT_BAUD, 1, &core->uart_baud) == 0, "uart3 init 115200");
    core->uart_ready = 1u;

    /* Full FW download with 115200 -> 3 Mbps WMT baudrate switch + post-DL rhw_en=1 */
    EXPECT(o1bt_core_download_fw(core, fw, fw_len, O1BT_UART_HS_BAUD_3M) == 0, "FW download succeeds");
    EXPECT(core->fw_loaded == 1u && core->fw_sections_loaded == 8u, "8 sections downloaded");
    EXPECT(m->wmt_baud_switches == 2u && m->wmt_func_on_cmds == 1u, "WMT pre+post-DL baud switch & func_on issued");
    /* 8 sections * (1 52B meta + 1 512B ACL chunk) = 16 WMT_PATCH_DWNLD cmds */
    EXPECT(m->wmt_dwnld_cmds == 16u && core->diag_chunks_sent == 8u, "16 Connac3 WMT+ACL patch packets sent & ACKed");
    EXPECT(core->diag_fw_mask == 0x17Fu, "all 7 FW bringup stages + connfem completed");
    EXPECT(core->uart_baud >= 2980000u && core->uart_baud <= 3020000u, "UART switched to 3 Mbps");

    /* Standard HCI bring-up */
    EXPECT(o1bt_core_hci_init(core) == 0, "HCI init succeeds");
    EXPECT(core->state == O1BT_STATE_READY, "state == READY");
    EXPECT(core->hci_version == 0x0Du && core->manufacturer_id == 0x0046u, "BT 5.4 MediaTek 0x0046 parsed");
    EXPECT(core->bd_addr_valid == 1u && core->bd_addr[5] == 0x70u && core->bd_addr[0] == 0xFFu, "BD_ADDR parsed");

    /* Pairing prep (SSP + Inquiry/Page Scan) */
    EXPECT(o1bt_core_set_pairable(core, 1) == 0, "set_pairable(1) succeeds");
    EXPECT(m->ssp_enabled == 1u && m->scan_enable_bits == 0x03u && core->state == O1BT_STATE_PAIRABLE, "SSP & scan bits set");

    /* Dual BLE + Classic scan discovery */
    O1BT_SCAN_REQ sreq;
    o1bt_memzero(&sreq, sizeof(sreq));
    sreq.mode = O1BT_SCAN_MODE_DUAL;
    sreq.active_scan = 1u;
    sreq.filter_duplicates = 1u;
    EXPECT(o1bt_core_start_scan(core, &sreq) == 0, "dual scan started");

    /* Drain incoming LE Adv Reports & Classic EIR packets from simulated UART */
    O1BT_H4_PACKET pkt;
    while (o1bt_core_wait_pkt(core, 0u, 0u, 1u, &pkt) == 0) {}

    EXPECT(core->devices.count == 2u, "2 unique devices discovered (duplicate adv deduped)");
    EXPECT(c_streq(core->devices.items[0].name, "Xiaomi Focus Pen"), "BLE Focus Pen name extracted");
    EXPECT(core->devices.items[0].rssi == -42 && core->devices.items[0].seen_count == 2u, "Focus Pen RSSI=-42 & seen=2");
    EXPECT(c_streq(core->devices.items[1].name, "Xiaomi Buds 5"), "Classic Buds 5 EIR name extracted");
    EXPECT(core->devices.items[1].addr_type == 0xFFu && core->devices.items[1].rssi == -55, "Classic addr_type & RSSI=-55");

    EXPECT(o1bt_core_stop_scan(core) == 0, "stop_scan succeeds");
    EXPECT(core->scan_active == 0u && core->state == O1BT_STATE_PAIRABLE, "returned to PAIRABLE state");
    PASS_CASE("test_full_mt6639_uart_wmt_hci_discovery");
}

static void test_bthx_abi_layouts(void)
{
    EXPECT(sizeof(O1BT_BTHX_VERSION) == 4u, "BTHX_VERSION == 4B");
    EXPECT(sizeof(O1BT_BTHX_CAPABILITIES) == 16u, "BTHX_CAPABILITIES == 16B");
    EXPECT(offsetof(O1BT_BTHX_CAPABILITIES, MaxAclTransferInSize) == 0u, "MaxAclTransferInSize @ +0");
    EXPECT(offsetof(O1BT_BTHX_CAPABILITIES, ScoSupport) == 4u, "ScoSupport @ +4");
    EXPECT(offsetof(O1BT_BTHX_CAPABILITIES, MaxScoChannels) == 8u, "MaxScoChannels @ +8");
    EXPECT(offsetof(O1BT_BTHX_CAPABILITIES, IsDeviceIdleCapable) == 12u, "IsDeviceIdleCapable @ +12");
    EXPECT(offsetof(O1BT_BTHX_CAPABILITIES, IsDeviceWakeCapable) == 13u, "IsDeviceWakeCapable @ +13");
    EXPECT(offsetof(O1BT_BTHX_HCI_RW_CONTEXT, DataLen) == 0u, "RW_CONTEXT.DataLen @ +0");
    EXPECT(offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Type) == 4u, "RW_CONTEXT.Type @ +4");
    EXPECT(offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Data) == 5u, "RW_CONTEXT.Data @ +5");
    EXPECT(BTHX_DDI_VERSION_1 == 0x00000001u, "BTHX_DDI_VERSION_1 == 0x1");
    EXPECT(BTHX_SCO_SUPPORT_HCI_BYPASS == 2u, "BTHX_SCO_SUPPORT_HCI_BYPASS == 2");
    EXPECT(IOCTL_BTHX_GET_VERSION == 0x00410403u, "GET_VERSION IOCTL exact");
    EXPECT(IOCTL_BTHX_SET_VERSION == 0x00410407u, "SET_VERSION IOCTL exact");
    EXPECT(IOCTL_BTHX_QUERY_CAPABILITIES == 0x0041040Bu, "QUERY_CAPABILITIES IOCTL exact");
    EXPECT(IOCTL_BTHX_WRITE_HCI == 0x0041040Fu, "WRITE_HCI IOCTL exact");
    EXPECT(IOCTL_BTHX_READ_HCI == 0x00410413u, "READ_HCI IOCTL exact");
    PASS_CASE("test_bthx_abi_layouts");
}

void host_test_main(void)
{
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    out_str("=== o1bt Host Unit Test Suite ===\r\n");

    test_prj060_guard();
    test_connv3_coexistence_with_wifi();
    test_connv3_cold_boot_and_safe_off();
    test_uart3_clocks_and_baud_divisors();
    test_mt6639_fw_parser();
    test_h4_streaming_parser();
    test_full_mt6639_uart_wmt_hci_discovery();
    test_bthx_abi_layouts();

    out_str("=== Summary: ");
    out_u32(g_pass);
    out_str(" passed, ");
    out_u32(g_fail);
    out_str(" failed ===\r\n");
    if (g_fail == 0u) {
        out_str("[PASS] All o1bt host unit tests passed!\r\n");
    }
    ExitProcess(g_fail == 0u ? 0u : 1u);
}
