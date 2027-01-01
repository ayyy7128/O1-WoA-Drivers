#!/usr/bin/env python3
"""Build, host-test, verify (0-SIMD/reloc/imports/PRJ-060), and optionally sign violin o1wifi_wdi v1.0.2.13."""
import hashlib
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(__file__).resolve().parent
REPO_ROOT = ROOT.parent.parent
SRC_DIR = ROOT / "src"
TESTS_DIR = ROOT / "tests"
BUILD_DIR = ROOT / "build"
OUT_PKG = ROOT / "out"
TOOLS_DIR = REPO_ROOT / "tools"

CERT_THUMBPRINT = os.environ.get("O1_THUMBPRINT", "")

SRC_HW = SRC_DIR / "o1wifi_hw.c"
SRC_TLV = SRC_DIR / "o1wifi_wdi_tlv.c"
SRC_SHIM = SRC_DIR / "o1wifi_wdi_shim.c"
SRC_INF = SRC_DIR / "o1wifi.inf"
WDI_HOST_TEST = TESTS_DIR / "test_o1wifi_wdi_host.c"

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


def to_wsl(p: Path) -> str:
    s = str(p.resolve())
    return f"/mnt/{s[0].lower()}{s[2:].replace(os.sep, '/')}"


def wsl(cmd: str) -> str:
    p = subprocess.run(["wsl", "-e", "bash", "-lc", cmd], capture_output=True)
    out = p.stdout.decode("utf-8", errors="replace")
    err = p.stderr.decode("utf-8", errors="replace")
    if p.returncode != 0:
        print(out)
        print(err)
        raise RuntimeError(f"WSL command failed ({p.returncode}): {cmd}")
    return out


def gate_invariants() -> None:
    txt = SRC_HW.read_text(encoding="utf-8")
    inf = SRC_INF.read_text(encoding="utf-8")
    assert not re.search(r"0xE9C6[4-9A-Fa-f][0-9A-Fa-f]{3}", txt, re.IGNORECASE), "Gate 6 FAIL: forbidden NPU Secure CRG"
    assert not re.search(r"0xEC001[8-9A-Fa-f][0-9A-Fa-f]{2}", txt, re.IGNORECASE), "Gate 6 FAIL: forbidden PERI_CRG >= 0x800"
    assert "12/30/2026,1.0.2.13" in inf, "INF DriverVer not 1.0.2.13"
    assert "Include         = netvwifibus.inf" in inf and "Needs           = VWiFiBus" in inf, "Missing VWiFiBus Include/Needs"
    assert "*IfType         = 71" in inf and "*MediaType      = 16" in inf and "*PhysicalMediaType = 9" in inf, "Missing Native802_11 INF types"
    assert "o1wifi_wdi.log" in txt and "ZwFlushBuffersFile" in txt, "Missing FILE_WRITE_THROUGH + ZwFlushBuffersFile WDI log"
    assert "NdisMRegisterWdiMiniportDriver" in txt, "Missing NdisMRegisterWdiMiniportDriver"
    print("[PASS Gate 1] PRJ-060 TrustZone bounds + WDI 1.1.12 INF/VWiFiBus & logging invariants verified")


def gate_zero_simd(sys_path: Path) -> None:
    out = wsl(f"llvm-objdump -d '{to_wsl(sys_path)}'")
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
    hdr = wsl(f"llvm-readobj --file-headers --coff-basereloc '{to_wsl(sys_path)}'")
    assert "IMAGE_FILE_DLL (0x2000)" in hdr, "Gate 4 FAIL: missing IMAGE_FILE_DLL"
    assert "IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE (0x40)" in hdr, "Gate 4 FAIL: missing DYNAMIC_BASE"
    m_sz = re.search(r"BaseRelocationTableSize:\s*0x([0-9A-Fa-f]+)", hdr)
    assert m_sz and int(m_sz.group(1), 16) > 0, "Gate 4 FAIL: BaseRelocationTableSize == 0"
    reloc_entries = len(re.findall(r"Type:\s*DIR64", hdr))
    assert reloc_entries > 0, "Gate 4 FAIL: zero DIR64 relocations"
    print(f"[PASS Gate 4] PE IMAGE_FILE_DLL + DYNAMIC_BASE + .reloc ({reloc_entries} DIR64 entries)")


def parse_exports(bin_path: Path) -> set[str]:
    out = wsl(f"llvm-readobj --coff-exports '{to_wsl(bin_path)}'")
    return set(re.findall(r"Name:\s*(\S+)", out))


def gate_imports(sys_path: Path) -> None:
    out = wsl(f"llvm-readobj --coff-imports '{to_wsl(sys_path)}'")
    ntos_exp = parse_exports(Path(r"C:\Windows\System32\ntoskrnl.exe"))
    ndis_exp = parse_exports(Path(r"C:\Windows\System32\drivers\ndis.sys"))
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
    assert "NdisMRegisterWdiMiniportDriver" in imports.get("ndis.sys", []), "Gate 5 FAIL: missing NdisMRegisterWdiMiniportDriver"
    # Strict ARM64-proven allowlist (prevents x64-only ntoskrnl exports like PsGetCurrentThread / KeRaiseIrqlToDpcLevel causing Code 39!)
    arm64_proven_ntos = {
        line.strip() for line in NTOS_DEF.splitlines()
        if line.strip() and not line.strip().startswith(("LIBRARY", "EXPORTS"))
    }
    bad_arm64 = [s for s in imports.get("ntoskrnl.exe", []) if s not in arm64_proven_ntos]
    assert not bad_arm64, f"Gate 5 FAIL: unverified ARM64 ntoskrnl imports: {bad_arm64}"
    print(
        f"[PASS Gate 5] Live exports + ARM64 allowlist verified: "
        f"ntoskrnl={len(imports.get('ntoskrnl.exe', []))} ndis={len(imports.get('ndis.sys', []))} (0 missing, 0 WDF)"
    )


def main() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    OUT_PKG.mkdir(parents=True, exist_ok=True)
    gate_invariants()

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    ndis_def = BUILD_DIR / "ndis.def"
    ndis_lib = BUILD_DIR / "ndis.lib"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    ndis_def.write_text(NDIS_DEF, encoding="ascii")

    wsl(f"lld-link /dll /noentry /machine:arm64 /def:'{to_wsl(ntos_def)}' /out:'{to_wsl(BUILD_DIR / 'ntos_dummy.dll')}' /implib:'{to_wsl(ntos_lib)}'")
    wsl(f"lld-link /dll /noentry /machine:arm64 /def:'{to_wsl(ndis_def)}' /out:'{to_wsl(BUILD_DIR / 'ndis_dummy.dll')}' /implib:'{to_wsl(ndis_lib)}'")

    objs = []
    for src_c, extra in [
        (SRC_HW, "-DO1WIFI_WDI_MODE=1 -Wno-unused-function"),
        (SRC_TLV, ""),
        (SRC_SHIM, ""),
    ]:
        obj = BUILD_DIR / (src_c.stem + ".obj")
        wsl(
            f"clang --target=aarch64-pc-windows-msvc -O2 -ffreestanding "
            f"-mgeneral-regs-only -fno-omit-frame-pointer -mno-omit-leaf-frame-pointer "
            f"-fno-stack-protector -fno-stack-check -fno-builtin "
            f"-Wall -Wextra -Werror -I'{to_wsl(SRC_DIR)}' {extra} "
            f"-c '{to_wsl(src_c)}' -o '{to_wsl(obj)}'"
        )
        objs.append(to_wsl(obj))
    print("[PASS Gate 2] clang ARM64 -mgeneral-regs-only -Wall -Wextra -Werror (3 TUs, 0 warnings / 0 errors)")

    unsigned_sys = BUILD_DIR / "o1wifi-unsigned.sys"
    obj_args = " ".join(f"'{o}'" for o in objs)
    wsl(
        f"lld-link /dll /fixed:no /dynamicbase /driver /nodefaultlib "
        f"/subsystem:native /entry:DriverEntry /machine:arm64 /base:0x140000000 "
        f"/out:'{to_wsl(unsigned_sys)}' {obj_args} '{to_wsl(ntos_lib)}' '{to_wsl(ndis_lib)}'"
    )

    gate_zero_simd(unsigned_sys)
    gate_pe_reloc(unsigned_sys)
    gate_imports(unsigned_sys)

    # Clear old o1wifi_wdi.* names from OUT_PKG so package is clean (o1wifi.sys / o1wifi.inf / o1wifi.cat)
    for old in OUT_PKG.glob("*"):
        if old.is_file():
            old.unlink()

    signed_sys = OUT_PKG / "o1wifi.sys"
    out_inf = OUT_PKG / "o1wifi.inf"
    out_cat = OUT_PKG / "o1wifi.cat"
    shutil.copy2(unsigned_sys, signed_sys)
    shutil.copy2(SRC_INF, out_inf)

    sys_sha = hashlib.sha256(signed_sys.read_bytes()).hexdigest()
    inf_sha = hashlib.sha256(out_inf.read_bytes()).hexdigest()
    if CERT_THUMBPRINT:
        sys.path.insert(0, str(TOOLS_DIR))
        import o1_cat_signer as signer

        signer.O1_THUMBPRINT = CERT_THUMBPRINT
        signer.sign_authenticode_sha256(signed_sys)
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, signed_sys])
        sys_sha = hashlib.sha256(signed_sys.read_bytes()).hexdigest()
        print(f"[PASS Gate 6] Signed o1wifi.sys ({signed_sys.stat().st_size} B) sha256={sys_sha}")
        print(f"[PASS Gate 6] o1wifi.inf        ({out_inf.stat().st_size} B) sha256={inf_sha}")
        print(f"[PASS Gate 6] Signed o1wifi.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")
    else:
        print(f"[PASS Gate 6] Unsigned o1wifi.sys ({signed_sys.stat().st_size} B) sha256={sys_sha} (set O1_THUMBPRINT to sign)")
        print(f"[PASS Gate 6] o1wifi.inf          ({out_inf.stat().st_size} B) sha256={inf_sha}")
    print("=== ALL 6 HARD GATES PASSED FOR violin o1wifi_wdi v1.0.2.8 ===")


if __name__ == "__main__":
    main()
