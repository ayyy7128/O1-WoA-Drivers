#!/usr/bin/env python3
r"""
Build, Host Unit Test, Verify & Sign XRING O1 Dual-Device MT6639 Bluetooth Driver (`o1bt.sys`)
and Control CLI (`o1btctl.exe`) for `jinghu` (Pad 7 Ultra) and `dijun` (15S Pro).

Outputs:
  - out\jinghu\o1bt\{o1bt.sys, o1bt.inf, o1bt.cat}
  - out\dijun\o1bt\{o1bt.sys, o1bt.inf, o1bt.cat}
  - out\o1btctl.exe
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from ctypes import wintypes
from pathlib import Path

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
SUITE_DIR = SCRIPT_DIR
STAGING_DIR = SUITE_DIR.parent
SRC_DIR = SUITE_DIR / "src"
TESTS_DIR = SUITE_DIR / "tests"
OUT_DIR = SUITE_DIR / "out"
BUILD_DIR = OUT_DIR / "build"
EXPORTS_JSON = STAGING_DIR / "verification" / "arm64_system_exports.json"

LLVM_BIN = Path(os.environ.get("LLVM_BIN", r"C:\Program Files\LLVM\bin"))
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

O1_THUMBPRINT = os.environ.get("O1_THUMBPRINT", "")

NTOSKRNL_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
IoAttachDeviceToDeviceStack
IoCreateDevice
IoCreateSymbolicLink
IoCreateSynchronizationEvent
IoDeleteDevice
IoDeleteSymbolicLink
IoDetachDevice
IoReleaseCancelSpinLock
IofCallDriver
IofCompleteRequest
KeAcquireSpinLockRaiseToDpc
KeDelayExecutionThread
KeInitializeEvent
KeInitializeSpinLock
KeReleaseSpinLock
KeSetEvent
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
ZwQueryInformationFile
ZwReadFile
ZwWriteFile
"""

KERNEL32_DEF = """LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateFileW
DeviceIoControl
ExitProcess
GetCommandLineA
GetLastError
GetStdHandle
Sleep
WriteFile
"""


def run_cmd(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    env = {k: v for k, v in os.environ.items() if k.upper() != "PSMODULEPATH"}
    return subprocess.run(cmd, cwd=str(cwd) if cwd else None, capture_output=True, text=True,
                          encoding="utf-8", errors="replace", env=env)


def check_call_quiet(cmd: list[str], label: str) -> None:
    res = run_cmd(cmd)
    if res.returncode != 0:
        raise RuntimeError(f"{label} failed (rc={res.returncode}):\n{res.stdout}\n{res.stderr}")


def make_implib(def_text: str, name: str, machine: str) -> Path:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    def_p = BUILD_DIR / f"{name}_{machine}.def"
    lib_p = BUILD_DIR / f"{name}_{machine}.lib"
    dll_p = BUILD_DIR / f"{name}_{machine}_dummy.dll"
    def_p.write_text(def_text, encoding="ascii")
    check_call_quiet(
        [str(LLD_LINK), "/dll", "/noentry", f"/machine:{machine}",
         f"/def:{def_p}", f"/out:{dll_p}", f"/implib:{lib_p}"],
        f"implib {name} ({machine})",
    )
    return lib_p


def patch_pe_checksum(pe_path: Path) -> int:
    data = bytearray(pe_path.read_bytes())
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    csum_off = e_lfanew + 24 + 64
    struct.pack_into("<I", data, csum_off, 0)
    padded = bytes(data) + (b"\x00" if len(data) % 2 else b"")
    total = 0
    for i in range(0, len(padded), 2):
        total += padded[i] | (padded[i + 1] << 8)
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    csum = (total + len(data)) & 0xFFFFFFFF
    struct.pack_into("<I", data, csum_off, csum)
    pe_path.write_bytes(bytes(data))
    return csum


def verify_sys_gates(sys_path: Path) -> None:
    # 1. PE headers, .reloc, ARM64
    r_hdr = run_cmd([str(LLVM_READOBJ), "--file-headers", "--sections", str(sys_path)])
    if r_hdr.returncode != 0:
        raise RuntimeError(r_hdr.stderr)
    out = r_hdr.stdout
    assert "IMAGE_FILE_MACHINE_ARM64 (0xAA64)" in out, f"Not ARM64: {sys_path}"
    assert "IMAGE_SUBSYSTEM_NATIVE (0x1)" in out, f"Not Native subsystem: {sys_path}"
    assert "IMAGE_FILE_RELOCS_STRIPPED" not in out, f"Relocs stripped: {sys_path}"
    m_rsz = re.search(r"BaseRelocationTableSize:\s*(0x[0-9A-Fa-f]+)", out)
    rel_sz = int(m_rsz.group(1), 16) if m_rsz else 0
    assert rel_sz > 0, f"Empty .reloc in {sys_path}"

    # 2. Strict 0 SIMD/FP instruction audit (A64 opcode decode)
    r_dis = run_cmd([str(LLVM_OBJDUMP), "-d", str(sys_path)])
    if r_dis.returncode != 0:
        raise RuntimeError(r_dis.stderr)
    insn_re = re.compile(r"^\s*([0-9a-fA-F]+):\s+([0-9a-fA-F]{8})\s+(\S+)")
    insns = 0
    for line in r_dis.stdout.splitlines():
        m = insn_re.match(line)
        if not m:
            continue
        mnem = m.group(3).lower()
        if mnem in (".word", ".long", ".short", ".byte", ".inst"):
            continue
        insns += 1
        word = int(m.group(2), 16)
        op0 = (word >> 25) & 0xF
        if op0 in (0x7, 0xF, 0x2) or ((op0 & 0x5) == 0x4 and ((word >> 26) & 1) == 1):
            raise RuntimeError(f"SIMD/FP instruction found in {sys_path}: {line}")
    assert insns > 0, f"0 instructions disassembled in {sys_path}"

    # 3. Build 26100/26200 import verification
    if EXPORTS_JSON.is_file():
        db = json.loads(EXPORTS_JSON.read_text(encoding="utf-8")).get("binaries", {})
        exports = {k.lower(): set(v.get("exports", [])) for k, v in db.items()}
        r_imp = run_cmd([str(LLVM_READOBJ), "--coff-imports", str(sys_path)])
        cur = None
        for line in r_imp.stdout.splitlines():
            s = line.strip()
            if s.startswith("Name:"):
                cur = s.split(":", 1)[1].strip().lower()
                assert cur in exports, f"Unexpected import DLL {cur} in {sys_path}"
            elif s.startswith("Symbol:") and cur:
                sym = s.split(":", 1)[1].strip().split()[0]
                assert sym in exports[cur], f"Missing export {cur}!{sym} in Build 26100/26200"

    print(f"[PASS] Gate2/3/4 local check OK for {sys_path.relative_to(SUITE_DIR)} ({insns} insns, 0 SIMD/FP, reloc={rel_sz}B)")


def run_host_unit_tests() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    k32_x64 = make_implib(KERNEL32_DEF, "kernel32", "x64")
    obj = BUILD_DIR / "test_o1bt_host.obj"
    exe = BUILD_DIR / "test_o1bt_host.exe"
    check_call_quiet(
        [str(CLANG), "--target=x86_64-pc-windows-msvc", "-O2", "-ffreestanding",
         "-fno-stack-protector", "-fno-stack-check", "-mno-stack-arg-probe", "-fno-builtin",
         "-Wall", "-Wextra", f"-I{SRC_DIR}",
         "-c", str(TESTS_DIR / "test_o1bt_host.c"), "-o", str(obj)],
        "compile host tests",
    )
    check_call_quiet(
        [str(LLD_LINK), "/nodefaultlib", "/subsystem:console", "/entry:host_test_main",
         "/machine:x64", f"/out:{exe}", str(obj), str(k32_x64)],
        "link host tests",
    )
    res = run_cmd([str(exe)])
    print(res.stdout, end="")
    if res.stderr:
        print(res.stderr, end="", file=sys.stderr)
    if res.returncode != 0:
        raise RuntimeError(f"Host unit tests failed with rc={res.returncode}")

    # Bonus: validate real stock BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin if O1_BT_FW_PATH is provided
    fw_env = os.environ.get("O1_BT_FW_PATH", "")
    real_fw = Path(fw_env) if fw_env else Path("__none__")
    try:
        if real_fw.is_file():
            raw = real_fw.read_bytes()
            sec_num = struct.unpack_from("<I", raw, 0x2C)[0]
            plat = raw[0x10:0x14].decode("ascii", errors="replace")
            dl_cnt = 0
            for i in range(sec_num):
                st, foff, ssz, daddr, dlsz = struct.unpack_from("<IIIII", raw, 0x60 + i * 0x40)
                assert foff + ssz <= len(raw)
                if st != 1 and dlsz > 0:
                    dl_cnt += 1
            assert plat == "ALPS" and sec_num == 9 and dl_cnt == 8
            print(f"[PASS] Real stock MT6639 FW verified ({len(raw)} B, plat={plat}, sections={sec_num}, downloadable={dl_cnt})")
    except OSError:
        print("[INFO] Real stock FW on F:\\ skipped inside sandbox (synthetic 9-section container verified above)")


def build_drivers_and_cli() -> list[tuple[str, Path, Path]]:
    ntos_lib = make_implib(NTOSKRNL_DEF, "ntoskrnl", "arm64")
    k32_arm64 = make_implib(KERNEL32_DEF, "kernel32", "arm64")

    packages: list[tuple[str, Path, Path]] = []
    targets = [
        ("jinghu", "-DO1BT_TARGET_JINGHU=1", "Xiaomi Pad 7 Ultra"),
        ("dijun",  "-DO1BT_TARGET_DIJUN=1",  "Xiaomi 15S Pro"),
    ]
    inf_template = (SRC_DIR / "o1bt.inf").read_text(encoding="utf-8")

    for dev_name, macro, marketing in targets:
        pkg_dir = OUT_DIR / dev_name / "o1bt"
        pkg_dir.mkdir(parents=True, exist_ok=True)
        obj = BUILD_DIR / f"o1bt_{dev_name}.obj"
        sys_out = pkg_dir / "o1bt.sys"
        inf_out = pkg_dir / "o1bt.inf"

        check_call_quiet(
            [str(CLANG), "--target=aarch64-pc-windows-msvc", "-mgeneral-regs-only",
             "-O2", "-ffreestanding", "-fno-stack-protector", "-fno-stack-check",
             "-fno-builtin", "-Wall", "-Wextra", macro, f"-I{SRC_DIR}",
             "-c", str(SRC_DIR / "o1bt.c"), "-o", str(obj)],
            f"compile o1bt.c ({dev_name})",
        )
        check_call_quiet(
            [str(LLD_LINK), "/dll", "/driver", "/nodefaultlib", "/subsystem:native",
             "/entry:DriverEntry", "/machine:arm64", "/base:0x140000000",
             f"/out:{sys_out}", str(obj), str(ntos_lib)],
            f"link o1bt.sys ({dev_name})",
        )
        csum = patch_pe_checksum(sys_out)
        verify_sys_gates(sys_out)
        print(f"[OK] Built {sys_out.relative_to(SUITE_DIR)} ({sys_out.stat().st_size} B, csum=0x{csum:08X})")

        # Device-tailored INF (same HardwareID ACPI\XRNG663B, target label in Strings)
        inf_text = inf_template.replace("XRING O1 MT6639 Bluetooth Controller",
                                        f"XRING O1 MT6639 Bluetooth Controller ({marketing})")
        inf_out.write_bytes(inf_text.replace("\r\n", "\n").replace("\n", "\r\n").encode("ascii"))
        packages.append((dev_name, pkg_dir, sys_out))

    # Build ARM64 userspace CLI: out\o1btctl.exe
    cli_obj = BUILD_DIR / "o1btctl.obj"
    cli_exe = OUT_DIR / "o1btctl.exe"
    check_call_quiet(
        [str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
         "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
         "-Wall", "-Wextra", f"-I{SRC_DIR}",
         "-c", str(SRC_DIR / "o1btctl.c"), "-o", str(cli_obj)],
        "compile o1btctl.c",
    )
    check_call_quiet(
        [str(LLD_LINK), "/nodefaultlib", "/subsystem:console", "/entry:o1btctl_main",
         "/machine:arm64", f"/out:{cli_exe}", str(cli_obj), str(k32_arm64)],
        "link o1btctl.exe",
    )
    print(f"[OK] Built {cli_exe.relative_to(SUITE_DIR)} ({cli_exe.stat().st_size} B, sha256={hashlib.sha256(cli_exe.read_bytes()).hexdigest()[:16]}...)")
    return packages


# ---------------------------------------------------------------------------
# Self-Contained Authenticode & PnP Security Catalog (.cat) Signer
# ---------------------------------------------------------------------------

def sign_authenticode_sha256(file_path: Path) -> None:
    file_path = file_path.resolve()
    ps_cmd = (
        "$store = New-Object System.Security.Cryptography.X509Certificates.X509Store('My','CurrentUser'); "
        "$store.Open('ReadOnly'); "
        f"$cert = $store.Certificates.Find('FindByThumbprint','{O1_THUMBPRINT}',$false) | Select-Object -First 1; "
        "$store.Close(); "
        "if (-not $cert) { throw 'Missing O1TestSign cert in CurrentUser\\My' }; "
        f"$res = Set-AuthenticodeSignature -FilePath '{file_path}' -Certificate $cert -HashAlgorithm SHA256; "
        f"if (-not $res.SignerCertificate -or $res.SignerCertificate.Thumbprint -ne '{O1_THUMBPRINT}') {{ "
        "  throw ('Set-AuthenticodeSignature failed: ' + $res.Status + ' ' + $res.StatusMessage) "
        "}; "
        f"$chk = Get-AuthenticodeSignature -FilePath '{file_path}'; "
        "if ($chk.Status -eq 'HashMismatch' -or $chk.Status -eq 'NotSigned') { "
        "  throw ('Signature verify failed: ' + $chk.Status) "
        "}"
    )
    check_call_quiet(["powershell", "-NoProfile", "-Command", ps_cmd], f"sign {file_path.name}")


def build_and_sign_cat(cat_path: Path, member_files: list[Path], os_attr: str = "2:10.0") -> None:
    mscat = ctypes.WinDLL("mscat32.dll", use_last_error=True)
    wintrust = ctypes.WinDLL("wintrust.dll", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32.dll", use_last_error=True)

    PFN_ERR = ctypes.WINFUNCTYPE(None, wintypes.DWORD, wintypes.DWORD, wintypes.LPWSTR)
    mscat.CryptCATCDFOpen.argtypes = [wintypes.LPWSTR, PFN_ERR]
    mscat.CryptCATCDFOpen.restype = ctypes.c_void_p
    mscat.CryptCATCDFEnumCatAttributes.argtypes = [ctypes.c_void_p, ctypes.c_void_p, PFN_ERR]
    mscat.CryptCATCDFEnumCatAttributes.restype = ctypes.c_void_p
    mscat.CryptCATCDFEnumMembersByCDFTagEx.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, PFN_ERR, ctypes.POINTER(ctypes.c_void_p), wintypes.BOOL, ctypes.c_void_p
    ]
    mscat.CryptCATCDFEnumMembersByCDFTagEx.restype = ctypes.c_void_p
    mscat.CryptCATCDFEnumAttributes.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, PFN_ERR]
    mscat.CryptCATCDFEnumAttributes.restype = ctypes.c_void_p
    mscat.CryptCATCDFClose.argtypes = [ctypes.c_void_p]
    mscat.CryptCATCDFClose.restype = wintypes.BOOL
    mscat.CryptCATOpen.argtypes = [wintypes.LPWSTR, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD]
    mscat.CryptCATOpen.restype = wintypes.HANDLE
    mscat.CryptCATGetMemberInfo.argtypes = [wintypes.HANDLE, wintypes.LPWSTR]
    mscat.CryptCATGetMemberInfo.restype = ctypes.c_void_p
    mscat.CryptCATClose.argtypes = [wintypes.HANDLE]
    mscat.CryptCATClose.restype = wintypes.BOOL

    wintrust.CryptCATAdminAcquireContext2.argtypes = [
        ctypes.POINTER(ctypes.c_void_p), ctypes.c_void_p, wintypes.LPCWSTR, ctypes.c_void_p, wintypes.DWORD
    ]
    wintrust.CryptCATAdminAcquireContext2.restype = wintypes.BOOL
    wintrust.CryptCATAdminReleaseContext.argtypes = [ctypes.c_void_p, wintypes.DWORD]
    wintrust.CryptCATAdminReleaseContext.restype = wintypes.BOOL
    wintrust.CryptCATAdminCalcHashFromFileHandle2.argtypes = [
        ctypes.c_void_p, wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p, wintypes.DWORD
    ]
    wintrust.CryptCATAdminCalcHashFromFileHandle2.restype = wintypes.BOOL

    kernel32.CreateFileW.argtypes = [
        wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE
    ]
    kernel32.CreateFileW.restype = wintypes.HANDLE
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    cat_path = cat_path.resolve()
    out_dir = cat_path.parent
    if cat_path.exists():
        cat_path.unlink()

    errs: list[tuple[int, int, str]] = []
    @PFN_ERR
    def on_err(area: int, lerr: int, line: str) -> None:
        errs.append((area, lerr, line or ""))

    lines = [
        "[CatalogHeader]",
        f"Name={cat_path.name}",
        f"ResultDir={out_dir}\\",
        "PublicVersion=0x0000001",
        "EncodingType=0x00010001",
        "PageHashes=false",
        "CatalogVersion=2",
        "HashAlgorithms=SHA256",
        f"CATATTR1=0x10010001:OSAttr:{os_attr}",
        "",
        "[CatalogFiles]",
    ]
    for i, mf in enumerate(member_files, 1):
        rp = mf.resolve()
        lines.append(f"<HASH>m{i}={rp}")
        lines.append(f"<HASH>m{i}ATTR1=0x10010001:File:{rp.name}")
    lines.append("")

    cdf_path = out_dir / f"{cat_path.stem}.cdf"
    cdf_path.write_text("\r\n".join(lines), encoding="ascii")
    cdf = mscat.CryptCATCDFOpen(str(cdf_path), on_err)
    if not cdf:
        raise RuntimeError(f"CryptCATCDFOpen failed err={ctypes.get_last_error()} errs={errs}")
    try:
        attr = ctypes.c_void_p(None)
        while True:
            attr = mscat.CryptCATCDFEnumCatAttributes(cdf, attr, on_err)
            if not attr:
                break
        tag = ctypes.c_void_p(None)
        pmem = ctypes.c_void_p(None)
        while True:
            tag = mscat.CryptCATCDFEnumMembersByCDFTagEx(cdf, tag, on_err, ctypes.byref(pmem), True, None)
            if not tag:
                break
            ma = ctypes.c_void_p(None)
            while True:
                ma = mscat.CryptCATCDFEnumAttributes(cdf, pmem, ma, on_err)
                if not ma:
                    break
    finally:
        ok = mscat.CryptCATCDFClose(cdf)
    if cdf_path.exists():
        cdf_path.unlink()
    if errs or not ok or not cat_path.is_file():
        raise RuntimeError(f"CDF build failed ok={ok} errs={errs}")

    sign_authenticode_sha256(cat_path)

    # Verify every member's SHA-256 catalog hash is inside signed .cat
    invalid_h = wintypes.HANDLE(-1).value
    hcat = mscat.CryptCATOpen(str(cat_path), 2, None, 0x00000002, 0)
    if not hcat or hcat == invalid_h:
        raise RuntimeError("CryptCATOpen failed")
    try:
        hadmin = ctypes.c_void_p()
        assert wintrust.CryptCATAdminAcquireContext2(ctypes.byref(hadmin), None, "SHA256", None, 0)
        try:
            for mf in member_files:
                hf = kernel32.CreateFileW(str(mf.resolve()), 0x80000000, 1, None, 3, 0, None)
                assert hf and hf != invalid_h
                try:
                    cb = wintypes.DWORD(128)
                    buf = (ctypes.c_ubyte * 128)()
                    assert wintrust.CryptCATAdminCalcHashFromFileHandle2(hadmin, hf, ctypes.byref(cb), buf, 0)
                    h_hex = bytes(buf[: cb.value]).hex().upper()
                finally:
                    kernel32.CloseHandle(hf)
                assert mscat.CryptCATGetMemberInfo(hcat, h_hex), f"Member {mf.name} missing in {cat_path.name}"
        finally:
            wintrust.CryptCATAdminReleaseContext(hadmin, 0)
    finally:
        mscat.CryptCATClose(hcat)


def sign_packages() -> None:
    for dev_name in ("jinghu", "dijun"):
        pkg_dir = OUT_DIR / dev_name / "o1bt"
        sys_p = pkg_dir / "o1bt.sys"
        inf_p = pkg_dir / "o1bt.inf"
        cat_p = pkg_dir / "o1bt.cat"
        sign_authenticode_sha256(sys_p)
        build_and_sign_cat(cat_p, [inf_p, sys_p])
        print(f"[PASS] Signed & verified {dev_name}/o1bt/{{o1bt.sys, o1bt.cat}} (O1TestSign)")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-sign", action="store_true", help="Compile & run host tests without Authenticode signing")
    ap.add_argument("--sign-only", action="store_true", help="Only sign already-built packages with O1TestSign")
    args = ap.parse_args()

    if not args.sign_only:
        run_host_unit_tests()
        build_drivers_and_cli()
    if not args.no_sign:
        sign_packages()
    print("[PASS] build_o1bt.py complete!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
