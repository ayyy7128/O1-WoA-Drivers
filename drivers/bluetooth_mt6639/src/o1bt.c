/*
 * o1bt.c — XRING O1 Dual-Device (jinghu & dijun) MediaTek MT6639 Bluetooth Driver
 *          Pure WDM ARM64 Kernel Driver + Windows BTHX Extensible Transport +
 *          DW-APB UART3 (0xEC118000) + Connac3 WMT/HCI H4 Engine
 *
 * Verified hardware against jinghu & dijun live_fdt.dts, o1wifi.c, and xr-clk.ko:
 *   - ACPI HID     : ACPI\XRNG663B
 *   - Shared Power : Connsys v3 PMIC_EN = GPIO_115 (0xEC128080 bit 2),
 *                    SPMI CH1 clk32k_o2 = 0x1001 bit 0 (0xE0001000)
 *                    Serialized with o1wifi.sys & o1touch.sys via
 *                    \BaseNamedObjects\O1SpmiFfaSync (IoCreateSynchronizationEvent).
 *                    NEVER touches WF_RST_N (GPIO_113, bit 0) or powers down Connsys
 *                    while Wi-Fi is active!
 *   - BT Reset/IRQ : BT_RST_N = GPIO_114 (0xEC128080 bit 1),
 *                    BT_HOST_WAKE = GPIO_037 (0xE000C080 bit 5, active level monitor)
 *   - UART3        : DW-APB 16550 @ 0xEC118000, reg-shift=2, clock=238,740,000 Hz,
 *                    GIC SPI 0x90 (GSI 176), Auto-RTS/CTS (PAD_GPIO_128..131 UART3_4)
 *   - PERI_CRG     : 0xEC001000 (strictly < +0x800 PRJ-060 NS window!)
 *                    pclk_uart3_abrg = +0x010/+0x018 bit 18 (0x00040000)
 *                    clk_uart3       = +0x010/+0x018 bit 20 (0x00100000)
 *   - Firmware     : BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin (740,468 B, 9 sections)
 *   - HCI / BTHX   : Full H4 parser/encoder, WMT-over-HCI (0xFC6F / 0xE4),
 *                    Standard HCI (Reset, Read_BD_ADDR, Inquiry, LE Scan, SSP),
 *                    Windows IOCTL_BTHX_* (0x410403..0x410413) + \Device\O1Bt IOCTLs.
 */

#include <stddef.h>
#include <stdint.h>
#include "o1bt_ioctl.h"

#ifndef O1BT_TARGET_ID
#ifdef O1BT_TARGET_DIJUN
#define O1BT_TARGET_ID O1BT_TARGET_ID_DIJUN
#else
#define O1BT_TARGET_ID O1BT_TARGET_ID_JINGHU
#endif
#endif

/* =========================================================================
 * Hardware Register & Protocol Constants (PRJ-060 Safe: all CRG/IOC < 0x800)
 * ========================================================================= */

#define O1BT_PA_SPMI                0xE0001000ULL
#define O1BT_PA_GPIO0               0xE000C000ULL /* GPIO_000..031; bit 3 = GPIO_003 PMIC_FAULTB */
#define O1BT_PA_GPIO1               0xE000C080ULL /* GPIO_032..063; bit3/4=UART1_4, bit5=GPIO_037 bt-gpio */
#define O1BT_PA_LPIS_IOC            0xE000D000ULL /* NS window strictly < 0x800 */
#define O1BT_PA_LPIS_IOM            0xE1506000ULL /* NS window strictly < 0x800 */
#define O1BT_PA_PERI_CRG            0xEC001000ULL /* NS window strictly < 0x800 (PRJ-060!) */
#define O1BT_PA_DWUART3             0xEC118000ULL /* serial0 / BT HCI UART */
#define O1BT_PA_GPIO4               0xEC128080ULL /* GPIO_113..144: bit0=WF_RST, bit1=BT_RST, bit2=PMIC_EN */
#define O1BT_PA_PERI_IOM            0xEC130000ULL /* NS window strictly < 0x800 */
#define O1BT_PA_PERIR_IOC           0xEC139000ULL /* NS window strictly < 0x800 */

#define O1BT_PRJ060_SAFE_LIMIT      0x0800u

/* PERI_CRG NS clock & reset offsets (verified verbatim against peri_crg.h & clk-o1.c, <0x800 PRJ-060 safe!) */
#define O1BT_CRG_CLKGT1_W1S         0x010u
#define O1BT_CRG_CLKGT1_RO          0x018u
#define O1BT_CRG_RST2_W1S           0x120u
#define O1BT_CRG_RST2_RO            0x128u
#define O1BT_CRG_CLKDIV3            0x20Cu
#define O1BT_CRG_PCLK_UART3_BIT     (1u << 18)    /* pclk_uart3_abrg */
#define O1BT_CRG_CLK_UART3_BIT      (1u << 20)    /* clk_uart3 */
#define O1BT_CRG_UART3_MASK         (O1BT_CRG_PCLK_UART3_BIT | O1BT_CRG_CLK_UART3_BIT)
#define O1BT_CRG_RST2_UART3_N_BIT   (1u << 21)    /* ip_rst_uart3_n (deassert reset!) */
#define O1BT_CRG_CLKDIV3_UART_SC_GT ((1u << (12u + 16u)) | (1u << 12u)) /* hiword-masked SC_GT_CLK_UART */

/* Connsys v3 GPIO4 (0xEC128080) bit mapping (verified against o1wifi.c & live_fdt.dts) */
#define O1BT_GPIO4_WF_RST_BIT       0u            /* GPIO_113 (READ-ONLY for BT! owned by o1wifi) */
#define O1BT_GPIO4_BT_RST_BIT       1u            /* GPIO_114 (BT_RST_N, owned by o1bt) */
#define O1BT_GPIO4_PMIC_EN_BIT      2u            /* GPIO_115 (CONNV3_PMIC_EN, shared with o1wifi) */
#define O1BT_GPIO1_UART1_TXD_BIT    3u            /* GPIO_035 (connv3 SCP UART1_4 TXD) */
#define O1BT_GPIO1_UART1_RXD_BIT    4u            /* GPIO_036 (connv3 SCP UART1_4 RXD) */
#define O1BT_GPIO1_HOST_WAKE_BIT    5u            /* GPIO_037 (bt-gpio host wake) */
#define O1BT_LPIS_OFF_GPIO035       0x0A4u        /* LPIS_IOM/IOC offset for PAD_GPIO_035 (<0x800) */
#define O1BT_LPIS_OFF_GPIO036       0x0A8u        /* LPIS_IOM/IOC offset for PAD_GPIO_036 (<0x800) */

/* PERI_IOM & PERIR_IOC offsets (verified verbatim against pinctrl-o1.c, strictly < 0x800!) */
#define O1BT_IOM_GPIO114            0x0D0u
#define O1BT_IOC_GPIO114            0x064u
#define O1BT_IOM_GPIO115            0x0D4u
#define O1BT_IOC_GPIO115            0x068u
#define O1BT_IOM_GPIO128            0x108u        /* UART3_4 TXD (func=1) */
#define O1BT_IOC_GPIO128            0x09Cu
#define O1BT_IOM_GPIO129            0x10Cu        /* UART3_4 RXD (func=1) */
#define O1BT_IOC_GPIO129            0x0A0u
#define O1BT_IOM_GPIO130            0x110u        /* UART3_4 CTS (func=1) */
#define O1BT_IOC_GPIO130            0x0A4u
#define O1BT_IOM_GPIO131            0x114u        /* UART3_4 RTS (func=1) */
#define O1BT_IOC_GPIO131            0x0A8u

/* PERIR_IOC pad config values (verified verbatim against ioc_reg.h & live jinghu debugfs/gpio):
 *   [7:4]=DS (1=9mA), bit3=PU, bit2=PD, bit1=ST, bit0=SL */
#define O1BT_IOC_PAD_NO_PULL_9MA    0x10u
#define O1BT_IOC_PAD_PULL_DOWN_9MA  0x14u
#define O1BT_IOC_PAD_PULL_UP_9MA    0x18u
#define O1BT_GPIO4_UART3_RXD_BIT    16u           /* GPIO_129 = GPIO4 bit 16 (113 + 16 = 129) */

/* DW APB GPIO register offsets */
#define O1BT_DW_GPIO_DDR            0x04u
#define O1BT_DW_GPIO_DR0            0x08u
#define O1BT_DW_GPIO_DR1            0x0Cu
#define O1BT_DW_GPIO_EXT            0x50u

/* SPMI CH1 registers (verified against o1wifi.c & o1touch.c) */
#define O1BT_SPMI_CH1_DATA          0x1A0u
#define O1BT_SPMI_CH1_ENTRY         0x1B0u
#define O1BT_SPMI_SID               15u
#define O1BT_SPMI_EXT_WRITEL        0x30u
#define O1BT_SPMI_EXT_READL         0x38u
#define O1BT_SPMI_REG_CLK32K_O2     0x1001u

/* DW-APB 16550 UART3 registers (reg-shift=2, reg-io-width=4) */
#define O1BT_UART_CLK_HZ            238740000u    /* 0x0E3AE220 from live_fdt.dts */
#define O1BT_UART_INIT_BAUD         115200u
#define O1BT_UART_HS_BAUD_3M        3000000u
#define O1BT_UART_HS_BAUD_4M        4000000u
#define O1BT_UART_HS_BAUD_12M       12000000u     /* 0x00B71B00 from /bt baudrate */

#define DW_UART_RBR                 0x00u         /* RX Buffer (DLAB=0) */
#define DW_UART_THR                 0x00u         /* TX Holding (DLAB=0) */
#define DW_UART_DLL                 0x00u         /* Divisor Latch Low (DLAB=1) */
#define DW_UART_IER                 0x04u         /* Interrupt Enable (DLAB=0) */
#define DW_UART_DLH                 0x04u         /* Divisor Latch High (DLAB=1) */
#define DW_UART_IIR                 0x08u         /* Interrupt Identity (Read) */
#define DW_UART_FCR                 0x08u         /* FIFO Control (Write) */
#define DW_UART_LCR                 0x0Cu         /* Line Control */
#define DW_UART_MCR                 0x10u         /* Modem Control */
#define DW_UART_LSR                 0x14u         /* Line Status */
#define DW_UART_MSR                 0x18u         /* Modem Status */
#define DW_UART_SCR                 0x1Cu         /* Scratchpad */
#define DW_UART_USR                 0x7Cu         /* UART Status Register */
#define DW_UART_TFL                 0x80u         /* TX FIFO Level */
#define DW_UART_RFL                 0x84u         /* RX FIFO Level */
#define DW_UART_SRR                 0x88u         /* Software Reset Register */
#define DW_UART_DLF                 0xC0u         /* Divisor Latch Fraction (4-bit) */
#define DW_UART_CPR                 0xF4u         /* Component Parameter Register */
#define DW_UART_UCV                 0xF8u         /* UART Component Version */

#define DW_UART_LCR_8N1             0x03u
#define DW_UART_LCR_DLAB            0x80u
#define DW_UART_FCR_ENABLE_FIFO     0x01u
#define DW_UART_FCR_CLR_RX          0x02u
#define DW_UART_FCR_CLR_TX          0x04u
#define DW_UART_FCR_RT_2LESS        0xC0u
#define DW_UART_MCR_DTR             0x01u
#define DW_UART_MCR_RTS             0x02u
#define DW_UART_MCR_AFCE            0x20u         /* Auto Flow Control Enable */
#define DW_UART_LSR_DR              0x01u         /* Data Ready */
#define DW_UART_LSR_OE              0x02u         /* Overrun Error */
#define DW_UART_LSR_THRE            0x20u         /* TX Holding Reg Empty */
#define DW_UART_LSR_TEMT            0x40u         /* Transmitter Empty */
#define DW_UART_USR_BUSY            0x01u
#define DW_UART_USR_TFNF            0x02u         /* TX FIFO Not Full */
#define DW_UART_USR_RFNE            0x08u         /* RX FIFO Not Empty */

/* Standard Bluetooth HCI Opcodes */
#define HCI_OP_INQUIRY              0x0401u
#define HCI_OP_INQUIRY_CANCEL       0x0402u
#define HCI_OP_SET_EVENT_MASK       0x0C01u
#define HCI_OP_RESET                0x0C03u
#define HCI_OP_WRITE_SCAN_ENABLE    0x0C1Au
#define HCI_OP_WRITE_SSP_MODE       0x0C56u
#define HCI_OP_READ_LOCAL_VER       0x1001u
#define HCI_OP_READ_BD_ADDR         0x1009u
#define HCI_OP_LE_SET_EVENT_MASK    0x2001u
#define HCI_OP_LE_SET_SCAN_PARAM    0x200Bu
#define HCI_OP_LE_SET_SCAN_ENABLE   0x200Cu

/* MediaTek Connac3 WMT-over-HCI Vendor Command / Event */
#define HCI_OP_MTK_WMT              0xFC6Fu
#define HCI_EVT_INQUIRY_COMPLETE    0x01u
#define HCI_EVT_INQUIRY_RESULT      0x02u
#define HCI_EVT_CMD_COMPLETE        0x0Eu
#define HCI_EVT_CMD_STATUS          0x0Fu
#define HCI_EVT_INQUIRY_RSSI        0x22u
#define HCI_EVT_EXT_INQUIRY_RESULT  0x2Fu
#define HCI_EVT_LE_META             0x3Eu
#define HCI_EVT_MTK_WMT             0xE4u

#define HCI_LE_SUBEVT_ADV_REPORT    0x02u
#define HCI_LE_SUBEVT_EXT_ADV_RPT   0x0Du

/* MediaTek WMT Sub-Operations (verified verbatim against btmtktty.c & btmtk_main.c) */
#define MTK_WMT_OP_PATCH_DWNLD      0x01u
#define MTK_WMT_OP_WAKEUP_EVT       0x03u
#define MTK_WMT_OP_UART_CONF        0x04u         /* query_uart_cmd (sub=2) & set_uart_cmd (sub=1) */
#define MTK_WMT_OP_HIF_CONF         0x04u
#define MTK_WMT_OP_FUNC_CTRL        0x06u
#define MTK_WMT_OP_RST              0x07u
#define MTK_WMT_OP_REG_WRITE        0x08u         /* enable_ctxrtx */

#define MTK_WMT_FLAG_START          0x01u
#define MTK_WMT_FLAG_CONTINUE       0x02u
#define MTK_WMT_FLAG_END            0x03u
#define MTK_WMT_FLAG_SINGLE         0x03u         /* PATCH_PHASE3 for single-block Connac3 */

#define MTK_WMT_MAX_CHUNK_BYTES     240u          /* Fits inside 255B HCI CMD limit */
#define MTK_ACL_PATCH_CHUNK_BYTES   1000u         /* Connac3 H4 ACL (0x02) patch chunk size */
#define MTK_SEC_SPEC_SEND_BYTES     52u           /* 13 * u32 u4SecSpec verbatim from entry+0x0C */

/* MT6639 Binary Patch Container Format (verified against BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin) */
#define MTK_FW_HDR_MIN_BYTES        0x60u
#define MTK_FW_SEC_ENTRY_BYTES      0x40u
#define MTK_FW_MAX_SECTIONS         16u
#define MTK_FW_SEC_TYPE_INFO_TLV    0x00000001u   /* Metadata only (dl_size==0), skip DL */
#define MTK_FW_SEC_TYPE_ROM_PATCH   0x00010002u   /* ILM/DLM ROM patch */
#define MTK_FW_SEC_TYPE_RAM_FW      0x00030002u   /* BGF MCU RAM firmware */

/* =========================================================================
 * Freestanding Pure-C Utility Helpers (0 SIMD / 0 FP)
 * ========================================================================= */

static void o1bt_memzero(void *dst, size_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void o1bt_memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

static void o1bt_strcpy_n(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (!dst || cap == 0u) return;
    if (!src) { dst[0] = '\0'; return; }
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

static uint16_t o1bt_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t o1bt_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void o1bt_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void o1bt_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* =========================================================================
 * Pure-C Host-Testable Core: PRJ-060 Guard, UART Baud Calc, Connsys Coex,
 * MT6639 Firmware Parser, HCI H4 Streaming Codec & Discovery Engine
 * ========================================================================= */

typedef enum _O1BT_MMIO_BLK {
    O1BT_BLK_PERI_CRG = 0,
    O1BT_BLK_PERI_IOM = 1,
    O1BT_BLK_PERIR_IOC = 2,
    O1BT_BLK_GPIO4 = 3,
    O1BT_BLK_GPIO1 = 4,
    O1BT_BLK_UART3 = 5,
    O1BT_BLK_COUNT = 6
} O1BT_MMIO_BLK;

typedef struct _O1BT_HW_OPS {
    void     *ctx;
    uint32_t (*rd32)(void *ctx, O1BT_MMIO_BLK blk, uint32_t off);
    void     (*wr32)(void *ctx, O1BT_MMIO_BLK blk, uint32_t off, uint32_t val);
    int      (*spmi_xfer)(void *ctx, uint16_t reg, uint8_t *val, int write);
    void     (*lock_shared)(void *ctx);
    void     (*unlock_shared)(void *ctx);
    void     (*delay_us)(void *ctx, uint32_t us);
    void     (*delay_ms)(void *ctx, uint32_t ms);
} O1BT_HW_OPS;

static int o1bt_is_prj060_safe(O1BT_MMIO_BLK blk, uint32_t off)
{
    if (blk == O1BT_BLK_PERI_CRG || blk == O1BT_BLK_PERI_IOM || blk == O1BT_BLK_PERIR_IOC) {
        return (off < O1BT_PRJ060_SAFE_LIMIT) ? 1 : 0;
    }
    return (off < 0x1000u) ? 1 : 0;
}

static uint32_t o1bt_safe_rd32(const O1BT_HW_OPS *ops, O1BT_MMIO_BLK blk, uint32_t off)
{
    if (!ops || !ops->rd32 || !o1bt_is_prj060_safe(blk, off)) return 0xDEAD0600u;
    return ops->rd32(ops->ctx, blk, off);
}

static int o1bt_safe_wr32(const O1BT_HW_OPS *ops, O1BT_MMIO_BLK blk, uint32_t off, uint32_t val)
{
    if (!ops || !ops->wr32 || !o1bt_is_prj060_safe(blk, off)) return -60;
    ops->wr32(ops->ctx, blk, off, val);
    return 0;
}

static void o1bt_safe_rmw32(const O1BT_HW_OPS *ops, O1BT_MMIO_BLK blk, uint32_t off, uint32_t clr, uint32_t set)
{
    if (!o1bt_is_prj060_safe(blk, off)) return;
    uint32_t v = o1bt_safe_rd32(ops, blk, off);
    (void)o1bt_safe_wr32(ops, blk, off, (v & ~clr) | set);
}

static void o1bt_gpio4_set_out(const O1BT_HW_OPS *ops, uint32_t bit, int high)
{
    if (bit >= 32u) return;
    uint32_t reg = (bit < 16u) ? O1BT_DW_GPIO_DR0 : O1BT_DW_GPIO_DR1;
    uint32_t sub = bit & 15u;
    (void)o1bt_safe_wr32(ops, O1BT_BLK_GPIO4, reg, (1u << (sub + 16u)) | ((high ? 1u : 0u) << sub));
    o1bt_safe_rmw32(ops, O1BT_BLK_GPIO4, O1BT_DW_GPIO_DDR, 0u, (1u << bit));
}

static void o1bt_gpio4_set_in(const O1BT_HW_OPS *ops, uint32_t bit)
{
    if (bit >= 32u) return;
    o1bt_safe_rmw32(ops, O1BT_BLK_GPIO4, O1BT_DW_GPIO_DDR, (1u << bit), 0u);
}

static uint32_t o1bt_gpio4_read_pin(const O1BT_HW_OPS *ops, uint32_t bit)
{
    if (bit >= 32u) return 0u;
    return (o1bt_safe_rd32(ops, O1BT_BLK_GPIO4, O1BT_DW_GPIO_EXT) >> bit) & 1u;
}

static uint32_t o1bt_gpio1_read_pin(const O1BT_HW_OPS *ops, uint32_t bit)
{
    if (bit >= 32u) return 0u;
    return (o1bt_safe_rd32(ops, O1BT_BLK_GPIO1, O1BT_DW_GPIO_EXT) >> bit) & 1u;
}

/* ---------- Connsys v3 Shared Power Bring-up & Safe Teardown ---------- */

typedef struct _O1BT_CONNV3_STATE {
    uint8_t powered;
    uint8_t shared_already_on;
    uint8_t clk32k_enabled_by_bt;
    uint8_t orig_clk32k;
    uint8_t bt_rst_high;
    uint8_t wifi_active_observed;
} O1BT_CONNV3_STATE;

/*
 * Power on Connsys v3 PMIC rail & BT_RST_N while strictly preserving o1wifi.sys:
 *   - Serialized via \BaseNamedObjects\O1SpmiFfaSync (ops->lock_shared / unlock_shared)
 *   - NEVER touches GPIO_113 (WF_RST_N)!
 *   - If GPIO_115 (CONNV3_PMIC_EN) is already HIGH, leaves it untouched and records
 *     shared_already_on = 1 so teardown will NEVER drop Wi-Fi's power rail.
 *   - Always toggles ONLY GPIO_114 (BT_RST_N) cleanly to reset the MT6639 BT core.
 */
static int o1bt_connv3_power_on(const O1BT_HW_OPS *ops, O1BT_CONNV3_STATE *cs)
{
    if (!ops || !cs) return -1;
    if (ops->lock_shared) ops->lock_shared(ops->ctx);

    uint32_t wf_rst  = o1bt_gpio4_read_pin(ops, O1BT_GPIO4_WF_RST_BIT);
    uint32_t pmic_en = o1bt_gpio4_read_pin(ops, O1BT_GPIO4_PMIC_EN_BIT);
    cs->wifi_active_observed = (uint8_t)(wf_rst != 0u);

    if (pmic_en != 0u) {
        cs->shared_already_on = 1u;
    } else {
        /* Configure GPIO_115 pinmux to GPIO func 0 (<0x800 NS window) & drive HIGH */
        o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO115, 7u, 0u);
        o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO115, 0xFFu, 0x10u);
        o1bt_gpio4_set_out(ops, O1BT_GPIO4_PMIC_EN_BIT, 1);
        if (ops->delay_ms) ops->delay_ms(ops->ctx, 20u);
    }

    /* Ensure PMIC clk32k_o2 (SPMI reg 0x1001 bit 0) is enabled */
    if (ops->spmi_xfer) {
        uint8_t v = 0u;
        if (ops->spmi_xfer(ops->ctx, O1BT_SPMI_REG_CLK32K_O2, &v, 0) == 0) {
            cs->orig_clk32k = v;
            if ((v & 1u) == 0u) {
                uint8_t nv = (uint8_t)(v | 1u);
                if (ops->spmi_xfer(ops->ctx, O1BT_SPMI_REG_CLK32K_O2, &nv, 1) == 0) {
                    cs->clk32k_enabled_by_bt = 1u;
                }
            }
        }
    }
    if (ops->delay_ms) ops->delay_ms(ops->ctx, 10u);

    int pmic_ok = (o1bt_gpio4_read_pin(ops, O1BT_GPIO4_PMIC_EN_BIT) != 0u);
    if (!pmic_ok) {
        if (ops->unlock_shared) ops->unlock_shared(ops->ctx);
        return -2;
    }

    /* Pulse ONLY BT_RST_N (GPIO_114, bit 1) low->high; NEVER touch WF_RST_N (GPIO_113, bit 0)
     * Exact Android btmtk_proj_sp.c L522-539 & live jinghu debugfs/gpio pinconf/strap sequence:
     *   1) TXD (128: 0x10 no_pull), CTS (130: 0x14 pull_down), RTS (131: 0x10 no_pull) -> UART3_4
     *   2) RXD (129: mux=0 GPIO, input, 0x14 pull_down) stays strap pin during BT_RST_N rising edge
     *   3) BT_RST_N LOW 50ms -> HIGH (matching btmtk_proj_sp.c L560-561)
     *   4) Wait 100ms for MT6639 ROM strap latch & boot (btmtktty.c L1004)
     *   5) RXD (129) -> UART3_4 (mux=1) + PULL_UP (0x18) (btmtk_set_uart_rx_aux / uart3_4_rxd_default) */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO114, 7u, 0u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO114, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO128, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO128, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129, 7u, 0u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO129, 0xFFu, O1BT_IOC_PAD_PULL_DOWN_9MA);
    o1bt_gpio4_set_in(ops, O1BT_GPIO4_UART3_RXD_BIT);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO130, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO130, 0xFFu, O1BT_IOC_PAD_PULL_DOWN_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO131, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO131, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_gpio4_set_out(ops, O1BT_GPIO4_BT_RST_BIT, 0);
    if (ops->delay_ms) ops->delay_ms(ops->ctx, 50u);
    o1bt_gpio4_set_out(ops, O1BT_GPIO4_BT_RST_BIT, 1);
    if (ops->delay_ms) ops->delay_ms(ops->ctx, 100u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO129, 0xFFu, O1BT_IOC_PAD_PULL_UP_9MA);

    cs->bt_rst_high = 1u;
    cs->powered = 1u;
    if (ops->unlock_shared) ops->unlock_shared(ops->ctx);
    return 0;
}

static int o1bt_connv3_power_off(const O1BT_HW_OPS *ops, O1BT_CONNV3_STATE *cs)
{
    if (!ops || !cs) return -1;
    if (ops->lock_shared) ops->lock_shared(ops->ctx);

    /* Always hold ONLY BT_RST_N (GPIO_114, bit 1) low to power down the BT core cleanly */
    if (cs->bt_rst_high) {
        o1bt_gpio4_set_out(ops, O1BT_GPIO4_BT_RST_BIT, 0);
        cs->bt_rst_high = 0u;
    }

    /*
     * COEXISTENCE RED LINE (Gate 5 & o1wifi.sys safety):
     *   NEVER pull GPIO_115 (CONNV3_PMIC_EN) low or clear SPMI 0x1001 bit 0 (clk32k_o2)
     *   during BT power-off, error recovery, or unload — doing so kills o1wifi.sys PCIe RC1!
     *   Also NEVER write GPIO_113 (WF_RST_N), read-only observation only.
     */
    uint32_t wf_rst = o1bt_gpio4_read_pin(ops, O1BT_GPIO4_WF_RST_BIT);
    cs->wifi_active_observed = (uint8_t)(wf_rst != 0u);
    cs->powered = 0u;
    if (ops->unlock_shared) ops->unlock_shared(ops->ctx);
    return 0;
}

/* ---------- DW-APB UART3 Clock Gate, Baud Divisor & Byte Transport ---------- */

typedef struct _O1BT_UART_DIV {
    uint16_t dll_dlh;     /* 16-bit integer divisor */
    uint8_t  dlf;         /* 4-bit Synopsys fractional divisor (0..15, units of 1/16) */
    uint32_t actual_baud; /* Resulting baudrate in bps */
} O1BT_UART_DIV;

/* Pure integer fractional baudrate calculation for DW-APB UART (DLF 4-bit) */
static int o1bt_uart_calc_div(uint32_t clk_hz, uint32_t target_baud, O1BT_UART_DIV *out)
{
    if (!out || clk_hz == 0u || target_baud == 0u) return -1;
    /* div_x16 = round(clk_hz / target_baud) = (clk_hz + target_baud/2) / target_baud
     * Because baud = clk_hz / (16 * (div + dlf/16)) = clk_hz / (16*div + dlf) = clk_hz / div_x16! */
    uint64_t div_x16 = ((uint64_t)clk_hz + (uint64_t)(target_baud / 2u)) / (uint64_t)target_baud;
    if (div_x16 < 16ULL) div_x16 = 16ULL; /* Minimum integer divisor = 1 */
    uint64_t integer_div = div_x16 >> 4;
    uint8_t  frac_div    = (uint8_t)(div_x16 & 0x0Fu);
    if (integer_div > 0xFFFFULL) return -2;

    out->dll_dlh     = (uint16_t)integer_div;
    out->dlf         = frac_div;
    out->actual_baud = (uint32_t)((uint64_t)clk_hz / div_x16);
    return 0;
}

static void o1bt_uart3_config_pinmux_pre_rst(const O1BT_HW_OPS *ops)
{
    /* Match btmtk_proj_sp.c L522-525 verbatim:
     *   Before BT_RST_N rises, switch TXD/CTS/RTS (GPIO 128/130/131) to UART3_4 (func=1),
     *   while keeping RXD (GPIO 129) in GPIO pull-down (MT6639 bootstrap strap pin!). */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO128, 7u, 1u); /* TXD */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129, 7u, 0u); /* RXD stays GPIO strap! */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO130, 7u, 1u); /* CTS */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO131, 7u, 1u); /* RTS */
}

static void o1bt_uart3_config_pinmux_rx_aux(const O1BT_HW_OPS *ops)
{
    /* Match btmtk_set_uart_rx_aux() (btmtktty.c L1006): switch RXD (GPIO 129) to UART3_4 AFTER 100ms! */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129, 7u, 1u);
}

static void o1bt_uart3_config_pinmux(const O1BT_HW_OPS *ops)
{
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO128, 7u, 1u); /* TXD */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO128, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129, 7u, 1u); /* RXD */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO129, 0xFFu, O1BT_IOC_PAD_PULL_UP_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO130, 7u, 1u); /* CTS */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO130, 0xFFu, O1BT_IOC_PAD_PULL_DOWN_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO131, 7u, 1u); /* RTS */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO131, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
}

static int o1bt_uart3_enable_clocks_only(const O1BT_HW_OPS *ops)
{
    /* 1. Enable parent UART clock gate in PERI_CRG_CLKDIV3 (+0x20C, hiword-masked bit 12) */
    if (o1bt_safe_wr32(ops, O1BT_BLK_PERI_CRG, O1BT_CRG_CLKDIV3, O1BT_CRG_CLKDIV3_UART_SC_GT) != 0) {
        return -60;
    }

    /* 2. Enable pclk_uart3_abrg (bit 18) & clk_uart3 (bit 20) in PERI_CRG_CLKGT1_W1S (+0x010) */
    uint32_t ro = o1bt_safe_rd32(ops, O1BT_BLK_PERI_CRG, O1BT_CRG_CLKGT1_RO);
    if ((ro & O1BT_CRG_UART3_MASK) != O1BT_CRG_UART3_MASK) {
        if (o1bt_safe_wr32(ops, O1BT_BLK_PERI_CRG, O1BT_CRG_CLKGT1_W1S, O1BT_CRG_UART3_MASK) != 0) {
            return -60;
        }
        if (ops->delay_us) ops->delay_us(ops->ctx, 100u);
        ro = o1bt_safe_rd32(ops, O1BT_BLK_PERI_CRG, O1BT_CRG_CLKGT1_RO);
    }
    if ((ro & O1BT_CRG_UART3_MASK) != O1BT_CRG_UART3_MASK) return -1;

    /* 3. MANDATORY: Deassert IP_RST_UART3_N (PERI_CRG_RST2_W1S +0x120 bit 21) BEFORE touching 0xEC118000!
     *    Reading 0xEC118000 while held in reset triggers ARM64 ESR=0x96000010 / WHEA 0x124 BSOD! */
    uint32_t rst_ro = o1bt_safe_rd32(ops, O1BT_BLK_PERI_CRG, O1BT_CRG_RST2_RO);
    if ((rst_ro & O1BT_CRG_RST2_UART3_N_BIT) == 0u) {
        if (o1bt_safe_wr32(ops, O1BT_BLK_PERI_CRG, O1BT_CRG_RST2_W1S, O1BT_CRG_RST2_UART3_N_BIT) != 0) {
            return -60;
        }
        if (ops->delay_us) ops->delay_us(ops->ctx, 100u);
        rst_ro = o1bt_safe_rd32(ops, O1BT_BLK_PERI_CRG, O1BT_CRG_RST2_RO);
    }
    if ((rst_ro & O1BT_CRG_RST2_UART3_N_BIT) == 0u) return -2;
    return 0;
}

static int o1bt_uart3_enable_clocks(const O1BT_HW_OPS *ops)
{
    int rc = o1bt_uart3_enable_clocks_only(ops);
    if (rc != 0) return rc;
    o1bt_uart3_config_pinmux(ops);
    return 0;
}

static int o1bt_uart3_wait_not_busy(const O1BT_HW_OPS *ops)
{
    for (unsigned i = 0; i < 2000u; ++i) {
        uint32_t usr = o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_USR);
        if ((usr & DW_UART_USR_BUSY) == 0u) return 0;
        if (ops->delay_us) ops->delay_us(ops->ctx, 5u);
    }
    (void)o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_USR);
    return -1;
}

/* Match xring_uart.c xr_uart_check_lcr() verbatim: DW-APB UART silently drops LCR writes
 * when USR.BUSY==1 (e.g. RX line break/glitch); force-idle FIFOs/RBR/USR and retry until LCR latches! */
static int o1bt_uart3_write_lcr(const O1BT_HW_OPS *ops, uint32_t lcr_val)
{
    for (unsigned tries = 0; tries < 200u; ++tries) {
        (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_LCR, lcr_val);
        uint32_t cur = o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_LCR) & 0xFFu;
        if (cur == (lcr_val & 0xFFu)) return 0;
        (void)o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_USR);
        (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR, DW_UART_FCR_ENABLE_FIFO);
        (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR,
                             DW_UART_FCR_ENABLE_FIFO | DW_UART_FCR_CLR_RX | DW_UART_FCR_CLR_TX);
        (void)o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_RBR);
        if (ops->delay_us) ops->delay_us(ops->ctx, 10u);
    }
    return -1;
}

static int o1bt_uart3_set_baud_clk(const O1BT_HW_OPS *ops, uint32_t clk_hz, uint32_t baud, int hw_flow, uint32_t *actual_out)
{
    O1BT_UART_DIV d;
    if (o1bt_uart_calc_div(clk_hz ? clk_hz : O1BT_UART_CLK_HZ, baud, &d) != 0) return -1;

    /* Wait until transmitter is idle before changing baudrate */
    for (unsigned i = 0; i < 2000u; ++i) {
        if ((o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_LSR) & DW_UART_LSR_TEMT) != 0u) break;
        if (ops->delay_us) ops->delay_us(ops->ctx, 5u);
    }
    (void)o1bt_uart3_wait_not_busy(ops);

    /* Program DLAB=1 (verified!) -> DLL/DLH/DLF -> 8N1 (DLAB=0, verified!) */
    if (o1bt_uart3_write_lcr(ops, DW_UART_LCR_8N1 | DW_UART_LCR_DLAB) != 0) return -2;
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_DLL, (uint32_t)(d.dll_dlh & 0xFFu));
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_DLH, (uint32_t)((d.dll_dlh >> 8) & 0xFFu));
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_DLF, (uint32_t)(d.dlf & 0x0Fu));
    if (o1bt_uart3_write_lcr(ops, DW_UART_LCR_8N1) != 0) return -3;

    /* Clear & enable TX/RX FIFOs (RT=00 1-byte trigger for clean polling), configure RTS/AFCE */
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR, DW_UART_FCR_ENABLE_FIFO);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR,
                         DW_UART_FCR_ENABLE_FIFO | DW_UART_FCR_CLR_RX | DW_UART_FCR_CLR_TX);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR, DW_UART_FCR_ENABLE_FIFO);
    uint32_t mcr = hw_flow ? (DW_UART_MCR_DTR | DW_UART_MCR_RTS | DW_UART_MCR_AFCE)
                           : (DW_UART_MCR_DTR | DW_UART_MCR_RTS);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_MCR, mcr);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_IER, 0u); /* Polled mode */

    /* Clear any pending error/modem/RX state matching xring_uart.c L1106-1109 */
    (void)o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_LSR);
    (void)o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_IIR);
    (void)o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_MSR);

    if (actual_out) *actual_out = d.actual_baud;
    return 0;
}

static int o1bt_uart3_set_baud(const O1BT_HW_OPS *ops, uint32_t baud, int hw_flow, uint32_t *actual_out)
{
    return o1bt_uart3_set_baud_clk(ops, O1BT_UART_CLK_HZ, baud, hw_flow, actual_out);
}

static int o1bt_uart3_init_no_pinmux(const O1BT_HW_OPS *ops, uint32_t init_baud, int hw_flow, uint32_t *actual_out)
{
    if (o1bt_uart3_enable_clocks_only(ops) != 0) return -1;
    /* Soft reset DW-APB UART + FIFOs via SRR (+0x88: bit0=UR, bit1=RFR, bit2=XFR) */
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_SRR, 0x07u);
    if (ops->delay_us) ops->delay_us(ops->ctx, 50u);
    return o1bt_uart3_set_baud(ops, init_baud, hw_flow, actual_out);
}

static int o1bt_uart3_init(const O1BT_HW_OPS *ops, uint32_t init_baud, int hw_flow, uint32_t *actual_out)
{
    if (o1bt_uart3_enable_clocks(ops) != 0) return -1;
    /* Soft reset DW-APB UART + FIFOs via SRR (+0x88: bit0=UR, bit1=RFR, bit2=XFR) */
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_SRR, 0x07u);
    if (ops->delay_us) ops->delay_us(ops->ctx, 50u);
    return o1bt_uart3_set_baud(ops, init_baud, hw_flow, actual_out);
}

static int o1bt_uart3_write_bytes(const O1BT_HW_OPS *ops, const uint8_t *buf, size_t len)
{
    if (!ops || !buf) return -1;
    for (size_t i = 0; i < len; ++i) {
        int ready = 0;
        for (unsigned w = 0; w < 50000u; ++w) {
            uint32_t lsr = o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_LSR);
            uint32_t usr = o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_USR);
            if ((lsr & DW_UART_LSR_THRE) != 0u || (usr & DW_UART_USR_TFNF) != 0u) {
                ready = 1;
                break;
            }
            if (ops->delay_us) ops->delay_us(ops->ctx, 2u);
        }
        if (!ready) return -2;
        (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_THR, (uint32_t)buf[i]);
    }
    return 0;
}

static size_t o1bt_uart3_read_nonblock(const O1BT_HW_OPS *ops, uint8_t *buf, size_t cap)
{
    if (!ops || !buf || cap == 0u) return 0u;
    size_t got = 0u;
    while (got < cap) {
        uint32_t lsr = o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_LSR);
        if ((lsr & DW_UART_LSR_DR) == 0u) break;
        buf[got++] = (uint8_t)(o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_RBR) & 0xFFu);
    }
    return got;
}

/* ---------- MT6639 Connac3 Firmware Container Parser ---------- */

typedef struct _O1BT_FW_SECTION {
    uint32_t sec_type;
    uint32_t file_off;
    uint32_t sec_size;
    uint32_t dl_addr;
    uint32_t dl_size;
    uint32_t dl_mode;
    uint32_t sec_spec0;
    uint32_t sec_spec1;
    uint32_t sec_spec2;
    uint32_t bin_info;        /* u4SecSpec[4] at entry+0x1C (bt_bin_type filter!) */
    uint8_t  sec_spec_raw[MTK_SEC_SPEC_SEND_BYTES]; /* entry+0x0C..+0x3F (52B sent verbatim) */
    uint8_t  downloadable;
} O1BT_FW_SECTION;

typedef struct _O1BT_FW_INFO {
    char            build_date[16];
    char            platform[5];
    uint32_t        section_count;
    uint32_t        downloadable_count;
    uint32_t        total_dl_bytes;
    O1BT_FW_SECTION sections[MTK_FW_MAX_SECTIONS];
} O1BT_FW_INFO;

/*
 * Parse real MediaTek MT6639 Connac3 patch image (BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin):
 *   0x00..0x0F : build_date (ASCII, e.g. "20250825135912")
 *   0x10..0x13 : platform   (ASCII, "ALPS")
 *   0x2C..0x2F : section_num (u32 LE, 9 on jinghu/dijun)
 *   0x60 + i*0x40 : section map entry:
 *     +0x00 sec_type, +0x04 file_off, +0x08 sec_size,
 *     +0x0C dl_addr,  +0x10 dl_size,  +0x14 dl_mode,
 *     +0x18 spec0,    +0x1C spec1,    +0x20 spec2
 */
static int o1bt_parse_mt6639_fw(const uint8_t *img, size_t img_len, O1BT_FW_INFO *out)
{
    if (!img || !out || img_len < MTK_FW_HDR_MIN_BYTES) return -1;
    o1bt_memzero(out, sizeof(*out));

    /* Validate platform marker ("ALPS" or printable ASCII) */
    if (img[0x10] < 0x20u || img[0x10] > 0x7Eu) return -2;
    for (unsigned i = 0; i < 15u && img[i] != 0u; ++i) {
        out->build_date[i] = (char)img[i];
    }
    for (unsigned i = 0; i < 4u; ++i) {
        out->platform[i] = (char)img[0x10u + i];
    }
    out->platform[4] = '\0';

    uint32_t sec_num = o1bt_le32(img + 0x2Cu);
    if (sec_num == 0u || sec_num > MTK_FW_MAX_SECTIONS) return -3;
    size_t table_end = MTK_FW_HDR_MIN_BYTES + (size_t)sec_num * MTK_FW_SEC_ENTRY_BYTES;
    if (table_end > img_len) return -4;

    out->section_count = sec_num;
    for (uint32_t i = 0; i < sec_num; ++i) {
        const uint8_t *e = img + MTK_FW_HDR_MIN_BYTES + (size_t)i * MTK_FW_SEC_ENTRY_BYTES;
        O1BT_FW_SECTION *s = &out->sections[i];
        s->sec_type  = o1bt_le32(e + 0x00u);
        s->file_off  = o1bt_le32(e + 0x04u);
        s->sec_size  = o1bt_le32(e + 0x08u);
        s->dl_addr   = o1bt_le32(e + 0x0Cu);
        s->dl_size   = o1bt_le32(e + 0x10u);
        s->dl_mode   = o1bt_le32(e + 0x14u);
        s->sec_spec0 = o1bt_le32(e + 0x18u);
        s->sec_spec1 = o1bt_le32(e + 0x1Cu);
        s->sec_spec2 = o1bt_le32(e + 0x20u);
        s->bin_info  = o1bt_le32(e + 0x1Cu); /* u4SecSpec[4]: Connac3 bin type */
        o1bt_memcpy(s->sec_spec_raw, e + 0x0Cu, MTK_SEC_SPEC_SEND_BYTES);

        if ((uint64_t)s->file_off + (uint64_t)s->sec_size > (uint64_t)img_len) {
            return -5;
        }
        if (s->sec_type != MTK_FW_SEC_TYPE_INFO_TLV && s->dl_size > 0u) {
            if (s->dl_size > s->sec_size) return -6;
            /* Match official btmtk_load_rom_patch_connac3 bt_bin_type[] filter:
             *   {0x00000000, 0x00000002, 0x00000003, 0x00000080, 0x00000090, 0x00010000}
             * Skips 0x00020000 (dynamic/LE-Audio overlay that overlaps 0x00941000!). */
            uint32_t bi = s->bin_info;
            if (bi == 0x00000000u || bi == 0x00000002u || bi == 0x00000003u ||
                bi == 0x00000080u || bi == 0x00000090u || bi == 0x00010000u) {
                s->downloadable = 1u;
                out->downloadable_count++;
                out->total_dl_bytes += s->dl_size;
            }
        }
    }
    return (out->downloadable_count > 0u) ? 0 : -7;
}

/* ---------- HCI H4 Streaming Frame Parser & Packet Encoders ---------- */

typedef struct _O1BT_H4_PACKET {
    uint8_t  pkt_type;
    uint16_t payload_len;
    uint8_t  payload[O1BT_MAX_HCI_PACKET_BYTES];
} O1BT_H4_PACKET;

typedef struct _O1BT_H4_PARSER {
    uint8_t  state;        /* 0=expect type, 1=expect header, 2=expect body */
    uint8_t  pkt_type;
    uint16_t hdr_need;
    uint16_t body_need;
    uint16_t total_need;
    uint16_t pos;
    uint32_t error_count;
    uint32_t frame_count;
    uint8_t  buf[O1BT_MAX_HCI_PACKET_BYTES];
} O1BT_H4_PARSER;

static void o1bt_h4_parser_reset(O1BT_H4_PARSER *p)
{
    if (!p) return;
    p->state      = 0u;
    p->pkt_type   = 0u;
    p->hdr_need   = 0u;
    p->body_need  = 0u;
    p->total_need = 0u;
    p->pos        = 0u;
}

/*
 * Feed one byte into the streaming HCI H4 UART parser.
 * Returns:
 *   1  = complete H4 packet emitted into *out_pkt (parser auto-resets for next packet)
 *   0  = more bytes needed
 *  -1  = invalid packet type or oversized packet (parser resyncs, error_count++)
 */
static int o1bt_h4_feed_byte(O1BT_H4_PARSER *p, uint8_t byte, O1BT_H4_PACKET *out_pkt)
{
    if (!p || !out_pkt) return -1;

    if (p->state == 0u) {
        switch (byte) {
        case HCI_H4_TYPE_CMD: p->hdr_need = 3u; break; /* opcode(2) + plen(1) */
        case HCI_H4_TYPE_ACL: p->hdr_need = 4u; break; /* handle(2) + dlen(2) */
        case HCI_H4_TYPE_SCO: p->hdr_need = 3u; break; /* handle(2) + dlen(1) */
        case HCI_H4_TYPE_EVT: p->hdr_need = 2u; break; /* evt(1)    + plen(1) */
        case HCI_H4_TYPE_ISO: p->hdr_need = 4u; break; /* handle(2) + dlen(2, 14b) */
        default:
            p->error_count++;
            return -1;
        }
        p->pkt_type = byte;
        p->pos      = 0u;
        p->state    = 1u;
        return 0;
    }

    if (p->pos >= O1BT_MAX_HCI_PACKET_BYTES) {
        p->error_count++;
        o1bt_h4_parser_reset(p);
        return -1;
    }
    p->buf[p->pos++] = byte;

    if (p->state == 1u) {
        if (p->pos < p->hdr_need) return 0;
        uint16_t dlen = 0u;
        if (p->pkt_type == HCI_H4_TYPE_EVT)      dlen = p->buf[1];
        else if (p->pkt_type == HCI_H4_TYPE_CMD) dlen = p->buf[2];
        else if (p->pkt_type == HCI_H4_TYPE_SCO) dlen = p->buf[2];
        else if (p->pkt_type == HCI_H4_TYPE_ACL) dlen = o1bt_le16(p->buf + 2u);
        else if (p->pkt_type == HCI_H4_TYPE_ISO) dlen = (uint16_t)(o1bt_le16(p->buf + 2u) & 0x3FFFu);

        if ((uint32_t)p->hdr_need + (uint32_t)dlen > O1BT_MAX_HCI_PACKET_BYTES) {
            p->error_count++;
            o1bt_h4_parser_reset(p);
            return -1;
        }
        p->body_need  = dlen;
        p->total_need = (uint16_t)(p->hdr_need + dlen);
        if (dlen == 0u) {
            out_pkt->pkt_type    = p->pkt_type;
            out_pkt->payload_len = p->total_need;
            o1bt_memcpy(out_pkt->payload, p->buf, p->total_need);
            p->frame_count++;
            o1bt_h4_parser_reset(p);
            return 1;
        }
        p->state = 2u;
        return 0;
    }

    /* state == 2: accumulating payload body */
    if (p->pos >= p->total_need) {
        out_pkt->pkt_type    = p->pkt_type;
        out_pkt->payload_len = p->total_need;
        o1bt_memcpy(out_pkt->payload, p->buf, p->total_need);
        p->frame_count++;
        o1bt_h4_parser_reset(p);
        return 1;
    }
    return 0;
}

/* Build standard HCI Command H4 wire frame: [0x01, op_lo, op_hi, plen, params...] */
static size_t o1bt_encode_hci_cmd(uint16_t opcode, const uint8_t *params, uint8_t plen,
                                  uint8_t *out_wire, size_t out_cap)
{
    size_t total = 4u + (size_t)plen;
    if (!out_wire || out_cap < total) return 0u;
    out_wire[0] = HCI_H4_TYPE_CMD;
    o1bt_put_le16(out_wire + 1u, opcode);
    out_wire[3] = plen;
    if (plen > 0u && params) o1bt_memcpy(out_wire + 4u, params, plen);
    return total;
}

/*
 * Build MediaTek Connac3 WMT-over-HCI Command frame (opcode 0xFC6F):
 *   H4: [0x01, 0x6F, 0xFC, hci_plen]
 *   WMT header (5B): [0x01, wmt_op, wmt_len_lo, wmt_len_hi, flag]
 *   WMT data[dlen]
 */
static size_t o1bt_encode_wmt_cmd(uint8_t wmt_op, uint8_t flag, const uint8_t *data, uint16_t dlen,
                                  uint8_t *out_wire, size_t out_cap)
{
    if (dlen > MTK_WMT_MAX_CHUNK_BYTES) return 0u;
    uint16_t wmt_payload_len = (uint16_t)(1u + dlen); /* flag + data */
    uint8_t  hci_plen        = (uint8_t)(4u + wmt_payload_len); /* 0x01 + op + len(2) + flag + data */
    size_t   total           = 4u + (size_t)hci_plen;
    if (!out_wire || out_cap < total) return 0u;

    out_wire[0] = HCI_H4_TYPE_CMD;
    o1bt_put_le16(out_wire + 1u, HCI_OP_MTK_WMT);
    out_wire[3] = hci_plen;
    out_wire[4] = 0x01u; /* WMT command indicator */
    out_wire[5] = wmt_op;
    o1bt_put_le16(out_wire + 6u, wmt_payload_len);
    out_wire[8] = flag;
    if (dlen > 0u && data) o1bt_memcpy(out_wire + 9u, data, dlen);
    return total;
}

/*
 * Encode MediaTek MT6639 UART set_uart_cmd (verified verbatim against btmtktty.c L578..665):
 *   H4+WMT: [01 6F FC 0A] [01 04 06 00 01] [baud_le32(4)] [fc(1): 0x40=HW, 0x00=NONE] -> wait:
 *   Note btmtktty.c: byte[9..11]=baud[0..2], byte[12]=fc (BT_FLOWCTRL_OFFSET=12), byte[13]=hub/rhw/crc!
 *   Verify exact baud_3M[] = {01,6F,FC,0A, 01,04,06,00, 01, C0,C6,2D, <fc>, 03} (14 bytes total)!
 */
static size_t o1bt_encode_wmt_set_baud_ex(uint32_t baudrate, int hw_flow, int rhw_en,
                                          uint8_t *out_wire, size_t out_cap)
{
    if (!out_wire || out_cap < 14u) return 0u;
    out_wire[0]  = HCI_H4_TYPE_CMD;
    out_wire[1]  = 0x6Fu;
    out_wire[2]  = 0xFCu;
    out_wire[3]  = 0x0Au;
    out_wire[4]  = 0x01u;
    out_wire[5]  = MTK_WMT_OP_UART_CONF; /* 0x04 */
    out_wire[6]  = 0x06u;
    out_wire[7]  = 0x00u;
    out_wire[8]  = 0x01u; /* SET_BAUD sub-flag */
    out_wire[9]  = (uint8_t)(baudrate & 0xFFu);
    out_wire[10] = (uint8_t)((baudrate >> 8) & 0xFFu);
    out_wire[11] = (uint8_t)((baudrate >> 16) & 0xFFu);
    out_wire[12] = hw_flow ? 0x40u : 0x00u; /* BT_HW_FC=0x40, BT_NONE_FC=0x00 */
    out_wire[13] = rhw_en ? 0x01u : 0x03u;  /* (!rhw<<1)|(!crc<<0): 0x03 pre-DL, 0x01 post-DL (btmtktty.c L662) */
    return 14u;
}

static size_t o1bt_encode_wmt_set_baud(uint32_t baudrate, int hw_flow, uint8_t *out_wire, size_t out_cap)
{
    return o1bt_encode_wmt_set_baud_ex(baudrate, hw_flow, 0, out_wire, out_cap);
}

/* ---------- Discovery Table & AD/EIR Name Extractor ---------- */

static void o1bt_extract_ad_name(const uint8_t *ad, size_t ad_len, char *name_out, uint8_t *name_len_out)
{
    if (!ad || !name_out || !name_len_out) return;
    size_t pos = 0u;
    while (pos < ad_len) {
        uint8_t field_len = ad[pos++];
        if (field_len == 0u || pos + field_len > ad_len) break;
        uint8_t ad_type = ad[pos];
        if ((ad_type == 0x08u || ad_type == 0x09u) && field_len > 1u) {
            size_t nlen = (size_t)(field_len - 1u);
            if (nlen > 31u) nlen = 31u;
            o1bt_memcpy(name_out, ad + pos + 1u, nlen);
            name_out[nlen] = '\0';
            *name_len_out = (uint8_t)nlen;
            if (ad_type == 0x09u) return; /* Complete Local Name takes priority */
        }
        pos += field_len;
    }
}

static void o1bt_record_device(O1BT_DEVICE_LIST *list, const uint8_t addr[6], uint8_t addr_type,
                               int8_t rssi, const uint8_t *cod, const uint8_t *ad, size_t ad_len)
{
    if (!list || !addr) return;
    uint32_t idx = O1BT_MAX_DISCOVERED_DEVS;
    for (uint32_t i = 0; i < list->count && i < O1BT_MAX_DISCOVERED_DEVS; ++i) {
        int same = 1;
        for (unsigned k = 0; k < 6u; ++k) {
            if (list->items[i].addr[k] != addr[k]) { same = 0; break; }
        }
        if (same) { idx = i; break; }
    }
    if (idx == O1BT_MAX_DISCOVERED_DEVS) {
        if (list->count >= O1BT_MAX_DISCOVERED_DEVS) return;
        idx = list->count++;
        o1bt_memzero(&list->items[idx], sizeof(list->items[idx]));
        o1bt_memcpy(list->items[idx].addr, addr, 6u);
    }
    O1BT_DEVICE_ENTRY *e = &list->items[idx];
    e->addr_type = addr_type;
    e->rssi      = rssi;
    e->seen_count++;
    if (cod) { e->cod[0] = cod[0]; e->cod[1] = cod[1]; e->cod[2] = cod[2]; }
    if (ad && ad_len > 0u) {
        o1bt_extract_ad_name(ad, ad_len, e->name, &e->name_len);
    }
}

/* Parse incoming HCI Event for BLE Advertising Reports & Classic Inquiry Results */
static void o1bt_process_discovery_event(O1BT_DEVICE_LIST *list, const O1BT_H4_PACKET *pkt)
{
    if (!list || !pkt || pkt->pkt_type != HCI_H4_TYPE_EVT || pkt->payload_len < 2u) return;
    uint8_t evt  = pkt->payload[0];
    uint8_t plen = pkt->payload[1];
    const uint8_t *p = pkt->payload + 2u;
    if ((uint16_t)(2u + plen) > pkt->payload_len) return;

    if (evt == HCI_EVT_LE_META && plen >= 2u) {
        uint8_t sub = p[0];
        if (sub == HCI_LE_SUBEVT_ADV_REPORT && plen >= 2u) {
            uint8_t nrep = p[1];
            size_t off = 2u;
            for (uint8_t r = 0; r < nrep && off + 10u <= plen; ++r) {
                /* event_type(1), addr_type(1), addr(6), data_len(1), data[data_len], rssi(1) */
                uint8_t atype = p[off + 1u];
                const uint8_t *addr = p + off + 2u;
                uint8_t dlen = p[off + 8u];
                if (off + 9u + dlen + 1u > plen) break;
                int8_t rssi = (int8_t)p[off + 9u + dlen];
                o1bt_record_device(list, addr, atype, rssi, NULL, p + off + 9u, dlen);
                off += (size_t)(10u + dlen);
            }
        } else if (sub == HCI_LE_SUBEVT_EXT_ADV_RPT && plen >= 2u) {
            uint8_t nrep = p[1];
            size_t off = 2u;
            for (uint8_t r = 0; r < nrep && off + 24u <= plen; ++r) {
                /* evt_type(2), addr_type(1), addr(6), pri_phy(1), sec_phy(1), sid(1),
                 * tx_pwr(1), rssi(1), periodic_int(2), dir_atype(1), dir_addr(6), dlen(1) */
                uint8_t atype = p[off + 2u];
                const uint8_t *addr = p + off + 3u;
                int8_t rssi = (int8_t)p[off + 13u];
                uint8_t dlen = p[off + 23u];
                if (off + 24u + dlen > plen) break;
                o1bt_record_device(list, addr, atype, rssi, NULL, p + off + 24u, dlen);
                off += (size_t)(24u + dlen);
            }
        }
    } else if (evt == HCI_EVT_INQUIRY_RESULT && plen >= 15u) {
        uint8_t n = p[0];
        size_t off = 1u;
        for (uint8_t i = 0; i < n && off + 14u <= plen; ++i) {
            o1bt_record_device(list, p + off, 0xFFu, -60, p + off + 9u, NULL, 0u);
            off += 14u;
        }
    } else if (evt == HCI_EVT_INQUIRY_RSSI && plen >= 15u) {
        uint8_t n = p[0];
        size_t off = 1u;
        for (uint8_t i = 0; i < n && off + 14u <= plen; ++i) {
            o1bt_record_device(list, p + off, 0xFFu, (int8_t)p[off + 13u], p + off + 8u, NULL, 0u);
            off += 14u;
        }
    } else if (evt == HCI_EVT_EXT_INQUIRY_RESULT && plen >= 15u) {
        /* num_resp(1), addr(6), page_scan(1), rsv(1), cod(3), clk_off(2), rssi(1), eir[...] */
        int8_t rssi = (int8_t)p[14];
        o1bt_record_device(list, p + 1u, 0xFFu, rssi, p + 9u, p + 15u, (size_t)(plen - 15u));
    }
}

/* ---------- High-Level MT6639 HCI / WMT Transaction Engine ---------- */

typedef struct _O1BT_CORE {
    O1BT_HW_OPS       ops;
    O1BT_CONNV3_STATE connv3;
    O1BT_H4_PARSER    parser;
    O1BT_DEVICE_LIST  devices;

    uint32_t          state;
    uint32_t          uart_ready;
    uint32_t          uart_clk_hz;
    uint32_t          uart_baud;
    uint32_t          uart_hw_flow;
    uint32_t          fw_loaded;
    uint32_t          fw_sections_loaded;
    uint32_t          bthx_active;
    uint32_t          pairable;
    uint32_t          scan_active;
    uint32_t          tx_packets;
    uint32_t          rx_packets;

    uint8_t           hci_version;
    uint16_t          hci_revision;
    uint16_t          manufacturer_id;
    uint16_t          lmp_subversion;
    uint8_t           bd_addr_valid;
    uint8_t           bd_addr[6];
    char              fw_build_date[16];
    char              detail[96];
    /* Raw RX, FW stage & MT6639 coredump ASCII capture */
    uint8_t           diag_rx_bytes[32];
    uint32_t          diag_rx_count;
    uint32_t          diag_lsr_or;
    uint32_t          diag_fw_mask;
    uint32_t          diag_chunks_sent;
    uint32_t          diag_last_wmt_st;
    uint32_t          diag_phase3_st;
    char              diag_cdump[512];
    uint32_t          diag_cdump_len;
} O1BT_CORE;

static void o1bt_capture_cdump_pkt(O1BT_CORE *c, const O1BT_H4_PACKET *pkt)
{
    if (!c || !pkt || pkt->pkt_type != HCI_H4_TYPE_ACL || pkt->payload_len <= 4u) return;
    if (pkt->payload[0] != 0x6Fu || pkt->payload[1] != 0xFCu) return;
    for (uint16_t i = 4u; i < pkt->payload_len && c->diag_cdump_len + 1u < sizeof(c->diag_cdump); ++i) {
        uint8_t ch = pkt->payload[i];
        if (ch == '\r' || ch == '\n') ch = '|';
        else if (ch < 0x20u || ch > 0x7Eu) ch = '.';
        c->diag_cdump[c->diag_cdump_len++] = (char)ch;
    }
    c->diag_cdump[c->diag_cdump_len] = '\0';
}

static int o1bt_core_wait_pkt(O1BT_CORE *c, uint8_t expect_evt, uint16_t expect_opcode,
                              uint32_t timeout_ms, O1BT_H4_PACKET *out_pkt)
{
    uint32_t loops = (timeout_ms == 0u) ? 1000u : (timeout_ms * 10u);
    for (uint32_t t = 0; t < loops; ++t) {
        uint32_t lsr = o1bt_safe_rd32(&c->ops, O1BT_BLK_UART3, DW_UART_LSR);
        c->diag_lsr_or |= (lsr & 0xFFu);
        uint8_t b = 0u;
        while (o1bt_uart3_read_nonblock(&c->ops, &b, 1u) == 1u) {
            if (c->diag_rx_count < sizeof(c->diag_rx_bytes)) {
                c->diag_rx_bytes[c->diag_rx_count++] = b;
            }
            int rc = o1bt_h4_feed_byte(&c->parser, b, out_pkt);
            if (rc == 1) {
                c->rx_packets++;
                if (out_pkt->pkt_type == HCI_H4_TYPE_EVT) {
                    o1bt_process_discovery_event(&c->devices, out_pkt);
                    uint8_t evt = out_pkt->payload[0];
                    if (expect_evt == 0u || evt == expect_evt) {
                        if (expect_evt == HCI_EVT_CMD_COMPLETE && expect_opcode != 0u) {
                            if (out_pkt->payload_len >= 5u && o1bt_le16(out_pkt->payload + 3u) == expect_opcode) {
                                return 0;
                            }
                            continue;
                        }
                        if (expect_evt == HCI_EVT_CMD_STATUS && expect_opcode != 0u) {
                            if (out_pkt->payload_len >= 6u && o1bt_le16(out_pkt->payload + 4u) == expect_opcode) {
                                return 0;
                            }
                            continue;
                        }
                        return 0;
                    }
                } else if (out_pkt->pkt_type == HCI_H4_TYPE_ACL) {
                    o1bt_capture_cdump_pkt(c, out_pkt);
                    if (expect_evt == 0u) return 0;
                } else if (expect_evt == 0u) {
                    return 0;
                }
            }
        }
        if (c->ops.delay_us) c->ops.delay_us(c->ops.ctx, 100u);
    }
    return -3; /* timeout */
}

static int o1bt_core_hci_cmd(O1BT_CORE *c, uint16_t opcode, const uint8_t *params, uint8_t plen,
                             uint8_t expect_evt, uint32_t timeout_ms, O1BT_H4_PACKET *resp)
{
    uint8_t wire[264];
    size_t wlen = o1bt_encode_hci_cmd(opcode, params, plen, wire, sizeof(wire));
    if (wlen == 0u) return -1;
    if (o1bt_uart3_write_bytes(&c->ops, wire, wlen) != 0) return -2;
    c->tx_packets++;
    return o1bt_core_wait_pkt(c, expect_evt, opcode, timeout_ms, resp);
}

static int o1bt_core_wmt_cmd(O1BT_CORE *c, uint8_t wmt_op, uint8_t flag,
                             const uint8_t *data, uint16_t dlen, uint32_t timeout_ms,
                             uint8_t *wmt_status_out)
{
    uint8_t wire[272];
    size_t wlen = o1bt_encode_wmt_cmd(wmt_op, flag, data, dlen, wire, sizeof(wire));
    if (wlen == 0u) return -1;
    if (o1bt_uart3_write_bytes(&c->ops, wire, wlen) != 0) return -2;
    c->tx_packets++;

    O1BT_H4_PACKET resp;
    int rc = o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, timeout_ms, &resp);
    if (rc != 0) return rc;
    /* WMT Event payload: [0xE4, plen, 0x02, wmt_op, wmt_len_lo, wmt_len_hi, status, ...] */
    if (resp.payload_len < 7u || resp.payload[2] != 0x02u || resp.payload[3] != wmt_op) return -4;
    if (wmt_status_out) *wmt_status_out = resp.payload[6];
    return 0;
}

static int o1bt_core_query_uart(O1BT_CORE *c)
{
    /* btmtk_uart_send_query_uart_cmd: 01 6F FC 05 01 04 01 00 02 -> 04 E4 0A 02 04 06 00 00 02 ... */
    static const uint8_t cmd[9] = { 0x01u, 0x6Fu, 0xFCu, 0x05u, 0x01u, 0x04u, 0x01u, 0x00u, 0x02u };
    for (int retry = 0; retry < 5; ++retry) {
        if (o1bt_uart3_write_bytes(&c->ops, cmd, sizeof(cmd)) != 0) return -2;
        c->tx_packets++;
        O1BT_H4_PACKET resp;
        if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 300u, &resp) == 0 &&
            resp.payload_len >= 7u && resp.payload[2] == 0x02u && resp.payload[3] == MTK_WMT_OP_UART_CONF) {
            return 0;
        }
        if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 50u);
    }
    return -3;
}

static int o1bt_core_enable_ctsrts(O1BT_CORE *c)
{
    /* btmtk_uart_send_enable_ctxrtx verbatim (48 bytes) */
    static const uint8_t cmd[48] = {
        0x01u, 0x6Fu, 0xFCu, 0x2Cu, 0x01u, 0x08u, 0x28u, 0x00u,
        0x01u, 0x01u, 0x00u, 0x03u, 0x10u, 0x00u, 0x09u, 0x80u,
        0x02u, 0x00u, 0x00u, 0x00u, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
        0x34u, 0x53u, 0x00u, 0x70u, 0x00u, 0x00u, 0x02u, 0x00u,
        0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x44u, 0x53u, 0x00u, 0x70u,
        0x00u, 0x00u, 0x04u, 0x00u, 0xFFu, 0xFFu, 0xFFu, 0xFFu
    };
    if (o1bt_uart3_write_bytes(&c->ops, cmd, sizeof(cmd)) != 0) return -2;
    c->tx_packets++;
    O1BT_H4_PACKET resp;
    int rc = o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 500u, &resp);
    if (rc != 0) return rc;
    if (resp.payload_len < 7u || resp.payload[3] != MTK_WMT_OP_REG_WRITE) return -4;
    return 0;
}

static int o1bt_core_send_wakeup_byte(O1BT_CORE *c)
{
    /* btmtk_uart_send_wakeup_cmd for MT6639: 1-byte 0xFF -> 04 E4 06 02 03 02 00 00 03 */
    static const uint8_t wake = 0xFFu;
    for (int retry = 0; retry < 3; ++retry) {
        if (o1bt_uart3_write_bytes(&c->ops, &wake, 1u) != 0) return -2;
        c->tx_packets++;
        O1BT_H4_PACKET resp;
        if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 300u, &resp) == 0 &&
            resp.payload_len >= 7u && resp.payload[2] == 0x02u && resp.payload[3] == MTK_WMT_OP_WAKEUP_EVT) {
            return 0;
        }
        if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 20u);
    }
    return -3;
}

static int o1bt_core_switch_baud(O1BT_CORE *c, uint32_t target_baud, int hw_flow)
{
    uint8_t wire[32];
    size_t wlen = o1bt_encode_wmt_set_baud(target_baud, hw_flow, wire, sizeof(wire));
    if (wlen == 0u) return -1;
    if (o1bt_uart3_write_bytes(&c->ops, wire, wlen) != 0) return -2;
    c->tx_packets++;

    /* MT6639 sends SET_UART reply (04 E4 06 02 04 02 00 00 01) AT THE OLD BAUDRATE FIRST! */
    O1BT_H4_PACKET resp;
    int rc = o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 500u, &resp);
    if (rc != 0) return rc;
    if (resp.payload_len < 7u || resp.payload[3] != MTK_WMT_OP_UART_CONF) return -4;

    /* Now switch host DW-APB UART3 to target baudrate + flow control, then send 0xFF wakeup */
    uint32_t actual = 0u;
    if (o1bt_uart3_set_baud_clk(&c->ops, c->uart_clk_hz, target_baud, hw_flow, &actual) != 0) return -3;
    c->uart_baud    = actual;
    c->uart_hw_flow = (uint32_t)(hw_flow ? 1u : 0u);
    if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 10u);
    return o1bt_core_send_wakeup_byte(c);
}

static int o1bt_core_send_driver_own_cmd(O1BT_CORE *c)
{
    /* btmtk_uart_driver_own_cmd verbatim (btmtktty.c L953): 01 6F FC 06 01 03 02 00 03 01 */
    static const uint8_t cmd[10] = { 0x01u, 0x6Fu, 0xFCu, 0x06u, 0x01u, 0x03u, 0x02u, 0x00u, 0x03u, 0x01u };
    if (o1bt_uart3_write_bytes(&c->ops, cmd, sizeof(cmd)) != 0) return -2;
    c->tx_packets++;
    O1BT_H4_PACKET resp;
    if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 500u, &resp) == 0 &&
        resp.payload_len >= 7u && resp.payload[2] == 0x02u && resp.payload[3] == MTK_WMT_OP_WAKEUP_EVT) {
        return 0;
    }
    return -3;
}

static int o1bt_core_send_connfem_jinghu(O1BT_CORE *c)
{
    /* Exact 62-byte MT6639 connfem WMT op 0x55 verified byte-for-byte against
     * btmtk_proj_sp.c L988-1072 & live jinghu Android dmesg (qm42195 + qm45197):
     *   fem_id=0x00330102, 12 pin entries, bt_flag=3 (epa_elna), vid=3, pid=1,
     *   rxmode=0, fe_ant_cnt=0x81, share_lp2g=0x80, spdt=0x80, rsv=0x80, bt_fem_id=0. */
    static const uint8_t cmd[62] = {
        0x01u, 0x6Fu, 0xFCu, 0x3Au,
        0x01u, 0x55u, 0x36u, 0x00u,
        0x01u, 0x02u, 0x01u, 0x33u, 0x00u, 0x0Cu,
        0x00u, 0x03u, 0x00u,  0x01u, 0x02u, 0x00u,  0x02u, 0x04u, 0x00u,
        0x04u, 0x83u, 0x00u,  0x05u, 0x82u, 0x00u,  0x06u, 0x84u, 0x00u,
        0x12u, 0x4Au, 0x00u,  0x0Cu, 0x4Bu, 0x00u,  0x14u, 0x4Cu, 0x00u,
        0x0Eu, 0xCAu, 0x00u,  0x0Fu, 0xCBu, 0x00u,  0x10u, 0xCCu, 0x00u,
        0x03u, 0x03u, 0x01u,
        0x00u, 0x81u, 0x80u, 0x80u, 0x80u,
        0x00u, 0x00u, 0x00u, 0x00u
    };
    if (o1bt_uart3_write_bytes(&c->ops, cmd, sizeof(cmd)) != 0) return -2;
    c->tx_packets++;
    O1BT_H4_PACKET resp;
    if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 1000u, &resp) == 0 &&
        resp.payload_len >= 7u && resp.payload[2] == 0x02u && resp.payload[3] == 0x55u) {
        return 0;
    }
    return -3;
}

/* Download Connac3 MT6639 sections from BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin
 * Verified verbatim against btmtk_main.h L70-73, btmtk_main.c L2531-2635, and btmtktty.c L1050-1155:
 *   PATCH_NEED_DOWNLOAD=0, PATCH_IS_DOWNLOAD_BY_OTHER=1, PATCH_READY=2 ! */
static int o1bt_core_download_fw(O1BT_CORE *c, const uint8_t *img, size_t img_len, uint32_t hs_baud)
{
    O1BT_FW_INFO fi;
    int prc = o1bt_parse_mt6639_fw(img, img_len, &fi);
    if (prc != 0) {
        o1bt_strcpy_n(c->detail, sizeof(c->detail), "fw_parse_failed");
        return prc;
    }

    c->state              = O1BT_STATE_FW_LOADING;
    c->fw_sections_loaded = 0u;
    c->diag_fw_mask       = 0u;
    c->diag_chunks_sent   = 0u;
    c->diag_last_wmt_st   = 0xFFu;
    c->diag_phase3_st     = 0u;
    c->diag_cdump_len     = 0u;
    c->diag_cdump[0]      = '\0';
    o1bt_strcpy_n(c->fw_build_date, sizeof(c->fw_build_date), fi.build_date);

    /* Step 1: Query UART at 115200 (no flow control) to verify MT6639 BT ROM is alive */
    if (o1bt_core_query_uart(c) != 0) {
        o1bt_strcpy_n(c->detail, sizeof(c->detail), "query_uart_fail");
        return -8;
    }
    c->diag_fw_mask |= 0x01u;

    /* Step 2: Enable controller HW CTS/RTS pins, then switch to high-speed baudrate (3M) + 0xFF wakeup */
    uint32_t active_baud = O1BT_UART_INIT_BAUD;
    if (hs_baud != O1BT_UART_INIT_BAUD) {
        int fc_ok = (o1bt_core_enable_ctsrts(c) == 0);
        if (fc_ok) c->diag_fw_mask |= 0x02u;
        int brc = o1bt_core_switch_baud(c, hs_baud, fc_ok ? 1 : 0);
        if (brc == 0) {
            active_baud = hs_baud;
            c->diag_fw_mask |= 0x04u;
        } else {
            /* Graceful fallback: continue at 115200 without HW FC */
            (void)o1bt_uart3_set_baud(&c->ops, O1BT_UART_INIT_BAUD, 0, &c->uart_baud);
            c->uart_hw_flow = 0u;
        }
    }

    /* Step 3: Stream Connac3 boot sections in exact btmtk_load_rom_patch_connac3 bt_bin_type[] order! */
    static const uint32_t bt_bin_order[6] = {
        0x00000000u, 0x00000002u, 0x00000003u, 0x00000080u, 0x00000090u, 0x00010000u
    };
    uint32_t loaded = 0u;
    static uint8_t acl_buf[10u + MTK_ACL_PATCH_CHUNK_BYTES];
    for (uint32_t bi = 0u; bi < 6u; ++bi) {
        for (uint32_t s = 0u; s < fi.section_count; ++s) {
            const O1BT_FW_SECTION *sec = &fi.sections[s];
            if (!sec->downloadable || sec->bin_info != bt_bin_order[bi]) continue;

            /* Match btmtk_main.c L2222 + btmtktty.c L1355 verbatim:
             * Use UART DMA raw stream (dma_flag=1) whenever HW flow control is active & sec_spec2 bit0==1! */
            uint8_t dma_flag = (c->uart_hw_flow && ((sec->sec_spec2 & 0xFFu) == 1u)) ? 1u : 0u;

            /* Section header: 01 6F FC 3A 01 01 36 00 00 <dma_flag> + u4SecSpec[0..12] (52 bytes) */
            uint8_t meta_cmd[10u + MTK_SEC_SPEC_SEND_BYTES];
            meta_cmd[0] = HCI_H4_TYPE_CMD;
            meta_cmd[1] = 0x6Fu;
            meta_cmd[2] = 0xFCu;
            meta_cmd[3] = (uint8_t)(MTK_SEC_SPEC_SEND_BYTES + 6u);
            meta_cmd[4] = 0x01u;
            meta_cmd[5] = MTK_WMT_OP_PATCH_DWNLD;
            meta_cmd[6] = (uint8_t)(MTK_SEC_SPEC_SEND_BYTES + 2u);
            meta_cmd[7] = 0x00u;
            meta_cmd[8] = 0x00u;     /* fw_state = 0 */
            meta_cmd[9] = dma_flag;  /* 1=UART DMA raw stream, 0=legacy WMT ACL chunks */
            o1bt_memcpy(meta_cmd + 10u, sec->sec_spec_raw, MTK_SEC_SPEC_SEND_BYTES);

            /* Verified vs btmtk_main.h L70-73:
             *   0 = PATCH_NEED_DOWNLOAD, 1 = PATCH_IS_DOWNLOAD_BY_OTHER (retry), 2 = PATCH_READY (skip) */
            uint8_t pstat = 0xFFu;
            for (int mtry = 0; mtry < 20; ++mtry) {
                if (o1bt_uart3_write_bytes(&c->ops, meta_cmd, sizeof(meta_cmd)) != 0) {
                    o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_sec_meta_tx_fail");
                    return -10;
                }
                c->tx_packets++;

                O1BT_H4_PACKET resp;
                if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 1000u, &resp) != 0 ||
                    resp.payload_len < 7u || resp.payload[3] != MTK_WMT_OP_PATCH_DWNLD) {
                    o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_sec_meta_fail");
                    return -10;
                }
                pstat = resp.payload[6];
                c->diag_last_wmt_st = pstat;
                if (pstat == 1u) {
                    if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 100u);
                    continue;
                }
                break;
            }
            if (pstat == 2u) {
                loaded++;
                c->fw_sections_loaded = loaded;
                continue;
            }
            if (pstat != 0u) {
                o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_sec_pstat_err");
                return -10;
            }

            if (dma_flag == 1u) {
                /* btmtk_uart_load_fw_patch_using_dma verbatim (btmtktty.c L1355-1470):
                 * stream raw dl_size bytes -> wait 2ms -> send 10B PATCH_PHASE3 cmd -> wait WMT ACK */
                if (o1bt_uart3_write_bytes(&c->ops, img + sec->file_off, sec->dl_size) != 0) {
                    o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_dma_tx_fail");
                    return -11;
                }
                if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 2u);
                static const uint8_t p3_cmd[10] = {
                    0x02u, 0x6Fu, 0xFCu, 0x05u, 0x00u, 0x01u, 0x01u, 0x01u, 0x00u, MTK_WMT_FLAG_END
                };
                if (o1bt_uart3_write_bytes(&c->ops, p3_cmd, sizeof(p3_cmd)) != 0) {
                    o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_dma_p3_tx_fail");
                    return -11;
                }
                c->tx_packets++;
                O1BT_H4_PACKET resp;
                if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 2000u, &resp) != 0 ||
                    resp.payload_len < 7u || resp.payload[3] != MTK_WMT_OP_PATCH_DWNLD) {
                    o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_dma_p3_fail");
                    return -11;
                }
                if (loaded < 8u) {
                    c->diag_phase3_st |= ((uint32_t)(resp.payload[6] & 0x0Fu)) << (loaded * 4u);
                }
                c->diag_chunks_sent++;
            } else {
                /* Legacy WMT ACL chunk mode (dma_flag == 0) */
                const uint8_t *src = img + sec->file_off;
                uint32_t rem = sec->dl_size;
                uint32_t off = 0u;
                while (rem > 0u) {
                    uint16_t chunk = (rem > MTK_ACL_PATCH_CHUNK_BYTES) ? MTK_ACL_PATCH_CHUNK_BYTES : (uint16_t)rem;
                    uint8_t phase;
                    if (off == 0u && chunk == rem)      phase = MTK_WMT_FLAG_END;
                    else if (off == 0u)                 phase = MTK_WMT_FLAG_START;
                    else if (chunk == rem)              phase = MTK_WMT_FLAG_END;
                    else                                phase = MTK_WMT_FLAG_CONTINUE;

                    uint16_t acl_len = (uint16_t)(chunk + 5u);
                    uint16_t wmt_len = (uint16_t)(chunk + 1u);
                    acl_buf[0] = HCI_H4_TYPE_ACL;
                    acl_buf[1] = 0x6Fu;
                    acl_buf[2] = 0xFCu;
                    acl_buf[3] = (uint8_t)(acl_len & 0xFFu);
                    acl_buf[4] = (uint8_t)((acl_len >> 8) & 0xFFu);
                    acl_buf[5] = 0x01u;
                    acl_buf[6] = MTK_WMT_OP_PATCH_DWNLD;
                    acl_buf[7] = (uint8_t)(wmt_len & 0xFFu);
                    acl_buf[8] = (uint8_t)((wmt_len >> 8) & 0xFFu);
                    acl_buf[9] = phase;
                    o1bt_memcpy(acl_buf + 10u, src + off, chunk);

                    if (o1bt_uart3_write_bytes(&c->ops, acl_buf, (size_t)(10u + chunk)) != 0) {
                        o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_patch_tx_fail");
                        return -11;
                    }
                    c->tx_packets++;

                    O1BT_H4_PACKET resp;
                    uint32_t to_ms = (phase == MTK_WMT_FLAG_END) ? 2000u : 500u;
                    if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, to_ms, &resp) != 0 ||
                        resp.payload_len < 7u || resp.payload[3] != MTK_WMT_OP_PATCH_DWNLD) {
                        o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_patch_chunk_fail");
                        return -11;
                    }
                    if (phase == MTK_WMT_FLAG_END && loaded < 8u) {
                        c->diag_phase3_st |= ((uint32_t)(resp.payload[6] & 0x0Fu)) << (loaded * 4u);
                    }
                    c->diag_chunks_sent++;
                    off += chunk;
                    rem -= chunk;
                }
            }
            loaded++;
            c->fw_sections_loaded = loaded;
        }
        /* Match btmtk_main.c L2623 verbatim: send connfem ePA/eLNA command right after 0x00000003! */
        if (bt_bin_order[bi] == 0x00000003u) {
            if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 50u);
            if (o1bt_core_send_connfem_jinghu(c) == 0) {
                c->diag_fw_mask |= 0x100u;
            }
        }
    }
    c->diag_fw_mask |= 0x08u;

    /* Reset raw RX diagnostic capture right before post-DL so we see EXACT bytes from RAM FW! */
    c->diag_rx_count = 0u;
    c->diag_lsr_or   = 0u;

    /* Step 3b (verified verbatim against btmtktty.c L1125-1152 & live Android dmesg 19.477->19.652s):
     * Wait 200ms for MT6639 BGF MCU RAM boot/cal, then send post-DL set_uart_cmd (rhw_en=1) + 0xFF wakeup! */
    if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 200u);
    if (active_baud != O1BT_UART_INIT_BAUD) {
        uint8_t wire[32];
        size_t wlen = o1bt_encode_wmt_set_baud_ex(active_baud, c->uart_hw_flow ? 1 : 0, 1, wire, sizeof(wire));
        for (int utry = 0; utry < 5 && wlen > 0u; ++utry) {
            if (o1bt_uart3_write_bytes(&c->ops, wire, wlen) != 0) break;
            c->tx_packets++;
            O1BT_H4_PACKET resp;
            if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 500u, &resp) == 0 &&
                resp.payload_len >= 7u && resp.payload[3] == MTK_WMT_OP_UART_CONF) {
                c->diag_fw_mask |= 0x10u;
                break;
            }
            if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 100u);
        }
        if (o1bt_core_send_wakeup_byte(c) == 0 || o1bt_core_send_driver_own_cmd(c) == 0) {
            c->diag_fw_mask |= 0x20u;
        }
    }

    /* Step 4: Enable MT6639 Bluetooth subsystem via btmtk_send_wmt_power_on_cmd verbatim:
     *   TX: 01 6F FC 06 01 06 02 00 00 01  ->  RX: 04 E4 05 02 06 01 00 <result> (0=OK, 2=retry) */
    {
        static const uint8_t pwr_cmd[10] = { 0x01u, 0x6Fu, 0xFCu, 0x06u, 0x01u, 0x06u, 0x02u, 0x00u, 0x00u, 0x01u };
        int pwr_ok = 0;
        for (int retry = 0; retry < 20; ++retry) {
            if (o1bt_uart3_write_bytes(&c->ops, pwr_cmd, sizeof(pwr_cmd)) != 0) break;
            c->tx_packets++;
            O1BT_H4_PACKET resp;
            if (o1bt_core_wait_pkt(c, HCI_EVT_MTK_WMT, 0u, 2000u, &resp) == 0 &&
                resp.payload_len >= 7u && resp.payload[3] == MTK_WMT_OP_FUNC_CTRL) {
                uint8_t st = resp.payload[6];
                c->diag_last_wmt_st = st;
                if (st == 0u) { pwr_ok = 1; break; }
                if (st == 2u) { if (c->ops.delay_ms) c->ops.delay_ms(c->ops.ctx, 50u); continue; }
                break;
            }
        }
        if (!pwr_ok) {
            o1bt_strcpy_n(c->detail, sizeof(c->detail), "wmt_func_on_fail");
            return -12;
        }
    }

    c->diag_fw_mask      |= 0x40u;
    c->fw_loaded          = 1u;
    c->fw_sections_loaded = loaded;
    o1bt_strcpy_n(c->detail, sizeof(c->detail), "fw_loaded");
    return 0;
}

/* Standard HCI bring-up: HCI_Reset -> Read_Local_Version -> Read_BD_ADDR -> Event Masks */
static int o1bt_core_hci_init(O1BT_CORE *c)
{
    O1BT_H4_PACKET resp;

    /* 1. HCI_Reset (0x0C03) */
    if (o1bt_core_hci_cmd(c, HCI_OP_RESET, NULL, 0u, HCI_EVT_CMD_COMPLETE, 1000u, &resp) != 0 ||
        resp.payload_len < 6u || resp.payload[5] != 0x00u) {
        o1bt_strcpy_n(c->detail, sizeof(c->detail), "hci_reset_fail");
        return -20;
    }

    /* 2. HCI_Read_Local_Version_Information (0x1001) */
    if (o1bt_core_hci_cmd(c, HCI_OP_READ_LOCAL_VER, NULL, 0u, HCI_EVT_CMD_COMPLETE, 500u, &resp) == 0 &&
        resp.payload_len >= 14u && resp.payload[5] == 0x00u) {
        c->hci_version     = resp.payload[6];
        c->hci_revision    = o1bt_le16(resp.payload + 7u);
        c->manufacturer_id = o1bt_le16(resp.payload + 10u);
        c->lmp_subversion  = o1bt_le16(resp.payload + 12u);
    }

    /* 3. HCI_Read_BD_ADDR (0x1009) */
    if (o1bt_core_hci_cmd(c, HCI_OP_READ_BD_ADDR, NULL, 0u, HCI_EVT_CMD_COMPLETE, 500u, &resp) == 0 &&
        resp.payload_len >= 12u && resp.payload[5] == 0x00u) {
        o1bt_memcpy(c->bd_addr, resp.payload + 6u, 6u);
        c->bd_addr_valid = 1u;
    }

    /* 4. Unmask standard + LE Meta events */
    {
        static const uint8_t evt_mask[8] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x3Fu };
        (void)o1bt_core_hci_cmd(c, HCI_OP_SET_EVENT_MASK, evt_mask, 8u, HCI_EVT_CMD_COMPLETE, 500u, &resp);
        static const uint8_t le_mask[8]  = { 0xFFu, 0x1Fu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };
        (void)o1bt_core_hci_cmd(c, HCI_OP_LE_SET_EVENT_MASK, le_mask, 8u, HCI_EVT_CMD_COMPLETE, 500u, &resp);
    }

    c->state = O1BT_STATE_READY;
    o1bt_strcpy_n(c->detail, sizeof(c->detail), "hci_ready");
    return 0;
}

static int o1bt_core_start_scan(O1BT_CORE *c, const O1BT_SCAN_REQ *req)
{
    if (!c || !req) return -1;
    O1BT_H4_PACKET resp;
    uint32_t mode = req->mode ? req->mode : O1BT_SCAN_MODE_BLE;

    if (mode & O1BT_SCAN_MODE_BLE) {
        /* LE_Set_Scan_Parameters: type, interval=0x0060(60ms), window=0x0030(30ms), own=0, filter=0 */
        uint8_t sp[7] = { req->active_scan ? 0x01u : 0x00u, 0x60u, 0x00u, 0x30u, 0x00u, 0x00u, 0x00u };
        if (o1bt_core_hci_cmd(c, HCI_OP_LE_SET_SCAN_PARAM, sp, 7u, HCI_EVT_CMD_COMPLETE, 500u, &resp) != 0) {
            return -2;
        }
        uint8_t en[2] = { 0x01u, req->filter_duplicates ? 0x01u : 0x00u };
        if (o1bt_core_hci_cmd(c, HCI_OP_LE_SET_SCAN_ENABLE, en, 2u, HCI_EVT_CMD_COMPLETE, 500u, &resp) != 0) {
            return -3;
        }
    }

    if (mode & O1BT_SCAN_MODE_CLASSIC) {
        /* HCI_Inquiry: GIAC 0x9E8B33, inquiry_length = 4 (~5.12s), num_responses = 0 (unlimited) */
        uint8_t inq[5] = { 0x33u, 0x8Bu, 0x9Eu, 0x04u, 0x00u };
        if (o1bt_core_hci_cmd(c, HCI_OP_INQUIRY, inq, 5u, HCI_EVT_CMD_STATUS, 500u, &resp) != 0) {
            return -4;
        }
    }

    c->scan_active = mode;
    c->state = O1BT_STATE_SCANNING;
    o1bt_strcpy_n(c->detail, sizeof(c->detail), "scanning");
    return 0;
}

static int o1bt_core_stop_scan(O1BT_CORE *c)
{
    if (!c) return -1;
    O1BT_H4_PACKET resp;
    if (c->scan_active & O1BT_SCAN_MODE_BLE) {
        uint8_t dis[2] = { 0x00u, 0x00u };
        (void)o1bt_core_hci_cmd(c, HCI_OP_LE_SET_SCAN_ENABLE, dis, 2u, HCI_EVT_CMD_COMPLETE, 500u, &resp);
    }
    if (c->scan_active & O1BT_SCAN_MODE_CLASSIC) {
        (void)o1bt_core_hci_cmd(c, HCI_OP_INQUIRY_CANCEL, NULL, 0u, HCI_EVT_CMD_COMPLETE, 500u, &resp);
    }
    c->scan_active = 0u;
    if (c->state == O1BT_STATE_SCANNING) {
        c->state = c->pairable ? O1BT_STATE_PAIRABLE : O1BT_STATE_READY;
    }
    o1bt_strcpy_n(c->detail, sizeof(c->detail), "scan_stopped");
    return 0;
}

static int o1bt_core_set_pairable(O1BT_CORE *c, int enable)
{
    if (!c) return -1;
    O1BT_H4_PACKET resp;
    uint8_t ssp = enable ? 0x01u : 0x00u;
    if (o1bt_core_hci_cmd(c, HCI_OP_WRITE_SSP_MODE, &ssp, 1u, HCI_EVT_CMD_COMPLETE, 500u, &resp) != 0) {
        return -2;
    }
    /* 0x03 = Inquiry Scan + Page Scan enabled (discoverable + connectable for pairing) */
    uint8_t scan_en = enable ? 0x03u : 0x00u;
    if (o1bt_core_hci_cmd(c, HCI_OP_WRITE_SCAN_ENABLE, &scan_en, 1u, HCI_EVT_CMD_COMPLETE, 500u, &resp) != 0) {
        return -3;
    }
    c->pairable = (uint32_t)(enable ? 1u : 0u);
    if (c->state == O1BT_STATE_READY || c->state == O1BT_STATE_PAIRABLE) {
        c->state = enable ? O1BT_STATE_PAIRABLE : O1BT_STATE_READY;
    }
    o1bt_strcpy_n(c->detail, sizeof(c->detail), enable ? "pairable_ssp_on" : "pairable_off");
    return 0;
}

#ifndef O1BT_HOST_TEST

/* =========================================================================
 * Minimal Windows 11 ARM64 WDM Kernel ABI (Verified Build 26100/26200)
 * ========================================================================= */

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN;
typedef uint8_t  UCHAR;
typedef uint8_t  KIRQL;
typedef uint16_t USHORT;
typedef uint16_t WCHAR;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef int64_t  LONGLONG;
typedef uint64_t ULONGLONG;
typedef uint64_t ULONG_PTR;
typedef void    *PVOID;
typedef void    *HANDLE;

#define STATUS_SUCCESS                  ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                  ((NTSTATUS)0x00000103L)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001L)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009AL)
#define STATUS_DEVICE_NOT_READY         ((NTSTATUS)0xC00000A3L)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_CANCELLED                ((NTSTATUS)0xC0000120L)
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)

#define IRP_MJ_CREATE                   0x00
#define IRP_MJ_CLOSE                    0x02
#define IRP_MJ_DEVICE_CONTROL           0x0E
#define IRP_MJ_INTERNAL_DEVICE_CONTROL  0x0F
#define IRP_MJ_SHUTDOWN                 0x10
#define IRP_MJ_CLEANUP                  0x12
#define IRP_MJ_POWER                    0x16
#define IRP_MJ_SYSTEM_CONTROL           0x17
#define IRP_MJ_PNP                      0x1B
#define IRP_MJ_MAXIMUM_FUNCTION         0x1B

#define IRP_MN_START_DEVICE             0x00
#define IRP_MN_QUERY_REMOVE_DEVICE      0x01
#define IRP_MN_REMOVE_DEVICE            0x02
#define IRP_MN_CANCEL_REMOVE_DEVICE     0x03
#define IRP_MN_STOP_DEVICE              0x04
#define IRP_MN_QUERY_STOP_DEVICE        0x05
#define IRP_MN_CANCEL_STOP_DEVICE       0x06
#define IRP_MN_SURPRISE_REMOVAL         0x17

#define DO_BUFFERED_IO                  0x00000004u
#define DO_DIRECT_IO                    0x00000010u
#define DO_DEVICE_INITIALIZING          0x00000080u
#define DO_POWER_PAGABLE                0x00002000u
#define FILE_DEVICE_BLUETOOTH           0x00000041u
#define POOL_FLAG_NON_PAGED             0x0000000000000040ULL
#define IO_NO_INCREMENT                 0
#define O1BT_POOL_TAG                   0x7442314Fu /* 'O1Bt' */

typedef struct _LIST_ENTRY {
    struct _LIST_ENTRY *Flink;
    struct _LIST_ENTRY *Blink;
} LIST_ENTRY;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG           Length;
    ULONG           Pad0;
    HANDLE          RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG           Attributes;
    ULONG           Pad1;
    PVOID           SecurityDescriptor;
    PVOID           SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID    Pointer;
    };
    ULONG_PTR Information;
} IO_STATUS_BLOCK;

typedef struct _DISPATCHER_HEADER {
    UCHAR      Type;
    UCHAR      Signalling;
    UCHAR      Size;
    UCHAR      Reserved;
    LONG       SignalState;
    LIST_ENTRY WaitListHead;
} DISPATCHER_HEADER;

typedef struct _KEVENT {
    DISPATCHER_HEADER Header;
} KEVENT;

struct _DEVICE_OBJECT;
struct _DRIVER_OBJECT;
struct _IRP;

typedef NTSTATUS (*PDRIVER_DISPATCH)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(struct _DRIVER_OBJECT *, struct _DEVICE_OBJECT *);
typedef void (*PDRIVER_UNLOAD)(struct _DRIVER_OBJECT *);
typedef void (*PDRIVER_CANCEL)(struct _DEVICE_OBJECT *, struct _IRP *);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(struct _DEVICE_OBJECT *, struct _IRP *, PVOID);

typedef struct _DRIVER_EXTENSION {
    struct _DRIVER_OBJECT *DriverObject;
    PDRIVER_ADD_DEVICE     AddDevice;
    ULONG                  Count;
    UNICODE_STRING         ServiceKeyName;
} DRIVER_EXTENSION;

typedef struct _DRIVER_OBJECT {
    int16_t                Type;
    int16_t                Size;
    struct _DEVICE_OBJECT *DeviceObject;
    ULONG                  Flags;
    PVOID                  DriverStart;
    ULONG                  DriverSize;
    PVOID                  DriverSection;
    DRIVER_EXTENSION      *DriverExtension;
    UNICODE_STRING         DriverName;
    PUNICODE_STRING        HardwareDatabase;
    PVOID                  FastIoDispatch;
    PVOID                  DriverInit;
    PVOID                  DriverStartIo;
    PDRIVER_UNLOAD         DriverUnload;
    PDRIVER_DISPATCH       MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
} DRIVER_OBJECT;

typedef struct _DEVICE_OBJECT {
    int16_t                Type;
    uint16_t               Size;
    LONG                   ReferenceCount;
    DRIVER_OBJECT         *DriverObject;
    struct _DEVICE_OBJECT *NextDevice;
    struct _DEVICE_OBJECT *AttachedDevice;
    struct _IRP           *CurrentIrp;
    PVOID                  Timer;
    ULONG                  Flags;
    ULONG                  Characteristics;
    PVOID                  Vpb;
    PVOID                  DeviceExtension;
    ULONG                  DeviceType;
    char                   StackSize;
    UCHAR                  _pad[256];
} DEVICE_OBJECT;

#pragma pack(push, 8)
typedef struct _IO_STACK_LOCATION {
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR Flags;
    UCHAR Control;
    union {
        struct {
            ULONG OutputBufferLength;
            ULONG _pad0;
            ULONG InputBufferLength;
            ULONG _pad1;
            ULONG IoControlCode;
            ULONG _pad2;
            PVOID Type3InputBuffer;
        } DeviceIoControl;
        struct {
            PVOID Arg1;
            PVOID Arg2;
            PVOID Arg3;
            PVOID Arg4;
        } Others;
    } Parameters;
    DEVICE_OBJECT         *DeviceObject;
    PVOID                  FileObject;
    PIO_COMPLETION_ROUTINE CompletionRoutine;
    PVOID                  Context;
} IO_STACK_LOCATION;
#pragma pack(pop)

typedef struct _IRP {
    int16_t  Type;
    uint16_t Size;
    PVOID    MdlAddress;
    ULONG    Flags;
    union {
        struct _IRP *MasterIrp;
        LONG         IrpCount;
        PVOID        SystemBuffer;
    } AssociatedIrp;
    LIST_ENTRY      ThreadListEntry;
    IO_STATUS_BLOCK IoStatus;
    char            RequestorMode;
    BOOLEAN         PendingReturned;
    char            StackCount;
    char            CurrentLocation;
    BOOLEAN         Cancel;
    KIRQL           CancelIrql;
    char            ApcEnvironment;
    UCHAR           AllocationFlags;
    IO_STATUS_BLOCK *UserIosb;
    KEVENT          *UserEvent;
    union {
        struct {
            PVOID UserApcRoutine;
            PVOID UserApcContext;
        } AsynchronousParameters;
        LONGLONG AllocationSize;
    } Overlay;
    PDRIVER_CANCEL CancelRoutine;
    PVOID          UserBuffer;
    union {
        struct {
            PVOID              DriverContext[4];
            PVOID              Thread;
            char              *AuxiliaryBuffer;
            LIST_ENTRY         ListEntry;
            IO_STACK_LOCATION *CurrentStackLocation;
            PVOID              OriginalFileObject;
        } Overlay;
    } Tail;
} IRP;

_Static_assert(offsetof(IRP, AssociatedIrp) == 0x18, "IRP.AssociatedIrp offset");
_Static_assert(offsetof(IRP, IoStatus) == 0x30, "IRP.IoStatus offset");
_Static_assert(offsetof(IRP, CancelRoutine) == 0x68, "IRP.CancelRoutine offset");
_Static_assert(offsetof(IRP, UserBuffer) == 0x70, "IRP.UserBuffer offset");
_Static_assert(offsetof(IRP, Tail.Overlay.CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation offset");
_Static_assert(sizeof(IO_STACK_LOCATION) == 0x48, "IO_STACK_LOCATION size");
_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction) == 0x70, "MajorFunction offset");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DeviceExtension offset");
_Static_assert(sizeof(O1BT_BTHX_VERSION) == 4u, "BTHX_VERSION size == 4");
_Static_assert(sizeof(O1BT_BTHX_CAPABILITIES) == 16u, "BTHX_CAPABILITIES size == 16");
_Static_assert(offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Data) == 5u, "BTHX_HCI_RW_CONTEXT.Data offset == 5");

/* ---------- Verified Build 26100/26200 ntoskrnl.exe Imports ONLY ---------- */

__declspec(dllimport) PVOID ExAllocatePool2(ULONGLONG Flags, size_t NumberOfBytes, ULONG Tag);
__declspec(dllimport) void ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) NTSTATUS IoCreateDevice(DRIVER_OBJECT *DriverObject, ULONG DeviceExtensionSize, PUNICODE_STRING DeviceName, ULONG DeviceType, ULONG DeviceCharacteristics, BOOLEAN Exclusive, DEVICE_OBJECT **DeviceObject);
__declspec(dllimport) void IoDeleteDevice(DEVICE_OBJECT *DeviceObject);
__declspec(dllimport) DEVICE_OBJECT *IoAttachDeviceToDeviceStack(DEVICE_OBJECT *SourceDevice, DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) void IoDetachDevice(DEVICE_OBJECT *TargetDevice);
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);
__declspec(dllimport) KEVENT *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) void IoReleaseCancelSpinLock(KIRQL Irql);
__declspec(dllimport) NTSTATUS IofCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) void IofCompleteRequest(IRP *Irp, char PriorityBoost);
__declspec(dllimport) void KeInitializeSpinLock(ULONG_PTR *SpinLock);
__declspec(dllimport) KIRQL KeAcquireSpinLockRaiseToDpc(ULONG_PTR *SpinLock);
__declspec(dllimport) void KeReleaseSpinLock(ULONG_PTR *SpinLock, KIRQL NewIrql);
__declspec(dllimport) void KeInitializeEvent(KEVENT *Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG Reason, char Mode, BOOLEAN Alertable, LONGLONG *Timeout);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char Mode, BOOLEAN Alertable, LONGLONG *Interval);
__declspec(dllimport) void KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) PVOID MmMapIoSpace(LONGLONG PhysicalAddress, size_t NumberOfBytes, ULONG CacheType);
__declspec(dllimport) void MmUnmapIoSpace(PVOID BaseAddress, size_t NumberOfBytes);
__declspec(dllimport) void PoStartNextPowerIrp(IRP *Irp);
__declspec(dllimport) NTSTATUS PoCallDriver(DEVICE_OBJECT *DeviceObject, IRP *Irp);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, void (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInfo);
__declspec(dllimport) void ObDereferenceObject(PVOID Object);
__declspec(dllimport) void RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock, LONGLONG *AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwQueryInformationFile(HANDLE FileHandle, IO_STATUS_BLOCK *IoStatusBlock, PVOID FileInformation, ULONG Length, ULONG FileInformationClass);
__declspec(dllimport) NTSTATUS ZwReadFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LONGLONG *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length, LONGLONG *ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);

void *memcpy(void *dst, const void *src, size_t n)
{
    volatile UCHAR *d = (volatile UCHAR *)dst;
    const volatile UCHAR *s = (const volatile UCHAR *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

void *memset(void *dst, int v, size_t n)
{
    volatile UCHAR *d = (volatile UCHAR *)dst;
    for (size_t i = 0; i < n; ++i) d[i] = (UCHAR)v;
    return dst;
}

/* ---------- Kernel Device Extension & Async TX/RX BTHX Queues ---------- */

#define O1BT_MAGIC_FILTER           0x4F314254u   /* 'O1BT' PnP LowerFilter / FDO */
#define O1BT_MAGIC_CTRL             0x4F314354u   /* 'O1CT' Standalone \Device\O1Bt Control DO */

#define O1BT_RX_QUEUE_DEPTH         32u
#define O1BT_PENDING_BTHX_MAX       8u
#define O1BT_PENDING_WRITE_MAX      16u

typedef struct _O1BT_DEV_EXT {
    uint32_t        Magic;        /* O1BT_MAGIC_FILTER */
    uint32_t        Pad0;
    DEVICE_OBJECT  *Fdo;
    DEVICE_OBJECT  *LowerDevice;
    DEVICE_OBJECT  *CtrlDev;
    ULONG_PTR       QueueLock;
    KEVENT          IoLockEvent;
    KEVENT          TxWakeEvent;
    HANDLE          SharedSyncHandle;
    KEVENT         *SharedSyncEvent;

    volatile LONG   StopFlag;
    PVOID           WorkerThreadObj;
    BOOLEAN         SymlinkCreated;

    /* Mapped MMIO bases (PRJ-060 strictly caps CRG/IOM/IOC to 0x800!) */
    uintptr_t       SpmiVa;
    uintptr_t       Gpio1PageVa;
    uintptr_t       Gpio0Va;
    uintptr_t       Gpio1Va;
    uintptr_t       LpisIocVa;
    uintptr_t       LpisIomVa;
    uintptr_t       PeriCrgVa;
    uintptr_t       Uart3Va;
    uintptr_t       Gpio4PageVa;
    uintptr_t       Gpio3Va;
    uintptr_t       Gpio4Va;
    uintptr_t       PeriIomVa;
    uintptr_t       PerirIocVa;

    /* Typed Async RX queues (BthMini.SYS posts separate READ_HCI IRPs for EVT=4 and ACL=2!) */
    O1BT_H4_PACKET  RxEvtRing[O1BT_RX_QUEUE_DEPTH];
    uint32_t        RxEvtHead;
    uint32_t        RxEvtTail;
    uint32_t        RxEvtCount;
    IRP            *PendingEvtIrps[O1BT_PENDING_BTHX_MAX];
    uint32_t        PendingEvtCount;

    O1BT_H4_PACKET  RxAclRing[O1BT_RX_QUEUE_DEPTH];
    uint32_t        RxAclHead;
    uint32_t        RxAclTail;
    uint32_t        RxAclCount;
    IRP            *PendingAclIrps[O1BT_PENDING_BTHX_MAX];
    uint32_t        PendingAclCount;

    /* DISPATCH_LEVEL-safe Async TX IRP queue for IOCTL_BTHX_WRITE_HCI */
    IRP            *PendingWriteIrps[O1BT_PENDING_WRITE_MAX];
    uint32_t        PendingWriteCount;

    /* Worker-owned batch buffer (kept off kernel stack to stay << 4 KB stack!) */
    O1BT_H4_PACKET  WorkerBatch[8];
    O1BT_H4_PACKET  WorkerPkt;

    /* Diagnostic milestone counters for o1bt.log */
    uint32_t        BthxLogMask;

    O1BT_CORE       Core;
    char            LogBuf[4096];
    uint32_t        LogLen;
} O1BT_DEV_EXT;

typedef struct _O1BT_CTRL_EXT {
    uint32_t        Magic;        /* O1BT_MAGIC_CTRL */
    uint32_t        Pad0;
    O1BT_DEV_EXT   *Filter;
} O1BT_CTRL_EXT;

/* ---------- Diagnostic Logger -> C:\Windows\O1Drivers\o1bt.log ---------- */

static void o1bt_log_str(O1BT_DEV_EXT *e, const char *s)
{
    if (!e || !s) return;
    while (*s && e->LogLen + 1u < sizeof(e->LogBuf)) e->LogBuf[e->LogLen++] = *s++;
}

static void o1bt_log_hex(O1BT_DEV_EXT *e, uint32_t v)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[10];
    int n = 0;
    if (v == 0u) tmp[n++] = '0';
    else { while (v && n < 8) { tmp[n++] = hx[v & 0xFu]; v >>= 4; } }
    o1bt_log_str(e, "0x");
    while (n > 0 && e->LogLen + 1u < sizeof(e->LogBuf)) e->LogBuf[e->LogLen++] = tmp[--n];
}

static void o1bt_log_flush(O1BT_DEV_EXT *e)
{
    if (!e || e->LogLen == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\SystemRoot\\O1Drivers\\o1bt.log");
    OBJECT_ATTRIBUTES oa;
    o1bt_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = 0x00000240u;
    HANDLE hf = NULL;
    IO_STATUS_BLOCK iosb;
    o1bt_memzero(&iosb, sizeof(iosb));
    if (NT_SUCCESS(ZwCreateFile(&hf, 0x40100080u, &oa, &iosb, NULL, 0x80u, 1u, 5u, 0x22u, NULL, 0u))) {
        LONGLONG off = 0;
        (void)ZwWriteFile(hf, NULL, NULL, NULL, &iosb, e->LogBuf, e->LogLen, &off, NULL);
        ZwClose(hf);
    }
}

/* ---------- Hardware Callbacks for O1BT_CORE ---------- */

static uintptr_t o1bt_blk_va(const O1BT_DEV_EXT *e, O1BT_MMIO_BLK blk)
{
    switch (blk) {
    case O1BT_BLK_PERI_CRG:  return e->PeriCrgVa;
    case O1BT_BLK_PERI_IOM:  return e->PeriIomVa;
    case O1BT_BLK_PERIR_IOC: return e->PerirIocVa;
    case O1BT_BLK_GPIO4:     return e->Gpio4Va;
    case O1BT_BLK_GPIO1:     return e->Gpio1Va;
    case O1BT_BLK_UART3:     return e->Uart3Va;
    default:                 return 0u;
    }
}

static uint32_t o1bt_hw_rd32(void *ctx, O1BT_MMIO_BLK blk, uint32_t off)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)ctx;
    if (!o1bt_is_prj060_safe(blk, off)) return 0xDEAD0600u;
    uintptr_t va = o1bt_blk_va(e, blk);
    if (!va) return 0u;
    uint32_t v = *(volatile uint32_t *)(va + off);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static void o1bt_hw_wr32(void *ctx, O1BT_MMIO_BLK blk, uint32_t off, uint32_t val)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)ctx;
    if (!o1bt_is_prj060_safe(blk, off)) return;
    uintptr_t va = o1bt_blk_va(e, blk);
    if (!va) return;
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int o1bt_hw_spmi_xfer(void *ctx, uint16_t reg, uint8_t *val, int write)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)ctx;
    if (!e->SpmiVa || !val) return -1;
    uint32_t cmd = 0x80000000u |
                   ((uint32_t)O1BT_SPMI_SID << 24) |
                   ((uint32_t)reg << 8) |
                   (write ? O1BT_SPMI_EXT_WRITEL : O1BT_SPMI_EXT_READL);
    if (write) {
        __asm__ volatile("dsb st" ::: "memory");
        *(volatile uint32_t *)(e->SpmiVa + O1BT_SPMI_CH1_DATA) = (uint32_t)(*val);
    }
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(e->SpmiVa + O1BT_SPMI_CH1_ENTRY) = cmd;
    __asm__ volatile("dsb sy" ::: "memory");
    for (unsigned i = 0; i < 400u; ++i) {
        uint32_t st = *(volatile uint32_t *)(e->SpmiVa + O1BT_SPMI_CH1_ENTRY);
        __asm__ volatile("dsb ld" ::: "memory");
        uint32_t flags = st & ((1u << 29) | (1u << 30));
        if (flags == 0u) { KeStallExecutionProcessor(5u); continue; }
        if (flags == (1u << 29)) {
            if (!write) {
                uint32_t r = *(volatile uint32_t *)(e->SpmiVa + O1BT_SPMI_CH1_DATA);
                __asm__ volatile("dsb ld" ::: "memory");
                *val = (uint8_t)(r & 0xFFu);
            }
            return 0;
        }
        return -2;
    }
    return -3;
}

static void o1bt_hw_delay_ms(void *ctx, uint32_t ms);

static void o1bt_hw_lock_shared(void *ctx)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)ctx;
    if (!e->SharedSyncEvent) {
        UNICODE_STRING ev_name;
        RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
        for (unsigned att = 0u; att < 100u && !e->SharedSyncEvent; ++att) {
            e->SharedSyncEvent = IoCreateSynchronizationEvent(&ev_name, &e->SharedSyncHandle);
            if (!e->SharedSyncEvent) o1bt_hw_delay_ms(e, 100u);
        }
    }
    if (e->SharedSyncEvent) {
        LONGLONG to = -50000000LL; /* 5 s */
        (void)KeWaitForSingleObject(e->SharedSyncEvent, 0, 0, 0, &to);
    }
}

static void o1bt_hw_unlock_shared(void *ctx)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)ctx;
    if (e->SharedSyncEvent) {
        (void)KeSetEvent(e->SharedSyncEvent, 0, 0);
    }
}

static void o1bt_hw_delay_us(void *ctx, uint32_t us)
{
    (void)ctx;
    if (us > 0u) KeStallExecutionProcessor(us);
}

static void o1bt_hw_delay_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    if (ms > 0u) {
        LONGLONG iv = -((LONGLONG)ms * 10000LL);
        (void)KeDelayExecutionThread(0, 0, &iv);
    }
}

static uint8_t *o1bt_read_kernel_file(const WCHAR *nt_path, size_t *out_len, size_t max_bytes)
{
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, nt_path);
    OBJECT_ATTRIBUTES oa;
    o1bt_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &us;
    oa.Attributes = 0x00000240u;
    HANDLE hf = NULL;
    IO_STATUS_BLOCK iosb;
    o1bt_memzero(&iosb, sizeof(iosb));
    NTSTATUS st = ZwCreateFile(&hf, 0x80100080u, &oa, &iosb, NULL, 0x80u, 1u, 1u, 0x20u, NULL, 0u);
    if (!NT_SUCCESS(st)) return NULL;
    struct { LONGLONG alloc; LONGLONG eof; ULONG links; BOOLEAN del; BOOLEAN dir; } fsi;
    o1bt_memzero(&fsi, sizeof(fsi));
    st = ZwQueryInformationFile(hf, &iosb, &fsi, sizeof(fsi), 5u);
    if (!NT_SUCCESS(st) || fsi.eof <= 0 || (size_t)fsi.eof > max_bytes) { ZwClose(hf); return NULL; }
    size_t sz = (size_t)fsi.eof;
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, O1BT_POOL_TAG);
    if (!buf) { ZwClose(hf); return NULL; }
    LONGLONG off = 0;
    st = ZwReadFile(hf, NULL, NULL, NULL, &iosb, buf, (ULONG)sz, &off, NULL);
    ZwClose(hf);
    if (!NT_SUCCESS(st) || iosb.Information != sz) {
        ExFreePoolWithTag(buf, O1BT_POOL_TAG);
        return NULL;
    }
    *out_len = sz;
    return buf;
}

static int o1bt_map_mmio(O1BT_DEV_EXT *e)
{
    if (e->Uart3Va) return 1;
    e->SpmiVa      = (uintptr_t)MmMapIoSpace((LONGLONG)O1BT_PA_SPMI, 0x1000u, 0);
    e->Gpio1PageVa = (uintptr_t)MmMapIoSpace((LONGLONG)(O1BT_PA_GPIO1 & ~0xFFFULL), 0x1000u, 0);
    e->LpisIocVa   = (uintptr_t)MmMapIoSpace((LONGLONG)O1BT_PA_LPIS_IOC, O1BT_PRJ060_SAFE_LIMIT, 0);
    e->LpisIomVa   = (uintptr_t)MmMapIoSpace((LONGLONG)O1BT_PA_LPIS_IOM, O1BT_PRJ060_SAFE_LIMIT, 0);
    e->PeriCrgVa   = (uintptr_t)MmMapIoSpace((LONGLONG)O1BT_PA_PERI_CRG, O1BT_PRJ060_SAFE_LIMIT, 0);
    e->Uart3Va     = (uintptr_t)MmMapIoSpace((LONGLONG)O1BT_PA_DWUART3, 0x1000u, 0);
    e->Gpio4PageVa = (uintptr_t)MmMapIoSpace((LONGLONG)(O1BT_PA_GPIO4 & ~0xFFFULL), 0x1000u, 0);
    e->PeriIomVa   = (uintptr_t)MmMapIoSpace((LONGLONG)O1BT_PA_PERI_IOM, O1BT_PRJ060_SAFE_LIMIT, 0);
    e->PerirIocVa  = (uintptr_t)MmMapIoSpace((LONGLONG)O1BT_PA_PERIR_IOC, O1BT_PRJ060_SAFE_LIMIT, 0);

    if (e->Gpio1PageVa) {
        e->Gpio0Va = e->Gpio1PageVa;
        e->Gpio1Va = e->Gpio1PageVa + (uintptr_t)(O1BT_PA_GPIO1 & 0xFFFu);
    }
    if (e->Gpio4PageVa) {
        e->Gpio3Va = e->Gpio4PageVa;
        e->Gpio4Va = e->Gpio4PageVa + (uintptr_t)(O1BT_PA_GPIO4 & 0xFFFu);
    }

    return (e->SpmiVa && e->Gpio1Va && e->PeriCrgVa && e->Uart3Va &&
            e->Gpio4Va && e->PeriIomVa && e->PerirIocVa) ? 1 : 0;
}

static void o1bt_unmap_mmio(O1BT_DEV_EXT *e)
{
    if (e->SpmiVa)      { MmUnmapIoSpace((PVOID)e->SpmiVa, 0x1000u); e->SpmiVa = 0; }
    if (e->Gpio1PageVa) { MmUnmapIoSpace((PVOID)e->Gpio1PageVa, 0x1000u); e->Gpio1PageVa = 0; e->Gpio0Va = 0; e->Gpio1Va = 0; }
    if (e->LpisIocVa)   { MmUnmapIoSpace((PVOID)e->LpisIocVa, O1BT_PRJ060_SAFE_LIMIT); e->LpisIocVa = 0; }
    if (e->LpisIomVa)   { MmUnmapIoSpace((PVOID)e->LpisIomVa, O1BT_PRJ060_SAFE_LIMIT); e->LpisIomVa = 0; }
    if (e->PeriCrgVa)   { MmUnmapIoSpace((PVOID)e->PeriCrgVa, O1BT_PRJ060_SAFE_LIMIT); e->PeriCrgVa = 0; }
    if (e->Uart3Va)     { MmUnmapIoSpace((PVOID)e->Uart3Va, 0x1000u); e->Uart3Va = 0; }
    if (e->Gpio4PageVa) { MmUnmapIoSpace((PVOID)e->Gpio4PageVa, 0x1000u); e->Gpio4PageVa = 0; e->Gpio3Va = 0; e->Gpio4Va = 0; }
    if (e->PeriIomVa)   { MmUnmapIoSpace((PVOID)e->PeriIomVa, O1BT_PRJ060_SAFE_LIMIT); e->PeriIomVa = 0; }
    if (e->PerirIocVa)  { MmUnmapIoSpace((PVOID)e->PerirIocVa, O1BT_PRJ060_SAFE_LIMIT); e->PerirIocVa = 0; }
}

/* ---------- BTHX Pending Read/Write IRPs & Typed Async Delivery ---------- */

static void o1bt_remove_irp_from_array(IRP **arr, uint32_t *count, IRP *target)
{
    for (uint32_t i = 0; i < *count; ++i) {
        if (arr[i] == target) {
            for (uint32_t j = i + 1u; j < *count; ++j) arr[j - 1u] = arr[j];
            (*count)--;
            return;
        }
    }
}

static void o1bt_cancel_read_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)dev->DeviceExtension;
    IoReleaseCancelSpinLock(irp->CancelIrql);

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
    o1bt_remove_irp_from_array(e->PendingEvtIrps, &e->PendingEvtCount, irp);
    o1bt_remove_irp_from_array(e->PendingAclIrps, &e->PendingAclCount, irp);
    KeReleaseSpinLock(&e->QueueLock, irql);

    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
}

static void o1bt_cancel_write_irp(DEVICE_OBJECT *dev, IRP *irp)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)dev->DeviceExtension;
    IoReleaseCancelSpinLock(irp->CancelIrql);

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
    o1bt_remove_irp_from_array(e->PendingWriteIrps, &e->PendingWriteCount, irp);
    KeReleaseSpinLock(&e->QueueLock, irql);

    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
}

static void o1bt_deliver_async_packet(O1BT_DEV_EXT *e, const O1BT_H4_PACKET *pkt)
{
    if (!e || !pkt) return;
    int is_evt = (pkt->pkt_type == HCI_H4_TYPE_EVT);
    int is_acl = (pkt->pkt_type == HCI_H4_TYPE_ACL);
    if (!is_evt && !is_acl) return;

    IRP *complete_irp = NULL;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
    IRP **p_arr = is_evt ? e->PendingEvtIrps : e->PendingAclIrps;
    uint32_t *p_cnt = is_evt ? &e->PendingEvtCount : &e->PendingAclCount;
    while (*p_cnt > 0u) {
        IRP *cand = p_arr[0];
        for (uint32_t j = 1u; j < *p_cnt; ++j) p_arr[j - 1u] = p_arr[j];
        (*p_cnt)--;
        if (__atomic_exchange_n(&cand->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            complete_irp = cand;
            break;
        }
    }
    if (!complete_irp) {
        O1BT_H4_PACKET *ring = is_evt ? e->RxEvtRing : e->RxAclRing;
        uint32_t *r_head = is_evt ? &e->RxEvtHead : &e->RxAclHead;
        uint32_t *r_tail = is_evt ? &e->RxEvtTail : &e->RxAclTail;
        uint32_t *r_cnt  = is_evt ? &e->RxEvtCount : &e->RxAclCount;
        if (*r_cnt == O1BT_RX_QUEUE_DEPTH) {
            *r_head = (*r_head + 1u) % O1BT_RX_QUEUE_DEPTH;
            (*r_cnt)--;
        }
        ring[*r_tail] = *pkt;
        *r_tail = (*r_tail + 1u) % O1BT_RX_QUEUE_DEPTH;
        (*r_cnt)++;
    }
    KeReleaseSpinLock(&e->QueueLock, irql);

    if (complete_irp) {
        IO_STACK_LOCATION *sp = complete_irp->Tail.Overlay.CurrentStackLocation;
        ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
        O1BT_BTHX_HCI_RW_CONTEXT *ctx = (O1BT_BTHX_HCI_RW_CONTEXT *)complete_irp->UserBuffer;
        ULONG need = (ULONG)(offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Data) + pkt->payload_len);
        if (ctx && out_len >= need) {
            ctx->Type    = pkt->pkt_type;
            ctx->DataLen = pkt->payload_len;
            o1bt_memcpy(ctx->Data, pkt->payload, pkt->payload_len);
            complete_irp->IoStatus.Status      = STATUS_SUCCESS;
            complete_irp->IoStatus.Information = need;
            if (is_evt && !(e->BthxLogMask & 0x10u)) {
                e->BthxLogMask |= 0x10u;
                o1bt_log_str(e, "bthx_rx_evt0 len="); o1bt_log_hex(e, pkt->payload_len);
                o1bt_log_str(e, " ev="); o1bt_log_hex(e, pkt->payload_len > 0u ? pkt->payload[0] : 0u);
                o1bt_log_str(e, "\r\n");
                o1bt_log_flush(e);
            } else if (is_acl && !(e->BthxLogMask & 0x20u)) {
                e->BthxLogMask |= 0x20u;
                o1bt_log_str(e, "bthx_rx_acl0 len="); o1bt_log_hex(e, pkt->payload_len);
                o1bt_log_str(e, "\r\n");
                o1bt_log_flush(e);
            }
        } else {
            complete_irp->IoStatus.Status      = STATUS_BUFFER_TOO_SMALL;
            complete_irp->IoStatus.Information = 0;
        }
        IofCompleteRequest(complete_irp, IO_NO_INCREMENT);
    }
}

static uint64_t o1bt_read_cntvct(void)
{
    uint64_t v = 0u;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

static uint64_t o1bt_read_cntfrq(void)
{
    uint64_t v = 0u;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v ? v : 38400000ULL;
}

static int o1bt_uart3_loopback_selftest(const O1BT_HW_OPS *ops, uint32_t *dt_ticks_out, uint32_t *meas_baud_out)
{
    /* Verify DW-APB UART3 clocking, DLL/DLH/DLF and TX->RX FIFO path via internal MCR.LB (bit 4),
     * and measure exact silicon baudrate using ARM64 cntvct_el0 across 16 bytes (160 bit times)! */
    uint32_t saved_mcr = o1bt_safe_rd32(ops, O1BT_BLK_UART3, DW_UART_MCR);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR,
                         DW_UART_FCR_ENABLE_FIFO | DW_UART_FCR_CLR_RX | DW_UART_FCR_CLR_TX);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR, DW_UART_FCR_ENABLE_FIFO);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_MCR, (saved_mcr & 0x0Fu) | 0x10u); /* LB=1, AFCE=0 */
    static const uint8_t pat[16] = {
        0x5Au, 0xA5u, 0x12u, 0x34u, 0x56u, 0x78u, 0x9Au, 0xBCu,
        0xDEu, 0xF0u, 0x01u, 0x6Fu, 0xFCu, 0x05u, 0xAAu, 0x55u
    };
    int ok = 0;
    uint32_t dt_u32 = 0u;
    uint32_t mbaud  = 0u;
    uint64_t t0 = o1bt_read_cntvct();
    if (o1bt_uart3_write_bytes(ops, pat, 16u) == 0) {
        uint8_t got[16];
        o1bt_memzero(got, sizeof(got));
        size_t n = 0u;
        for (unsigned i = 0; i < 40000u && n < 16u; ++i) {
            n += o1bt_uart3_read_nonblock(ops, got + n, 16u - n);
            if (n < 16u && ops->delay_us) ops->delay_us(ops->ctx, 5u);
        }
        uint64_t t1 = o1bt_read_cntvct();
        uint64_t dt = (t1 > t0) ? (t1 - t0) : 1ULL;
        uint64_t frq = o1bt_read_cntfrq();
        dt_u32 = (uint32_t)(dt & 0xFFFFFFFFULL);
        if (n == 16u) {
            ok = 1;
            for (size_t k = 0; k < 16u; ++k) {
                if (got[k] != pat[k]) { ok = 0; break; }
            }
            if (ok) {
                /* 16 bytes * 10 bits/byte (8N1) = 160 bit times */
                mbaud = (uint32_t)((160ULL * frq) / dt);
            }
        }
    }
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_MCR, saved_mcr);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR,
                         DW_UART_FCR_ENABLE_FIFO | DW_UART_FCR_CLR_RX | DW_UART_FCR_CLR_TX);
    (void)o1bt_safe_wr32(ops, O1BT_BLK_UART3, DW_UART_FCR, DW_UART_FCR_ENABLE_FIFO);
    if (dt_ticks_out)  *dt_ticks_out  = dt_u32;
    if (meas_baud_out) *meas_baud_out = mbaud;
    return ok;
}

static void o1bt_lpis_rmw32(uintptr_t va, uint32_t off, uint32_t clr, uint32_t set)
{
    if (!va || off >= O1BT_PRJ060_SAFE_LIMIT) return;
    uint32_t v = *(volatile uint32_t *)(va + off);
    __asm__ volatile("dsb ld" ::: "memory");
    v = (v & ~clr) | set;
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(va + off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void o1bt_gpio1_set_out(const O1BT_HW_OPS *ops, uint32_t bit, int high)
{
    if (bit >= 32u) return;
    uint32_t reg = (bit < 16u) ? O1BT_DW_GPIO_DR0 : O1BT_DW_GPIO_DR1;
    uint32_t sub = bit & 15u;
    (void)o1bt_safe_wr32(ops, O1BT_BLK_GPIO1, reg, (1u << (sub + 16u)) | ((high ? 1u : 0u) << sub));
    o1bt_safe_rmw32(ops, O1BT_BLK_GPIO1, O1BT_DW_GPIO_DDR, 0u, (1u << bit));
}

/*
 * Opt-in diagnostic cold power cycle (ONLY invoked via explicit IOCTL_O1BT_COLD_CYCLE!):
 * Matches Android connv3_core.c L360-391 + f1_pmic.c L275-307 + btmtk_proj_sp.c L522-539:
 *   1) Drop BT_RST_N (GPIO_114) & PMIC_EN (GPIO_115) LOW 50ms (clean Connsys v3 off)
 *   2) Drive SCP UART1_4 (GPIO_035/036) output HIGH (connv3_uart_pre)
 *   3) Set UART3 TXD/CTS/RTS=UART3_4, RXD=GPIO input pull-down (0x14)
 *   4) Raise BT_RST_N (GPIO_114) HIGH BEFORE PMIC_EN rises (never touching WF_RST_N!)
 *   5) Wait 30ms -> Raise PMIC_EN (GPIO_115) HIGH (0->1 cold boot edge!)
 *   6) Wait 20ms -> Ensure SPMI 0x1001 bit0 ON -> Switch GPIO_035/036 to UART1_4
 *   7) Wait 100ms -> Switch RXD (GPIO_129) to UART3_4 + 0x18 pull-up!
 */
static int o1bt_do_cold_cycle_connv3(O1BT_DEV_EXT *e)
{
    const O1BT_HW_OPS *ops = &e->Core.ops;
    if (ops->lock_shared) ops->lock_shared(ops->ctx);

    /* SAFETY FENCE (R4 0x124 root cause): NEVER drop PMIC_EN while o1wifi_wdi has PCIe RC1 live!
     * Dropping PMIC_EN while Wi-Fi is polling BAR0 triggers PCIe Completion Timeout -> WHEA 0x124! */
    if (o1bt_gpio4_read_pin(ops, O1BT_GPIO4_WF_RST_BIT) != 0u) {
        if (ops->unlock_shared) ops->unlock_shared(ops->ctx);
        o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "cold_cycle_blocked_wifi_active");
        return -61;
    }

    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO114, 7u, 0u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO114, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO115, 7u, 0u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO115, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);

    /* 1. Power off Connsys v3 cleanly + pulse GPIO_084 (bt-find-my-phone, GPIO3 bit 3) HIGH 5ms -> LOW */
    o1bt_gpio4_set_out(ops, O1BT_GPIO4_BT_RST_BIT, 0);
    o1bt_gpio4_set_out(ops, O1BT_GPIO4_PMIC_EN_BIT, 0);
    o1bt_hw_delay_ms(e, 50u);

    if (e->Gpio3Va) {
        o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, 0x74u, 7u, 0u);
        o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, 0x08u, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
        *(volatile uint32_t *)(e->Gpio3Va + O1BT_DW_GPIO_DR0) = (1u << (3u + 16u)) | (1u << 3u);
        uint32_t ddr3 = *(volatile uint32_t *)(e->Gpio3Va + O1BT_DW_GPIO_DDR);
        *(volatile uint32_t *)(e->Gpio3Va + O1BT_DW_GPIO_DDR) = ddr3 | (1u << 3u);
        __asm__ volatile("dsb sy" ::: "memory");
        o1bt_hw_delay_ms(e, 5u);
        *(volatile uint32_t *)(e->Gpio3Va + O1BT_DW_GPIO_DR0) = (1u << (3u + 16u));
        __asm__ volatile("dsb sy" ::: "memory");
    }

    /* 2. connv3_uart_pre(): GPIO_035/036 = GPIO output HIGH before PMIC_EN rises */
    o1bt_lpis_rmw32(e->LpisIomVa, O1BT_LPIS_OFF_GPIO035, 7u, 0u);
    o1bt_lpis_rmw32(e->LpisIocVa, O1BT_LPIS_OFF_GPIO035, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_lpis_rmw32(e->LpisIomVa, O1BT_LPIS_OFF_GPIO036, 7u, 0u);
    o1bt_lpis_rmw32(e->LpisIocVa, O1BT_LPIS_OFF_GPIO036, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_gpio1_set_out(ops, O1BT_GPIO1_UART1_TXD_BIT, 1);
    o1bt_gpio1_set_out(ops, O1BT_GPIO1_UART1_RXD_BIT, 1);

    /* 3. btmtk_pre_power_on_handler(): TXD/CTS/RTS=UART3_4, RXD=GPIO PD strap, BT_RST_N=1 BEFORE PMIC_EN! */
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO128, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO128, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129, 7u, 0u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO129, 0xFFu, O1BT_IOC_PAD_PULL_DOWN_9MA);
    o1bt_gpio4_set_in(ops, O1BT_GPIO4_UART3_RXD_BIT);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO130, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO130, 0xFFu, O1BT_IOC_PAD_PULL_DOWN_9MA);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO131, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO131, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_gpio4_set_out(ops, O1BT_GPIO4_BT_RST_BIT, 1);
    o1bt_hw_delay_ms(e, 30u);

    /* 4. Raise PMIC_EN (GPIO_115) HIGH (0->1 cold power-on edge!) */
    o1bt_gpio4_set_out(ops, O1BT_GPIO4_PMIC_EN_BIT, 1);
    o1bt_hw_delay_ms(e, 20u);

    /* 5. Ensure SPMI 0x1001 bit 0 (clk32k_o2) enabled + connv3_uart_default() */
    if (ops->spmi_xfer) {
        uint8_t v = 0u;
        if (ops->spmi_xfer(ops->ctx, O1BT_SPMI_REG_CLK32K_O2, &v, 0) == 0 && (v & 1u) == 0u) {
            uint8_t nv = (uint8_t)(v | 1u);
            (void)ops->spmi_xfer(ops->ctx, O1BT_SPMI_REG_CLK32K_O2, &nv, 1);
        }
    }
    o1bt_lpis_rmw32(e->LpisIomVa, O1BT_LPIS_OFF_GPIO035, 7u, 1u);
    o1bt_lpis_rmw32(e->LpisIocVa, O1BT_LPIS_OFF_GPIO035, 0xFFu, O1BT_IOC_PAD_NO_PULL_9MA);
    o1bt_lpis_rmw32(e->LpisIomVa, O1BT_LPIS_OFF_GPIO036, 7u, 1u);
    o1bt_lpis_rmw32(e->LpisIocVa, O1BT_LPIS_OFF_GPIO036, 0xFFu, O1BT_IOC_PAD_PULL_UP_9MA);

    /* 6. Wait 100ms for MT6639 ROM boot, then switch RXD to UART3_4 + pull-up 0x18 */
    o1bt_hw_delay_ms(e, 100u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129, 7u, 1u);
    o1bt_safe_rmw32(ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO129, 0xFFu, O1BT_IOC_PAD_PULL_UP_9MA);

    e->Core.connv3.bt_rst_high = 1u;
    e->Core.connv3.powered = 1u;
    if (ops->unlock_shared) ops->unlock_shared(ops->ctx);
    return (o1bt_gpio4_read_pin(ops, O1BT_GPIO4_PMIC_EN_BIT) != 0u) ? 0 : -2;
}

static void o1bt_log_diag_snapshot(O1BT_DEV_EXT *e, int phase, int lb_ok, uint32_t lb_dt, uint32_t meas_baud)
{
    uint32_t rb_dll = 0u, rb_dlh = 0u, rb_dlf = 0u;
    if (o1bt_uart3_write_lcr(&e->Core.ops, DW_UART_LCR_8N1 | DW_UART_LCR_DLAB) == 0) {
        rb_dll = o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_UART3, DW_UART_DLL) & 0xFFu;
        rb_dlh = o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_UART3, DW_UART_DLH) & 0xFFu;
        rb_dlf = o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_UART3, DW_UART_DLF) & 0xFFu;
        (void)rb_dlh;
        (void)o1bt_uart3_write_lcr(&e->Core.ops, DW_UART_LCR_8N1);
    }
    uint8_t spmi_val = 0xEEu;
    o1bt_hw_lock_shared(e);
    (void)o1bt_hw_spmi_xfer(e, O1BT_SPMI_REG_CLK32K_O2, &spmi_val, 0);
    o1bt_hw_unlock_shared(e);
    uint32_t g0ext = e->Gpio0Va ? *(volatile uint32_t *)(e->Gpio0Va + O1BT_DW_GPIO_EXT) : 0u;
    uint32_t g3ext = e->Gpio3Va ? *(volatile uint32_t *)(e->Gpio3Va + O1BT_DW_GPIO_EXT) : 0u;
    uint32_t iom35 = e->LpisIomVa ? *(volatile uint32_t *)(e->LpisIomVa + O1BT_LPIS_OFF_GPIO035) : 0u;
    uint32_t iom36 = e->LpisIomVa ? *(volatile uint32_t *)(e->LpisIomVa + O1BT_LPIS_OFF_GPIO036) : 0u;

    o1bt_log_str(e, "uart3_diag ph="); o1bt_log_hex(e, (uint32_t)phase);
    o1bt_log_str(e, " lb="); o1bt_log_hex(e, (uint32_t)lb_ok);
    o1bt_log_str(e, " dt="); o1bt_log_hex(e, lb_dt);
    o1bt_log_str(e, " mbaud="); o1bt_log_hex(e, meas_baud);
    o1bt_log_str(e, " clk="); o1bt_log_hex(e, e->Core.uart_clk_hz);
    o1bt_log_str(e, " dll="); o1bt_log_hex(e, rb_dll);
    o1bt_log_str(e, " dlf="); o1bt_log_hex(e, rb_dlf);
    o1bt_log_str(e, " mcr="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_UART3, DW_UART_MCR));
    o1bt_log_str(e, " spmi32k="); o1bt_log_hex(e, spmi_val);
    o1bt_log_str(e, "\r\npin_diag g0="); o1bt_log_hex(e, g0ext);
    o1bt_log_str(e, " g1="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_GPIO1, O1BT_DW_GPIO_EXT));
    o1bt_log_str(e, " g3="); o1bt_log_hex(e, g3ext);
    o1bt_log_str(e, " g4="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_GPIO4, O1BT_DW_GPIO_EXT));
    o1bt_log_str(e, " iom35="); o1bt_log_hex(e, iom35);
    o1bt_log_str(e, " iom36="); o1bt_log_hex(e, iom36);
    o1bt_log_str(e, " iom128="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO128));
    o1bt_log_str(e, " iom129="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO129));
    o1bt_log_str(e, " iom130="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO130));
    o1bt_log_str(e, " iom131="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_PERI_IOM, O1BT_IOM_GPIO131));
    o1bt_log_str(e, " ioc129="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_PERIR_IOC, O1BT_IOC_GPIO129));
    o1bt_log_str(e, "\r\n");
    o1bt_log_flush(e);
}

static int o1bt_do_power_and_fw(O1BT_DEV_EXT *e, int load_fw, int cold_cycle)
{
    if (!o1bt_map_mmio(e)) {
        o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "mmio_map_fail");
        return -1;
    }

    int direct_attached = 0;
    uint32_t lb_dt = 0u, meas_baud = 0u;
    int lb_ok = 0;

    /* Allow clean re-bringup on retry if FW was not yet loaded */
    if (!e->Core.fw_loaded || cold_cycle) {
        e->Core.fw_loaded     = 0u;
        e->Core.diag_rx_count = 0u;
        e->Core.diag_lsr_or   = 0u;
        e->Core.uart_clk_hz   = O1BT_UART_CLK_HZ;
        o1bt_h4_parser_reset(&e->Core.parser);

        /* Step 1: Initialize & unreset DW-APB UART3 to 115200 8N1 (MCR=DTR|RTS) */
        int urc = o1bt_uart3_init_no_pinmux(&e->Core.ops, O1BT_UART_INIT_BAUD, 0, &e->Core.uart_baud);
        if (urc != 0) {
            e->Core.state = O1BT_STATE_ERROR;
            o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "uart3_clk_or_init_fail");
            return urc;
        }
        lb_ok = o1bt_uart3_loopback_selftest(&e->Core.ops, &lb_dt, &meas_baud);
        if (lb_ok && meas_baud > 1000u && meas_baud < 500000u) {
            uint32_t diff = (meas_baud > 115222u) ? (meas_baud - 115222u) : (115222u - meas_baud);
            if (diff > 4600u) {
                e->Core.uart_clk_hz = (uint32_t)(((uint64_t)O1BT_UART_CLK_HZ * (uint64_t)meas_baud) / 115222ULL);
            }
        }

        /* Step 2: Connsys v3 power bringup supporting BOTH boot orders:
         *   - Case A (Wi-Fi already ran connv3_cold_bt_ready=1): PMIC_EN=1 && BT_RST_N=1 -> DIRECT ATTACH!
         *   - Case B (BT booted FIRST before o1wifi_wdi's first scan): PMIC_EN=0 && WF_RST_N=0 ->
         *             run full Android connv3 cold boot (GPIO_084 + connv3_uart_pre + BT_RST_N=1 -> PMIC_EN=1 -> clk32k)!
         *   - Case C (PMIC_EN=1 && BT_RST_N=0): pulse BT_RST_N cleanly without touching PMIC_EN or WF_RST_N! */
        uint32_t pmic_on = o1bt_gpio4_read_pin(&e->Core.ops, O1BT_GPIO4_PMIC_EN_BIT);
        uint32_t bt_on   = o1bt_gpio4_read_pin(&e->Core.ops, O1BT_GPIO4_BT_RST_BIT);
        uint32_t wf_on   = o1bt_gpio4_read_pin(&e->Core.ops, O1BT_GPIO4_WF_RST_BIT);
        int first_radio_cold = (!cold_cycle && !pmic_on && !wf_on) ? 1 : 0;
        if (!cold_cycle && pmic_on && bt_on) {
            direct_attached = 1;
            o1bt_uart3_config_pinmux(&e->Core.ops);
            e->Core.connv3.powered = 1u;
            e->Core.connv3.bt_rst_high = 1u;
            e->Core.connv3.shared_already_on = 1u;
            e->Core.connv3.wifi_active_observed = (uint8_t)(wf_on != 0u);
        } else {
            int prc = (cold_cycle || first_radio_cold) ? o1bt_do_cold_cycle_connv3(e)
                                                       : o1bt_connv3_power_on(&e->Core.ops, &e->Core.connv3);
            if (prc != 0) {
                e->Core.state = O1BT_STATE_ERROR;
                if (prc != -61) o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "connv3_power_fail");
                return prc;
            }
        }
        e->Core.state = O1BT_STATE_CONNV3_ON;

        o1bt_hw_delay_ms(e, 5u);
        urc = o1bt_uart3_set_baud_clk(&e->Core.ops, e->Core.uart_clk_hz, O1BT_UART_INIT_BAUD, 0, &e->Core.uart_baud);
        if (urc != 0) {
            e->Core.state = O1BT_STATE_ERROR;
            o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "uart3_rebaud_fail");
            return urc;
        }
        e->Core.uart_ready   = 1u;
        e->Core.uart_hw_flow = 0u;
        e->Core.state        = O1BT_STATE_UART_READY;
        o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail),
                      direct_attached ? "uart3_direct" : (first_radio_cold ? "uart3_first_cold" : "uart3_ready"));
        o1bt_log_diag_snapshot(e, direct_attached ? 1 : ((cold_cycle || first_radio_cold) ? 3 : 2), lb_ok, lb_dt, meas_baud);
    }

    if (load_fw && !e->Core.fw_loaded) {
        size_t fw_len = 0u;
        uint8_t *fw = o1bt_read_kernel_file(
            L"\\SystemRoot\\System32\\drivers\\BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin",
            &fw_len, 2u * 1024u * 1024u);
        if (!fw) {
            fw = o1bt_read_kernel_file(
                L"\\SystemRoot\\O1Drivers\\o1bt\\BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin",
                &fw_len, 2u * 1024u * 1024u);
        }
        if (!fw) {
            o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "fw_file_missing");
            return -2;
        }
        int drc = o1bt_core_download_fw(&e->Core, fw, fw_len, O1BT_UART_HS_BAUD_3M);
        /* Phase B fallback: if Phase A direct attach got query_uart_fail, pulse BT_RST_N cleanly and retry once */
        if (drc == -8 && direct_attached) {
            o1bt_log_str(e, "phaseA_direct_miss n="); o1bt_log_hex(e, e->Core.diag_rx_count);
            o1bt_log_str(e, " lsr_or="); o1bt_log_hex(e, e->Core.diag_lsr_or);
            o1bt_log_str(e, " -> phaseB_rst_pulse\r\n");
            o1bt_log_flush(e);
            e->Core.diag_rx_count = 0u;
            e->Core.diag_lsr_or   = 0u;
            o1bt_h4_parser_reset(&e->Core.parser);
            if (o1bt_connv3_power_on(&e->Core.ops, &e->Core.connv3) == 0) {
                o1bt_hw_delay_ms(e, 5u);
                (void)o1bt_uart3_set_baud_clk(&e->Core.ops, e->Core.uart_clk_hz, O1BT_UART_INIT_BAUD, 0, &e->Core.uart_baud);
                o1bt_log_diag_snapshot(e, 2, lb_ok, lb_dt, meas_baud);
                drc = o1bt_core_download_fw(&e->Core, fw, fw_len, O1BT_UART_HS_BAUD_3M);
            }
        }
        ExFreePoolWithTag(fw, O1BT_POOL_TAG);
        o1bt_log_str(e, "fw_diag drc="); o1bt_log_hex(e, (uint32_t)drc);
        o1bt_log_str(e, " mask="); o1bt_log_hex(e, e->Core.diag_fw_mask);
        o1bt_log_str(e, " secs="); o1bt_log_hex(e, e->Core.fw_sections_loaded);
        o1bt_log_str(e, " chunks="); o1bt_log_hex(e, e->Core.diag_chunks_sent);
        o1bt_log_str(e, " p3st="); o1bt_log_hex(e, e->Core.diag_phase3_st);
        o1bt_log_str(e, " wmt_st="); o1bt_log_hex(e, e->Core.diag_last_wmt_st);
        o1bt_log_str(e, " g1post="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_GPIO1, O1BT_DW_GPIO_EXT));
        o1bt_log_str(e, "\r\n");
        if (drc != 0) {
            /* Drain up to 300ms of any MT6639 coredump ASCII packets so we get full assert file/line! */
            O1BT_H4_PACKET dump_pkt;
            (void)o1bt_core_wait_pkt(&e->Core, 0xFEu, 0u, 300u, &dump_pkt);
            o1bt_log_str(e, "rx_diag n="); o1bt_log_hex(e, e->Core.diag_rx_count);
            o1bt_log_str(e, " lsr_or="); o1bt_log_hex(e, e->Core.diag_lsr_or);
            o1bt_log_str(e, " end_lsr="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_UART3, DW_UART_LSR));
            o1bt_log_str(e, " end_msr="); o1bt_log_hex(e, o1bt_safe_rd32(&e->Core.ops, O1BT_BLK_UART3, DW_UART_MSR));
            for (uint32_t i = 0; i < e->Core.diag_rx_count && i < 32u; ++i) {
                o1bt_log_str(e, " "); o1bt_log_hex(e, e->Core.diag_rx_bytes[i]);
            }
            o1bt_log_str(e, "\r\n");
            if (e->Core.diag_cdump_len > 0u) {
                o1bt_log_str(e, "cdump=["); o1bt_log_str(e, e->Core.diag_cdump); o1bt_log_str(e, "]\r\n");
            }
            o1bt_log_flush(e);
            return drc;
        }
        int hrc = o1bt_core_hci_init(&e->Core);
        if (hrc == 0) e->Core.diag_fw_mask |= 0x80u;
        o1bt_log_str(e, "hci_init hrc="); o1bt_log_hex(e, (uint32_t)hrc);
        o1bt_log_str(e, " ver="); o1bt_log_hex(e, e->Core.hci_version);
        o1bt_log_str(e, " mfg="); o1bt_log_hex(e, e->Core.manufacturer_id);
        o1bt_log_str(e, " bd_ok="); o1bt_log_hex(e, e->Core.bd_addr_valid);
        o1bt_log_str(e, "\r\n");
        o1bt_log_flush(e);
        return hrc;
    }
    return 0;
}

static void o1bt_drain_tx_write_irps(O1BT_DEV_EXT *e, int *did_work)
{
    IRP *batch[8];
    uint32_t nb = 0u;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
    while (e->PendingWriteCount > 0u && nb < 8u) {
        IRP *cand = e->PendingWriteIrps[0];
        for (uint32_t j = 1u; j < e->PendingWriteCount; ++j) {
            e->PendingWriteIrps[j - 1u] = e->PendingWriteIrps[j];
        }
        e->PendingWriteCount--;
        if (__atomic_exchange_n(&cand->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            batch[nb++] = cand;
        }
    }
    KeReleaseSpinLock(&e->QueueLock, irql);

    for (uint32_t i = 0; i < nb; ++i) {
        IRP *irp = batch[i];
        IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
        const O1BT_BTHX_HCI_RW_CONTEXT *ctx = (const O1BT_BTHX_HCI_RW_CONTEXT *)(
            sp->Parameters.DeviceIoControl.Type3InputBuffer ?
            sp->Parameters.DeviceIoControl.Type3InputBuffer :
            irp->AssociatedIrp.SystemBuffer);
        uint32_t *out_written = (uint32_t *)(irp->UserBuffer ? irp->UserBuffer : irp->AssociatedIrp.SystemBuffer);

        NTSTATUS st = STATUS_UNSUCCESSFUL;
        ULONG_PTR info = 0;
        if (ctx && out_written && e->Core.uart_ready) {
            uint8_t type_b = ctx->Type;
            int rc = o1bt_uart3_write_bytes(&e->Core.ops, &type_b, 1u);
            if (rc == 0) rc = o1bt_uart3_write_bytes(&e->Core.ops, ctx->Data, ctx->DataLen);
            if (rc == 0) {
                e->Core.tx_packets++;
                *out_written = ctx->DataLen; /* Binary-verified BthMini.SYS 0x140003190! */
                info = sizeof(uint32_t);     /* Binary-verified BthMini.SYS 0x1400030d4 (MUST == 4)! */
                st = STATUS_SUCCESS;
                if (!(e->BthxLogMask & 0x08u)) {
                    e->BthxLogMask |= 0x08u;
                    o1bt_log_str(e, "bthx_tx0 type="); o1bt_log_hex(e, ctx->Type);
                    o1bt_log_str(e, " len="); o1bt_log_hex(e, ctx->DataLen);
                    o1bt_log_str(e, " op="); o1bt_log_hex(e, ctx->DataLen >= 2u ? o1bt_le16(ctx->Data) : 0u);
                    o1bt_log_str(e, "\r\n");
                    o1bt_log_flush(e);
                }
            }
        } else {
            st = STATUS_DEVICE_NOT_READY;
        }
        irp->IoStatus.Status      = st;
        irp->IoStatus.Information = info;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        *did_work = 1;
    }
}

static void o1bt_rx_worker(PVOID ctx)
{
    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)ctx;

    uint8_t tmp[256];
    while (!__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) {
        int did_work = 0;
        if (e->Core.uart_ready && e->Core.connv3.powered) {
            LONGLONG zero_to = 0LL;
            if (KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &zero_to) == STATUS_SUCCESS) {
                /* 1. Drain any pending BTHX WRITE_HCI IRPs at PASSIVE_LEVEL */
                o1bt_drain_tx_write_irps(e, &did_work);

                /* 2. Drain UART3 RX FIFO and collect completed H4 packets */
                uint32_t npkt = 0u;
                size_t n = o1bt_uart3_read_nonblock(&e->Core.ops, tmp, sizeof(tmp));
                if (n > 0u) did_work = 1;
                for (size_t i = 0; i < n; ++i) {
                    if (o1bt_h4_feed_byte(&e->Core.parser, tmp[i], &e->WorkerPkt) == 1) {
                        e->Core.rx_packets++;
                        if (e->WorkerPkt.pkt_type == HCI_H4_TYPE_EVT) {
                            o1bt_process_discovery_event(&e->Core.devices, &e->WorkerPkt);
                        }
                        if (npkt < 8u) e->WorkerBatch[npkt++] = e->WorkerPkt;
                    }
                }

                /* Release IoLockEvent BEFORE completing READ_HCI IRPs to avoid re-entrancy deadlock! */
                KeSetEvent(&e->IoLockEvent, 0, 0);

                for (uint32_t k = 0; k < npkt; ++k) {
                    o1bt_deliver_async_packet(e, &e->WorkerBatch[k]);
                }
            }
        }

        if (!did_work) {
            LONGLONG wait_iv = e->Core.bthx_active ? -10000LL /* 1 ms */ : -50000LL /* 5 ms */;
            (void)KeWaitForSingleObject(&e->TxWakeEvent, 0, 0, 0, &wait_iv);
        }
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---------- WDM PnP, Power & IOCTL Dispatch ---------- */

static void o1bt_skip_stack(IRP *irp)
{
    irp->CurrentLocation++;
    irp->Tail.Overlay.CurrentStackLocation++;
}

static NTSTATUS o1bt_sync_completion(DEVICE_OBJECT *dev, IRP *irp, PVOID ctx)
{
    (void)dev; (void)irp;
    KeSetEvent((KEVENT *)ctx, 0, 0);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS o1bt_forward_sync(DEVICE_OBJECT *lower, IRP *irp)
{
    KEVENT ev;
    KeInitializeEvent(&ev, 0, 0);
    IO_STACK_LOCATION *cur = irp->Tail.Overlay.CurrentStackLocation;
    IO_STACK_LOCATION *nxt = cur - 1;
    o1bt_memcpy(nxt, cur, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    nxt->Control = 0xE0u;
    nxt->CompletionRoutine = o1bt_sync_completion;
    nxt->Context = &ev;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        (void)KeWaitForSingleObject(&ev, 0, 0, 0, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static void o1bt_cancel_irp_array(IRP **arr, uint32_t *count, IRP **out, uint32_t *nout, uint32_t cap)
{
    for (uint32_t i = 0; i < *count; ++i) {
        IRP *irp = arr[i];
        if (__atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
            if (*nout < cap) out[(*nout)++] = irp;
        }
    }
    *count = 0u;
}

static void o1bt_stop_device(O1BT_DEV_EXT *e)
{
    __atomic_store_n(&e->StopFlag, 1, __ATOMIC_RELEASE);
    (void)KeSetEvent(&e->TxWakeEvent, 0, 0);
    if (e->WorkerThreadObj) {
        (void)KeWaitForSingleObject(e->WorkerThreadObj, 0, 0, 0, NULL);
        ObDereferenceObject(e->WorkerThreadObj);
        e->WorkerThreadObj = NULL;
    }

    /* Cancel any pending BTHX READ_HCI (EVT/ACL) & WRITE_HCI IRPs */
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
    IRP *to_cancel[O1BT_PENDING_BTHX_MAX * 2u + O1BT_PENDING_WRITE_MAX];
    uint32_t nc = 0u;
    o1bt_cancel_irp_array(e->PendingEvtIrps, &e->PendingEvtCount, to_cancel, &nc,
                          (uint32_t)(sizeof(to_cancel) / sizeof(to_cancel[0])));
    o1bt_cancel_irp_array(e->PendingAclIrps, &e->PendingAclCount, to_cancel, &nc,
                          (uint32_t)(sizeof(to_cancel) / sizeof(to_cancel[0])));
    o1bt_cancel_irp_array(e->PendingWriteIrps, &e->PendingWriteCount, to_cancel, &nc,
                          (uint32_t)(sizeof(to_cancel) / sizeof(to_cancel[0])));
    e->RxEvtHead = e->RxEvtTail = e->RxEvtCount = 0u;
    e->RxAclHead = e->RxAclTail = e->RxAclCount = 0u;
    KeReleaseSpinLock(&e->QueueLock, irql);
    for (uint32_t i = 0; i < nc; ++i) {
        to_cancel[i]->IoStatus.Status = STATUS_CANCELLED;
        to_cancel[i]->IoStatus.Information = 0;
        IofCompleteRequest(to_cancel[i], IO_NO_INCREMENT);
    }

    /* Safe Connsys v3 BT-only teardown (NEVER drops Wi-Fi's shared PMIC rail!) */
    if (e->Core.connv3.powered) {
        (void)o1bt_connv3_power_off(&e->Core.ops, &e->Core.connv3);
    }
    e->Core.fw_loaded  = 0u;
    e->Core.uart_ready = 0u;
    e->Core.state      = O1BT_STATE_OFF;
    o1bt_unmap_mmio(e);
}

static NTSTATUS o1bt_dispatch_create_close(DEVICE_OBJECT *dev, IRP *irp)
{
    uint32_t magic = dev->DeviceExtension ? *(const uint32_t *)dev->DeviceExtension : 0u;
    if (magic == O1BT_MAGIC_FILTER) {
        O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)dev->DeviceExtension;
        o1bt_skip_stack(irp);
        return IofCallDriver(e->LowerDevice, irp);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1bt_dispatch_power(DEVICE_OBJECT *dev, IRP *irp)
{
    uint32_t magic = dev->DeviceExtension ? *(const uint32_t *)dev->DeviceExtension : 0u;
    PoStartNextPowerIrp(irp);
    if (magic == O1BT_MAGIC_FILTER) {
        O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)dev->DeviceExtension;
        o1bt_skip_stack(irp);
        return PoCallDriver(e->LowerDevice, irp);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS o1bt_dispatch_pnp(DEVICE_OBJECT *dev, IRP *irp)
{
    uint32_t magic = dev->DeviceExtension ? *(const uint32_t *)dev->DeviceExtension : 0u;
    if (magic != O1BT_MAGIC_FILTER) {
        irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)dev->DeviceExtension;
    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    UCHAR minor = sp->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = o1bt_forward_sync(e->LowerDevice, irp);
        if (NT_SUCCESS(st)) {
            o1bt_log_str(e, "o1bt v1.0.1.0 Stage-2 BTHX LowerFilter (BthMini+BthPort) target=");
            o1bt_log_hex(e, O1BT_TARGET_ID);
            o1bt_log_str(e, "\r\n");
            o1bt_log_flush(e);

            /* Auto-boot MT6639 5-section FW @ 3 Mbps BEFORE returning START_DEVICE to BthMini.SYS! */
            LONGLONG to = -100000000LL; /* 10 s */
            int brc = -99;
            if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
                brc = o1bt_do_power_and_fw(e, 1, 0);
                if (brc == 0) {
                    /* Drain any residual bytes & reset H4 parser so BthMini gets a clean stream */
                    uint8_t trash[64];
                    while (o1bt_uart3_read_nonblock(&e->Core.ops, trash, sizeof(trash)) > 0u) {}
                    o1bt_h4_parser_reset(&e->Core.parser);
                    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
                    e->RxEvtHead = e->RxEvtTail = e->RxEvtCount = 0u;
                    e->RxAclHead = e->RxAclTail = e->RxAclCount = 0u;
                    KeReleaseSpinLock(&e->QueueLock, irql);
                }
                KeSetEvent(&e->IoLockEvent, 0, 0);
            }
            o1bt_log_str(e, "start_auto_fw rc="); o1bt_log_hex(e, (uint32_t)brc);
            o1bt_log_str(e, " state="); o1bt_log_hex(e, e->Core.state);
            o1bt_log_str(e, " baud="); o1bt_log_hex(e, e->Core.uart_baud);
            o1bt_log_str(e, " detail="); o1bt_log_str(e, e->Core.detail);
            o1bt_log_str(e, "\r\n");
            o1bt_log_flush(e);

            if (brc == 0 && !e->WorkerThreadObj) {
                __atomic_store_n(&e->StopFlag, 0, __ATOMIC_RELEASE);
                HANDLE th = NULL;
                st = PsCreateSystemThread(&th, 0x001F03FFu, NULL, NULL, NULL, o1bt_rx_worker, e);
                if (NT_SUCCESS(st)) {
                    (void)ObReferenceObjectByHandle(th, 0x001F03FFu, NULL, 0, &e->WorkerThreadObj, NULL);
                    ZwClose(th);
                }
            } else if (brc != 0) {
                st = STATUS_DEVICE_NOT_READY;
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }

    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL || minor == IRP_MN_REMOVE_DEVICE) {
        o1bt_stop_device(e);
        if (minor == IRP_MN_REMOVE_DEVICE) {
            if (e->SymlinkCreated) {
                UNICODE_STRING sym;
                RtlInitUnicodeString(&sym, O1BT_DOS_SYMLINK_NAME_W);
                (void)IoDeleteSymbolicLink(&sym);
                e->SymlinkCreated = 0;
            }
            if (e->CtrlDev) {
                IoDeleteDevice(e->CtrlDev);
                e->CtrlDev = NULL;
            }
            if (e->SharedSyncHandle) {
                ZwClose(e->SharedSyncHandle);
                e->SharedSyncHandle = NULL;
                e->SharedSyncEvent = NULL;
            }
            irp->IoStatus.Status = STATUS_SUCCESS;
            o1bt_skip_stack(irp);
            NTSTATUS st = IofCallDriver(e->LowerDevice, irp);
            IoDetachDevice(e->LowerDevice);
            IoDeleteDevice(dev);
            return st;
        }
        irp->IoStatus.Status = STATUS_SUCCESS;
        o1bt_skip_stack(irp);
        return IofCallDriver(e->LowerDevice, irp);
    }

    if (minor == IRP_MN_QUERY_REMOVE_DEVICE || minor == IRP_MN_QUERY_STOP_DEVICE ||
        minor == IRP_MN_CANCEL_REMOVE_DEVICE || minor == IRP_MN_CANCEL_STOP_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
    }
    o1bt_skip_stack(irp);
    return IofCallDriver(e->LowerDevice, irp);
}

static NTSTATUS o1bt_dispatch_ioctl(DEVICE_OBJECT *dev, IRP *irp)
{
    uint32_t magic = dev->DeviceExtension ? *(const uint32_t *)dev->DeviceExtension : 0u;
    int is_filter = (magic == O1BT_MAGIC_FILTER);
    O1BT_DEV_EXT *e = NULL;
    if (is_filter) {
        e = (O1BT_DEV_EXT *)dev->DeviceExtension;
    } else if (magic == O1BT_MAGIC_CTRL) {
        e = ((O1BT_CTRL_EXT *)dev->DeviceExtension)->Filter;
    }
    if (!e) {
        irp->IoStatus.Status = STATUS_DEVICE_NOT_READY;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_DEVICE_NOT_READY;
    }

    IO_STACK_LOCATION *sp = irp->Tail.Overlay.CurrentStackLocation;
    ULONG code    = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG in_len  = sp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st   = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    /* ---- Standard Windows BTHX Extensible Transport DDI (binary-verified vs Build 26200.8037 BthMini.SYS) ---- */
    if (code == IOCTL_BTHX_GET_VERSION) {
        O1BT_BTHX_VERSION *ver = (O1BT_BTHX_VERSION *)(irp->UserBuffer ? irp->UserBuffer : irp->AssociatedIrp.SystemBuffer);
        if (!ver || out_len < sizeof(*ver)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            ver->Version = BTHX_DDI_VERSION_1; /* 0x00000001u (bit 0 verified at BthMini 0x14000d3a0!) */
            e->Core.bthx_active = 1u;
            info = sizeof(*ver);
            if (!(e->BthxLogMask & 0x01u)) {
                e->BthxLogMask |= 0x01u;
                o1bt_log_str(e, "bthx_get_ver=0x1\r\n");
                o1bt_log_flush(e);
            }
        }
    } else if (code == IOCTL_BTHX_SET_VERSION) {
        const O1BT_BTHX_VERSION *ver = (const O1BT_BTHX_VERSION *)(sp->Parameters.DeviceIoControl.Type3InputBuffer ?
                                                                   sp->Parameters.DeviceIoControl.Type3InputBuffer :
                                                                   irp->AssociatedIrp.SystemBuffer);
        if (!ver || in_len < sizeof(*ver) || (ver->Version & BTHX_DDI_VERSION_1) == 0u) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            e->Core.bthx_active = 1u;
            info = 0;
            if (!(e->BthxLogMask & 0x02u)) {
                e->BthxLogMask |= 0x02u;
                o1bt_log_str(e, "bthx_set_ver="); o1bt_log_hex(e, ver->Version);
                o1bt_log_str(e, "\r\n");
                o1bt_log_flush(e);
            }
        }
    } else if (code == IOCTL_BTHX_QUERY_CAPABILITIES) {
        O1BT_BTHX_CAPABILITIES *cap = (O1BT_BTHX_CAPABILITIES *)(irp->UserBuffer ? irp->UserBuffer : irp->AssociatedIrp.SystemBuffer);
        if (!cap || out_len < sizeof(*cap)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            o1bt_memzero(cap, sizeof(*cap));
            cap->MaxAclTransferInSize = 1024u;
            cap->ScoSupport           = BTHX_SCO_SUPPORT_HCI_BYPASS; /* MUST be 2 (BthMini 0x14000e218!) */
            cap->MaxScoChannels       = 1u;                          /* MUST be 1 (BthMini 0x14000e224!) */
            cap->IsDeviceIdleCapable  = 0u;
            cap->IsDeviceWakeCapable  = 0u;
            info = sizeof(*cap); /* 16 bytes (BthMini 0x14000e0a0!) */
            if (!(e->BthxLogMask & 0x04u)) {
                e->BthxLogMask |= 0x04u;
                o1bt_log_str(e, "bthx_qcap acl=1024 sco=2 ch=1\r\n");
                o1bt_log_flush(e);
            }
        }
    } else if (code == IOCTL_BTHX_WRITE_HCI) {
        const O1BT_BTHX_HCI_RW_CONTEXT *ctx = (const O1BT_BTHX_HCI_RW_CONTEXT *)(
            sp->Parameters.DeviceIoControl.Type3InputBuffer ?
            sp->Parameters.DeviceIoControl.Type3InputBuffer :
            irp->AssociatedIrp.SystemBuffer);
        uint32_t *out_written = (uint32_t *)(irp->UserBuffer ? irp->UserBuffer : irp->AssociatedIrp.SystemBuffer);
        if (!ctx || in_len < offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Data) ||
            ctx->DataLen == 0u || ctx->DataLen > O1BT_MAX_HCI_PACKET_BYTES ||
            in_len < offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Data) + ctx->DataLen ||
            !out_written || out_len < sizeof(uint32_t)) {
            st = STATUS_INVALID_PARAMETER;
        } else if (!e->Core.uart_ready || __atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE)) {
            st = STATUS_DEVICE_NOT_READY;
        } else {
            /* DISPATCH_LEVEL-safe async enqueue to o1bt_rx_worker! */
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
            if (__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE) || e->PendingWriteCount >= O1BT_PENDING_WRITE_MAX) {
                KeReleaseSpinLock(&e->QueueLock, irql);
                st = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                sp->Control |= 0x01u; /* SL_PENDING_RETURNED */
                __atomic_store_n(&irp->CancelRoutine, o1bt_cancel_write_irp, __ATOMIC_RELEASE);
                if (irp->Cancel && __atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
                    KeReleaseSpinLock(&e->QueueLock, irql);
                    st = STATUS_CANCELLED;
                } else {
                    e->PendingWriteIrps[e->PendingWriteCount++] = irp;
                    KeReleaseSpinLock(&e->QueueLock, irql);
                    (void)KeSetEvent(&e->TxWakeEvent, 0, 0);
                    return STATUS_PENDING;
                }
            }
        }
    } else if (code == IOCTL_BTHX_READ_HCI) {
        const uint32_t *req_type_p = (const uint32_t *)(
            sp->Parameters.DeviceIoControl.Type3InputBuffer ?
            sp->Parameters.DeviceIoControl.Type3InputBuffer :
            irp->AssociatedIrp.SystemBuffer);
        uint32_t req_type = (req_type_p && in_len >= sizeof(uint32_t)) ? *req_type_p : 0u;
        if (req_type != HCI_H4_TYPE_EVT && req_type != HCI_H4_TYPE_ACL) {
            st = STATUS_INVALID_PARAMETER;
        } else if (!irp->UserBuffer || out_len < offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Data) + 4u) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            int is_evt = (req_type == HCI_H4_TYPE_EVT);
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
            O1BT_H4_PACKET *ring = is_evt ? e->RxEvtRing : e->RxAclRing;
            uint32_t *r_head = is_evt ? &e->RxEvtHead : &e->RxAclHead;
            uint32_t *r_cnt  = is_evt ? &e->RxEvtCount : &e->RxAclCount;
            IRP **p_arr      = is_evt ? e->PendingEvtIrps : e->PendingAclIrps;
            uint32_t *p_cnt  = is_evt ? &e->PendingEvtCount : &e->PendingAclCount;

            if (*r_cnt > 0u) {
                O1BT_H4_PACKET pkt = ring[*r_head];
                *r_head = (*r_head + 1u) % O1BT_RX_QUEUE_DEPTH;
                (*r_cnt)--;
                KeReleaseSpinLock(&e->QueueLock, irql);
                ULONG need = (ULONG)(offsetof(O1BT_BTHX_HCI_RW_CONTEXT, Data) + pkt.payload_len);
                if (out_len < need) {
                    st = STATUS_BUFFER_TOO_SMALL;
                } else {
                    O1BT_BTHX_HCI_RW_CONTEXT *ctx = (O1BT_BTHX_HCI_RW_CONTEXT *)irp->UserBuffer;
                    ctx->Type    = pkt.pkt_type;
                    ctx->DataLen = pkt.payload_len;
                    o1bt_memcpy(ctx->Data, pkt.payload, pkt.payload_len);
                    info = need;
                }
            } else if (__atomic_load_n(&e->StopFlag, __ATOMIC_ACQUIRE) || *p_cnt >= O1BT_PENDING_BTHX_MAX) {
                KeReleaseSpinLock(&e->QueueLock, irql);
                st = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                sp->Control |= 0x01u; /* SL_PENDING_RETURNED */
                __atomic_store_n(&irp->CancelRoutine, o1bt_cancel_read_irp, __ATOMIC_RELEASE);
                if (irp->Cancel && __atomic_exchange_n(&irp->CancelRoutine, NULL, __ATOMIC_ACQ_REL) != NULL) {
                    KeReleaseSpinLock(&e->QueueLock, irql);
                    st = STATUS_CANCELLED;
                } else {
                    p_arr[(*p_cnt)++] = irp;
                    KeReleaseSpinLock(&e->QueueLock, irql);
                    return STATUS_PENDING;
                }
            }
        }

    /* ---- Custom \Device\O1Bt Control & HCI Passthrough IOCTLs ---- */
    } else if (code == IOCTL_O1BT_GET_STATUS) {
        if (!irp->AssociatedIrp.SystemBuffer || out_len < sizeof(O1BT_STATUS)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1BT_STATUS *s = (O1BT_STATUS *)irp->AssociatedIrp.SystemBuffer;
            o1bt_memzero(s, sizeof(*s));
            s->abi_version        = 1u;
            s->target_device      = O1BT_TARGET_ID;
            s->state              = e->Core.state;
            s->connv3_powered     = e->Core.connv3.powered;
            s->connv3_shared_wifi = (uint32_t)(e->Core.connv3.shared_already_on || e->Core.connv3.wifi_active_observed);
            s->uart_ready         = e->Core.uart_ready;
            s->uart_baudrate      = e->Core.uart_baud;
            s->uart_hw_flow       = e->Core.uart_hw_flow;
            s->fw_loaded          = e->Core.fw_loaded;
            s->fw_sections_loaded = e->Core.fw_sections_loaded;
            s->bthx_active        = e->Core.bthx_active;
            s->pairable           = e->Core.pairable;
            s->scan_active        = e->Core.scan_active;
            s->discovered_count   = e->Core.devices.count;
            s->tx_packets         = e->Core.tx_packets;
            s->rx_packets         = e->Core.rx_packets;
            s->rx_errors          = e->Core.parser.error_count;
            s->host_wake_level    = e->Gpio1Va ? o1bt_gpio1_read_pin(&e->Core.ops, O1BT_GPIO1_HOST_WAKE_BIT) : 0u;
            s->hci_version        = e->Core.hci_version;
            s->hci_revision       = e->Core.hci_revision;
            s->manufacturer_id    = e->Core.manufacturer_id;
            s->lmp_subversion     = e->Core.lmp_subversion;
            s->bd_addr_valid      = e->Core.bd_addr_valid;
            o1bt_memcpy(s->bd_addr, e->Core.bd_addr, 6u);
            o1bt_memcpy(s->fw_build_date, e->Core.fw_build_date, sizeof(s->fw_build_date));
            o1bt_memcpy(s->detail, e->Core.detail, sizeof(s->detail));
            info = sizeof(*s);
        }
    } else if (code == IOCTL_O1BT_POWER_ON || code == IOCTL_O1BT_LOAD_FW || code == IOCTL_O1BT_COLD_CYCLE) {
        LONGLONG to = -50000000LL;
        if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
            int do_fw   = (code == IOCTL_O1BT_LOAD_FW || code == IOCTL_O1BT_COLD_CYCLE) ? 1 : 0;
            int do_cold = (code == IOCTL_O1BT_COLD_CYCLE) ? 1 : 0;
            int rc = o1bt_do_power_and_fw(e, do_fw, do_cold);
            o1bt_log_str(e, "ioctl_bringup cold="); o1bt_log_hex(e, (uint32_t)do_cold);
            o1bt_log_str(e, " rc="); o1bt_log_hex(e, (uint32_t)rc);
            o1bt_log_str(e, " state="); o1bt_log_hex(e, e->Core.state);
            o1bt_log_str(e, " baud="); o1bt_log_hex(e, e->Core.uart_baud);
            o1bt_log_str(e, " secs="); o1bt_log_hex(e, e->Core.fw_sections_loaded);
            o1bt_log_str(e, " detail="); o1bt_log_str(e, e->Core.detail);
            o1bt_log_str(e, "\r\n");
            o1bt_log_flush(e);
            KeSetEvent(&e->IoLockEvent, 0, 0);
            if (rc != 0) st = STATUS_UNSUCCESSFUL;
        } else {
            st = STATUS_DEVICE_NOT_READY;
        }
    } else if (code == IOCTL_O1BT_POWER_OFF) {
        LONGLONG to = -50000000LL;
        if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
            (void)o1bt_connv3_power_off(&e->Core.ops, &e->Core.connv3);
            e->Core.fw_loaded = 0u;
            e->Core.state = O1BT_STATE_OFF;
            o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "powered_off");
            KeSetEvent(&e->IoLockEvent, 0, 0);
        } else {
            st = STATUS_DEVICE_NOT_READY;
        }
    } else if (code == IOCTL_O1BT_HCI_XFER) {
        if (!irp->AssociatedIrp.SystemBuffer || in_len < sizeof(O1BT_HCI_XFER_REQ) || out_len < sizeof(O1BT_HCI_XFER_RESP)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else if (!e->Core.uart_ready) {
            st = STATUS_DEVICE_NOT_READY;
        } else {
            O1BT_HCI_XFER_REQ req;
            o1bt_memcpy(&req, irp->AssociatedIrp.SystemBuffer, sizeof(req));
            O1BT_HCI_XFER_RESP *resp = (O1BT_HCI_XFER_RESP *)irp->AssociatedIrp.SystemBuffer;
            o1bt_memzero(resp, sizeof(*resp));
            if (req.tx_len == 0u || req.tx_len > sizeof(req.tx_data)) {
                st = STATUS_INVALID_PARAMETER;
            } else {
                LONGLONG to = -50000000LL;
                if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
                    uint8_t pt = req.pkt_type ? req.pkt_type : HCI_H4_TYPE_CMD;
                    int rc = o1bt_uart3_write_bytes(&e->Core.ops, &pt, 1u);
                    if (rc == 0) rc = o1bt_uart3_write_bytes(&e->Core.ops, req.tx_data, req.tx_len);
                    if (rc == 0) {
                        e->Core.tx_packets++;
                        O1BT_H4_PACKET pkt;
                        uint16_t op = (pt == HCI_H4_TYPE_CMD && req.tx_len >= 2u) ? o1bt_le16(req.tx_data) : 0u;
                        rc = o1bt_core_wait_pkt(&e->Core, req.expect_evt, op,
                                                req.timeout_ms ? req.timeout_ms : 1000u, &pkt);
                        if (rc == 0) {
                            resp->status   = 0u;
                            resp->pkt_type = pkt.pkt_type;
                            resp->evt_code = (pkt.payload_len > 0u) ? pkt.payload[0] : 0u;
                            resp->rx_len   = (pkt.payload_len <= sizeof(resp->rx_data)) ? pkt.payload_len : (uint16_t)sizeof(resp->rx_data);
                            o1bt_memcpy(resp->rx_data, pkt.payload, resp->rx_len);
                        } else {
                            resp->status = (uint32_t)rc;
                        }
                    } else {
                        resp->status = (uint32_t)rc;
                    }
                    KeSetEvent(&e->IoLockEvent, 0, 0);
                    info = sizeof(*resp);
                } else {
                    st = STATUS_DEVICE_NOT_READY;
                }
            }
        }
    } else if (code == IOCTL_O1BT_START_SCAN) {
        if (!irp->AssociatedIrp.SystemBuffer || in_len < sizeof(O1BT_SCAN_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else if (!e->Core.uart_ready) {
            st = STATUS_DEVICE_NOT_READY;
        } else {
            O1BT_SCAN_REQ req;
            o1bt_memcpy(&req, irp->AssociatedIrp.SystemBuffer, sizeof(req));
            LONGLONG to = -50000000LL;
            if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
                int rc = o1bt_core_start_scan(&e->Core, &req);
                KeSetEvent(&e->IoLockEvent, 0, 0);
                if (rc != 0) st = STATUS_UNSUCCESSFUL;
            } else {
                st = STATUS_DEVICE_NOT_READY;
            }
        }
    } else if (code == IOCTL_O1BT_STOP_SCAN) {
        LONGLONG to = -50000000LL;
        if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
            (void)o1bt_core_stop_scan(&e->Core);
            KeSetEvent(&e->IoLockEvent, 0, 0);
        }
    } else if (code == IOCTL_O1BT_GET_DEVICES) {
        if (!irp->AssociatedIrp.SystemBuffer || out_len < sizeof(O1BT_DEVICE_LIST)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            LONGLONG to = -30000000LL;
            if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
                o1bt_memcpy(irp->AssociatedIrp.SystemBuffer, &e->Core.devices, sizeof(O1BT_DEVICE_LIST));
                KeSetEvent(&e->IoLockEvent, 0, 0);
                info = sizeof(O1BT_DEVICE_LIST);
            } else {
                st = STATUS_DEVICE_NOT_READY;
            }
        }
    } else if (code == IOCTL_O1BT_SET_PAIRABLE) {
        if (!irp->AssociatedIrp.SystemBuffer || in_len < sizeof(O1BT_PAIRABLE_REQ)) {
            st = STATUS_INVALID_PARAMETER;
        } else if (!e->Core.uart_ready) {
            st = STATUS_DEVICE_NOT_READY;
        } else {
            const O1BT_PAIRABLE_REQ *req = (const O1BT_PAIRABLE_REQ *)irp->AssociatedIrp.SystemBuffer;
            LONGLONG to = -50000000LL;
            if (NT_SUCCESS(KeWaitForSingleObject(&e->IoLockEvent, 0, 0, 0, &to))) {
                int rc = o1bt_core_set_pairable(&e->Core, req->enable ? 1 : 0);
                KeSetEvent(&e->IoLockEvent, 0, 0);
                if (rc != 0) st = STATUS_UNSUCCESSFUL;
            } else {
                st = STATUS_DEVICE_NOT_READY;
            }
        }
    } else if (code == IOCTL_O1BT_POLL_EVENT) {
        if (!irp->AssociatedIrp.SystemBuffer || out_len < sizeof(O1BT_HCI_XFER_RESP)) {
            st = STATUS_BUFFER_TOO_SMALL;
        } else {
            O1BT_HCI_XFER_RESP *resp = (O1BT_HCI_XFER_RESP *)irp->AssociatedIrp.SystemBuffer;
            o1bt_memzero(resp, sizeof(*resp));
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&e->QueueLock);
            if (e->RxEvtCount > 0u) {
                O1BT_H4_PACKET pkt = e->RxEvtRing[e->RxEvtHead];
                e->RxEvtHead = (e->RxEvtHead + 1u) % O1BT_RX_QUEUE_DEPTH;
                e->RxEvtCount--;
                KeReleaseSpinLock(&e->QueueLock, irql);
                resp->status   = 0u;
                resp->pkt_type = pkt.pkt_type;
                resp->evt_code = (pkt.payload_len > 0u) ? pkt.payload[0] : 0u;
                resp->rx_len   = (pkt.payload_len <= sizeof(resp->rx_data)) ? pkt.payload_len : (uint16_t)sizeof(resp->rx_data);
                o1bt_memcpy(resp->rx_data, pkt.payload, resp->rx_len);
                info = sizeof(*resp);
            } else {
                KeReleaseSpinLock(&e->QueueLock, irql);
                resp->status = 1u; /* empty */
                info = sizeof(*resp);
            }
        }
    } else if (is_filter) {
        /* LowerFilter MUST forward any unknown IOCTL (e.g. IOCTL_ACPI_*) to LowerDevice! */
        o1bt_skip_stack(irp);
        return IofCallDriver(e->LowerDevice, irp);
    } else {
        st = STATUS_INVALID_DEVICE_REQUEST;
    }

    irp->IoStatus.Status      = st;
    irp->IoStatus.Information = info;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}

static const O1BT_HW_OPS g_o1bt_kernel_hw_ops = {
    NULL,
    o1bt_hw_rd32,
    o1bt_hw_wr32,
    o1bt_hw_spmi_xfer,
    o1bt_hw_lock_shared,
    o1bt_hw_unlock_shared,
    o1bt_hw_delay_us,
    o1bt_hw_delay_ms,
};

static NTSTATUS o1bt_add_device(DRIVER_OBJECT *drv, DEVICE_OBJECT *pdo)
{
    /* 1. Create UNNAMED PnP LowerFilter DO so BthMini.SYS attaches cleanly above us */
    DEVICE_OBJECT *fdo = NULL;
    NTSTATUS st = IoCreateDevice(drv, (ULONG)sizeof(O1BT_DEV_EXT), NULL,
                                 FILE_DEVICE_BLUETOOTH, 0u, 0, &fdo);
    if (!NT_SUCCESS(st)) return st;

    O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)fdo->DeviceExtension;
    o1bt_memzero(e, sizeof(*e));
    e->Magic = O1BT_MAGIC_FILTER;
    e->Fdo   = fdo;
    KeInitializeSpinLock(&e->QueueLock);
    KeInitializeEvent(&e->IoLockEvent, 1 /* SynchronizationEvent */, 1 /* Signaled */);
    KeInitializeEvent(&e->TxWakeEvent, 1 /* SynchronizationEvent */, 0 /* Nonsignaled */);

    /* Mandatory shared sync event matching o1wifi.sys & o1touch.sys */
    UNICODE_STRING ev_name;
    RtlInitUnicodeString(&ev_name, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    e->SharedSyncEvent = IoCreateSynchronizationEvent(&ev_name, &e->SharedSyncHandle);

    e->Core.ops     = g_o1bt_kernel_hw_ops;
    e->Core.ops.ctx = e;
    o1bt_strcpy_n(e->Core.detail, sizeof(e->Core.detail), "added");

    e->LowerDevice = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!e->LowerDevice) {
        if (e->SharedSyncHandle) ZwClose(e->SharedSyncHandle);
        IoDeleteDevice(fdo);
        return STATUS_UNSUCCESSFUL;
    }

    fdo->Flags |= (e->LowerDevice->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE));
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;

    /* 2. Create standalone Control DO (\Device\O1Bt + \DosDevices\O1Bt) for o1btctl.exe diagnostics */
    UNICODE_STRING dev_name, sym_name;
    RtlInitUnicodeString(&dev_name, O1BT_NT_DEVICE_NAME_W);
    RtlInitUnicodeString(&sym_name, O1BT_DOS_SYMLINK_NAME_W);
    DEVICE_OBJECT *ctrl = NULL;
    if (NT_SUCCESS(IoCreateDevice(drv, (ULONG)sizeof(O1BT_CTRL_EXT), &dev_name,
                                  FILE_DEVICE_BLUETOOTH, 0u, 0, &ctrl))) {
        O1BT_CTRL_EXT *ce = (O1BT_CTRL_EXT *)ctrl->DeviceExtension;
        o1bt_memzero(ce, sizeof(*ce));
        ce->Magic  = O1BT_MAGIC_CTRL;
        ce->Filter = e;
        ctrl->Flags |= DO_BUFFERED_IO;
        ctrl->Flags &= ~DO_DEVICE_INITIALIZING;
        e->CtrlDev = ctrl;
        if (NT_SUCCESS(IoCreateSymbolicLink(&sym_name, &dev_name))) {
            e->SymlinkCreated = 1;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS o1bt_pass_through(DEVICE_OBJECT *dev, IRP *irp)
{
    uint32_t magic = dev->DeviceExtension ? *(const uint32_t *)dev->DeviceExtension : 0u;
    if (magic == O1BT_MAGIC_FILTER) {
        O1BT_DEV_EXT *e = (O1BT_DEV_EXT *)dev->DeviceExtension;
        o1bt_skip_stack(irp);
        return IofCallDriver(e->LowerDevice, irp);
    }
    irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static void o1bt_driver_unload(DRIVER_OBJECT *drv)
{
    (void)drv;
}

NTSTATUS DriverEntry(DRIVER_OBJECT *DriverObject, PUNICODE_STRING RegistryPath)
{
    (void)RegistryPath;
    for (unsigned i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = o1bt_pass_through;
    }
    DriverObject->MajorFunction[IRP_MJ_CREATE]                  = o1bt_dispatch_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]                   = o1bt_dispatch_create_close;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP]                 = o1bt_dispatch_create_close;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL]          = o1bt_dispatch_ioctl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = o1bt_dispatch_ioctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = o1bt_dispatch_pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = o1bt_dispatch_power;
    DriverObject->DriverExtension->AddDevice                    = o1bt_add_device;
    DriverObject->DriverUnload                                  = o1bt_driver_unload;
    return STATUS_SUCCESS;
}

#endif /* !O1BT_HOST_TEST */
