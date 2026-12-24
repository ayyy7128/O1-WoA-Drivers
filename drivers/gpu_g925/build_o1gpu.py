#!/usr/bin/env python3
r"""
Compile, host-test (including real jinghu mali_csffw.bin parse + LPAE + 16-qword PanVK submit packet),
verify Build 26200 ntoskrnl.exe imports + 0 SIMD instructions, sign, and build CAT catalog for
P1-C o1gpu.sys (ARM Immortalis-G925 MC16 / Mali CSF v13):
  F:\WOA\jinghu_woa\v2_reboot\out\p1_pkg\o1gpu\{o1gpu.sys, o1gpu.inf, o1gpu.cat}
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
SRC_C = ROOT / "src" / "o1gpu.c"
SRC_CTL_C = ROOT / "src" / "o1gpuctl.c"
SRC_INF = ROOT / "src" / "o1gpu.inf"
MALI_REF = ROOT.parent / "refs" / "UniXNU-xring-o1-common" / "drivers" / "XringMaliCsf"
MALI_CORE_C = MALI_REF / "XringMaliCsfCore.c"
MALI_KMD_C = MALI_REF / "XringMaliCsfKmdCore.c"
STOCK_FW = ROOT / "out" / "build" / "stock_p1" / "mali_csffw.bin"
REF_NTOS_EXE = ROOT / "out" / "build" / "stock_p1" / "ntoskrnl.exe"

OUT_PKG = ROOT / "out" / "p1_pkg" / "o1gpu"
BUILD_DIR = ROOT / "out" / "build" / "o1gpu"
OUT_PKG.mkdir(parents=True, exist_ok=True)
BUILD_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
IoAllocateMdl
IoAttachDeviceToDeviceStack
IoCreateDevice
IoCreateSymbolicLink
IoDeleteDevice
IoDeleteSymbolicLink
IoDetachDevice
IoFreeMdl
IofCallDriver
IofCompleteRequest
KeDelayExecutionThread
KeInitializeEvent
KeInitializeMutex
KeQueryPerformanceCounter
KeReleaseMutex
KeRevertToUserGroupAffinityThread
KeSetEvent
KeSetSystemGroupAffinityThread
KeStallExecutionProcessor
KeWaitForSingleObject
MmAllocateContiguousMemorySpecifyCache
MmBuildMdlForNonPagedPool
MmFreeContiguousMemorySpecifyCache
MmGetPhysicalAddress
MmMapIoSpace
MmMapLockedPagesSpecifyCache
MmUnmapIoSpace
MmUnmapLockedPages
ObDereferenceObject
ObReferenceObjectByHandle
PoCallDriver
PoStartNextPowerIrp
PsCreateSystemThread
PsTerminateSystemThread
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwReadFile
ZwWriteFile
"""

KERNEL32_DEF = """LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateEventW
CreateFileW
DeviceIoControl
ExitProcess
FreeLibrary
GetCommandLineW
GetLastError
GetProcAddress
GetStdHandle
LoadLibraryA
QueryPerformanceCounter
QueryPerformanceFrequency
ResetEvent
Sleep
WaitForSingleObject
WriteFile
"""

HOST_TEST_C = r"""
#define O1GPU_HOST_TEST 1
#include "o1gpu.c"
#include "o1gpu_v13_cs.h"
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>

static void test_real_jinghu_fw_parse(void) {
    FILE *f = fopen("/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/stock_p1/mali_csffw.bin", "rb");
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    assert(sz == 307200);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);

    xring_mali_fw_info_t info;
    assert(xring_mali_fw_parse(buf, (size_t)sz, 1, &info) == XRING_MALI_OK);
    assert(info.section_count == 9u);
    assert(info.mapped_pages_non_prot == 240u);
    assert(info.shared_section_idx == 8);
    assert(info.sections[8].va_start == 0x04000000u);
    free(buf);
    printf("[PASS] jinghu stock mali_csffw.bin (307200 B): 9 sections, 240 pages, shared VA 0x04000000\n");
}

static void test_lpae_and_submit_packet(void) {
    static uint8_t pt_mem[16 * 4096] __attribute__((aligned(4096)));
    xring_mali_lpae_ctx_t lpae;
    assert(xring_mali_lpae_init(&lpae, pt_mem, 0x80000000ULL, 16u) == XRING_MALI_OK);
    xring_mali_map_attr_t rw = { 1, 1, 0, MALI_MEMATTR_IDX_NON_CACHEABLE, 0 };
    assert(xring_mali_lpae_map_page(&lpae, 0x10010000ULL, 0x90001000ULL, rw) == XRING_MALI_OK);
    uint64_t pa = 0, pte = 0;
    assert(xring_mali_lpae_translate(&lpae, 0x10010000ULL, &pa, &pte) == XRING_MALI_OK);
    assert(pa == 0x90001000ULL);
    assert(xring_mali_lpae_unmap_page(&lpae, 0x10010000ULL) == XRING_MALI_OK);

    uint64_t pkt[16];
    assert(xring_mali_cs_encode_submit_packet(pkt, 128u, 0x10020000ULL, 32u, 1u, 0x10010080ULL, 0x0000000100000001ULL) == XRING_MALI_OK);
    assert(xring_mali_calc_memrepair_mask(0x5770677ULL) != 0u);
    assert(o1g_verify_selftest_words(0x56494F4CU, 0x494E3942U, 0x1337C0DEU, 0x44444444U,
                                     0xCA119B03U, 0xCAFEBABFU, 0x0000000100000001ULL, 0U) == 1);
    assert(o1g_verify_selftest_words(0x56494F4CU, 0x494E3942U, 0x1337C0DEU, 0x44444444U,
                                     0xCA119B03U, 0xCAFEBABFU, 0x0000000100000001ULL, 1U) == 0);
    printf("[PASS] 48-bit LPAE map/translate/unmap, 16-qword PanVK submit packet & MEMREPAIR mask verified\n");
}

static void test_stage_g2_kmd_helpers(void) {
    assert(sizeof(O1GPU_BO_CPU_MAP_REPLY) == 24u);
    assert(sizeof(O1GPU_BO_CPU_UNMAP) == 24u);
    assert(sizeof(O1GPU_GROUP_CREATE_REPLY) == 40u);
    assert(sizeof(O1GPU_DIAG) == 96u);
    assert(sizeof(XringMaliAbiDeviceInfo) == 184u);

    /* Doorbells DB1..DB23: never DB0 (MCU), unique per subqueue inside every CSG */
    for (uint32_t s = 0; s < 8u; ++s) {
        uint32_t seen[4];
        for (uint32_t q = 0; q < 4u; ++q) {
            uint32_t db = o1g_csg_subq_db(s, q);
            assert(db >= 1u && db <= 23u);
            for (uint32_t p = 0; p < q; ++p) assert(seen[p] != db);
            seen[q] = db;
        }
        uint64_t va = o1g_as0_slot_base_va(s);
        assert(va == 0x04020000ULL + (uint64_t)s * 0x40000ULL);
        assert(va + 0x40000ULL <= 0x04220000ULL);
    }

    /* LRU AS1..AS7 eviction when 8 clients compete for 7 hardware AS slots */
    xring_mali_lru_pool_t as_pool;
    assert(xring_mali_lru_init(&as_pool, XRING_MALI_HW_USER_AS_FIRST, 7u) == XRING_MALI_OK);
    for (uint64_t cid = 1; cid <= 7; ++cid) {
        uint32_t hw = 0; int res = 0; uint64_t ev = 0;
        assert(xring_mali_lru_acquire(&as_pool, cid, &hw, &res, &ev) == XRING_MALI_OK);
        assert(hw >= 1u && hw <= 7u && res == 0 && ev == 0ULL);
    }
    /* Touch client 1 so client 2 becomes LRU victim */
    {
        uint32_t hw = 0; int res = 0; uint64_t ev = 0;
        assert(xring_mali_lru_acquire(&as_pool, 1ULL, &hw, &res, &ev) == XRING_MALI_OK);
        assert(res == 1 && ev == 0ULL);
    }
    {
        uint32_t hw = 0; int res = 0; uint64_t ev = 0;
        assert(xring_mali_lru_acquire(&as_pool, 8ULL, &hw, &res, &ev) == XRING_MALI_OK);
        assert(res == 0 && ev == 2ULL);
    }
    printf("[PASS] Stage G2 ABI v2 structs, DB1..23 spread, AS0 slot windows & AS1..7 LRU eviction verified\n");
}

static void test_v13_compute_cs_and_shaders(void) {
    /* Verify Mali Arch v13 CS instruction bit-encodings against v13.xml */
    assert(o1g_v13_cs_req_resource(1, 0, 0, 0) == 0x2200000000000001ULL);
    assert(o1g_v13_cs_req_resource(0, 0, 0, 0) == 0x2200000000000000ULL);
    assert(o1g_v13_cs_set_sb_entry(0, 0) == 0x1700000000000000ULL);
    assert(o1g_v13_cs_run_compute(1, O1G_V13_TASK_AXIS_X, 0, 0, 0, 0, 0) == 0x0400000000000001ULL);
    assert(o1g_v13_cs_run_compute(8, O1G_V13_TASK_AXIS_Y, 0, 0, 0, 0, 0) == 0x0400000000004008ULL);

    /* Verify WG_SIZE packing: (64, 1, 1) => 63; (8, 8, 1) => 7 | (7 << 10) */
    assert(o1g_v13_pack_wg_size(64u, 1u, 1u, 0u) == 63u);
    assert(o1g_v13_pack_wg_size(8u, 8u, 1u, 0u) == (7u | (7u << 10)));

    /* Verify SPD & TSD packing */
    uint32_t spd[8], tsd[8];
    o1g_v13_pack_spd_compute(spd, 0x0000000010100000ULL, O1G_V13_PRELOAD_GLOBAL_ID_X, O1G_V13_REG_ALLOC_64_PER_THREAD);
    assert(spd[0] == (8u | (1u << 4)));
    assert(spd[1] == 0x1000u);
    assert(spd[2] == 0x10100000u && spd[3] == 0u);
    o1g_v13_pack_tsd_empty(tsd);
    assert(tsd[0] == 0u && tsd[1] == 0x1Fu);

    /* Verify full 18-qword compute dispatch CS & FAU[63:56] slot count in r9 */
    uint64_t cs[O1G_V13_COMPUTE_DISPATCH_QWORDS];
    uint32_t n = o1g_v13_emit_compute_dispatch(
        cs, 0ULL, 0x10110080ULL, 2u, 0x10110000ULL, 0x10110040ULL,
        8u, 8u, 1u, 128u, 128u, 1u, 8u, O1G_V13_TASK_AXIS_Y);
    assert(n == O1G_V13_COMPUTE_DISPATCH_QWORDS);
    /* cs[2] is MOVE32 r9, (2 << 24) */
    assert(cs[2] == xring_mali_cs_move32(9u, 0x02000000u));
    assert(cs[15] == 0x0400000000004008ULL);

    /* Verify assembled Valhall shader terminators (NOP.wait0 + NOP.end) */
    assert(g_o1g_valhall_compute_verify_1d[5] == 0x0800C00000000000ULL);
    assert(g_o1g_valhall_compute_verify_1d[6] == 0x7800C00000000000ULL);
    assert(g_o1g_valhall_render_2d_bgra[14] == 0x0800C00000000000ULL);
    assert(g_o1g_valhall_render_2d_bgra[15] == 0x7800C00000000000ULL);
    printf("[PASS] Mali v13 RUN_COMPUTE/SPD/TSD/FAU encoders & Valhall 5th-Gen shader binaries verified\n");
}

int main(void) {
    test_real_jinghu_fw_parse();
    test_lpae_and_submit_packet();
    test_stage_g2_kmd_helpers();
    test_v13_compute_cs_and_shaders();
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
    assert STOCK_FW.exists(), f"Missing stock firmware: {STOCK_FW}"

    # 1. Host unit tests via WSL gcc (linking real XringMaliCsfCore.c + XringMaliCsfKmdCore.c)
    test_c = BUILD_DIR / "test_o1gpu.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra "
        "-I/mnt/f/WOA/jinghu_woa/v2_reboot/src "
        "-I/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf "
        "/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/o1gpu/test_o1gpu.c "
        "/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf/XringMaliCsfCore.c "
        "/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf/XringMaliCsfKmdCore.c "
        "-o /tmp/o1gpu_host_test && /tmp/o1gpu_host_test"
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

    # 3. Compile freestanding ARM64 objects (-mgeneral-regs-only => zero SIMD)
    cflags = [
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
        f"-I{MALI_REF}",
        "-c",
    ]
    obj_gpu  = BUILD_DIR / "o1gpu.obj"
    obj_core = BUILD_DIR / "XringMaliCsfCore.obj"
    obj_kmd  = BUILD_DIR / "XringMaliCsfKmdCore.obj"
    run(cflags + [str(SRC_C), "-o", str(obj_gpu)])
    run(cflags + [str(MALI_CORE_C), "-o", str(obj_core)])
    run(cflags + [str(MALI_KMD_C), "-o", str(obj_kmd)])

    sys_raw = BUILD_DIR / "o1gpu_unsigned.sys"
    run([
        str(LLD_LINK),
        "/dll",
        "/driver",
        "/nodefaultlib",
        "/subsystem:native",
        "/entry:DriverEntry",
        "/machine:arm64",
        "/base:0x140000000",
        str(obj_gpu),
        str(obj_core),
        str(obj_kmd),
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

    # 5. Sign o1gpu.sys, copy o1gpu.inf, generate signed o1gpu.cat
    out_sys = OUT_PKG / "o1gpu.sys"
    out_inf = OUT_PKG / "o1gpu.inf"
    out_cat = OUT_PKG / "o1gpu.cat"
    out_sys.write_bytes(sys_raw.read_bytes())
    signer.sign_authenticode_sha256(out_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])

    print(f"[OK] o1gpu.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
    print(f"[OK] o1gpu.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")

    # 6. Build freestanding ARM64 userspace CLI & Stage G2 verifier: out/p1_pkg/o1gpuctl.exe
    k32_def = BUILD_DIR / "kernel32.def"
    k32_lib = BUILD_DIR / "kernel32.lib"
    k32_def.write_text(KERNEL32_DEF, encoding="ascii")
    run([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{k32_def}", f"/out:{BUILD_DIR / 'k32_dummy.dll'}", f"/implib:{k32_lib}",
    ])
    uflags = [
        str(CLANG),
        "--target=aarch64-pc-windows-msvc",
        "-O2",
        "-ffreestanding",
        "-fno-stack-protector",
        "-fno-stack-check",
        "-fno-builtin",
        "-Wall",
        "-Wextra",
        f"-I{MALI_REF}",
        f"-I{ROOT / 'src'}",
        "-c",
    ]
    obj_ctl = BUILD_DIR / "o1gpuctl.obj"
    obj_ctl_core = BUILD_DIR / "XringMaliCsfCore_user.obj"
    run(uflags + [str(SRC_CTL_C), "-o", str(obj_ctl)])
    run(uflags + [str(MALI_CORE_C), "-o", str(obj_ctl_core)])

    out_ctl = ROOT / "out" / "p1_pkg" / "o1gpuctl.exe"
    run([
        str(LLD_LINK),
        "/nodefaultlib",
        "/subsystem:console",
        "/entry:o1gpuctl_entry",
        "/machine:arm64",
        str(obj_ctl),
        str(obj_ctl_core),
        str(k32_lib),
        f"/out:{out_ctl}",
    ])
    ctl_hdr = run([str(LLVM_READOBJ), "--file-headers", str(out_ctl)]).stdout
    assert "IMAGE_FILE_MACHINE_ARM64" in ctl_hdr, f"Not ARM64 PE: {out_ctl}"
    ctl_imps = read_imports(out_ctl)
    assert set(ctl_imps.keys()) == {"kernel32.dll"}, f"Unexpected o1gpuctl.exe imports: {ctl_imps}"
    print(f"[OK] o1gpuctl.exe ({out_ctl.stat().st_size} B) imports={sorted(ctl_imps['kernel32.dll'])} sha256={hashlib.sha256(out_ctl.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
