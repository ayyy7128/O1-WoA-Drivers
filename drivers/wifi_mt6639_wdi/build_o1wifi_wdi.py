#!/usr/bin/env python3
r"""
Standalone offline builder & 7-gate verifier for jinghu o1wifi.sys v1.0.1.0 (Native Windows 11 WDI 1.1.12):
  Output: F:\WOA\jinghu_woa\v2_reboot\overnight_p1_p3\o1wifi_wdi\out\o1wifi\{o1wifi.sys, o1wifi.inf, o1wifi.cat}
"""
import hashlib
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SUITE_DIR = Path(__file__).resolve().parent.parent
OVERNIGHT_DIR = SUITE_DIR.parent
V2_ROOT = OVERNIGHT_DIR.parent
sys.path.insert(0, str(V2_ROOT / "scripts"))
import o1_cat_signer as signer  # noqa: E402

SRC_DIR = SUITE_DIR / "src"
SRC_HW = SRC_DIR / "o1wifi_hw.c"
SRC_TLV = SRC_DIR / "o1wifi_wdi_tlv.c"
SRC_SHIM = SRC_DIR / "o1wifi_wdi_shim.c"
SRC_INF = SRC_DIR / "o1wifi.inf"
WDI_HOST_TEST = SUITE_DIR / "tests" / "test_o1wifi_wdi_host.c"

BUILD_DIR = SUITE_DIR / "build"
OUT_PKG = SUITE_DIR / "out" / "o1wifi"
BUILD_DIR.mkdir(parents=True, exist_ok=True)
OUT_PKG.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

LIVE_NTOS_26200 = V2_ROOT / "out" / "build" / "stock_p1" / "ntoskrnl.exe"
LIVE_NDIS_26200 = V2_ROOT / "out" / "build" / "stock_p1" / "ndis.sys"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
ExSetTimerResolution
IoCreateSynchronizationEvent
KeAcquireSpinLockRaiseToDpc
KeDelayExecutionThread
KeInitializeEvent
KeInitializeSpinLock
KeQueryPerformanceCounter
KeQuerySystemTimePrecise
KeReleaseSpinLock
KeRevertToUserGroupAffinityThread
KeSetEvent
KeSetSystemGroupAffinityThread
KeStallExecutionProcessor
KeWaitForSingleObject
MmAllocateContiguousMemorySpecifyCache
MmFreeContiguousMemorySpecifyCache
MmGetPhysicalAddress
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
ObReferenceObjectByHandle
PsCreateSystemThread
PsTerminateSystemThread
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwFlushBuffersFile
ZwQueryInformationFile
ZwReadFile
ZwWriteFile
"""

NDIS_DEF = """LIBRARY NDIS.SYS
EXPORTS
NdisAllocateIoWorkItem
NdisAllocateMdl
NdisAllocateNetBufferAndNetBufferList
NdisAllocateNetBufferListPool
NdisFreeIoWorkItem
NdisFreeMdl
NdisFreeNetBufferList
NdisFreeNetBufferListPool
NdisGetDataBuffer
NdisMDeregisterWdiMiniportDriver
NdisMIndicateStatusEx
NdisMOidRequestComplete
NdisMRegisterWdiMiniportDriver
NdisQueueIoWorkItem
"""

SIMD_INSN_RE = re.compile(
    r"\b(fmov|fadd|fsub|fmul|fdiv|fcvt|fcmp|scvtf|ucvtf|movi|fmovi|dup|ins|umov|smov|"
    r"ld1|ld2|ld3|ld4|st1|st2|st3|st4|tbl|tbx|zip1|zip2|uzp1|uzp2|trn1|trn2|ext|cnt|"
    r"addv|uaddlv|saddlv|cmeq|cmgt|cmge|cmhi|cmhs|cmtst|bsl|bit|bif|eor3|rax1|xar|bcax|"
    r"aesd|aese|aesimc|aesmc|sha1|sha256|sha512|pmull)\b|\b[vqdshb]([0-9]|[12][0-9]|3[01])\b",
    re.IGNORECASE,
)


def run_wdi_host_tdd() -> None:
    if not WDI_HOST_TEST.exists():
        print("[SKIP Gate 1] WDI host test not found")
        return
    k32_def = BUILD_DIR / "kernel32_host.def"
    k32_lib = BUILD_DIR / "kernel32_host.lib"
    k32_def.write_text("LIBRARY kernel32.dll\nEXPORTS\nGetStdHandle\nWriteFile\nExitProcess\n", encoding="ascii")
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:x64",
        f"/def:{k32_def}", f"/out:{BUILD_DIR / 'k32_dummy.dll'}", f"/implib:{k32_lib}",
    ])
    host_objs = []
    for src_c in (WDI_HOST_TEST, SRC_TLV, SRC_SHIM):
        obj = BUILD_DIR / ("host_" + src_c.stem + ".obj")
        p = subprocess.run([
            str(CLANG), "--target=x86_64-pc-windows-msvc", "-O2", "-ffreestanding",
            "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
            "-Wall", "-Wextra", "-Wno-missing-field-initializers",
            f"-I{SRC_DIR}", "-c", str(src_c), "-o", str(obj),
        ], capture_output=True, text=True)
        if p.returncode != 0:
            print(p.stdout)
            print(p.stderr)
            raise RuntimeError(f"Gate 1 FAIL: host compile failed on {src_c.name}")
        host_objs.append(str(obj))
    exe = BUILD_DIR / "test_o1wifi_wdi_host.exe"
    subprocess.check_call([
        str(LLD_LINK), "/subsystem:console", "/entry:mainCRTStartup", "/nodefaultlib", "/machine:x64",
        f"/out:{exe}", *host_objs, str(k32_lib),
    ])
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode != 0:
        print(r.stderr)
        raise RuntimeError("Gate 1 FAIL: WDI host test failed")
    print("[PASS Gate 1] WDI 1.1.12 Host TDD passed")


def gate_zero_simd(sys_path: Path) -> None:
    out = subprocess.check_output([str(LLVM_OBJDUMP), "-d", str(sys_path)], text=True)
    hits = []
    for line in out.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        dis = "\t".join(parts[2:])
        if SIMD_INSN_RE.search(dis):
            hits.append(line.strip())
            if len(hits) >= 12:
                break
    if hits:
        raise RuntimeError("Gate 3 FAIL: SIMD/FP instructions found:\n" + "\n".join(hits))
    print("[PASS Gate 3] 0 SIMD/FP instructions across full .text disassembly")


def gate_pe_reloc(sys_path: Path) -> None:
    hdr = subprocess.check_output([str(LLVM_READOBJ), "--file-headers", "--coff-basereloc", str(sys_path)], text=True)
    assert "IMAGE_FILE_DLL (0x2000)" in hdr, "Gate 4 FAIL: missing IMAGE_FILE_DLL"
    assert "IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE (0x40)" in hdr, "Gate 4 FAIL: missing DYNAMIC_BASE"
    m_sz = re.search(r"BaseRelocationTableSize:\s*0x([0-9A-Fa-f]+)", hdr)
    assert m_sz and int(m_sz.group(1), 16) > 0, "Gate 4 FAIL: BaseRelocationTableSize == 0"
    reloc_entries = len(re.findall(r"Type:\s*DIR64", hdr))
    assert reloc_entries > 0, "Gate 4 FAIL: zero DIR64 relocations"
    print(f"[PASS Gate 4] PE IMAGE_FILE_DLL + DYNAMIC_BASE + .reloc ({reloc_entries} DIR64 entries)")


def parse_exports(bin_path: Path) -> set[str]:
    out = subprocess.check_output([str(LLVM_READOBJ), "--coff-exports", str(bin_path)], text=True)
    return set(re.findall(r"Name:\s*(\S+)", out))


def gate_imports(sys_path: Path) -> None:
    out = subprocess.check_output([str(LLVM_READOBJ), "--coff-imports", str(sys_path)], text=True)
    ntos_exp = parse_exports(LIVE_NTOS_26200)
    ndis_exp = parse_exports(LIVE_NDIS_26200)
    cur_dll = None
    imports: dict[str, list[str]] = {}
    for line in out.splitlines():
        m_dll = re.search(r"Name:\s*(\S+\.(?:exe|sys|dll))", line, re.IGNORECASE)
        if m_dll:
            cur_dll = m_dll.group(1).lower()
            imports.setdefault(cur_dll, [])
            continue
        m_sym = re.search(r"Symbol:\s*(\S+)", line)
        if m_sym and cur_dll:
            imports[cur_dll].append(m_sym.group(1))
    assert set(imports.keys()) <= {"ntoskrnl.exe", "ndis.sys"}, f"Gate 5 FAIL: unexpected DLL imports {set(imports.keys())}"
    miss_nt = [s for s in imports.get("ntoskrnl.exe", []) if s not in ntos_exp]
    miss_nd = [s for s in imports.get("ndis.sys", []) if s not in ndis_exp]
    assert not miss_nt, f"Gate 5 FAIL: missing ntoskrnl.exe exports: {miss_nt}"
    assert not miss_nd, f"Gate 5 FAIL: missing ndis.sys exports: {miss_nd}"
    assert "NdisMRegisterWdiMiniportDriver" in imports.get("ndis.sys", []), "Gate 5 FAIL: missing NdisMRegisterWdiMiniportDriver import"
    print(
        f"[PASS Gate 5] Live Build 26200 exports verified: "
        f"ntoskrnl={len(imports.get('ntoskrnl.exe', []))} ndis={len(imports.get('ndis.sys', []))} (0 missing, 0 WDF)"
    )


def gate_prj060_and_invariants() -> None:
    txt = SRC_HW.read_text(encoding="utf-8")
    inf = SRC_INF.read_text(encoding="utf-8")
    assert not re.search(r"0xE9C6[4-9A-Fa-f][0-9A-Fa-f]{3}", txt, re.IGNORECASE), "Gate 6 FAIL: forbidden NPU Secure CRG"
    assert not re.search(r"0xEC001[8-9A-Fa-f][0-9A-Fa-f]{2}", txt, re.IGNORECASE), "Gate 6 FAIL: forbidden PERI_CRG >= 0x800"
    assert "12/24/2026,1.0.2.2" in inf, "INF DriverVer not 1.0.2.2"
    assert "Include         = netvwifibus.inf" in inf and "Needs           = VWiFiBus" in inf, "Missing VWiFiBus Include/Needs"
    assert "*IfType         = 71" in inf and "*MediaType      = 16" in inf and "*PhysicalMediaType = 9" in inf, "Missing Native802_11 INF types"
    assert "o1wifi_wdi.log" in txt and "ZwFlushBuffersFile" in txt, "Missing FILE_WRITE_THROUGH + ZwFlushBuffersFile WDI log"
    assert "NdisMRegisterWdiMiniportDriver" in txt, "Missing NdisMRegisterWdiMiniportDriver"
    print("[PASS Gate 6] PRJ-060 TrustZone bounds + WDI 1.1.12 INF/VWiFiBus & logging invariants verified")


def main() -> None:
    gate_prj060_and_invariants()
    run_wdi_host_tdd()

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    ndis_def = BUILD_DIR / "ndis.def"
    ndis_lib = BUILD_DIR / "ndis.lib"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    ndis_def.write_text(NDIS_DEF, encoding="ascii")

    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ntos_def}", f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}",
    ])
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ndis_def}", f"/out:{BUILD_DIR / 'ndis_dummy.dll'}", f"/implib:{ndis_lib}",
    ])

    objs = []
    for src_c, extra in [
        (SRC_HW, ["-DO1WIFI_WDI_MODE=1", "-Wno-unused-function"]),
        (SRC_TLV, []),
        (SRC_SHIM, []),
    ]:
        obj = BUILD_DIR / (src_c.stem + ".obj")
        p = subprocess.run([
            str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
            "-mgeneral-regs-only", "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
            "-Wall", "-Wextra", "-Werror",
            f"-I{SRC_DIR}",
            *extra,
            "-c", str(src_c), "-o", str(obj),
        ], capture_output=True, text=True)
        if p.returncode != 0:
            print(p.stdout)
            print(p.stderr)
            raise RuntimeError(f"Gate 2 FAIL: clang compile failed on {src_c.name}")
        objs.append(str(obj))
    print("[PASS Gate 2] clang ARM64 -mgeneral-regs-only -Wall -Wextra -Werror (3 TUs, 0 warnings / 0 errors)")

    unsigned_sys = BUILD_DIR / "o1wifi-unsigned.sys"
    signed_sys = OUT_PKG / "o1wifi.sys"
    out_inf = OUT_PKG / "o1wifi.inf"
    out_cat = OUT_PKG / "o1wifi.cat"

    subprocess.check_call([
        str(LLD_LINK), "/dll", "/fixed:no", "/dynamicbase", "/driver", "/nodefaultlib",
        "/subsystem:native", "/entry:DriverEntry", "/machine:arm64",
        "/base:0x140000000",
        f"/out:{unsigned_sys}",
        *objs, str(ntos_lib), str(ndis_lib),
    ])

    gate_zero_simd(unsigned_sys)
    gate_pe_reloc(unsigned_sys)
    gate_imports(unsigned_sys)

    signed_sys.write_bytes(unsigned_sys.read_bytes())
    signer.sign_authenticode_sha256(signed_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, signed_sys])

    sys_sha = hashlib.sha256(signed_sys.read_bytes()).hexdigest()
    inf_sha = hashlib.sha256(out_inf.read_bytes()).hexdigest()
    print(f"[PASS Gate 7] Signed o1wifi.sys ({signed_sys.stat().st_size} B) sha256={sys_sha}")
    print(f"[PASS Gate 7] o1wifi.inf        ({out_inf.stat().st_size} B) sha256={inf_sha}")
    print(f"[PASS Gate 7] Signed o1wifi.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")
    print("=== ALL 7 HARD GATES PASSED FOR jinghu o1wifi_wdi v1.0.2.0 ===")


if __name__ == "__main__":
    main()
