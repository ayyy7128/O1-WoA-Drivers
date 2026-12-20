#!/usr/bin/env python3
r"""
Compile, host-test, verify Build 26200 ntoskrnl.exe imports + 0 SIMD instructions,
sign, and build CAT catalog for P1-A o1disp.sys (WDDM KMDOD):
  F:\WOA\jinghu_woa\v2_reboot\out\p1_pkg\o1disp\{o1disp.sys, o1disp.inf, o1disp.cat}
"""
import hashlib
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import o1_cat_signer as signer

ROOT = SCRIPT_DIR.parent
SRC_C = ROOT / "src" / "o1disp.c"
SRC_INF = ROOT / "src" / "o1disp.inf"
OUT_PKG = ROOT / "out" / "p1_pkg" / "o1disp"
BUILD_DIR = ROOT / "out" / "build" / "o1disp"
OUT_PKG.mkdir(parents=True, exist_ok=True)
BUILD_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"
REF_NTOS_EXE = ROOT / "out" / "build" / "stock_p1" / "ntoskrnl.exe"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExAllocateTimer
ExDeleteTimer
ExFreePoolWithTag
ExSetTimer
IoBuildDeviceIoControlRequest
IoGetDeviceObjectPointer
IofCallDriver
KeCancelTimer
KeDelayExecutionThread
KeInitializeDpc
KeInitializeEvent
KeInitializeTimer
KeQueryPerformanceCounter
KeSetTimerEx
KeStallExecutionProcessor
KeWaitForSingleObject
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwLoadDriver
ZwWriteFile
"""

HOST_TEST_C = r"""
#define O1DISP_HOST_TEST 1
#include "o1disp.c"
#include <stdio.h>
#include <assert.h>

static void test_abi_layouts(void) {
    /* Verify every critical struct size & offset matches Build 26200 BasicDisplay.sys */
    assert(sizeof(KMDDOD_INITIALIZATION_DATA) == 336);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiGetScanLine) == 0x0F0);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiQueryVidPnHWCapability) == 0x0F8);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiPresentDisplayOnly) == 0x100);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiStopDeviceAndReleasePostDisplayOwnership) == 0x108);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiSystemDisplayEnable) == 0x110);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiSystemDisplayWrite) == 0x118);
    assert(offsetof(KMDDOD_INITIALIZATION_DATA, DxgkDdiControlInterrupt) == 0x128);
    assert(sizeof(DXGKARG_GETSCANLINE) == 12);
    assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, DisplayOnlyVsync.VidPnTargetId) == 8);
    assert(sizeof(DXGKRNL_INTERFACE) == 576);
    assert(offsetof(DXGKRNL_INTERFACE, DeviceHandle) == 0x08);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbGetDeviceInformation) == 0x18);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbQueryServices) == 0x38);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbNotifyInterrupt) == 0x80);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbNotifyDpc) == 0x88);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbQueryVidPnInterface) == 0x90);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbAcquirePostDisplayOwnership) == 0xD8);
    assert(sizeof(DXGK_CHILD_DESCRIPTOR) == 28);
    assert(sizeof(DXGK_DISPLAY_INFORMATION) == 32);
    assert(sizeof(DXGK_BRIGHTNESS_INTERFACE) == 56);
    assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_2) == 88);
    assert(sizeof(DXGK_BRIGHTNESS_INTERFACE_3) == 72);
    assert(sizeof(DXGK_BRIGHTNESS_GET_NIT_RANGES_OUT) == 204);
    assert(sizeof(DXGK_COLORIMETRY) == 52);
    assert(sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2) == 128);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, NativeTiming) == 8);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, LinkCapabilities) == 64);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, Colorimetry) == 68);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, NativeOrientation) == 120);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DisplayTechnology) == 121);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, BuiltInPanelIndex) == 122);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DescriptorType) == 123);
    assert(offsetof(DXGK_QUERYINTEGRATEDDISPLAYOUT2, DitheringSupport) == 124);
    assert(offsetof(D3DKMDT_VIDPN_TARGET_MODE, WireFormatAndPreference) == 64);
    printf("[PASS] KMDOD Build 26200 ARM64 ABI struct sizes & offsets verified (WDDM 2.5 IntegratedDisplay2 HDR10 + BRIGHTNESS_V3)\n");
}

static void test_integrated_display2_validator(void) {
    /* Replicate EVERY SINGLE dxgkrnl Build 26200 validator check (0x1402088b0, 0x140208bc8, 0x140260e60, 0x140379c40) */
    DXGK_QUERYINTEGRATEDDISPLAYOUT2 out;
    o1d_fill_integrated_display_out2(&out, 3200U, 2136U);
    assert(out.Flags < 16U);
    assert(out.NativeTiming.ActiveSize.cx == 3200U && out.NativeTiming.ActiveSize.cy == 2136U);
    assert(out.NativeTiming.VSyncFreq.Numerator == 120U && out.NativeTiming.VSyncFreq.Denominator == 1U);
    /* LinkCapabilities: < 4096, within 0x7F (no bit7/bit9/bit10!), bit 2 HighColorSpace SET! */
    assert(out.LinkCapabilities < 4096U);
    assert((out.LinkCapabilities & ~0x007FU) == 0U);
    assert((out.LinkCapabilities & DXGK_MONITORLINKINFO_CAP_HIGHCOLORSPACE) != 0U);
    /* Colorimetry (0x1402088b0 + 0x14005d518): all points in [1..1023], luminance ordering, bpc, flags < 8 */
    const DXGK_COLORIMETRY *c = &out.Colorimetry;
    assert(c->RedPoint.cx >= 1U && c->RedPoint.cx <= 1023U && c->RedPoint.cy >= 1U && c->RedPoint.cy <= 1023U);
    assert(c->GreenPoint.cx >= 1U && c->GreenPoint.cx <= 1023U && c->GreenPoint.cy >= 1U && c->GreenPoint.cy <= 1023U);
    assert(c->BluePoint.cx >= 1U && c->BluePoint.cx <= 1023U && c->BluePoint.cy >= 1U && c->BluePoint.cy <= 1023U);
    assert(c->WhitePoint.cx >= 1U && c->WhitePoint.cx <= 1023U && c->WhitePoint.cy >= 1U && c->WhitePoint.cy <= 1023U);
    assert(c->MaxLuminance > 0U && c->MaxFullFrameLuminance <= c->MaxLuminance);
    assert(c->MinLuminance < c->MaxLuminance && c->MinLuminance < c->MaxFullFrameLuminance);
    assert((c->FormatBitDepths & 0x3U) == 0U && (c->FormatBitDepths & 0xFCU) != 0U);
    assert(c->StandardColorimetryFlags < 8U && (c->StandardColorimetryFlags & DXGK_COLORIMETRY_FLAG_ST2084) != 0U);
    /* Enum range checks (0x140208c8c..0x140208d40) */
    assert(out.NativeOrientation >= 1U && out.NativeOrientation <= 4U);
    assert(out.DisplayTechnology >= 1U && out.DisplayTechnology <= 5U);
    assert(out.BuiltInPanelIndex <= 16U);
    assert(out.DescriptorType == DXGK_DISPLAY_DESCRIPTOR_TYPE_EDID);
    assert((out.DitheringSupport & 0x3U) == 0U);
    printf("[PASS] QAI23 DXGK_QUERYINTEGRATEDDISPLAYOUT2 passes ALL Build 26200 dxgkrnl validators (link=0x%x flags=0x%x)\n",
           out.LinkCapabilities, c->StandardColorimetryFlags);
}

static void test_dsi_dcs_packets(void) {
    uint16_t d0 = o1d_brightness_pct_to_dbv(0);
    uint16_t d50 = o1d_brightness_pct_to_dbv(50);
    uint16_t d100 = o1d_brightness_pct_to_dbv(100);
    assert(d0 == O1_DBV_MIN);
    assert(d100 == O1_DBV_MAX);
    assert(d50 > d0 && d50 < d100);
    assert(o1d_millinits_to_dbv(0U) == O1_DBV_MIN);
    assert(o1d_millinits_to_dbv(O1_NITS_MIN_MILLI) == O1_DBV_MIN);
    assert(o1d_millinits_to_dbv(O1_NITS_MAX_MILLI) == O1_DBV_MAX);
    assert(o1d_millinits_to_dbv(400000U) > O1_DBV_MIN && o1d_millinits_to_dbv(400000U) < O1_DBV_MAX);

    uint32_t hdr = 0, pld = 0;
    o1d_build_dcs_backlight_pkt(0x1234U, &hdr, &pld);
    assert(hdr == (0x39U | (3U << 8)));
    assert(pld == (0x51U | (0x12U << 8) | (0x34U << 16)));
    assert(O1_DCS_COMMIT_6C_HS == 0x00006C05U);
    assert(O1_DCS_COMMIT_6C_LP == 0x01006C05U);

    o1d_build_dcs_long2_lp(0x2FU, 0x03U, &hdr, &pld);
    assert(hdr == 0x01000239U && pld == 0x0000032FU);
    o1d_build_dcs_long2_lp(0x2FU, 0x02U, &hdr, &pld);
    assert(hdr == 0x01000239U && pld == 0x0000022FU);
    o1d_build_dcs_long2_lp(0x5AU, 0x00U, &hdr, &pld);
    assert(hdr == 0x01000239U && pld == 0x0000005AU);
    o1d_build_dcs_long2_lp(0x2FU, 0x33U, &hdr, &pld);
    assert(hdr == 0x01000239U && pld == 0x0000332FU);

    assert(o1d_find_mode_index(120U) == 0U && g_o1_modes[0].dcs_2f_code == 0x03U && g_o1_modes[0].need_5a00 == 0U);
    assert(o1d_find_mode_index(90U) == 1U  && g_o1_modes[1].dcs_2f_code == 0x02U && g_o1_modes[1].need_5a00 == 0U);
    assert(o1d_find_mode_index(60U) == 2U  && g_o1_modes[2].dcs_2f_code == 0x33U && g_o1_modes[2].need_5a00 == 1U);
    assert(o1d_find_mode_index(144U) == 0U);
    printf("[PASS] Real o80_42_02_0a Dual-DSI2 DCS 0x51+0x6C backlight (d50=0x%04x) & LP 120/90/60Hz switch verified\n", d50);
}

static void test_synthetic_edid(void) {
    uint8_t edid[256];
    o1d_build_edid_256(edid);
    /* Verify EDID 1.4 header, version, 10 bpc, extension count, and both block checksums */
    assert(edid[0] == 0x00 && edid[1] == 0xFF && edid[6] == 0xFF && edid[7] == 0x00);
    assert(edid[8] == 0x61 && edid[9] == 0x21); /* 'XIA' */
    assert(edid[18] == 0x01 && edid[19] == 0x04); /* EDID 1.4 */
    assert(edid[20] == 0xB5); /* Digital 10 bpc */
    assert(edid[126] == 1);
    uint32_t s0 = 0, s1 = 0;
    for (int i = 0; i < 128; ++i) { s0 += edid[i]; s1 += edid[128 + i]; }
    assert((s0 & 0xFFU) == 0U);
    assert((s1 & 0xFFU) == 0U);
    /* Verify DTD1 = 3200x2136 @ 60Hz (421.20MHz exact) and DTD2 = 3200x2136 @ 90Hz (631.80MHz exact) */
    uint32_t pclk1 = (uint32_t)edid[54] | ((uint32_t)edid[55] << 8);
    uint32_t h1 = (uint32_t)edid[56] | (((uint32_t)(edid[58] >> 4)) << 8);
    uint32_t v1 = (uint32_t)edid[59] | (((uint32_t)(edid[61] >> 4)) << 8);
    assert(pclk1 == 42120U && h1 == 3200U && v1 == 2136U);
    assert((uint64_t)pclk1 * 10000ULL == (uint64_t)g_o1_modes[2].h_total * g_o1_modes[2].v_total * g_o1_modes[2].refresh_hz);
    uint32_t pclk2 = (uint32_t)edid[72] | ((uint32_t)edid[73] << 8);
    uint32_t h2 = (uint32_t)edid[74] | (((uint32_t)(edid[76] >> 4)) << 8);
    uint32_t v2 = (uint32_t)edid[77] | (((uint32_t)(edid[79] >> 4)) << 8);
    assert(pclk2 == 63180U && h2 == 3200U && v2 == 2136U);
    assert((uint64_t)pclk2 * 10000ULL == (uint64_t)g_o1_modes[1].h_total * g_o1_modes[1].v_total * g_o1_modes[1].refresh_hz);
    /* Verify CTA-861-G Colorimetry (BT.2020 + DCI-P3) & HDR Static Metadata (ST2084 PQ) */
    assert(edid[128] == 0x02 && edid[129] == 0x03 && edid[130] == 15);
    assert(edid[132] == 0xE3 && edid[133] == 0x05 && edid[134] == 0xC0 && edid[135] == 0x80);
    assert(edid[136] == 0xE6 && edid[137] == 0x06 && edid[138] == 0x07 && edid[139] == 0x01);
    printf("[PASS] 256-byte Synthetic EDID 1.4 + CTA-861-G HDR10/BT.2020/DCI-P3 verified\n");
}

static void test_dirty_rect_blit(void) {
    uint32_t src[16 * 8];
    uint32_t dst[16 * 8];
    for (int i = 0; i < 16 * 8; ++i) {
        src[i] = 0xFF000000U | (uint32_t)i;
        dst[i] = 0U;
    }
    /* Out-of-bounds rect must clip safely without overflow */
    o1d_blit_rect_32bpp((uint8_t *)dst, 16 * 4, 16, 8,
                        (const uint8_t *)src, 16 * 4,
                        -5, 2, 20, 6, 0, 0);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 16; ++x) {
            uint32_t want = (y >= 2 && y < 6) ? (0xFF000000U | (uint32_t)(y * 16 + x)) : 0U;
            assert(dst[y * 16 + x] == want);
        }
    }
    /* Verify 10-bit A2B10G10R10 -> X8R8G8B8 HDR blit conversion */
    uint32_t hdr_src[4] = {
        (0x3FFU << 0) | (0x000U << 10) | (0x000U << 20) | (3U << 30), /* Pure Red */
        (0x000U << 0) | (0x3FFU << 10) | (0x000U << 20) | (3U << 30), /* Pure Green */
        (0x000U << 0) | (0x000U << 10) | (0x3FFU << 20) | (3U << 30), /* Pure Blue */
        (0x200U << 0) | (0x100U << 10) | (0x080U << 20) | (3U << 30), /* R=0x80, G=0x40, B=0x20 */
    };
    uint32_t hdr_dst[4] = { 0, 0, 0, 0 };
    o1d_blit_rect_10bit_to_x8r8g8b8((uint8_t *)hdr_dst, 16, 4, 1, (const uint8_t *)hdr_src, 16, 0, 0, 4, 1, D3DDDIFMT_A2B10G10R10);
    assert(hdr_dst[0] == 0xFFFF0000U);
    assert(hdr_dst[1] == 0xFF00FF00U);
    assert(hdr_dst[2] == 0xFF0000FFU);
    assert(hdr_dst[3] == 0xFF804020U);
    printf("[PASS] Clipped 32bpp SDR & 10-bit HDR (A2B10G10R10 -> X8R8G8B8) PresentDisplayOnly blits verified\n");
}

int main(void) {
    test_abi_layouts();
    test_integrated_display2_validator();
    test_dsi_dcs_packets();
    test_synthetic_edid();
    test_dirty_rect_blit();
    return 0;
}
"""


def run(cmd, **kw):
    res = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if res.returncode != 0:
        print("FAILED:", " ".join(map(str, cmd)))
        if res.stdout:
            print(res.stdout)
        if res.stderr:
            print(res.stderr)
        sys.exit(res.returncode)
    return res


def read_exports(pe_path: Path) -> set[str]:
    out = run([str(LLVM_READOBJ), "--coff-exports", str(pe_path)]).stdout
    exps = set()
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("Name:"):
            exps.add(line.split(":", 1)[1].strip())
    return exps


def read_imports(pe_path: Path) -> dict[str, set[str]]:
    out = run([str(LLVM_READOBJ), "--coff-imports", str(pe_path)]).stdout
    imps: dict[str, set[str]] = {}
    cur = None
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("Name:"):
            cur = s.split(":", 1)[1].strip().lower()
            imps.setdefault(cur, set())
        elif s.startswith("Symbol:") and cur is not None:
            sym = s.split(":", 1)[1].strip().split()[0]
            imps[cur].add(sym)
    return imps


def check_zero_simd(sys_path: Path):
    out = run([str(LLVM_OBJDUMP), "-d", str(sys_path)]).stdout
    bad = []
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fmul|movi|ld1|st1)\b")
    for line in out.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t", 2)
        if len(parts) < 3:
            continue
        insn = parts[1].strip() + " " + parts[2].strip()
        if simd_re.search(insn):
            bad.append(line.strip())
    if bad:
        print(f"ERROR: Found {len(bad)} SIMD/FP instructions in {sys_path.name}!")
        for b in bad[:10]:
            print(" ", b)
        sys.exit(1)
    print(f"[PASS] Zero SIMD/FP instructions verified in {sys_path.name}")


def main():
    # 1. Host unit tests (via WSL gcc)
    test_c = BUILD_DIR / "test_o1disp.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra -I/mnt/f/WOA/jinghu_woa/v2_reboot/src "
        "/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/o1disp/test_o1disp.c "
        "-o /tmp/o1disp_host_test && /tmp/o1disp_host_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        sys.exit(p.returncode)
    print(p.stdout.decode("utf-8", "replace").strip())

    # 2. Import lib for ntoskrnl.exe
    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    run([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ntos_def}", f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}",
    ])

    # 3. Compile freestanding ARM64 KMDOD (-mgeneral-regs-only => zero SIMD)
    obj = BUILD_DIR / "o1disp.obj"
    sys_raw = BUILD_DIR / "o1disp_unsigned.sys"
    run([
        str(CLANG),
        "--target=aarch64-pc-windows-msvc",
        "-O2",
        "-ffreestanding",
        "-mgeneral-regs-only",
        "-fno-stack-protector",
        "-fno-stack-check",
        "-fno-builtin",
        "-Wall",
        "-Wextra",
        "-c",
        str(SRC_C),
        "-o",
        str(obj),
    ])

    run([
        str(LLD_LINK),
        "/dll",
        "/driver",
        "/nodefaultlib",
        "/subsystem:native",
        "/entry:DriverEntry",
        "/machine:arm64",
        "/base:0x140000000",
        str(obj),
        str(ntos_lib),
        f"/out:{sys_raw}",
    ])

    # 4. Verify imports against jinghu's exact Build 26200 ntoskrnl.exe + zero SIMD
    imps = read_imports(sys_raw)
    assert set(imps.keys()) == {"ntoskrnl.exe"}, f"Unexpected import DLLs: {imps.keys()}"
    ntos_exps = read_exports(REF_NTOS_EXE)
    missing = imps["ntoskrnl.exe"] - ntos_exps
    if missing:
        print("ERROR: Missing ntoskrnl.exe exports:", sorted(missing))
        sys.exit(1)
    print(f"[PASS] All {len(imps['ntoskrnl.exe'])} ntoskrnl.exe imports verified against jinghu Build 26200")
    check_zero_simd(sys_raw)

    # 5. Sign o1disp.sys, copy o1disp.inf, generate signed o1disp.cat
    out_sys = OUT_PKG / "o1disp.sys"
    out_inf = OUT_PKG / "o1disp.inf"
    out_cat = OUT_PKG / "o1disp.cat"
    out_sys.write_bytes(sys_raw.read_bytes())
    signer.sign_authenticode_sha256(out_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])

    print(f"[OK] o1disp.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
    print(f"[OK] o1disp.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")


if __name__ == "__main__":
    main()
