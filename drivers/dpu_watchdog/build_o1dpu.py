#!/usr/bin/env python3
r"""
本地编译并测试签名 jinghu 专属 o1dpu 驱动（v29_smp_quiet 纯净喂狗版 + v30_p0_quiet 含 O1DrvSvc 版），
并基于冻结基线生成且用 regf + Windows 原生 offreg.dll 全树校验干净 BCD.pe。
"""
import ctypes
import hashlib
import os
import struct
import subprocess
import sys
from ctypes import wintypes
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = Path(r"F:\WOA\jinghu_woa\v2_reboot")
SRC_C = ROOT / "src" / "o1dpu_diag.c"
BUILD_DIR = ROOT / "out" / "build"
OUT_DIR = ROOT / "out"
BUILD_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"

THUMBPRINT = "<YOUR_TESTSIGN_CERT_THUMBPRINT>"
SRC_BCD = Path(r"F:\WOA\jinghu_woa\release_freeze_20261213\esp_seed\BCD.pe")
DST_BCD = OUT_DIR / "BCD.pe"
SRC_BCD_SHA256 = "0861c039fa0d7c87810140c70eacea0321aae1f024b88bd001262b0ea8e6e0cb"
LOADER_GUID = "{7619dcc9-fafe-11d9-b411-000476eba25f}"

DEF_TEXT = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
IoBuildDeviceIoControlRequest
IoGetDeviceAttachmentBaseRef
IoGetAttachedDeviceReference
IoGetConfigurationInformation
IoGetDeviceObjectPointer
IofCallDriver
KeDelayExecutionThread
KeInitializeDpc
KeInitializeEvent
KeInitializeTimer
KeSetPriorityThread
KeSetTimerEx
KeStackAttachProcess
KeUnstackDetachProcess
KeWaitForSingleObject
MmIsAddressValid
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
PsCreateSystemThread
PsGetCurrentThread
ZwClose
ZwCreateKey
ZwOpenKey
ZwOpenSymbolicLinkObject
ZwQuerySymbolicLinkObject
ZwQuerySystemInformation
ZwQueryValueKey
ZwSetValueKey
"""

VARIANTS = {
    "v29_smp_quiet": {
        "stem": "o1dpu-jinghu-v29-smp-quiet",
        "defines": ["-DO1_DISABLE_KERNEL_PATCH=1", "-DO1_DISABLE_BUGCHECK_HOOK=1"],
    },
    "v30_p0_quiet": {
        "stem": "o1dpu-jinghu-v30-p0-quiet",
        "defines": ["-DO1_DISABLE_KERNEL_PATCH=1", "-DO1_DISABLE_BUGCHECK_HOOK=1", "-DO1_REGISTER_DRVSVC=1"],
    },
}


def sign_and_verify_pe(file_path: Path) -> None:
    ps_cmd = (
        "$store = New-Object System.Security.Cryptography.X509Certificates.X509Store('My','CurrentUser'); "
        "$store.Open('ReadOnly'); "
        f"$cert = $store.Certificates.Find('FindByThumbprint','{THUMBPRINT}',$false) | Select-Object -First 1; "
        "$store.Close(); "
        "if (-not $cert) { throw 'Missing O1TestSign cert' }; "
        f"$res = Set-AuthenticodeSignature -FilePath '{file_path}' -Certificate $cert -HashAlgorithm SHA256; "
        f"if ($res.SignerCertificate.Thumbprint -ne '{THUMBPRINT}') {{ throw 'Sign failed' }}; "
        f"$chk = Get-AuthenticodeSignature -FilePath '{file_path}'; "
        "if ($chk.Status -eq 'HashMismatch') { throw 'HashMismatch' }; "
        f"if ($chk.SignerCertificate.Thumbprint -ne '{THUMBPRINT}') {{ throw 'Verify thumbprint failed' }}"
    )
    env = {k: v for k, v in os.environ.items() if k.upper() != "PSMODULEPATH"}
    subprocess.check_call(["powershell", "-NoProfile", "-Command", ps_cmd], env=env)


def build_o1dpu_variants() -> None:
    def_path = BUILD_DIR / "ntoskrnl_jinghu.def"
    lib_path = BUILD_DIR / "ntoskrnl_jinghu.lib"
    def_path.write_text(DEF_TEXT, encoding="ascii")
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{def_path}",
        f"/out:{BUILD_DIR / 'ntoskrnl_jinghu-dummy.dll'}",
        f"/implib:{lib_path}",
    ])
    for name, cfg in VARIANTS.items():
        stem = cfg["stem"]
        obj = BUILD_DIR / f"{stem}.obj"
        unsigned = BUILD_DIR / f"{stem}-unsigned.sys"
        signed = BUILD_DIR / f"{stem}.sys"
        subprocess.check_call([
            str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
            "-mgeneral-regs-only",
            "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
            *cfg["defines"],
            "-c", str(SRC_C), "-o", str(obj),
        ])
        subprocess.check_call([
            str(LLD_LINK), "/dll", "/driver", "/nodefaultlib",
            "/subsystem:native", "/entry:DriverEntry", "/machine:arm64",
            "/base:0x140000000", f"/out:{unsigned}", str(obj), str(lib_path),
        ])
        signed.write_bytes(unsigned.read_bytes())
        sign_and_verify_pe(signed)
        sha = hashlib.sha256(signed.read_bytes()).hexdigest()
        print(f"[OK] {name:14s}: {signed.name} ({signed.stat().st_size} B) sha256={sha}")


def regf_checksum(buf: bytes) -> int:
    ck = 0
    for i in range(0, 0x1FC, 4):
        ck ^= struct.unpack_from("<I", buf, i)[0]
    return 0xFFFFFFFE if ck == 0xFFFFFFFF else (1 if ck == 0 else ck)


def dump_hive_offreg(path: Path) -> dict[str, dict[str, tuple[int, bytes]]]:
    offreg = ctypes.WinDLL(r"C:\Windows\System32\offreg.dll")
    ORHKEY = wintypes.HANDLE
    offreg.OROpenHive.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(ORHKEY)]
    offreg.OROpenHive.restype = wintypes.DWORD
    offreg.ORCloseHive.argtypes = [ORHKEY]
    offreg.ORCloseHive.restype = wintypes.DWORD
    offreg.OROpenKey.argtypes = [ORHKEY, wintypes.LPCWSTR, ctypes.POINTER(ORHKEY)]
    offreg.OROpenKey.restype = wintypes.DWORD
    offreg.ORCloseKey.argtypes = [ORHKEY]
    offreg.ORCloseKey.restype = wintypes.DWORD
    offreg.OREnumKey.argtypes = [
        ORHKEY, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD),
        wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p,
    ]
    offreg.OREnumKey.restype = wintypes.DWORD
    offreg.OREnumValue.argtypes = [
        ORHKEY, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD),
        ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p, ctypes.POINTER(wintypes.DWORD),
    ]
    offreg.OREnumValue.restype = wintypes.DWORD

    hroot = ORHKEY()
    assert offreg.OROpenHive(str(path), ctypes.byref(hroot)) == 0
    tree: dict[str, dict[str, tuple[int, bytes]]] = {}

    def walk(hkey: ORHKEY, prefix: str) -> None:
        vals: dict[str, tuple[int, bytes]] = {}
        idx = 0
        while True:
            vn = ctypes.create_unicode_buffer(256)
            vnl = wintypes.DWORD(256)
            vt = wintypes.DWORD(0)
            vdl = wintypes.DWORD(0)
            rc = offreg.OREnumValue(hkey, idx, vn, ctypes.byref(vnl), ctypes.byref(vt), None, ctypes.byref(vdl))
            if rc == 259:
                break
            assert rc in (0, 234)
            vn = ctypes.create_unicode_buffer(256)
            vnl = wintypes.DWORD(256)
            vb = ctypes.create_string_buffer(max(vdl.value, 1))
            assert offreg.OREnumValue(hkey, idx, vn, ctypes.byref(vnl), ctypes.byref(vt), vb, ctypes.byref(vdl)) == 0
            vals[vn.value] = (vt.value, vb.raw[:vdl.value])
            idx += 1
        tree[prefix] = vals
        kidx = 0
        while True:
            kn = ctypes.create_unicode_buffer(256)
            knl = wintypes.DWORD(256)
            rc = offreg.OREnumKey(hkey, kidx, kn, ctypes.byref(knl), None, None, None)
            if rc == 259:
                break
            assert rc == 0
            sub = ORHKEY()
            assert offreg.OROpenKey(hkey, kn.value, ctypes.byref(sub)) == 0
            try:
                walk(sub, f"{prefix}\\{kn.value}" if prefix else kn.value)
            finally:
                assert offreg.ORCloseKey(sub) == 0
            kidx += 1

    try:
        walk(hroot, "")
    finally:
        assert offreg.ORCloseHive(hroot) == 0
    return tree


def build_and_verify_bcd_pe() -> None:
    raw = SRC_BCD.read_bytes()
    assert len(raw) == 20480 and hashlib.sha256(raw).hexdigest() == SRC_BCD_SHA256
    assert raw[:4] == b"regf" and struct.unpack_from("<I", raw, 0x1FC)[0] == regf_checksum(raw)
    DST_BCD.write_bytes(raw)
    tree = dump_hive_offreg(DST_BCD)
    assert f"Objects\\{LOADER_GUID}\\Elements\\22000013" not in tree  # no dbgtransport
    assert f"Objects\\{LOADER_GUID}\\Elements\\260000a0" not in tree  # no debug on
    assert tree[f"Objects\\{LOADER_GUID}\\Elements\\16000048"] == {"Element": (3, b"\x01")}
    assert tree[f"Objects\\{LOADER_GUID}\\Elements\\16000049"] == {"Element": (3, b"\x01")}
    assert tree[f"Objects\\{LOADER_GUID}\\Elements\\26000022"] == {"Element": (3, b"\x01")}
    print(f"[OK] BCD.pe verified via regf + offreg.dll ({len(tree)} keys, sha256={SRC_BCD_SHA256})")


def main() -> None:
    build_o1dpu_variants()
    build_and_verify_bcd_pe()
    print("=== BASE DRIVERS & BCD.PE READY ===")


if __name__ == "__main__":
    main()
