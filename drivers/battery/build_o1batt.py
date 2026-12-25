#!/usr/bin/env python3
r"""
build_o1batt.py - Self-contained Host Unit Test, ARM64 Build, PE/SIMD/Import Gate Check,
                  and Authenticode + .cat Packaging Script for XRING O1 o1batt Driver Suite.

Outputs under staging\p2_batt\:
  - out\jinghu\o1batt\{o1batt.sys, o1batt.inf, o1batt.cat}
  - out\dijun\o1batt\{o1batt.sys, o1batt.inf, o1batt.cat}
  - out\o1battctl.exe

STRICT SAFETY: Never runs adb/fastboot or touches F:\WOA original directories.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
from ctypes import wintypes
from pathlib import Path

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
SUITE_DIR  = SCRIPT_DIR.parent
SRC_DIR    = SUITE_DIR / "src"
TESTS_DIR  = SUITE_DIR / "tests"
BUILD_DIR  = SUITE_DIR / "build"
OUT_DIR    = SUITE_DIR / "out"
EXPORTS_DB = SUITE_DIR.parent / "verification" / "arm64_system_exports.json"

LLVM_BIN     = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG        = LLVM_BIN / "clang.exe"
LLD_LINK     = LLVM_BIN / "lld-link.exe"
LLVM_LIB     = LLVM_BIN / "llvm-lib.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

O1_THUMBPRINT = "C0E224008A922ACA6E0DD1D8B97A7057B58D99C2"

NTOSKRNL_SYMS = [
    "ExAllocatePool2",
    "ExFreePoolWithTag",
    "MmMapIoSpace",
    "MmUnmapIoSpace",
    "RtlInitUnicodeString",
    "IoCreateDevice",
    "IoDeleteDevice",
    "IoAttachDeviceToDeviceStack",
    "IoDetachDevice",
    "IoCreateSymbolicLink",
    "IoDeleteSymbolicLink",
    "IoCreateSynchronizationEvent",
    "IoCallDriver",
    "IoCompleteRequest",
    "PoCallDriver",
    "PoStartNextPowerIrp",
    "KeInitializeEvent",
    "KeSetEvent",
    "KeInitializeMutex",
    "KeReleaseMutex",
    "KeWaitForSingleObject",
    "KeStallExecutionProcessor",
    "PsCreateSystemThread",
    "PsTerminateSystemThread",
    "ObReferenceObjectByHandle",
    "ObfDereferenceObject",
    "ZwCreateFile",
    "ZwWriteFile",
    "ZwClose",
]

BATTC_SYMS = [
    "BatteryClassInitializeDevice",
    "BatteryClassUnload",
    "BatteryClassIoctl",
    "BatteryClassStatusNotify",
    "BatteryClassSystemControl",
    "BatteryClassQueryWmiDataBlock",
]

KERNEL32_CTL_SYMS = [
    "GetStdHandle",
    "WriteFile",
    "CreateFileW",
    "DeviceIoControl",
    "CloseHandle",
    "GetLastError",
    "GetCommandLineW",
    "ExitProcess",
]

KERNEL32_TEST_SYMS = [
    "GetStdHandle",
    "WriteFile",
    "ExitProcess",
]


def run(cmd: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    env = {k: v for k, v in os.environ.items() if k.upper() != "PSMODULEPATH"}
    proc = subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=env,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"Command failed (rc={proc.returncode}): {' '.join(cmd)}\n"
            f"STDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}"
        )
    return proc


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def make_import_lib(dll_name: str, syms: list[str], machine: str, out_lib: Path) -> None:
    def_path = out_lib.with_suffix(".def")
    dummy_dll = out_lib.with_suffix(".dummy.dll")
    lines = [f"LIBRARY {dll_name}", "EXPORTS"] + [f"    {s}" for s in syms] + [""]
    def_path.write_text("\r\n".join(lines), encoding="ascii")
    run([
        str(LLD_LINK),
        "/dll",
        "/noentry",
        f"/machine:{machine}",
        f"/def:{def_path}",
        f"/out:{dummy_dll}",
        f"/implib:{out_lib}",
    ])


def patch_pe_checksum(pe_path: Path) -> int:
    data = bytearray(pe_path.read_bytes())
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    csum_off = e_lfanew + 24 + 64
    struct.pack_into("<I", data, csum_off, 0)
    padded = bytes(data) if (len(data) % 2 == 0) else (bytes(data) + b"\x00")
    total = 0
    for i in range(0, len(padded), 2):
        total += padded[i] | (padded[i + 1] << 8)
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    csum = (total + len(data)) & 0xFFFFFFFF
    struct.pack_into("<I", data, csum_off, csum)
    pe_path.write_bytes(data)
    return csum


def run_host_unit_tests(k32_x64_lib: Path) -> None:
    print("[1/6] Compiling & running Host Unit Tests (native Windows x64)...")
    test_src = TESTS_DIR / "test_o1batt_core.c"
    test_obj = BUILD_DIR / "test_o1batt_core.obj"
    test_exe = BUILD_DIR / "test_o1batt_core.exe"

    run([
        str(CLANG),
        "--target=x86_64-pc-windows-msvc",
        "-O2",
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-ffreestanding",
        "-fno-stack-protector",
        "-fno-builtin",
        f"-I{SRC_DIR}",
        "-c",
        str(test_src),
        "-o",
        str(test_obj),
    ])
    run([
        str(LLD_LINK),
        "/subsystem:console",
        "/entry:mainCRTStartup",
        "/nodefaultlib",
        "/machine:x64",
        f"/out:{test_exe}",
        str(test_obj),
        str(k32_x64_lib),
    ])
    proc = run([str(test_exe)], cwd=BUILD_DIR)
    for ln in proc.stdout.splitlines():
        print("  " + ln)


def build_sys_for_device(device: str, ntos_lib: Path, battc_lib: Path) -> Path:
    macro_map = {
        "jinghu": "O1BATT_TARGET_JINGHU",
        "dijun":  "O1BATT_TARGET_DIJUN",
        "violin": "O1BATT_TARGET_VIOLIN",
    }
    macro = macro_map[device]
    obj_path = BUILD_DIR / f"o1batt_{device}.obj"
    pkg_dir  = OUT_DIR / device / "o1batt"
    pkg_dir.mkdir(parents=True, exist_ok=True)
    sys_path = pkg_dir / "o1batt.sys"

    run([
        str(CLANG),
        "--target=aarch64-pc-windows-msvc",
        "-mgeneral-regs-only",
        "-O2",
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-ffreestanding",
        "-fno-stack-protector",
        "-fno-stack-check",
        "-fno-builtin",
        f"-D{macro}=1",
        f"-I{SRC_DIR}",
        "-c",
        str(SRC_DIR / "o1batt.c"),
        "-o",
        str(obj_path),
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
        "/opt:ref",
        "/opt:icf",
        f"/implib:{BUILD_DIR / f'o1batt_{device}.lib'}",
        f"/out:{sys_path}",
        str(obj_path),
        str(ntos_lib),
        str(battc_lib),
    ])
    csum = patch_pe_checksum(sys_path)
    print(f"  [OK] Built {sys_path} ({sys_path.stat().st_size} B, csum=0x{csum:08X})")
    return sys_path


def write_device_inf(device: str) -> Path:
    pkg_dir = OUT_DIR / device / "o1batt"
    pkg_dir.mkdir(parents=True, exist_ok=True)
    inf_path = pkg_dir / "o1batt.inf"
    desc_map = {
        "jinghu": "Xiaomi Pad 7 Ultra (jinghu) Battery & USB-C PD Controller",
        "dijun":  "Xiaomi 15S Pro (dijun) Battery & USB-C PD Controller",
        "violin": "Xiaomi Pad 7S Pro (violin) Battery & USB-C PD Controller",
    }
    desc = desc_map[device]
    text = (SRC_DIR / "o1batt.inf").read_text(encoding="utf-8")
    text = text.replace(
        'O1Batt.DeviceDesc  = "Xiaomi XRING O1 Battery & USB-C PD Controller"',
        f'O1Batt.DeviceDesc  = "{desc}"',
    )
    inf_path.write_text(text.replace("\r\n", "\n").replace("\n", "\r\n"), encoding="ascii")
    return inf_path


def build_ctl_exe(k32_arm64_lib: Path) -> Path:
    obj_path = BUILD_DIR / "o1battctl.obj"
    exe_path = OUT_DIR / "o1battctl.exe"
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    run([
        str(CLANG),
        "--target=aarch64-pc-windows-msvc",
        "-O2",
        "-std=c11",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-ffreestanding",
        "-fno-stack-protector",
        "-fno-stack-check",
        "-fno-builtin",
        f"-I{SRC_DIR}",
        "-c",
        str(SRC_DIR / "o1battctl.c"),
        "-o",
        str(obj_path),
    ])
    run([
        str(LLD_LINK),
        "/subsystem:console",
        "/entry:mainCRTStartup",
        "/nodefaultlib",
        "/machine:arm64",
        "/opt:ref",
        "/opt:icf",
        f"/out:{exe_path}",
        str(obj_path),
        str(k32_arm64_lib),
    ])
    print(f"  [OK] Built {exe_path} ({exe_path.stat().st_size} B)")
    return exe_path


def self_check_sys_gates(sys_path: Path) -> None:
    # Gate 2: PE Machine ARM64 & BaseRelocationTableSize > 0
    hdr = run([str(LLVM_READOBJ), "--file-headers", "--sections", str(sys_path)]).stdout
    if "IMAGE_FILE_MACHINE_ARM64 (0xAA64)" not in hdr:
        raise RuntimeError(f"{sys_path}: NOT ARM64")
    if "IMAGE_SUBSYSTEM_NATIVE (0x1)" not in hdr:
        raise RuntimeError(f"{sys_path}: NOT NATIVE subsystem")
    m_sz = re.search(r"BaseRelocationTableSize:\s*(0x[0-9A-Fa-f]+)", hdr)
    rel_sz = int(m_sz.group(1), 16) if m_sz else 0
    if rel_sz <= 0 or ".reloc" not in hdr:
        raise RuntimeError(f"{sys_path}: Missing .reloc table (size={rel_sz})")

    # Gate 3: 0 SIMD/NEON/FP instructions (ARMv8-A A64 opcode decode)
    dis = run([str(LLVM_OBJDUMP), "-d", str(sys_path)]).stdout
    insn_re = re.compile(r"^\s*([0-9a-fA-F]+):\s+([0-9a-fA-F]{8})\s+(\S+)")
    insns = 0
    bad = []
    for line in dis.splitlines():
        m = insn_re.match(line)
        if not m:
            continue
        mnem = m.group(3).lower()
        if mnem in (".word", ".long", ".short", ".byte", ".inst"):
            continue
        insns += 1
        w = int(m.group(2), 16)
        op0 = (w >> 25) & 0xF
        if op0 in (0x7, 0xF, 0x2) or ((op0 & 0x5) == 0x4 and ((w >> 26) & 1) == 1):
            bad.append(line.strip())
    if insns == 0 or bad:
        raise RuntimeError(f"{sys_path}: SIMD/FP audit failed (insns={insns}, bad={bad[:3]})")

    # Gate 4: Import table verification against Build 26200 ARM64 ntoskrnl.exe & battc.sys
    imp_txt = run([str(LLVM_READOBJ), "--coff-imports", str(sys_path)]).stdout
    imps: dict[str, set[str]] = {}
    cur = None
    for ln in imp_txt.splitlines():
        s = ln.strip()
        if s.startswith("Name:"):
            cur = s.split(":", 1)[1].strip().lower()
            imps.setdefault(cur, set())
        elif s.startswith("Symbol:") and cur:
            sym = s.split(":", 1)[1].strip().split()[0]
            if sym:
                imps[cur].add(sym)

    if EXPORTS_DB.is_file():
        db = json.loads(EXPORTS_DB.read_text(encoding="utf-8"))
        nt_exp = set(db["binaries"]["ntoskrnl.exe"]["exports"])
        missing_nt = sorted(imps.get("ntoskrnl.exe", set()) - nt_exp)
        if missing_nt:
            raise RuntimeError(f"{sys_path}: Missing ntoskrnl.exe exports: {missing_nt}")
    missing_battc = sorted(imps.get("battc.sys", set()) - set(BATTC_SYMS))
    if missing_battc:
        raise RuntimeError(f"{sys_path}: Unexpected battc.sys imports: {missing_battc}")
    unexpected_dlls = sorted(set(imps.keys()) - {"ntoskrnl.exe", "battc.sys"})
    if unexpected_dlls:
        raise RuntimeError(f"{sys_path}: Unexpected import DLLs: {unexpected_dlls}")

    print(
        f"  [PASS] Gate 2/3/4 {sys_path.parent.parent.name}/o1batt.sys: "
        f"reloc={rel_sz}B, insns={insns}, 0 SIMD/FP, "
        f"ntoskrnl={len(imps.get('ntoskrnl.exe', set()))}, battc={len(imps.get('battc.sys', set()))}"
    )


# ---------------------------------------------------------------------------
# Embedded Authenticode + .cat Catalog Signer (Windows native mscat32/wintrust)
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
    run(["powershell", "-NoProfile", "-Command", ps_cmd])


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
        wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
        wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE
    ]
    kernel32.CreateFileW.restype = wintypes.HANDLE
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    cat_path = cat_path.resolve()
    out_dir = cat_path.parent
    if cat_path.exists():
        cat_path.unlink()

    errors: list[tuple[int, int, str]] = []

    @PFN_ERR
    def on_err(area: int, local_err: int, line: str) -> None:
        errors.append((area, local_err, line or ""))

    cdf_lines = [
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
    for idx, mf in enumerate(member_files, 1):
        rp = mf.resolve()
        cdf_lines.append(f"<HASH>m{idx}={rp}")
        cdf_lines.append(f"<HASH>m{idx}ATTR1=0x10010001:File:{rp.name}")
    cdf_lines.append("")

    cdf_path = out_dir / (cat_path.stem + ".cdf")
    cdf_path.write_text("\r\n".join(cdf_lines), encoding="ascii")

    cdf = mscat.CryptCATCDFOpen(str(cdf_path), on_err)
    if not cdf:
        raise RuntimeError(f"CryptCATCDFOpen failed err={ctypes.get_last_error()} errors={errors}")
    try:
        attr = ctypes.c_void_p(None)
        while True:
            attr = mscat.CryptCATCDFEnumCatAttributes(cdf, attr, on_err)
            if not attr:
                break
        tag_ptr = ctypes.c_void_p(None)
        p_member = ctypes.c_void_p(None)
        while True:
            tag_ptr = mscat.CryptCATCDFEnumMembersByCDFTagEx(
                cdf, tag_ptr, on_err, ctypes.byref(p_member), True, None
            )
            if not tag_ptr:
                break
            m_attr = ctypes.c_void_p(None)
            while True:
                m_attr = mscat.CryptCATCDFEnumAttributes(cdf, p_member, m_attr, on_err)
                if not m_attr:
                    break
    finally:
        ok = mscat.CryptCATCDFClose(cdf)
    if cdf_path.exists():
        cdf_path.unlink()
    if errors or not ok or not cat_path.is_file():
        raise RuntimeError(f"Catalog build failed ok={ok} errors={errors}")

    sign_authenticode_sha256(cat_path)

    # Verify all member hashes exist in signed catalog
    invalid_handle = wintypes.HANDLE(-1).value
    hcat = mscat.CryptCATOpen(str(cat_path), 2, None, 0x00000002, 0)
    if not hcat or hcat == invalid_handle:
        raise RuntimeError(f"CryptCATOpen failed err={ctypes.get_last_error()}")
    try:
        hadmin = ctypes.c_void_p()
        if not wintrust.CryptCATAdminAcquireContext2(ctypes.byref(hadmin), None, "SHA256", None, 0):
            raise RuntimeError("CryptCATAdminAcquireContext2 failed")
        try:
            for mf in member_files:
                hf = kernel32.CreateFileW(str(mf.resolve()), 0x80000000, 1, None, 3, 0, None)
                try:
                    cb = wintypes.DWORD(128)
                    buf = (ctypes.c_ubyte * 128)()
                    if not wintrust.CryptCATAdminCalcHashFromFileHandle2(hadmin, hf, ctypes.byref(cb), buf, 0):
                        raise RuntimeError(f"CalcHash failed for {mf.name}")
                    h_hex = bytes(buf[: cb.value]).hex().upper()
                finally:
                    kernel32.CloseHandle(hf)
                if not mscat.CryptCATGetMemberInfo(hcat, h_hex):
                    raise RuntimeError(f"Member {mf.name} hash {h_hex} missing from {cat_path.name}")
        finally:
            wintrust.CryptCATAdminReleaseContext(hadmin, 0)
    finally:
        mscat.CryptCATClose(hcat)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build, test, verify & sign XRING O1 o1batt driver suite")
    ap.add_argument("--no-sign", action="store_true", help="Skip Authenticode/.cat signing (sandbox dry-run)")
    ap.add_argument("--sign-only", action="store_true", help="Only sign existing out/{jinghu,dijun,violin}/o1batt packages")
    args = ap.parse_args()

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    sys_jinghu = OUT_DIR / "jinghu" / "o1batt" / "o1batt.sys"
    sys_dijun  = OUT_DIR / "dijun"  / "o1batt" / "o1batt.sys"
    sys_violin = OUT_DIR / "violin" / "o1batt" / "o1batt.sys"
    inf_jinghu = OUT_DIR / "jinghu" / "o1batt" / "o1batt.inf"
    inf_dijun  = OUT_DIR / "dijun"  / "o1batt" / "o1batt.inf"
    inf_violin = OUT_DIR / "violin" / "o1batt" / "o1batt.inf"
    ctl_exe    = OUT_DIR / "o1battctl.exe"

    if not args.sign_only:
        # Generate import libraries
        k32_x64_lib   = BUILD_DIR / "kernel32_x64.lib"
        k32_arm64_lib = BUILD_DIR / "kernel32_arm64.lib"
        ntos_lib      = BUILD_DIR / "ntoskrnl.lib"
        battc_lib     = BUILD_DIR / "battc.lib"

        make_import_lib("kernel32.dll", KERNEL32_TEST_SYMS, "x64",   k32_x64_lib)
        make_import_lib("kernel32.dll", KERNEL32_CTL_SYMS,  "arm64", k32_arm64_lib)
        make_import_lib("ntoskrnl.exe", NTOSKRNL_SYMS,      "arm64", ntos_lib)
        make_import_lib("battc.sys",    BATTC_SYMS,         "arm64", battc_lib)

        # 1. Host Unit Tests
        run_host_unit_tests(k32_x64_lib)

        # 2. Build ARM64 drivers for jinghu, dijun & violin
        print("[2/6] Compiling ARM64 o1batt.sys for jinghu, dijun & violin (-mgeneral-regs-only, /dll)...")
        sys_jinghu = build_sys_for_device("jinghu", ntos_lib, battc_lib)
        sys_dijun  = build_sys_for_device("dijun",  ntos_lib, battc_lib)
        sys_violin = build_sys_for_device("violin", ntos_lib, battc_lib)

        # 3. Build ARM64 CLI o1battctl.exe
        print("[3/6] Compiling ARM64 o1battctl.exe...")
        ctl_exe = build_ctl_exe(k32_arm64_lib)

        # 4. Generate per-device INF files
        print("[4/6] Writing per-device o1batt.inf packages...")
        inf_jinghu = write_device_inf("jinghu")
        inf_dijun  = write_device_inf("dijun")
        inf_violin = write_device_inf("violin")

        # 5. Self-check Gates 2/3/4
        print("[5/6] Self-verifying Gates 2 (.reloc/ARM64), 3 (0 SIMD/FP), 4 (Imports)...")
        self_check_sys_gates(sys_jinghu)
        self_check_sys_gates(sys_dijun)
        self_check_sys_gates(sys_violin)

    # 6. Authenticode signing & .cat generation
    if args.no_sign:
        print("[6/6] Skipping signing (--no-sign active).")
    else:
        print("[6/6] Authenticode signing (.sys) & generating signed .cat packages (O1TestSign)...")
        for dev, sp, ip in (("jinghu", sys_jinghu, inf_jinghu), ("dijun", sys_dijun, inf_dijun), ("violin", sys_violin, inf_violin)):
            sign_authenticode_sha256(sp)
            cat_p = sp.parent / "o1batt.cat"
            build_and_sign_cat(cat_p, [ip, sp])
            print(
                f"  [PASS] Signed {dev}: "
                f"sys={sha256_file(sp)[:16]}.. cat={sha256_file(cat_p)[:16]}.."
            )

    print("========================================================================")
    print("  BUILD COMPLETE: o1batt suite (jinghu + dijun + violin + o1battctl.exe)")
    print(f"  jinghu sys : {sys_jinghu} (sha256={sha256_file(sys_jinghu)})")
    print(f"  dijun  sys : {sys_dijun} (sha256={sha256_file(sys_dijun)})")
    print(f"  violin sys : {sys_violin} (sha256={sha256_file(sys_violin)})")
    print(f"  cli    exe : {ctl_exe} (sha256={sha256_file(ctl_exe)})")
    print("========================================================================")
    return 0


if __name__ == "__main__":
    sys.exit(main())
