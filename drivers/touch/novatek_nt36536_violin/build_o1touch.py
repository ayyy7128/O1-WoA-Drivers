#!/usr/bin/env python3
"""Build o1touch.sys (Xiaomi Pad 7S Pro / violin, Novatek NT36536 touch).

Usage:
  python build_o1touch.py                # compile + link (unsigned)
  python build_o1touch.py --sign         # + Authenticode + .cat (Windows only, needs O1_THUMBPRINT)
  O1_LLVM_BIN=/path/to/llvm/bin python build_o1touch.py   # explicit clang/lld-link dir

Works on Windows (LLVM) or inside WSL (Ubuntu 24.04: /usr/bin/clang, /usr/bin/lld-link).
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SRC_C = ROOT / "o1touch.c"
SRC_INF = ROOT / "o1touch.inf"
SRC_FW = ROOT / "fw" / "o1touch_fw.bin"
OUT_PKG = ROOT / "out"
BUILD_DIR = OUT_PKG / "build"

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
ZwCreateFile
ZwOpenKey
ZwQueryInformationFile
ZwQueryValueKey
ZwReadFile
ZwSetValueKey
ZwWriteFile
"""

HIDCLASS_DEF = """LIBRARY HIDCLASS.SYS
EXPORTS
HidRegisterMinidriver
"""


def find_tool(name: str) -> str:
    env = os.environ.get("O1_LLVM_BIN")
    if env:
        for cand in (Path(env) / name, Path(env) / f"{name}.exe"):
            if cand.exists():
                return str(cand)
    found = shutil.which(name)
    if not found:
        sys.exit(f"找不到 {name}：请安装 LLVM（含 lld-link）或设置 O1_LLVM_BIN")
    return found


def run(cmd: list[str]) -> None:
    print("+", " ".join(str(c) for c in cmd))
    subprocess.check_call(cmd)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--sign", action="store_true", help="签名并生成 .cat（仅 Windows）")
    ap.add_argument("--cert", default=os.environ.get("O1_THUMBPRINT", ""), help="测试证书指纹")
    args = ap.parse_args()

    clang = find_tool("clang")
    lld_link = find_tool("lld-link")
    OUT_PKG.mkdir(parents=True, exist_ok=True)
    BUILD_DIR.mkdir(parents=True, exist_ok=True)

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    hid_def = BUILD_DIR / "hidclass.def"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    hid_def.write_text(HIDCLASS_DEF, encoding="ascii")
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    hid_lib = BUILD_DIR / "hidclass.lib"
    run([lld_link, "/dll", "/noentry", "/machine:arm64", f"/def:{ntos_def}",
         f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}"])
    run([lld_link, "/dll", "/noentry", "/machine:arm64", f"/def:{hid_def}",
         f"/out:{BUILD_DIR / 'hid_dummy.dll'}", f"/implib:{hid_lib}"])

    obj = BUILD_DIR / "o1touch.obj"
    unsigned_sys = BUILD_DIR / "o1touch-unsigned.sys"
    run([clang, "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
         "-mgeneral-regs-only", "-fno-stack-protector", "-fno-stack-check",
         "-fno-builtin", "-Wall", "-Wextra", "-c", str(SRC_C), "-o", str(obj)])
    run([lld_link, "/dll", "/driver", "/nodefaultlib", "/subsystem:native",
         "/entry:DriverEntry", "/machine:arm64", "/base:0x140000000",
         f"/out:{unsigned_sys}", str(obj), str(ntos_lib), str(hid_lib)])

    out_sys = OUT_PKG / "o1touch.sys"
    out_inf = OUT_PKG / "o1touch.inf"
    out_fw = OUT_PKG / "o1touch_fw.bin"
    shutil.copyfile(unsigned_sys, out_sys)
    shutil.copyfile(SRC_INF, out_inf)
    print(f"[OK] {out_sys} ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
    print(f"[OK] {out_inf} sha256={hashlib.sha256(out_inf.read_bytes()).hexdigest()}")
    if SRC_FW.exists():
        shutil.copyfile(SRC_FW, out_fw)
        print(f"[OK] {out_fw} ({out_fw.stat().st_size} B) sha256={hashlib.sha256(out_fw.read_bytes()).hexdigest()}")
    else:
        print(f"[WARN] 缺少固件 {SRC_FW}（从设备 /odm/firmware 取得后放入 fw/）")

    if args.sign:
        if os.name != "nt":
            sys.exit("--sign 只能在 Windows 上执行（需要 PowerShell + 测试证书）")
        if not args.cert:
            sys.exit("--sign 需要 --cert <指纹> 或环境变量 O1_THUMBPRINT")
        tools_dir = ROOT.parent.parent.parent / "tools"
        sys.path.insert(0, str(tools_dir))
        import o1_cat_signer as signer  # noqa: E402
        signer.O1_THUMBPRINT = args.cert
        signer.sign_authenticode_sha256(out_sys)
        cat_info = signer.build_and_sign_cat(OUT_PKG / "o1touch.cat", [out_inf, out_sys])
        print(f"[OK] o1touch.cat ({cat_info['size']} B) sha256={cat_info['sha256']}")


if __name__ == "__main__":
    main()
