/* Host unit tests for o1pogo.c: 5-TLC HID descriptor + Nanosic 68B frame parser */
#define O1POGO_HOST_TEST 1
#include "o1pogo.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_hid_descriptor(void)
{
    const uint8_t *d = g_o1pogo_report_desc;
    size_t n = sizeof(g_o1pogo_report_desc);
    uint32_t report_size = 0, report_count = 0, report_id = 0;
    uint32_t in_bits[256], out_bits[256], feat_bits[256];
    memset(in_bits, 0, sizeof(in_bits));
    memset(out_bits, 0, sizeof(out_bits));
    memset(feat_bits, 0, sizeof(feat_bits));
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
            else if (tag == 0x8) in_bits[report_id] += report_size * report_count;
            else if (tag == 0x9) out_bits[report_id] += report_size * report_count;
            else if (tag == 0xB) feat_bits[report_id] += report_size * report_count;
        } else if (type == 1) {
            if (tag == 7) report_size = val;
            else if (tag == 9) report_count = val;
            else if (tag == 8) report_id = val;
        }
    }
    assert(depth == 0);
    assert(in_bits[POGO_RID_KEYBOARD] == (POGO_LEN_KEYBOARD - 1u) * 8u);
    assert(out_bits[POGO_RID_KEYBOARD] == 8u);
    assert(in_bits[POGO_RID_CONSUMER] == (POGO_LEN_CONSUMER - 1u) * 8u);
    assert(in_bits[POGO_RID_TOUCHPAD] == (POGO_LEN_TOUCHPAD - 1u) * 8u);
    assert(in_bits[POGO_RID_MOUSE]    == (POGO_LEN_MOUSE - 1u) * 8u);
    assert(feat_bits[POGO_RID_FEAT_MAX]  == 8u);
    assert(feat_bits[POGO_RID_FEAT_MODE] == 8u);
    assert(feat_bits[POGO_RID_FEAT_SEL]  == 8u);
    assert(feat_bits[POGO_RID_FEAT_CERT] == 256u * 8u);
    printf("[PASS] HID descriptor (%zu B): KB=9B, CONS=3B, PTP=29B, MS=8B, Feats OK\n", n);
}

static void test_cmd_checksums(void)
{
    uint8_t vcmd[66] = {0x32,0x00,0x4F,0x30,0x80,0x18,0x01,0x00};
    pogo_build_cmd_checksum(vcmd, 8u);
    assert(vcmd[8] == 0x18u);
    uint8_t oncmd[66] = {0x32,0x00,0x4E,0x31,0x80,0x38,0x25,0x01,0x01};
    pogo_build_cmd_checksum(oncmd, 9u);
    assert(oncmd[9] == 0x5Eu);
    printf("[PASS] Command checksums match stock nanosic_driver.ko (0x18, 0x5E)\n");
}

static void test_rx_parser(void)
{
    uint8_t rx[68];
    memset(rx, 0, sizeof(rx));
    rx[0] = 0x57; rx[1] = 0x00; rx[2] = 0x39;
    /* Concatenated: Keyboard (9B) + Consumer (5B) + Touchpad (27B) */
    uint8_t *p = rx + 3;
    p[0] = 0x05; p[1] = 0x02; p[3] = 0x04; /* Shift + 'a' */
    p += 9;
    p[0] = 0x06; p[1] = 0xE9; p[2] = 0x00; /* Volume Up */
    p += 5;
    p[0] = 0x19; p[1] = 0x01; /* Clickpad pressed */
    p[2] = 0x03; p[3] = 0x01; /* Tip+InRange (Confidence bit2 clear -> should auto-set!) */
    p[6] = 0xE8; p[7] = 0x03; /* X=1000 */
    p[8] = 0xF4; p[9] = 0x01; /* Y=500 */
    p[26] = 0x01;             /* 1 contact */

    int conn = 1;
    POGO_PARSE_OUT out;
    assert(pogo_parse_rx68(rx, 0x1234u, &conn, &out) == 1);
    assert(out.report_count == 3u);
    assert(out.reports[0].len == 9u && out.reports[0].data[0] == 0x05u && out.reports[0].data[3] == 0x04u);
    assert(out.reports[1].len == 3u && out.reports[1].data[0] == 0x06u && out.reports[1].data[1] == 0xE9u);
    assert(out.reports[2].len == 29u && out.reports[2].data[0] == 0x19u);
    assert((out.reports[2].data[2] & 0x05u) == 0x05u); /* Tip + Confidence */
    assert(out.reports[2].data[27] == 0x34u && out.reports[2].data[28] == 0x12u);

    /* Detach packet (0x22 vendor 38 80 A2, v[7]=0) -> 4 release reports */
    memset(rx, 0, sizeof(rx));
    rx[0] = 0xD7; rx[2] = 0x4A;
    rx[3] = 0x22; rx[5] = 0x38; rx[6] = 0x80; rx[7] = 0xA2; rx[12] = 0x00;
    assert(pogo_parse_rx68(rx, 0x2222u, &conn, &out) == 1);
    assert(conn == 0 && out.detached_event == 1 && out.report_count == 4u);
    printf("[PASS] RX68 parser: KB+Consumer+PTP concatenation & detach release OK\n");
}

static void test_fw_boot_builders(void)
{
    uint8_t fake_fw[64 + 516];
    memset(fake_fw, 0, sizeof(fake_fw));
    /* Header bytes */
    for (int i = 0; i < 7; ++i) fake_fw[i] = (uint8_t)(0xA0 + i);
    fake_fw[21] = 0x11; fake_fw[22] = 0x22; fake_fw[23] = 0x33; fake_fw[24] = 0x44;
    fake_fw[25] = 0x55; fake_fw[26] = 0x66;
    fake_fw[27] = 0x77; fake_fw[28] = 0x88;
    fake_fw[29] = 0x99; fake_fw[30] = 0xAA;
    /* ram_size = 516 (0x00000204) at +48 */
    fake_fw[48] = 0x04; fake_fw[49] = 0x02; fake_fw[50] = 0x00; fake_fw[51] = 0x00;
    /* 129 LE words of 0x00000001 -> sum = 129 (0x81) */
    for (int w = 0; w < 129; ++w) fake_fw[64 + w * 4] = 1;

    uint8_t hdr[65];
    uint32_t ram_sz = 0, ram_sum = 0;
    assert(pogo_fw_build_header_pkt(fake_fw, sizeof(fake_fw), hdr, &ram_sz, &ram_sum) == 0);
    assert(ram_sz == 516u && ram_sum == 129u);
    assert(hdr[0] == 0x06u && hdr[1] == 0xA0u && hdr[7] == 0xA6u);
    assert(hdr[8] == 0x40u && hdr[9] == 0x81u);
    assert(hdr[10] == 0x45u && hdr[11] == 0x23u && hdr[12] == 0x00u && hdr[13] == 0x00u);
    assert(hdr[14] == 0x40u && hdr[15] == 0x00u);
    assert(hdr[18] == 0x04u && hdr[19] == 0x02u);
    assert(hdr[22] == 0x11u && hdr[25] == 0x44u);
    assert(hdr[26] == 0x55u && hdr[31] == 0xAAu);
    assert(hdr[53] == 0x81u && hdr[54] == 0x00u);
    uint8_t expect_sum = 0;
    for (int i = 1; i < 64; ++i) expect_sum = (uint8_t)(expect_sum + hdr[i]);
    assert(hdr[64] == expect_sum);

    uint8_t c0[512], c1[512];
    uint32_t n0 = pogo_fw_build_bin_chunk(fake_fw + 64, ram_sz, 0u, c0);
    assert(n0 == 503u && c0[0] == 0x07u);
    assert(c0[1] == 0 && c0[2] == 0 && c0[3] == 0 && c0[4] == 0);
    assert(c0[5] == 0 && c0[6] == 0 && c0[7] == 0x01 && c0[8] == 0xF7);
    assert(c0[9] == 1 && c0[10] == 0 && c0[13] == 1);
    uint32_t n1 = pogo_fw_build_bin_chunk(fake_fw + 64, ram_sz, 503u, c1);
    assert(n1 == 13u && c1[0] == 0x07u);
    assert(c1[3] == 0x01 && c1[4] == 0xF7);
    assert(c1[7] == 0x00 && c1[8] == 0x0D);
    printf("[PASS] WN8030 RAM-boot header (65B) & chunk (512B BE) builders OK\n");
}

int main(void)
{
    test_hid_descriptor();
    test_cmd_checksums();
    test_rx_parser();
    test_fw_boot_builders();
    printf("ALL POGO HOST TESTS PASSED\n");
    return 0;
}
