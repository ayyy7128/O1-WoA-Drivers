/* 宿主机逻辑自测：HID 描述符 + 坐标变换 + 报告构建（gcc/clang 均可，不依赖 Windows） */
#define O1TOUCH_HOST_TEST 1
#include "o1touch.c"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_hid_descriptor(void)
{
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
    printf("[PASS] HID descriptor: %zu bytes, ID1=%u bits (64B report), ID2=%u bits\n",
           n, in_bits_id1, feat_bits_id2);
}

static void test_report_rotation0(void)
{
    O1_TOUCH_FILTER flt;
    memset(&flt, 0, sizeof(flt));
    flt.rotation = 0;
    GTP_FRAME f;
    memset(&f, 0, sizeof(f));
    f.contact[0].down = 1;
    f.contact[0].x = 1320;
    f.contact[0].y = 881;
    uint8_t rep[O1_HID_INPUT_REPORT_BYTES];
    int rc = o1_build_hid_touch_report(&flt, &f, 0x1234, rep);
    assert(rc == 1);
    assert(rep[0] == O1_HID_REPORT_ID_TOUCH);
    assert(rep[63] == 1);
    assert((rep[1] & 0x01u) == 0x01u);
    assert(rep[2] == 1); /* contact id */
    assert((uint16_t)(rep[3] | (rep[4] << 8)) == 1320);
    assert((uint16_t)(rep[5] | (rep[6] << 8)) == 881);
    assert(rep[61] == 0x34 && rep[62] == 0x12);
    printf("[PASS] report rotation=0: 1 contact (1320,881), scan_time=0x1234\n");
}

static void test_report_rotation3(void)
{
    O1_TOUCH_FILTER flt;
    memset(&flt, 0, sizeof(flt));
    flt.rotation = 3; /* 90° CCW: (x,y) -> (y, 32767-x) */
    GTP_FRAME f;
    memset(&f, 0, sizeof(f));
    f.contact[7].down = 1;
    f.contact[7].x = 1000;
    f.contact[7].y = 2000;
    uint8_t rep[O1_HID_INPUT_REPORT_BYTES];
    int rc = o1_build_hid_touch_report(&flt, &f, 0, rep);
    assert(rc == 1);
    assert(rep[63] == 1);
    assert(rep[2] == 8);
    assert((uint16_t)(rep[3] | (rep[4] << 8)) == 2000);
    assert((uint16_t)(rep[5] | (rep[6] << 8)) == 31767);
    printf("[PASS] report rotation=3: slot7 (1000,2000) -> (2000,31767)\n");
}

static void test_release(void)
{
    O1_TOUCH_FILTER flt;
    memset(&flt, 0, sizeof(flt));
    flt.rotation = 0;
    GTP_FRAME f;
    memset(&f, 0, sizeof(f));
    f.contact[2].down = 1;
    f.contact[2].x = 300;
    f.contact[2].y = 400;
    uint8_t rep[O1_HID_INPUT_REPORT_BYTES];
    assert(o1_build_hid_touch_report(&flt, &f, 0, rep) == 1);
    memset(&f, 0, sizeof(f));
    assert(o1_build_hid_touch_report(&flt, &f, 0, rep) == 1); /* 抬起帧仍带一个 up 报告 */
    assert(rep[63] == 1);
    assert((rep[1] & 0x01u) == 0x00u);
    assert((uint16_t)(rep[3] | (rep[4] << 8)) == 300);
    assert(o1_build_hid_touch_report(&flt, &f, 0, rep) == 0); /* 下一帧无触点 */
    assert(rep[63] == 0);
    printf("[PASS] release: one up report with last position, then idle\n");
}

static void test_checksum(void)
{
    uint8_t p[65];
    memset(p, 0, sizeof(p));
    p[0] = 0x09; p[1] = 0x3E; p[2] = 0x7D; p[3] = 0x80;
    uint32_t sum = 0;
    for (unsigned i = 0; i < 64; ++i) sum += p[i];
    p[64] = (uint8_t)(0u - sum);
    assert(o1_nvt_checksum_ok(p) == 1);
    p[64] ^= 1u;
    assert(o1_nvt_checksum_ok(p) == 0);
    printf("[PASS] checksum: sum-negate rule matches NT36536 packet layout\n");
}

static void test_decode(void)
{
    uint8_t p[65];
    memset(p, 0, sizeof(p));
    /* slot0: id=1 status=1, x=1000, y=2000, w=5 */
    p[0] = 0x09; p[1] = 0x3E; p[2] = 0x7D; p[3] = 0x80; p[4] = 5;
    GTP_FRAME f;
    int rc = o1_nvt_decode_packet(p, 2136u, 3200u, &f);
    assert(rc == 1);
    assert(f.touch_num == 1);
    assert(f.contact[0].down == 1);
    assert(f.contact[0].raw_x == 1000 && f.contact[0].raw_y == 2000);
    assert(f.contact[0].x == (uint16_t)((1000ull * 32767ull) / 2136ull));
    assert(f.contact[0].y == (uint16_t)((2000ull * 32767ull) / 3200ull));
    assert(f.contact[0].w == 5);
    /* 恢复标记：前 6 字节全 0x77 */
    memset(p, 0x77, sizeof(p));
    assert(o1_nvt_decode_packet(p, 2136u, 3200u, &f) == -2);
    /* 空闲包 */
    memset(p, 0, sizeof(p));
    assert(o1_nvt_decode_packet(p, 2136u, 3200u, &f) == 0);
    printf("[PASS] decode: 65B standard packet, portrait 2136x3200, recovery marker\n");
}

static void test_fw_parse(void)
{
    static uint8_t fw[0x2000];
    memset(fw, 0, sizeof(fw));
    uint32_t hs = 0x250u;
    fw[0] = (uint8_t)hs; fw[1] = (uint8_t)(hs >> 8);
    fw[0x20] = 0x00; /* 非 cascade */
    /* 前两个分区 */
    uint32_t p0[3] = {0x250u, 0x000000u, 0x100u};
    uint32_t p1[3] = {0x350u, 0x100000u, 0x100u};
    memcpy(fw + 0, p0, 12);
    memcpy(fw + 12, p1, 12);
    fw[0x18] = 0x11; fw[0x1C] = 0x22;
    /* info 分区 @0x30：sram,size,file_offs,crc，且 size!=0/file_offs==0 → limit=0x40 */
    uint32_t p2[4] = {0x200000u, 0x100u, 0x0u, 0x3333u};
    memcpy(fw + 0x30, p2, 16);
    /* 结束标记与校验 */
    fw[0x2000 - 3] = 'N'; fw[0x2000 - 2] = 'V'; fw[0x2000 - 1] = 'T';
    fw[0x2000 - 4096] = 0x17; fw[0x2000 - 4095] = 0xE8;
    NVT_FW_IMAGE img;
    assert(o1_nvt_parse_fw(fw, sizeof(fw), &img) == 0);
    assert(img.cascade == 0);
    assert(img.part_count == 3);
    assert(img.part[0].file_offs == 0x250 && img.part[0].sram_addr == 0 && img.part[0].size == 0x100);
    assert(img.part[1].sram_addr == 0x100000 && img.part[1].crc == 0x22);
    assert(img.part[2].file_offs == 0 && img.part[2].sram_addr == 0x200000);
    fw[0x2000 - 1] = 'X';
    assert(o1_nvt_parse_fw(fw, sizeof(fw), &img) != 0);
    printf("[PASS] fw parse: 3 partitions, cascade flag, NVT tail check\n");
}

static void test_thp_decode(void)
{
    static NVT_THP_TRACKER tr;
    static uint8_t mat[60 * 40 * 2];
    memset(&tr, 0, sizeof(tr));
    GTP_FRAME f;
    /* 8 calibration frames @ baseline=10000 */
    for (unsigned fr = 0; fr < 8u; ++fr) {
        for (unsigned i = 0; i < 2400u; ++i) {
            int16_t v = (int16_t)(10000 + (int)(i % 5));
            mat[i * 2u] = (uint8_t)(v & 0xFF);
            mat[i * 2u + 1u] = (uint8_t)((v >> 8) & 0xFF);
        }
        assert(o1_nvt_thp_decode(&tr, mat, 60u, 40u, &f) == 0);
    }
    /* Isolated single-cell +256 glitch must be rejected! */
    for (unsigned i = 0; i < 2400u; ++i) {
        int16_t v = (int16_t)(10000 + (int)(i % 5));
        mat[i * 2u] = (uint8_t)(v & 0xFF);
        mat[i * 2u + 1u] = (uint8_t)((v >> 8) & 0xFF);
    }
    unsigned g1 = 15u * 60u + 25u;
    int16_t gv = (int16_t)(10000 + (int)(g1 % 5) + 256);
    mat[g1 * 2u] = (uint8_t)(gv & 0xFF); mat[g1 * 2u + 1u] = (uint8_t)((gv >> 8) & 0xFF);
    assert(o1_nvt_thp_decode(&tr, mat, 60u, 40u, &f) == 0);
    /* Real 2-finger positive-delta clusters (3x3 >=3 cells >=45, sum >=280) */
    for (unsigned i = 0; i < 2400u; ++i) {
        int16_t v = (int16_t)(10000 + (int)(i % 5));
        mat[i * 2u] = (uint8_t)(v & 0xFF);
        mat[i * 2u + 1u] = (uint8_t)((v >> 8) & 0xFF);
    }
    unsigned p1 = 20u * 60u + 30u, p1n = 20u * 60u + 31u, p1m = 21u * 60u + 30u;
    unsigned p2 = 10u * 60u + 10u, p2n = 11u * 60u + 10u, p2m = 10u * 60u + 11u;
    int16_t v1 = (int16_t)(10000 + (int)(p1 % 5) + 600);
    int16_t v1n = (int16_t)(10000 + (int)(p1n % 5) + 200);
    int16_t v1m = (int16_t)(10000 + (int)(p1m % 5) + 150);
    int16_t v2 = (int16_t)(10000 + (int)(p2 % 5) + 400);
    int16_t v2n = (int16_t)(10000 + (int)(p2n % 5) + 180);
    int16_t v2m = (int16_t)(10000 + (int)(p2m % 5) + 120);
    mat[p1 * 2u] = (uint8_t)(v1 & 0xFF); mat[p1 * 2u + 1u] = (uint8_t)((v1 >> 8) & 0xFF);
    mat[p1n * 2u] = (uint8_t)(v1n & 0xFF); mat[p1n * 2u + 1u] = (uint8_t)((v1n >> 8) & 0xFF);
    mat[p1m * 2u] = (uint8_t)(v1m & 0xFF); mat[p1m * 2u + 1u] = (uint8_t)((v1m >> 8) & 0xFF);
    mat[p2 * 2u] = (uint8_t)(v2 & 0xFF); mat[p2 * 2u + 1u] = (uint8_t)((v2 >> 8) & 0xFF);
    mat[p2n * 2u] = (uint8_t)(v2n & 0xFF); mat[p2n * 2u + 1u] = (uint8_t)((v2n >> 8) & 0xFF);
    mat[p2m * 2u] = (uint8_t)(v2m & 0xFF); mat[p2m * 2u + 1u] = (uint8_t)((v2m >> 8) & 0xFF);
    assert(o1_nvt_thp_decode(&tr, mat, 60u, 40u, &f) == 1);
    assert(f.touch_num == 2);
    assert(f.contact[0].down == 1 && f.contact[1].down == 1);
    /* Verify Y-axis inversion: row=10 -> high Y (> 20000) */
    assert(f.contact[1].y > 20000u);

    /* Large-area palm / cover press (>140 active cells) must cleanly release active fingers! */
    for (unsigned i = 0; i < 2400u; ++i) {
        int16_t v = (int16_t)(10000 + (int)(i % 5) + ((i < 300u) ? 250 : 0));
        mat[i * 2u] = (uint8_t)(v & 0xFF);
        mat[i * 2u + 1u] = (uint8_t)((v >> 8) & 0xFF);
    }
    assert(o1_nvt_thp_decode(&tr, mat, 60u, 40u, &f) == 1);
    assert(f.touch_num == 0);
    assert(tr.palm_drops >= 1u);
    /* Subsequent palm frame stays idle (0), no runaway ghost touches */
    assert(o1_nvt_thp_decode(&tr, mat, 60u, 40u, &f) == 0);

    /* Negative-delta trough (baseline drop after cover/cable lift) must NOT invert into ghost touches! */
    for (unsigned i = 0; i < 2400u; ++i) {
        int16_t v = (int16_t)(10000 + (int)(i % 5) - ((i == p1 || i == p1n || i == p1m) ? 350 : 0));
        mat[i * 2u] = (uint8_t)(v & 0xFF);
        mat[i * 2u + 1u] = (uint8_t)((v >> 8) & 0xFF);
    }
    assert(o1_nvt_thp_decode(&tr, mat, 60u, 40u, &f) == 0);
    /* Weak cable-brush ripple (pk=110 < 140) must be rejected */
    for (unsigned i = 0; i < 2400u; ++i) {
        int16_t v = (int16_t)(10000 + (int)(i % 5) + ((i == p2 || i == p2n || i == p2m) ? 110 : 0));
        mat[i * 2u] = (uint8_t)(v & 0xFF);
        mat[i * 2u + 1u] = (uint8_t)((v >> 8) & 0xFF);
    }
    assert(o1_nvt_thp_decode(&tr, mat, 60u, 40u, &f) == 0);
    printf("[PASS] THP decode: 60x40 calibration, 2-finger centroid, palm/cover/negative/cable rejection\n");
}

int main(void)
{
    test_hid_descriptor();
    test_report_rotation0();
    test_report_rotation3();
    test_release();
    test_checksum();
    test_decode();
    test_fw_parse();
    test_thp_decode();
    printf("ALL HOST TESTS PASSED\n");
    return 0;
}
