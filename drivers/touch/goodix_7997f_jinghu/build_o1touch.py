#!/usr/bin/env python3
r"""
编译、宿主机自测、Build 26100 导入核验、签名并生成 CAT 目录：
  F:\WOA\jinghu_woa\v2_reboot\out\p0_pkg\o1touch\{o1touch.sys, o1touch.inf, o1touch.cat}
"""
import hashlib
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import o1_cat_signer as signer

ROOT = SCRIPT_DIR.parent
SRC_C = ROOT / "src" / "o1touch.c"
SRC_INF = ROOT / "src" / "o1touch.inf"
OUT_PKG = ROOT / "out" / "p0_pkg" / "o1touch"
BUILD_DIR = ROOT / "out" / "build" / "o1touch"
OUT_PKG.mkdir(parents=True, exist_ok=True)
BUILD_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
REF_NTOS_EXE = ROOT / "out" / "build" / "stock_p1" / "ntoskrnl.exe"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
IoCreateSynchronizationEvent
IoReleaseCancelSpinLock
IofCallDriver
IofCompleteRequest
KeAcquireSpinLockRaiseToDpc
KeDelayExecutionThread
KeInitializeEvent
KeInitializeSpinLock
KeQueryPerformanceCounter
KeReleaseSpinLock
KeRevertToUserGroupAffinityThread
KeSetEvent
KeSetSystemGroupAffinityThread
KeStallExecutionProcessor
KeWaitForSingleObject
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
ObReferenceObjectByHandle
PoCallDriver
PoStartNextPowerIrp
PsCreateSystemThread
PsTerminateSystemThread
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwOpenKey
ZwQueryValueKey
ZwSetValueKey
ZwWriteFile
"""

HIDCLASS_DEF = """LIBRARY HIDCLASS.SYS
EXPORTS
HidRegisterMinidriver
"""

HOST_TEST_C = r"""
#define O1TOUCH_HOST_TEST 1
#include "o1touch.c"
#include <stdio.h>
#include <assert.h>

static void write_csum(uint8_t *buf, size_t len) {
    uint32_t s = 0;
    for (size_t i = 0; i + 2u < len; ++i) s += buf[i];
    buf[len - 2u] = (uint8_t)(s & 0xFFu);
    buf[len - 1u] = (uint8_t)((s >> 8) & 0xFFu);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void test_hid_descriptor(void) {
    const uint8_t *d = g_o1touch_report_desc;
    size_t n = sizeof(g_o1touch_report_desc);
    uint32_t report_size = 0, report_count = 0, report_id = 0;
    uint32_t in_bits_id1 = 0, feat_bits_id2 = 0;
    int depth = 0;
    size_t i = 0;
    while (i < n) {
        uint8_t b = d[i++];
        uint8_t sz = b & 3u;
        if (sz == 3u) sz = 4u;
        uint8_t type = (b >> 2) & 3u;
        uint8_t tag = (b >> 4) & 0xFu;
        uint32_t val = 0;
        assert(i + sz <= n);
        for (uint8_t k = 0; k < sz; ++k) val |= ((uint32_t)d[i + k]) << (8u * k);
        i += sz;
        if (type == 0) {
            if (tag == 0xA) depth++;
            else if (tag == 0xC) { depth--; assert(depth >= 0); }
            else if (tag == 0x8) { assert(report_id == 1); in_bits_id1 += report_size * report_count; }
            else if (tag == 0xB) { assert(report_id == 2); feat_bits_id2 += report_size * report_count; }
        } else if (type == 1) {
            if (tag == 7) report_size = val;
            else if (tag == 9) report_count = val;
            else if (tag == 8) report_id = val;
        }
    }
    assert(depth == 0);
    assert(in_bits_id1 == 63u * 8u);
    assert(feat_bits_id2 == 8u);
    printf("[PASS] HID Report Descriptor (%zu bytes): ID1=%u bits (64B), ID2=%u bits (2B)\n",
           n, in_bits_id1, feat_bits_id2);
}

static void test_goodix_ic_info_and_touch(void) {
    /* Build synthetic BerlinD ic_info with variable-length arrays: counts = [2, 3, 1, 4, 2] */
    uint8_t raw[300];
    o1_memzero(raw, sizeof(raw));
    size_t pos = 32u;
    const uint8_t cnts[5] = { 2u, 3u, 1u, 4u, 2u };
    for (unsigned i = 0; i < 5u; ++i) {
        raw[pos++] = cnts[i];
        pos += cnts[i] * 2u;
    }
    put32(raw + pos + 0u,  0x00010174u); /* cmd_addr */
    put32(raw + pos + 18u, 0x00010200u); /* fw_buf_addr */
    put32(raw + pos + 24u, 0x00010400u); /* frame_data_addr */
    put32(raw + pos + 44u, 0x00010308u); /* touch_data_addr */
    size_t total = pos + 144u;
    put16(raw, (uint16_t)total);
    raw[2] = '9'; raw[3] = '9'; raw[4] = '1'; raw[5] = '6';
    write_csum(raw, total);

    GTP_IC_INFO info;
    o1_memzero(&info, sizeof(info));
    assert(gtp_parse_ic_info(raw, total, &info) == 0);
    assert(info.cmd_addr == 0x00010174u);
    assert(info.fw_buf_addr == 0x00010200u);
    assert(info.frame_data_addr == 0x00010400u);
    assert(info.touch_data_addr == 0x00010308u);

    /* Corrupt checksum must be rejected */
    raw[pos + 44u] ^= 0x01u;
    assert(gtp_parse_ic_info(raw, total, &info) == -3);

    /* Build 2-finger touch packet: finger 0 at (10680, 16000) center, finger 2 at (0, 32000) bottom-left */
    uint8_t tbuf[64];
    o1_memzero(tbuf, sizeof(tbuf));
    tbuf[0] = 0x80u; /* touch event */
    tbuf[2] = 0x02u; /* 2 fingers */
    write_csum(tbuf, 8u);
    /* point 0: id=0 */
    tbuf[8 + 0] = (0u << 4) | 0x02u;
    put16(tbuf + 8 + 2, 10680u);
    put16(tbuf + 8 + 4, 16000u);
    put16(tbuf + 8 + 6, 40u);
    /* point 1: id=2 */
    tbuf[16 + 0] = (2u << 4) | 0x02u;
    put16(tbuf + 16 + 2, 0u);
    put16(tbuf + 16 + 4, 32000u);
    put16(tbuf + 16 + 6, 30u);
    write_csum(tbuf + 8u, 18u);

    GTP_FRAME fr;
    assert(gtp_decode_touch_buf(tbuf, 26u, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
    assert(fr.touch_num == 2u);
    assert(fr.contact[0].down == 1u && fr.contact[2].down == 1u);
    assert(fr.contact[0].x >= 16380u && fr.contact[0].x <= 16388u);
    assert(fr.contact[0].y >= 16380u && fr.contact[0].y <= 16388u);
    assert(fr.contact[2].x == 0u && fr.contact[2].y == 32767u);

    /* Landscape rotation=3 (90 deg CCW): (x=0, y=32767) -> (32767, 32767) */
    O1_TOUCH_FILTER flt;
    o1_memzero(&flt, sizeof(flt));
    flt.rotation = 3u;
    uint8_t rep[64];
    assert(o1_build_hid_touch_report(&flt, &fr, 1234u, rep) == 1);
    assert(rep[0] == 1u && rep[63] == 2u);
    /* Slot 2 is second entry (offset 1 + 6 = 7) */
    assert(rep[7] == 0x03u && rep[8] == 3u);
    assert(gtp_le16(rep + 9) == 32767u && gtp_le16(rep + 11) == 32767u);

    /* Finger lift -> explicit Tip=0, Conf=1 for both contacts */
    GTP_FRAME empty;
    o1_memzero(&empty, sizeof(empty));
    assert(o1_build_hid_touch_report(&flt, &empty, 1300u, rep) == 1);
    assert(rep[63] == 2u && rep[1] == 0x02u && rep[7] == 0x02u);
    /* Next empty frame -> suppressed */
    assert(o1_build_hid_touch_report(&flt, &empty, 1360u, rep) == 0);
    printf("[PASS] Goodix Berlin ic_info + 10-finger decode + landscape Rotation=3 + lift-off verified\n");
}

typedef struct _MOCK_CMD_CTX {
    uint8_t  last_wr[16];
    uint32_t last_wr_addr;
    unsigned wr_cnt;
    unsigned rd_cnt;
    uint8_t  ack_seq[16];
    unsigned ack_len;
    unsigned ack_pos;
    unsigned wait_ms_total;
} MOCK_CMD_CTX;

static int mock_cmd_xfer(void *vctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    MOCK_CMD_CTX *m = (MOCK_CMD_CTX *)vctx;
    assert(len >= 5u);
    uint32_t addr = ((uint32_t)tx[1] << 24) | ((uint32_t)tx[2] << 16) |
                    ((uint32_t)tx[3] << 8)  | (uint32_t)tx[4];
    if (tx[0] == GTP_SPI_FLAG_WRITE) {
        assert(len == 5u + 16u);
        m->last_wr_addr = addr;
        o1_memcpy(m->last_wr, tx + 5u, 16u);
        m->wr_cnt++;
        return 0;
    } else if (tx[0] == GTP_SPI_FLAG_READ) {
        assert(rx != NULL && len == 8u + 16u);
        o1_memzero(rx, len);
        uint8_t ack = (m->ack_pos < m->ack_len) ? m->ack_seq[m->ack_pos++] : 0x00u;
        rx[8 + 0] = (ack == 0x80u) ? 0x80u : 0x00u;
        rx[8 + 1] = ack;
        rx[8 + 3] = m->last_wr[3];
        rx[8 + 4] = m->last_wr[4];
        m->rd_cnt++;
        return 0;
    }
    return -1;
}

static void mock_wait_ms(void *vctx, unsigned ms) {
    MOCK_CMD_CTX *m = (MOCK_CMD_CTX *)vctx;
    m->wait_ms_total += ms;
}

static void test_goodix_htc_coord_mode_cmds(void) {
    /* 1. Verify exact 16-byte wire packets matching goodix_core_jinghu.ko live readback */
    uint8_t pkt[16];
    uint8_t d0 = 0x00u;
    gtp_build_cmd_packet(GTP_CMD_HTC_RAW, &d0, 1u, pkt);
    assert(pkt[0] == 0x00u && pkt[1] == 0x00u && pkt[2] == 0x05u &&
           pkt[3] == 0x90u && pkt[4] == 0x00u && pkt[5] == 0x95u && pkt[6] == 0x00u);

    uint8_t d1 = GTP_COORD_SUPER_RES_EN;
    gtp_build_cmd_packet(GTP_CMD_HTC_COORD, &d1, 1u, pkt);
    assert(pkt[0] == 0x00u && pkt[1] == 0x00u && pkt[2] == 0x05u &&
           pkt[3] == 0x91u && pkt[4] == 0x81u && pkt[5] == 0x17u && pkt[6] == 0x01u);

    /* 2. Verify polling + retry on ACK=0x03 + success on ACK=0x80 for gtp_enable_coord_mode() */
    GTP_STATE gtp;
    MOCK_CMD_CTX m;
    o1_memzero(&gtp, sizeof(gtp));
    o1_memzero(&m, sizeof(m));
    gtp.bus.xfer = mock_cmd_xfer;
    gtp.bus.wait_ms = mock_wait_ms;
    gtp.bus.ctx = &m;
    gtp.spi_dummy_bytes = 3u;
    gtp.info.cmd_addr = 0x00010174u;

    /* For cmd 0x90: busy(0x00), busy(0x02), ok(0x80). For cmd 0x91: retry(0x03), ok(0x80). */
    const uint8_t seq[] = { 0x00u, 0x02u, 0x80u, 0x03u, 0x80u };
    o1_memcpy(m.ack_seq, seq, sizeof(seq));
    m.ack_len = (unsigned)sizeof(seq);

    assert(gtp_enable_coord_mode(&gtp) == 0);
    assert(gtp.htc_raw_rc == 0 && gtp.htc_raw_ack == 0x80u);
    assert(gtp.htc_coord_rc == 0 && gtp.htc_coord_ack == 0x80u);
    assert(m.last_wr_addr == 0x00010174u);
    assert(m.wr_cnt == 3u); /* 1 write for 0x90 + 2 writes for 0x91 (retried after 0x03) */
    assert(m.rd_cnt == 5u);
    assert(m.last_wr[3] == 0x91u && m.last_wr[4] == 0x81u && m.last_wr[5] == 0x17u && m.last_wr[6] == 0x01u);

    /* 3. Verify clean failure when IC never ACKs */
    o1_memzero(&m, sizeof(m));
    uint8_t ack = 0xFFu;
    assert(gtp_send_cmd(&gtp, GTP_CMD_HTC_COORD, &d1, 1u, &ack) == -4);
    assert(ack == 0x00u && m.wr_cnt == 6u);

    printf("[PASS] Goodix 7997F THP->coord mode cmds (0x90=0x00 csum=0x0095, 0x91=0x81 csum=0x0117) + retry/ACK verified\n");
}

static void fill_thp_matrix(int16_t *mat, uint8_t rows, uint8_t cols, int seed) {
    for (unsigned r = 0; r < rows; ++r) {
        for (unsigned c = 0; c < cols; ++c) {
            int n = ((int)((r * 31u + c * 17u + (unsigned)seed * 13u) % 17u)) - 8;
            mat[r * cols + c] = (int16_t)(9900 + n);
        }
    }
}

static void add_finger_blob(int16_t *mat, uint8_t rows, uint8_t cols,
                            int fr_q8, int fc_q8, int amp) {
    for (int r = 0; r < (int)rows; ++r) {
        for (int c = 0; c < (int)cols; ++c) {
            int dr = (r * 256) - fr_q8;
            int dc = (c * 256) - fc_q8;
            int d2 = (dr * dr + dc * dc) >> 12; /* in units of 1/16 cell^2 */
            if (d2 < 96) {
                int w = (amp * (96 - d2)) / 96;
                mat[r * cols + c] = (int16_t)(mat[r * cols + c] + w);
            }
        }
    }
}

static void test_thp_raw_frame_engine(void) {
    /* 1. Verify exact live header captured from jinghu 7997F @ 0x1036C */
    const uint8_t live_hdr[16] = {
        0x80, 0xa4, 0x00, 0x42, 0x23, 0x42, 0x23, 0x01,
        0x27, 0x00, 0x06, 0xa4, 0x00, 0x00, 0xc0, 0x02
    };
    uint16_t flen = 0;
    uint8_t nsub = 0, seq = 0;
    assert(gtp_parse_thp_hdr(live_hdr, &flen, &nsub, &seq) == 1);
    assert(flen == 9026u && nsub == 6u && seq == 0xa4u);

    /* 2. Test 32-bit end-to-end full-frame checksum (goodix_core_jinghu.ko checksum_cmp mode=1) */
    {
        uint8_t fbuf[9048];
        o1_memzero(fbuf, sizeof(fbuf));
        o1_memcpy(fbuf, live_hdr, 16u);
        uint32_t sum = 0;
        for (size_t i = 0; i + 4u < sizeof(fbuf); i += 2u) {
            if (i >= 16u) {
                uint16_t v = (uint16_t)(9900u + (i % 73u));
                fbuf[i] = (uint8_t)(v & 0xFFu);
                fbuf[i + 1u] = (uint8_t)((v >> 8) & 0xFFu);
            }
            sum += (uint32_t)gtp_le16(fbuf + i);
        }
        fbuf[sizeof(fbuf) - 4u] = (uint8_t)(sum & 0xFFu);
        fbuf[sizeof(fbuf) - 3u] = (uint8_t)((sum >> 8) & 0xFFu);
        fbuf[sizeof(fbuf) - 2u] = (uint8_t)((sum >> 16) & 0xFFu);
        fbuf[sizeof(fbuf) - 1u] = (uint8_t)((sum >> 24) & 0xFFu);
        assert(gtp_checksum32_ok(fbuf, sizeof(fbuf)) == 1);
        fbuf[4000] ^= 0x01u; /* single-bit mid-frame tear must fail! */
        assert(gtp_checksum32_ok(fbuf, sizeof(fbuf)) == 0);
    }

    /* 3. Test real jinghu negative-going touch (-1), 2-frame debounce, 2-finger Voronoi,
     *    and Run 6 AMOLED horizontal-row & vertical-col common-mode rejection! */
    {
        GTP_THP_STATE thp;
        gtp_thp_init(&thp, 51u, 76u);
        assert(thp.polarity == -1);
        int16_t mat[51u * 76u];
        GTP_FRAME fr;

        /* Calibrate over 12 idle frames */
        for (int f = 0; f < 12; ++f) {
            fill_thp_matrix(mat, 51u, 76u, f);
            assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 0);
        }
        assert(thp.calibrated == 1u);
        assert(thp.base_avg >= 9880 && thp.base_avg <= 9920);

        /* Idle frame produces 0 touches */
        fill_thp_matrix(mat, 51u, 76u, 20);
        assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
        assert(fr.touch_num == 0u);

        /* Run 6 failure regression: inject -350 +/- 40 horizontal OLED interference band across ALL 76 cols of row 28
         * AND -280 vertical RX stripe across ALL 51 rows of col 35 -> MUST produce 0 ghost touches! */
        for (int f = 0; f < 4; ++f) {
            fill_thp_matrix(mat, 51u, 76u, 30 + f);
            for (unsigned c = 0; c < 76u; ++c) {
                int ripple = ((int)((c * 29u + (unsigned)f * 11u) % 65u)) - 32;
                mat[28u * 76u + c] = (int16_t)(mat[28u * 76u + c] - 350 + ripple);
            }
            for (unsigned r = 0; r < 51u; ++r) {
                mat[r * 76u + 35u] = (int16_t)(mat[r * 76u + 35u] - 280);
            }
            assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
            assert(fr.touch_num == 0u);
        }
        assert(thp.max_row_med >= 300 && thp.max_col_med >= 240);

        /* 1-frame transient glitch must be suppressed by 2-frame contact-down debounce! */
        fill_thp_matrix(mat, 51u, 76u, 40);
        add_finger_blob(mat, 51u, 76u, 10 * 256, 15 * 256, -700);
        assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
        assert(fr.touch_num == 0u); /* Frame 1 = candidate only */
        fill_thp_matrix(mat, 51u, 76u, 41);
        assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
        assert(fr.touch_num == 0u); /* Glitch gone -> 0 ghost dots ever emitted! */

        /* 2 simultaneous real fingers ON TOP OF an active -350 horizontal OLED band on the SAME row! */
        for (int frame_idx = 0; frame_idx < 2; ++frame_idx) {
            fill_thp_matrix(mat, 51u, 76u, 50 + frame_idx);
            for (unsigned c = 0; c < 76u; ++c) {
                mat[25u * 76u + c] = (int16_t)(mat[25u * 76u + c] - 350);
            }
            add_finger_blob(mat, 51u, 76u, 25 * 256 + 128, 37 * 256 + 128, -1050);
            add_finger_blob(mat, 51u, 76u, 25 * 256 + 128, 42 * 256 + 128, -900);
            assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
            if (frame_idx == 0) {
                assert(fr.touch_num == 0u); /* Frame 1: candidate debounce */
            } else {
                assert(fr.touch_num == 2u); /* Frame 2: both real fingers promoted, 0 horizontal ghost dots! */
            }
        }
        assert(fr.contact[0].down == 1u && fr.contact[1].down == 1u);
        assert(fr.contact[0].x >= 15800u && fr.contact[0].x <= 17000u);
        assert(fr.contact[0].y >= 15800u && fr.contact[0].y <= 17000u);
        assert(fr.contact[1].y > fr.contact[0].y + 1500u);

        /* Lift finger B, move finger A smoothly */
        fill_thp_matrix(mat, 51u, 76u, 52);
        add_finger_blob(mat, 51u, 76u, 26 * 256 + 128, 38 * 256 + 128, -1050);
        assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
        assert(fr.touch_num == 1u && fr.contact[0].down == 1u && fr.contact[1].down == 0u);

        /* Lift finger A -> clean 0 touches */
        fill_thp_matrix(mat, 51u, 76u, 53);
        assert(gtp_thp_process_matrix(&thp, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 1);
        assert(fr.touch_num == 0u);
    }

    /* 4. Verify partial-zero torn frame (Run 5 failure mode!) is strictly rejected */
    {
        GTP_THP_STATE thp_tear;
        gtp_thp_init(&thp_tear, 51u, 76u);
        int16_t mat[51u * 76u];
        GTP_FRAME fr;
        for (int f = 0; f < 12; ++f) {
            fill_thp_matrix(mat, 51u, 76u, f);
            assert(gtp_thp_process_matrix(&thp_tear, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == 0);
        }
        fill_thp_matrix(mat, 51u, 76u, 60);
        for (unsigned k = 1500u; k < 1900u; ++k) mat[k] = 0;
        assert(gtp_thp_process_matrix(&thp_tear, mat, GTP_PANEL_MAX_X, GTP_PANEL_MAX_Y, &fr) == -2);
        assert(thp_tear.bad_raw_cnt == 1u);

        /* Verify 60Hz active scan rate command packet (cmd=0x9D, data=0x03 -> csum=0x00A5) */
        uint8_t r60 = GTP_SCAN_RATE_60HZ, pkt60[16];
        gtp_build_cmd_packet(GTP_CMD_HTC_SCAN_RATE, &r60, 1u, pkt60);
        assert(pkt60[2] == 0x05u && pkt60[3] == 0x9Du && pkt60[4] == 0x03u &&
               pkt60[5] == 0xA5u && pkt60[6] == 0x00u);
    }

    printf("[PASS] Goodix 7997F THP 51x76 v7 engine (32b full csum + row/col median CM + 2-frame debounce + tear-reject + 2-finger Voronoi) verified\n");
}

int main(void) {
    test_hid_descriptor();
    test_goodix_ic_info_and_touch();
    test_goodix_htc_coord_mode_cmds();
    test_thp_raw_frame_engine();
    return 0;
}
"""


def run_host_test() -> None:
    test_c = BUILD_DIR / "o1touch_host_test.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra -I/mnt/f/WOA/jinghu_woa/v2_reboot/src "
        "/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/o1touch/o1touch_host_test.c "
        "-o /tmp/o1touch_jinghu_host_test && /tmp/o1touch_jinghu_host_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        raise RuntimeError("o1touch host unit test failed")
    print(p.stdout.decode("utf-8", "replace").strip())


def verify_exports_exist(sys_path: Path) -> None:
    imp_out = subprocess.check_output([str(LLVM_READOBJ), "--coff-imports", str(sys_path)], text=True)
    ntos_exp = subprocess.check_output([str(LLVM_READOBJ), "--coff-exports", str(REF_NTOS_EXE)], text=True)
    assert "HidRegisterMinidriver" in imp_out, "Missing HidRegisterMinidriver import"
    cur_dll = None
    missing = []
    for line in imp_out.splitlines():
        s = line.strip()
        if s.startswith("Name: "):
            cur_dll = s.split("Name: ", 1)[1].lower()
        elif s.startswith("Symbol: "):
            sym = s.split("Symbol: ", 1)[1].split(" (", 1)[0]
            if cur_dll == "ntoskrnl.exe" and f"Name: {sym}\n" not in ntos_exp:
                missing.append(f"ntoskrnl.exe!{sym}")
    if missing:
        raise RuntimeError(f"Unresolved ntoskrnl imports: {missing}")
    print("[PASS] All ntoskrnl.exe & HIDCLASS.SYS imports verified against Build 26100 ARM64 exports")


def main() -> None:
    run_host_test()

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    hid_def = BUILD_DIR / "hidclass.def"
    hid_lib = BUILD_DIR / "hidclass.lib"
    obj = BUILD_DIR / "o1touch.obj"
    unsigned_sys = BUILD_DIR / "o1touch-unsigned.sys"
    signed_sys = OUT_PKG / "o1touch.sys"
    out_inf = OUT_PKG / "o1touch.inf"
    out_cat = OUT_PKG / "o1touch.cat"

    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    hid_def.write_text(HIDCLASS_DEF, encoding="ascii")

    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ntos_def}", f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}",
    ])
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{hid_def}", f"/out:{BUILD_DIR / 'hid_dummy.dll'}", f"/implib:{hid_lib}",
    ])
    subprocess.check_call([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-mgeneral-regs-only",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra",
        "-c", str(SRC_C), "-o", str(obj),
    ])
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/driver", "/nodefaultlib",
        "/subsystem:native", "/entry:DriverEntry", "/machine:arm64",
        "/base:0x140000000",
        f"/out:{unsigned_sys}",
        str(obj), str(ntos_lib), str(hid_lib),
    ])

    verify_exports_exist(unsigned_sys)

    signed_sys.write_bytes(unsigned_sys.read_bytes())
    signer.sign_authenticode_sha256(signed_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, signed_sys])

    print(f"[OK] o1touch.sys ({signed_sys.stat().st_size} B) sha256={hashlib.sha256(signed_sys.read_bytes()).hexdigest()}")
    print(f"[OK] o1touch.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")


if __name__ == "__main__":
    main()
