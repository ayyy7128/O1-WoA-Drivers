#define O1DISP_HOST_TEST 1
#include "o1disp.c"
#include <assert.h>
#include <stdio.h>

static void test_abi_layouts(void)
{
    assert(sizeof(KMDDOD_INITIALIZATION_DATA) == 336);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiGetScanLine) == 0x0F0);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiQueryVidPnHWCapability) == 0x0F8);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiPresentDisplayOnly) == 0x100);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiStopDeviceAndReleasePostDisplayOwnership) == 0x108);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiSystemDisplayEnable) == 0x110);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiSystemDisplayWrite) == 0x118);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiControlInterrupt) == 0x128);
    assert(sizeof(DXGKRNL_INTERFACE) == 576);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbAcquirePostDisplayOwnership) == 0xD8);
    assert(sizeof(DXGK_CHILD_DESCRIPTOR) == 28);
    assert(sizeof(DXGK_DISPLAY_INFORMATION) == 32);
    assert(sizeof(DXGK_BRIGHTNESS_INTERFACE) == 56);
    assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_2) == 88);
    assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_3) == 72);
    assert(sizeof(DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT) == 204);
    assert(sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2) == 128);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DisplayTechnology) == 121);
    /* Verify fixed RCH9 offset matches ViolinGopDxe.c / O1GopDxe.c */
    assert(g_o1_rch_offsets[2] == 0x0B000U);
    assert(g_o1_rch_offsets[9] == 0x13000U);
    printf("[PASS] KMDOD ARM64 ABI layouts & violin RCH9 offset (0x13000) verified\n");
}

static void test_integrated_display2_lcd(void)
{
    DXGK_QUERYINTEGRATEDDISPLAYOUT2 out;
    o1d_fill_integrated_display_out2(&out, 3200U, 2136U);
    assert(out.Flags < 16U);
    assert(out.NativeTiming.ActiveSize.cx == 3200U && out.NativeTiming.ActiveSize.cy == 2136U);
    assert(out.NativeTiming.VSyncFreq.Numerator == 120U && out.NativeTiming.VSyncFreq.Denominator == 1U);
    assert(out.DisplayTechnology == DXGK_DISPLAY_TECH_LCD); /* 2 = LCD */
    assert(out.DescriptorType == DXGK_DISPLAY_DESCRIPTOR_TYPE_EDID);
    assert((out.LinkCapabilities & ~0x007FU) == 0U);
    assert(out.Colorimetry.MinLuminance < out.Colorimetry.MaxFullFrameLuminance);
    assert(out.Colorimetry.MaxFullFrameLuminance <= out.Colorimetry.MaxLuminance);
    printf("[PASS] QAI23 IntegratedDisplay2 LCD (tech=%u, 3200x2136@120Hz) verified\n", out.DisplayTechnology);
}

static void test_ktz8866a_11bit_backlight(void)
{
    /* Verify 0%..100% never writes 0x000 (shutdown code) and stays in [0x010..0x7FF] */
    uint16_t b0   = o1d_brightness_pct_to_ktz(0);
    uint16_t b50  = o1d_brightness_pct_to_ktz(50);
    uint16_t b100 = o1d_brightness_pct_to_ktz(100);
    assert(b0 == O1_KTZ_BL_MIN && b0 > 0u);
    assert(b100 == O1_KTZ_BL_MAX && b100 == 0x7FFu);
    assert(b50 > b0 && b50 < b100);

    /* Monotonicity across 0..100% */
    uint16_t prev = 0;
    for (uint32_t p = 0; p <= 100u; ++p) {
        uint16_t cur = o1d_brightness_pct_to_ktz((uint8_t)p);
        assert(cur >= O1_KTZ_BL_MIN && cur <= O1_KTZ_BL_MAX);
        assert(cur >= prev);
        prev = cur;
    }

    /* Millinits roundtrip */
    assert(o1d_millinits_to_ktz(0u) == O1_KTZ_BL_MIN);
    assert(o1d_millinits_to_ktz(O1_NITS_MIN_MILLI) == O1_KTZ_BL_MIN);
    assert(o1d_millinits_to_ktz(O1_NITS_MAX_MILLI) == O1_KTZ_BL_MAX);
    uint32_t mn = o1d_ktz_to_millinits(0x400u);
    uint16_t rt = o1d_millinits_to_ktz(mn);
    assert(rt >= 0x3FFu && rt <= 0x401u);

    /* 11-bit split into KTZ8866A reg 0x04 (LSB[2:0]) and reg 0x05 (MSB[10:3]) */
    uint8_t lsb = 0, msb = 0;
    o1d_ktz_encode_11bit(0x5A3u, &lsb, &msb);
    assert(lsb == 0x03u);
    assert(msb == 0xB4u); /* 0x5A3 >> 3 = 0xB4 */
    assert(o1d_ktz_decode_11bit(lsb, msb) == 0x5A3u);

    /* Safety clamp on 0x000 and 0xFFF */
    o1d_ktz_encode_11bit(0x000u, &lsb, &msb);
    assert(o1d_ktz_decode_11bit(lsb, msb) == O1_KTZ_BL_MIN);
    o1d_ktz_encode_11bit(0xFFFu, &lsb, &msb);
    assert(o1d_ktz_decode_11bit(lsb, msb) == O1_KTZ_BL_MAX);
    printf("[PASS] KTZ8866A 11-bit [0x%03X..0x%03X] curve, clamp, and 0x04/0x05 split verified (50%%=0x%03X)\n",
           O1_KTZ_BL_MIN, O1_KTZ_BL_MAX, b50);
}

static void test_edid_and_blits(void)
{
    uint8_t edid[256];
    o1d_build_edid_256(edid);
    assert(edid[0] == 0x00 && edid[1] == 0xFF && edid[7] == 0x00);
    assert(edid[10] == 0x1A && edid[11] == 0x08); /* O81A */
    assert(edid[21] == 26 && edid[22] == 18);     /* 12.5" 264x176 mm */
    uint32_t s0 = 0, s1 = 0;
    for (int i = 0; i < 128; ++i) { s0 += edid[i]; s1 += edid[128 + i]; }
    assert((s0 & 0xFFu) == 0u && (s1 & 0xFFu) == 0u);

    uint32_t src[16 * 4], dst[16 * 4];
    for (int i = 0; i < 64; ++i) { src[i] = 0xFF000000U | (uint32_t)i; dst[i] = 0U; }
    o1d_blit_rect_32bpp((uint8_t *)dst, 64, 16, 4, (const uint8_t *)src, 64, -2, 1, 20, 3, 0, 0);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 16; ++x)
            assert(dst[y * 16 + x] == ((y >= 1 && y < 3) ? (0xFF000000U | (uint32_t)(y * 16 + x)) : 0U));

    uint32_t hdr_src[2] = { (0x3FFU << 0) | (3U << 30), (0x3FFU << 20) | (3U << 30) };
    uint32_t hdr_dst[2] = { 0, 0 };
    o1d_blit_rect_10bit_to_x8r8g8b8((uint8_t *)hdr_dst, 8, 2, 1, (const uint8_t *)hdr_src, 8, 0, 0, 2, 1, D3DDDIFMT_A2B10G10R10);
    assert(hdr_dst[0] == 0xFFFF0000U && hdr_dst[1] == 0xFF0000FFU);
    printf("[PASS] violin 12.5\" EDID (264x176mm, O81A) & 32bpp/HDR10 blits verified\n");
}

int main(void)
{
    test_abi_layouts();
    test_integrated_display2_lcd();
    test_ktz8866a_11bit_backlight();
    test_edid_and_blits();
    return 0;
}
