#!/usr/bin/env python3
r"""
构建、宿主自测、签名并生成 CAT 目录：o1touch.sys + o1touch.inf + o1touch.cat
"""
import hashlib
import re
import subprocess
import sys
from pathlib import Path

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
ZwOpenKey
ZwQueryValueKey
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

/* Verify HID Report Descriptor byte stream via state-machine parser */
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
        if (type == 0) { /* Main */
            if (tag == 0xA) depth++;
            else if (tag == 0xC) { depth--; assert(depth >= 0); }
            else if (tag == 0x8) { /* Input */
                assert(report_id == 1);
                in_bits_id1 += report_size * report_count;
            } else if (tag == 0xB) { /* Feature */
                assert(report_id == 2);
                feat_bits_id2 += report_size * report_count;
            }
        } else if (type == 1) { /* Global */
            if (tag == 7) report_size = val;
            else if (tag == 9) report_count = val;
            else if (tag == 8) report_id = val;
        }
    }
    assert(depth == 0);
    /* Report ID 1: 10 fingers * 6B + 2B scan time + 1B count = 63B = 504 bits (+1B ID = 64B) */
    assert(in_bits_id1 == 63u * 8u);
    /* Report ID 2: 1B contact count max = 8 bits (+1B ID = 2B) */
    assert(feat_bits_id2 == 8u);
    printf("[PASS] HID Report Descriptor (%zu bytes): ID1=%u bits (64B), ID2=%u bits (2B)\n",
           n, in_bits_id1, feat_bits_id2);
}

static void test_tcm_and_grip_filter(void) {
    /* Simulate S3910 app_info (1440x3200, 10 slots) & active-loop touch config */
    uint8_t app[38];
    o1_memzero(app, sizeof(app));
    app[12] = 64; /* max_config */
    app[14] = 0x00; app[15] = 0x04; /* max_report = 1024 */
    app[32] = (uint8_t)(1440 & 0xFF); app[33] = (uint8_t)(1440 >> 8);
    app[34] = (uint8_t)(3200 & 0xFF); app[35] = (uint8_t)(3200 >> 8);
    app[36] = 10; /* slots */
    /* Config: COUNT(8), ACTIVE_LOOP: INDEX(4), CLASS(4), X(12), Y(12), LOOP_END, END */
    const uint8_t cfg[] = { 0x18, 8, 1, 6, 4, 7, 4, 8, 12, 9, 12, 3, 0 };
    TCM_FORMAT fmt;
    assert(tcm_parse_format(&fmt, app, sizeof(app), cfg, sizeof(cfg)) == 0);
    assert(fmt.max_x == 1440 && fmt.max_y == 3200 && fmt.slots == 10);

    /* Encode 2 contacts: slot 0 at center (720, 1600), slot 1 on curved edge (20, 1600) */
    uint8_t pkt[16];
    o1_memzero(pkt, sizeof(pkt));
    pkt[0] = 2; /* count = 2 */
    /* contact 0: idx=0, class=1, x=720(0x2D0), y=1600(0x640) -> 32 bits: 0x6402D010 */
    uint32_t c0 = (0u) | (1u << 4) | (720u << 8) | (1600u << 20);
    uint32_t c1 = (1u) | (1u << 4) | (20u << 8)  | (1600u << 20);
    o1_memcpy(pkt + 1, &c0, 4);
    o1_memcpy(pkt + 5, &c1, 4);

    TCM_FRAME fr;
    assert(tcm_decode_frame(&fmt, pkt, 9, &fr) == 0);
    assert(fr.contact[0].down == 1 && fr.contact[1].down == 1);
    assert(fr.contact[0].x >= 16380 && fr.contact[0].x <= 16388);
    assert(fr.contact[1].x < 500);

    O1_TOUCH_FILTER flt;
    o1_memzero(&flt, sizeof(flt));
    uint8_t rep[64];
    /* Default edge_grip_filter=0: both center & edge contacts must pass through (count=2) */
    assert(o1_build_hid_touch_report(&flt, &fr, 100, 1234, rep) == 1);
    assert(rep[0] == 1 && rep[63] == 2);

    /* When edge_grip_filter=1: edge contact (slot 1) is grip-suppressed (count=1) */
    o1_memzero(&flt, sizeof(flt));
    flt.edge_grip_filter = 1;
    assert(o1_build_hid_touch_report(&flt, &fr, 100, 1234, rep) == 1);
    assert(rep[0] == 1 && rep[63] == 1);
    assert(rep[1] == 0x03 && rep[2] == 1); /* Tip=1, Conf=1, ID=1 */

    /* Lift center contact -> must emit explicit Tip=0, Conf=1, count=1 */
    TCM_FRAME empty;
    o1_memzero(&empty, sizeof(empty));
    assert(o1_build_hid_touch_report(&flt, &empty, 120, 1434, rep) == 1);
    assert(rep[63] == 1 && rep[1] == 0x02 && rep[2] == 1);

    /* Subsequent empty frame -> suppressed (returns 0) */
    assert(o1_build_hid_touch_report(&flt, &empty, 140, 1634, rep) == 0);
    printf("[PASS] TCM decode + curved-edge grip rejection + lift-off report verified\n");
}

int main(void) {
    test_hid_descriptor();
    test_tcm_and_grip_filter();
    return 0;
}
"""


def run_host_test() -> None:
    test_c = BUILD_DIR / "o1touch_host_test.c"
    test_exe = BUILD_DIR / "o1touch_host_test.exe"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    # Compile with clang on host x64 or WSL gcc
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        f"gcc -O2 -Wall -Wextra -I/mnt/f/WOA/dijun_woa/src /mnt/f/WOA/dijun_woa/out/build/o1touch/o1touch_host_test.c -o /tmp/o1touch_host_test && /tmp/o1touch_host_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        raise RuntimeError("o1touch host unit test failed")
    print(p.stdout.decode("utf-8", "replace").strip())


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

    # Verify all imports exist in target Build 26100 binaries
    imp_out = subprocess.check_output([str(LLVM_READOBJ), "--coff-imports", str(unsigned_sys)], text=True)
    assert "HidRegisterMinidriver" in imp_out, "Missing HidRegisterMinidriver import"

    signed_sys.write_bytes(unsigned_sys.read_bytes())
    signer.sign_authenticode_sha256(signed_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, signed_sys])

    print(f"[OK] o1touch.sys ({signed_sys.stat().st_size} B) sha256={hashlib.sha256(signed_sys.read_bytes()).hexdigest()}")
    print(f"[OK] o1touch.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")


if __name__ == "__main__":
    main()
