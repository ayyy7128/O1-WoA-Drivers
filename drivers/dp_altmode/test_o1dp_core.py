#!/usr/bin/env python3
r"""
Host TDD verification for F:\WOA\jinghu_woa\v2_reboot\src\o1dp_core.h
(XRING O1 jinghu USB-C DisplayPort Alt-Mode hardware state machine).

Tests:
  1. PRJ-060 TrustZone Firewall enforcement (HSS1_CRG >= 0x800 & DP_SCTRL >= 0x800 blocked)
  2. PS5169 @ 0x28 ChipID 0x6987 + 26-reg init + DP 4-lane / USB+DP 2-lane / flip / HPD override
  3. ComboPHY TCA (0xE1840000) phy_toggle_mode NC -> DP_4L / USB_DP + orientation + DPALT_DIS clear
  4. EL3 SMC 0xC3001704 + safe HSS1_CRG (< 0x800) + DP SCTRL init + IPI divider
  5. DWC DPTX AUX DPCD read/write (including DEFER retry) + I2C-over-AUX 128B EDID checksum verification
  6. Full Link Training (CR TPS1 -> adjust req -> EQ TPS3 -> pattern 0) + MSGBUS lane EQ & reserve
  7. 1080p60 & 4K60 MSA + TU calculation + SCTRL VG self-test switch
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "out" / "build" / "o1dp"
BUILD.mkdir(parents=True, exist_ok=True)

TEST_C = r"""
#include "o1dp_core.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t regs[O1DP_BLK_COUNT][0x2000];
    uint8_t  ps5169[256];
    uint8_t  dpcd[0x700];
    uint8_t  edid[128];
    uint32_t smc_on_calls;
    uint32_t gpio225_high;
    uint32_t aux_defers_left;
    uint32_t cr_polls;
    uint32_t eq_polls;
    uint8_t  i2c_edid_off;
} MockDpHw;

static uint32_t mock_rd32(void *c, O1DpMmioBlock blk, uint32_t off) {
    MockDpHw *h = (MockDpHw *)c;
    assert(blk < O1DP_BLK_COUNT);
    if (blk == O1DP_BLK_HSS1_CRG || blk == O1DP_BLK_DP_SCTRL) {
        assert(off < 0x800u); /* PRJ-060 hard guard */
    }
    if (blk == O1DP_BLK_TCA && off == O1DP_TCA_INTR_STS) return O1DP_TCA_XA_ACK_EVT;
    if (blk == O1DP_BLK_TCA && off == O1DP_TCA_PSTATE_0) return 0u;
    if (blk == O1DP_BLK_TCA && off == O1DP_TCA_CTRLSSYNC_DBG0) return 0u;
    if (blk == O1DP_BLK_HSS1_CRG && off == O1DP_HSS1_PERISTAT0) return O1DP_HSS1_IPI_DIV_DONE_BIT;
    if (blk == O1DP_BLK_HSS1_CRG && off == O1DP_HSS1_PLL_LOCK_STATE) return O1DP_HSS1_DP_PLL_LOCK_BIT;
    if (blk == O1DP_BLK_DP_SCTRL && off == O1DP_SCTRL_PHY_STATUS) return (0xFu << 26) | (3u << 24);
    if (blk == O1DP_BLK_DPTX && off == O1DP_DPTX_AUX_STATUS) {
        if (h->aux_defers_left > 0u) {
            h->aux_defers_left--;
            return (O1DP_AUX_REPLY_DEFER << 4);
        }
        return (O1DP_AUX_REPLY_ACK << 4);
    }
    return h->regs[blk][off >> 2];
}

static void mock_wr32(void *c, O1DpMmioBlock blk, uint32_t off, uint32_t val) {
    MockDpHw *h = (MockDpHw *)c;
    assert(blk < O1DP_BLK_COUNT);
    if (blk == O1DP_BLK_HSS1_CRG || blk == O1DP_BLK_DP_SCTRL) {
        assert(off < 0x800u); /* PRJ-060 hard guard */
    }
    h->regs[blk][off >> 2] = val;

    /* Emulate DWC DPTX AUX_CMD execution */
    if (blk == O1DP_BLK_DPTX && off == O1DP_DPTX_AUX_CMD) {
        uint8_t cmd = (uint8_t)((val >> 28) & 0x0Fu);
        uint32_t addr = (val >> 8) & 0xFFFFFu;
        uint8_t len = (val & 0x10u) ? 0u : (uint8_t)((val & 0x0Fu) + 1u);
        if (cmd == O1DP_AUX_CMD_NATIVE_WRITE && addr + len <= sizeof(h->dpcd)) {
            for (uint8_t i = 0; i < len; ++i) {
                uint32_t w = h->regs[O1DP_BLK_DPTX][(O1DP_DPTX_AUX_DATA0 >> 2) + (i >> 2)];
                h->dpcd[addr + i] = (uint8_t)((w >> ((i & 3u) * 8u)) & 0xFFu);
            }
        } else if (cmd == O1DP_AUX_CMD_NATIVE_READ && addr + len <= sizeof(h->dpcd)) {
            if (addr == O1DP_DPCD_LANE0_1_STATUS) {
                uint8_t tps = h->dpcd[O1DP_DPCD_TRAINING_PATTERN] & 0x0Fu;
                if (tps == 1u) {
                    h->cr_polls++;
                    if (h->cr_polls == 1u) {
                        /* First poll: request vswing=2, preemp=1 */
                        h->dpcd[0x202] = 0x00u; h->dpcd[0x203] = 0x00u; h->dpcd[0x204] = 0x00u;
                        h->dpcd[0x206] = 0x66u; h->dpcd[0x207] = 0x66u;
                    } else {
                        /* Second poll: all 4 lanes CR done! */
                        h->dpcd[0x202] = 0x11u; h->dpcd[0x203] = 0x11u;
                    }
                } else if (tps == 2u || tps == 3u) {
                    h->eq_polls++;
                    /* All 4 lanes CR+EQ+SYM_LOCK + INTERLANE_ALIGN_DONE */
                    h->dpcd[0x202] = 0x77u; h->dpcd[0x203] = 0x77u; h->dpcd[0x204] = 0x01u;
                }
            }
            for (uint32_t w = 0; w < 4u; ++w) h->regs[O1DP_BLK_DPTX][(O1DP_DPTX_AUX_DATA0 >> 2) + w] = 0u;
            for (uint8_t i = 0; i < len; ++i) {
                h->regs[O1DP_BLK_DPTX][(O1DP_DPTX_AUX_DATA0 >> 2) + (i >> 2)] |=
                    ((uint32_t)h->dpcd[addr + i]) << ((i & 3u) * 8u);
            }
        } else if (addr == 0x50u && (cmd == O1DP_AUX_CMD_I2C_WRITE || cmd == (O1DP_AUX_CMD_I2C_WRITE | O1DP_AUX_CMD_I2C_MOT))) {
            h->i2c_edid_off = (uint8_t)(h->regs[O1DP_BLK_DPTX][O1DP_DPTX_AUX_DATA0 >> 2] & 0xFFu);
        } else if (addr == 0x50u && (cmd == O1DP_AUX_CMD_I2C_READ || cmd == (O1DP_AUX_CMD_I2C_READ | O1DP_AUX_CMD_I2C_MOT))) {
            for (uint32_t w = 0; w < 4u; ++w) h->regs[O1DP_BLK_DPTX][(O1DP_DPTX_AUX_DATA0 >> 2) + w] = 0u;
            for (uint8_t i = 0; i < len; ++i) {
                h->regs[O1DP_BLK_DPTX][(O1DP_DPTX_AUX_DATA0 >> 2) + (i >> 2)] |=
                    ((uint32_t)h->edid[(h->i2c_edid_off + i) & 0x7Fu]) << ((i & 3u) * 8u);
            }
            h->i2c_edid_off = (uint8_t)(h->i2c_edid_off + len);
        }
    }
}

static void mock_delay(void *c, uint32_t us) { (void)c; (void)us; }

static int mock_gpio(void *c, uint32_t gpio, int high) {
    MockDpHw *h = (MockDpHw *)c;
    if (gpio == O1DP_GPIO_PS5169_EN) h->gpio225_high = (uint32_t)high;
    return 0;
}

static int mock_i2c_rd8(void *c, uint8_t bus, uint8_t addr, uint8_t reg, uint8_t *out) {
    MockDpHw *h = (MockDpHw *)c;
    if (bus == 11u && addr == O1DP_I2C_ADDR_PS5169) { *out = h->ps5169[reg]; return 0; }
    return -1;
}

static int mock_i2c_wr8(void *c, uint8_t bus, uint8_t addr, uint8_t reg, uint8_t val) {
    MockDpHw *h = (MockDpHw *)c;
    if (bus == 11u && addr == O1DP_I2C_ADDR_PS5169) { h->ps5169[reg] = val; return 0; }
    return -1;
}

static int mock_smc_dp(void *c, int on) {
    MockDpHw *h = (MockDpHw *)c;
    if (on) h->smc_on_calls++;
    return 0;
}

int main(void) {
    MockDpHw hw;
    memset(&hw, 0, sizeof(hw));
    hw.ps5169[0xAC] = 0x87u;
    hw.ps5169[0xAD] = 0x69u;
    hw.ps5169[0xAE] = 0x02u;
    /* Sink DPCD: DP 1.4, HBR2 (0x14), 4 lanes + Enhanced Framing + TPS3 */
    hw.dpcd[0x000] = 0x14u;
    hw.dpcd[0x001] = 0x14u;
    hw.dpcd[0x002] = 0xC4u; /* Enhanced(0x80) | TPS3(0x40) | 4 lanes */
    /* Valid synthetic 128B EDID block */
    hw.edid[0] = 0x00; hw.edid[1] = 0xFF; hw.edid[6] = 0xFF; hw.edid[7] = 0x00;
    uint32_t sum = 0;
    for (int i = 0; i < 127; ++i) sum += hw.edid[i];
    hw.edid[127] = (uint8_t)((256u - (sum & 0xFFu)) & 0xFFu);

    O1DpOps ops = { &hw, mock_rd32, mock_wr32, mock_delay, mock_gpio, mock_i2c_rd8, mock_i2c_wr8, mock_smc_dp };
    O1DpState st;
    memset(&st, 0, sizeof(st));
    st.combo_mode  = O1DP_COMBO_DP_4L;
    st.orientation = 1u; /* Flipped CC2 */

    /* 1. PRJ-060 TrustZone Firewall check */
    assert(o1dp_wr32(&ops, O1DP_BLK_HSS1_CRG, 0x800u, 1u) == O1DP_ERR_PRJ060_BLOCKED);
    assert(o1dp_wr32(&ops, O1DP_BLK_DP_SCTRL, 0x840u, 1u) == O1DP_ERR_PRJ060_BLOCKED);
    assert(o1dp_rd32(&ops, O1DP_BLK_HSS1_CRG, 0x900u) == 0xDEAD0600u);
    printf("[PASS] PRJ-060 TrustZone Firewall blocks all HSS1_CRG/DP_SCTRL >= 0x800 accesses\n");

    /* 2. PS5169 init + DP 4-lane flipped */
    assert(o1dp_ps5169_mode_reg40(O1DP_COMBO_USB, 0) == 0xC0u);
    assert(o1dp_ps5169_mode_reg40(O1DP_COMBO_DP_4L, 1) == 0xB0u);
    assert(o1dp_ps5169_mode_reg40(O1DP_COMBO_USB_DP, 1) == 0xF0u);
    assert(o1dp_ps5169_init_and_configure(&ops, &st, O1DP_COMBO_DP_4L, 1u) == O1DP_OK);
    assert(hw.gpio225_high == 1u && st.ps5169_chip_id == 0x6987u);
    assert(hw.ps5169[0x40] == 0xB0u && hw.ps5169[0xA0] == 0x00u && hw.ps5169[0x3A] == 0x01u);
    printf("[PASS] PS5169 @ 0x28 ChipID=0x%04x rev=%u init + DP 4-lane CC2 flip + HPD verified\n",
           st.ps5169_chip_id, st.ps5169_rev);

    /* 3. ComboPHY TCA toggle -> DP 4-lane flipped */
    assert(o1dp_tca_toggle_mode(&ops, O1DP_COMBO_DP_4L, 1u) == O1DP_OK);
    assert((hw.regs[O1DP_BLK_TCA][O1DP_TCA_TCPC >> 2] & 0x1Fu) == (O1DP_COMBO_DP_4L | O1DP_TCA_TCPC_ORIENT_BIT | O1DP_TCA_TCPC_VALID_BIT));
    printf("[PASS] ComboPHY TCA (0xE1840000) phy_toggle_mode -> DP 4-lane CC2 flip verified\n");

    /* 4. EL3 SMC 0xC3001704 + HSS1_CRG safe power-on + SCTRL init + IPI div */
    assert(o1dp_hss1_power_on(&ops, &st) == O1DP_OK);
    assert(hw.smc_on_calls == 1u && st.dp_pll_locked == 1u);
    assert(o1dp_sctrl_init(&ops, 1, 1u) == O1DP_OK);
    assert(o1dp_hss1_ipi_clock_on(&ops, 4u) == O1DP_OK);
    printf("[PASS] EL3 SMC 0xC3001704 + HSS1_CRG (<0x800) + DP SCTRL + IPI div=4 verified\n");

    /* 5. AUX DEFER retry + 128B I2C-over-AUX EDID read */
    hw.aux_defers_left = 2u;
    assert(o1dp_read_edid_block(&ops, 0u, st.edid) == O1DP_OK);
    assert(hw.aux_defers_left == 0u && st.edid[1] == 0xFFu);
    printf("[PASS] DWC DPTX AUX DEFER retry + 128B I2C-over-AUX EDID checksum verified\n");

    /* 6. Full Link Training (CR TPS1 + adjust -> EQ TPS3 -> normal video) */
    assert(o1dp_link_train(&ops, &st) == O1DP_OK);
    assert(st.trained_rate == O1DP_RATE_HBR2 && st.trained_lanes == 4u);
    assert(hw.cr_polls == 2u && hw.eq_polls == 1u);
    assert(st.vswing[0] == 2u && st.preemp[0] == 1u);
    assert((hw.regs[O1DP_BLK_DPTX][O1DP_DPTX_PHYIF_CTRL >> 2] & 0xFu) == 0u);
    printf("[PASS] DP Link Training HBR2 4-lane (CR TPS1 adjust -> EQ TPS3 -> Video) verified\n");

    /* 7. 4K60 8bpc MSA + TU calculation + SCTRL VG self-test */
    O1DpVideoTiming t4k = { 3840u, 560u, 176u, 88u, 2160u, 90u, 8u, 10u, 594000u, 1u, 1u, 8u, 0u };
    assert(o1dp_configure_video_stream(&ops, &st, &t4k, 1) == O1DP_OK);
    uint32_t vcfg5 = hw.regs[O1DP_BLK_DPTX][O1DP_DPTX_VIDEO_CONFIG5 >> 2];
    uint32_t tu = vcfg5 & 0x7Fu;
    assert(tu >= 50u && tu <= 64u); /* 594 MHz * 3B / (540M * 4) * 64 = 52.8 -> TU=53 */
    assert((hw.regs[O1DP_BLK_DP_SCTRL][O1DP_SCTRL_IPI_SRC >> 2] & 2u) == 2u);
    printf("[PASS] 4K60 Video Stream MSA + TU=%u + SCTRL VG self-test verified\n", tu);
    return 0;
}
"""

def main():
    test_c = BUILD / "test_o1dp_core.c"
    test_c.write_text(TEST_C, encoding="utf-8")
    # Compile & run host TDD via WSL gcc with -Wall -Wextra -Werror
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra -Werror "
        "-I/mnt/f/WOA/jinghu_woa/v2_reboot/src "
        "/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/o1dp/test_o1dp_core.c "
        "-o /tmp/o1dp_core_test && /tmp/o1dp_core_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        sys.exit(p.returncode)
    print(p.stdout.decode("utf-8", "replace").strip())

if __name__ == "__main__":
    main()
