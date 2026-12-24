#!/usr/bin/env python3
r"""
Build & 7-gate offline verifier for Stage B: o1gpu_wddm (WDDM 2.5 Render-Only + Mali CSF v13 Core):
  Output: F:\WOA\jinghu_woa\v2_reboot\out\p1_pkg\o1gpu_wddm\{o1gpu.sys, o1gpu.inf, o1gpu.cat}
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
SRC_C = ROOT / "src" / "o1gpu_wddm.c"
SRC_MALI_C = ROOT / "src" / "o1gpu.c"
SRC_INF = ROOT / "src" / "o1gpu_wddm.inf"
MALI_REF = ROOT.parent / "refs" / "UniXNU-xring-o1-common" / "drivers" / "XringMaliCsf"
MALI_CORE_C = MALI_REF / "XringMaliCsfCore.c"
MALI_KMD_C = MALI_REF / "XringMaliCsfKmdCore.c"
REF_NTOS_EXE = ROOT / "out" / "build" / "stock_p1" / "ntoskrnl.exe"

OUT_PKG = ROOT / "out" / "p1_pkg" / "o1gpu_wddm"
BUILD_DIR = ROOT / "out" / "build" / "o1gpu_wddm"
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
ExEventObjectType DATA
ExFreePoolWithTag
IoAllocateMdl
IoBuildDeviceIoControlRequest
IoFreeMdl
IoGetDeviceObjectPointer
IofCallDriver
KeAcquireSpinLockRaiseToDpc
KeDelayExecutionThread
KeGetCurrentIrql
KeGetCurrentThread
KeInitializeEvent
KeInitializeMutex
KeInitializeSpinLock
KeQueryPerformanceCounter
KeReleaseMutex
KeReleaseSpinLock
KeResetEvent
KeRevertToUserGroupAffinityThread
KeSetEvent
KeSetPriorityThread
KeSetSystemGroupAffinityThread
KeStackAttachProcess
KeStallExecutionProcessor
KeUnstackDetachProcess
KeWaitForMultipleObjects
KeWaitForSingleObject
MmAllocateContiguousMemorySpecifyCache
MmBuildMdlForNonPagedPool
MmFreeContiguousMemorySpecifyCache
MmGetPhysicalAddress
MmMapIoSpace
MmMapLockedPagesSpecifyCache
MmProbeAndLockPages
MmUnlockPages
MmUnmapIoSpace
MmUnmapLockedPages
ObDereferenceObject
ObfReferenceObject
ObOpenObjectByPointer
ObReferenceObjectByHandle
ObReferenceObjectByPointer
PsCreateSystemThread
PsGetCurrentProcess
PsTerminateSystemThread
RtlInitUnicodeString
ZwAllocateVirtualMemory
ZwClose
ZwCreateEvent
ZwCreateFile
ZwLoadDriver
ZwQuerySystemInformation
ZwReadFile
ZwWaitForSingleObject
ZwWriteFile
"""

HOST_TEST_C = r"""
#define O1GPU_HOST_TEST 1
#include "o1gpu_wddm.c"
#include <stdio.h>
#include <string.h>
#include <assert.h>

int main(void) {
    assert(sizeof(O1W_DRIVER_INIT_DATA) == 0x490u);
    assert(sizeof(O1GPU_ESCAPE_HDR) == 32u);
    assert(sizeof(O1GPU_WDDM_SUBMIT_PKT) == 48u);
    assert(sizeof(O1GPU_DIAG) == 96u);

    uint8_t qai0[12];
    memset(qai0, 0, sizeof(qai0));
    assert(o1gw_fill_renderonly_umdriverprivate(qai0, sizeof(qai0)) == 1);
    assert(*(uint32_t *)(qai0 + 0) == 2u && *(uint32_t *)(qai0 + 4) == 0x2500u && *(uint32_t *)(qai0 + 8) == 1u);

    uint8_t qai1[584];
    memset(qai1, 0, sizeof(qai1));
    assert(o1gw_fill_renderonly_drivercaps(qai1, 583u, 3u) == 0);
    assert(o1gw_fill_renderonly_drivercaps(qai1, 584u, 3u) == 1);
    assert(*(uint32_t *)(qai1 + 0x03Cu) == 0x12u);       /* FlipOnVSyncMmIo | FlipIndependent (0x1400e9dc4) */
    assert(*(uint32_t *)(qai1 + 0x044u) == 0x8078u);     /* GpuMmuSupported (bit 6 ON, bit 7 IoMmu OFF -> no ExShareAddressSpaceWithDevice!) */
    assert(*(uint16_t *)(qai1 + 0x218u) == 0x0001u);     /* SupportNonVGA=1, SupportSmoothRotation=0 */
    assert(*(uint16_t *)(qai1 + 0x21Au) == 0x0101u);     /* BasicRender.sys 0x1400024b0 verbatim */
    assert(*(uint32_t *)(qai1 + 0x04Cu) == 3u);          /* 3 nodes: 3D, Copy, Compute */
    assert(*(uint32_t *)(qai1 + 0x150u) == 0x2500u);     /* WDDM 2.5 Virtual */

    uint8_t qai13[24];
    assert(o1gw_fill_gpummucaps(qai13, 23u) == 0);
    assert(o1gw_fill_gpummucaps(qai13, 24u) == 1);
    assert(*(uint32_t *)(qai13 + 0x00u) == 0u);          /* Flags = 0 */
    assert(*(uint32_t *)(qai13 + 0x04u) == 0u);          /* CPU_VIRTUAL */
    assert(*(uint32_t *)(qai13 + 0x08u) == 39u);         /* VirtualAddressBitCount = 39 */
    assert(*(uint32_t *)(qai13 + 0x10u) == 3u);          /* PageTableLevelCount = 3 */

    uint32_t sum_bits = 0u;
    for (uint32_t lvl = 0u; lvl < 3u; ++lvl) {
        uint8_t qai14[20];
        assert(o1gw_fill_pagetableleveldesc(qai14, 19u, lvl) == 0);
        assert(o1gw_fill_pagetableleveldesc(qai14, 20u, lvl) == 1);
        sum_bits += *(uint32_t *)(qai14 + 0x00u);
        assert(*(uint32_t *)(qai14 + 0x04u) == 0u);      /* SystemMemory */
        assert(*(uint32_t *)(qai14 + 0x08u) == 0u);      /* SystemMemory */
        assert(*(uint32_t *)(qai14 + 0x0Cu) == 4096u);
        assert(*(uint32_t *)(qai14 + 0x10u) == 4096u);
    }
    assert(sum_bits == 39u - 12u);
    assert(o1gw_fill_pagetableleveldesc(qai13, 20u, 3u) == 0);

    uint8_t seg_desc[64], qai11[40];
    memset(seg_desc, 0, sizeof(seg_desc));
    memset(qai11, 0, sizeof(qai11));
    *(uint8_t **)(qai11 + 8) = seg_desc;
    assert(o1gw_fill_renderonly_segment(O1W_QAI_QUERYSEGMENT4, qai11, sizeof(qai11), 0x400000000ULL) == 1);
    assert(*(uint32_t *)(seg_desc + 0) == 0x00080415u);  /* Exact BasicRender.sys 0x1400022f8 (WDDM >= 2.0 0x5013) */

    uint8_t qai24[44], qai25[53], qai26[28], qai27[128];
    assert(o1gw_fill_g925_node_perfdata(qai24, 43u, 0u) == 0);
    assert(o1gw_fill_g925_node_perfdata(qai24, 44u, 0u) == 1);
    assert(*(uint64_t *)(qai24 + 0x00u) == 1392000000ULL);
    assert(o1gw_fill_g925_adapter_perfdata(qai25, 52u) == 0);
    assert(o1gw_fill_g925_adapter_perfdata(qai25, 53u) == 1);
    assert(*(uint32_t *)(qai25 + 0x30u) == O1W_PERF_ADAPTER_TEMP_DECI_C);
    assert(o1w_fill_qai_adapter_perfdata_caps(qai26, sizeof(qai26)) == 1);
    assert(o1w_fill_qai_gpuversion(qai27, sizeof(qai27)) == 1);
    printf("[PASS] o1gpu_wddm WDDM 2.5 Render-Only 1168B/584B QAI & G925 PerfData/Escape ABI verified\n");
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
    return {l.split(":", 1)[1].strip() for l in out.splitlines() if l.strip().startswith("Name:")}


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
            imps[cur].add(s.split(":", 1)[1].strip().split()[0])
    return imps


def check_zero_simd(sys_path: Path):
    out = run([str(LLVM_OBJDUMP), "-d", str(sys_path)]).stdout
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fmul|movi|ld1|st1)\b")
    bad = []
    for line in out.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t", 2)
        if len(parts) < 3:
            continue
        if simd_re.search(parts[1].strip() + " " + parts[2].strip()):
            bad.append(line.strip())
    if bad:
        print(f"ERROR: Found {len(bad)} SIMD/FP instructions in {sys_path.name}!")
        for b in bad[:10]:
            print(" ", b)
        sys.exit(1)
    print(f"[PASS] Zero SIMD/FP instructions verified in {sys_path.name}")


def check_pe_reloc(sys_path: Path):
    hdr = run([str(LLVM_READOBJ), "--file-headers", "--coff-basereloc", str(sys_path)]).stdout
    assert "IMAGE_FILE_DLL (0x2000)" in hdr, "Missing IMAGE_FILE_DLL"
    assert "IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE (0x40)" in hdr, "Missing DYNAMIC_BASE"
    relocs = len(re.findall(r"Type:\s*DIR64", hdr))
    assert relocs > 0, "Zero DIR64 relocations"
    print(f"[PASS] PE IMAGE_FILE_DLL + DYNAMIC_BASE + .reloc ({relocs} DIR64 entries)")


def main():
    test_c = BUILD_DIR / "test_o1gpu_wddm.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra "
        "-I/mnt/f/WOA/jinghu_woa/v2_reboot/src "
        "-I/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf "
        "/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/o1gpu_wddm/test_o1gpu_wddm.c "
        "/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf/XringMaliCsfCore.c "
        "/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf/XringMaliCsfKmdCore.c "
        "-o /tmp/o1gpu_wddm_test && /tmp/o1gpu_wddm_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        sys.exit(p.returncode)
    print(p.stdout.decode("utf-8", "replace").strip())

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    run([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ntos_def}", f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}",
    ])

    cflags = [
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-mgeneral-regs-only", "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
        f"-I{ROOT / 'src'}", f"-I{MALI_REF}",
    ]
    obj_wddm = BUILD_DIR / "o1gpu_wddm.obj"
    obj_mali = BUILD_DIR / "o1gpu_mali_core.obj"
    obj_core = BUILD_DIR / "XringMaliCsfCore.obj"
    obj_kmd = BUILD_DIR / "XringMaliCsfKmdCore.obj"
    run(cflags + ["-c", str(SRC_C), "-o", str(obj_wddm)])
    run(cflags + ["-DO1GPU_WDDM_MODE=1", "-c", str(SRC_MALI_C), "-o", str(obj_mali)])
    run(cflags + ["-c", str(MALI_CORE_C), "-o", str(obj_core)])
    run(cflags + ["-c", str(MALI_KMD_C), "-o", str(obj_kmd)])

    unsigned_sys = BUILD_DIR / "o1gpu_wddm_unsigned.sys"
    run([
        str(LLD_LINK), "/driver", "/dll", "/fixed:no", "/dynamicbase",
        "/subsystem:native", "/entry:DriverEntry", "/machine:arm64",
        "/nodefaultlib", "/base:0x140000000",
        f"/out:{unsigned_sys}",
        str(obj_wddm), str(obj_mali), str(obj_core), str(obj_kmd), str(ntos_lib),
    ])

    check_zero_simd(unsigned_sys)
    check_pe_reloc(unsigned_sys)

    imps = read_imports(unsigned_sys)
    assert set(imps.keys()) == {"ntoskrnl.exe"}, f"Unexpected DLL imports: {imps}"
    stock_exps = read_exports(REF_NTOS_EXE)
    missing = sorted(imps["ntoskrnl.exe"] - stock_exps)
    assert not missing, f"Missing ntoskrnl.exe exports in Build 26200: {missing}"
    print(f"[PASS] All {len(imps['ntoskrnl.exe'])} ntoskrnl.exe imports verified against jinghu Build 26200")

    out_sys = OUT_PKG / "o1gpu.sys"
    out_inf = OUT_PKG / "o1gpu.inf"
    out_cat = OUT_PKG / "o1gpu.cat"
    out_sys.write_bytes(unsigned_sys.read_bytes())
    signer.sign_authenticode_sha256(out_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
    sys_sha = hashlib.sha256(out_sys.read_bytes()).hexdigest()
    print(f"[OK] WDDM 2.5 Render-Only o1gpu.sys ({out_sys.stat().st_size} B) sha256={sys_sha}")
    print(f"[OK] o1gpu.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")
    print("=== ALL STAGE B WDDM 2.5 RENDER-ONLY GATES PASSED ===")


if __name__ == "__main__":
    main()
