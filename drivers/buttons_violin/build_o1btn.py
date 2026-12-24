#!/usr/bin/env python3
"""Host-test, cross-compile (WSL Ubuntu-24.04 clang), verify 0 SIMD & imports, and sign o1btn.sys."""
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent.parent
OUT = HERE / "out"
SIGNER_DIR = REPO_ROOT / "tools"
THUMBPRINT = os.environ.get("O1_THUMBPRINT", "")


def to_wsl(p: Path) -> str:
    s = str(p.resolve()).replace("\\", "/")
    if len(s) >= 2 and s[1] == ":":
        return f"/mnt/{s[0].lower()}{s[2:]}"
    return s

OUT.mkdir(parents=True, exist_ok=True)

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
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
ZwWriteFile
"""

HID_DEF = """LIBRARY HIDCLASS.SYS
EXPORTS
HidRegisterMinidriver
"""


def wsl(cmd: str) -> str:
    p = subprocess.run(
        ["wsl", "-d", "Ubuntu-24.04", "-e", "bash", "-lc", cmd],
        capture_output=True, text=True, encoding="utf-8", errors="replace",
    )
    if p.returncode != 0:
        print("WSL FAILED:", cmd)
        if p.stdout:
            print(p.stdout)
        if p.stderr:
            print(p.stderr)
        sys.exit(p.returncode)
    return p.stdout


def main() -> None:
    here_wsl = to_wsl(HERE)
    out_wsl = to_wsl(OUT)
    # 1. Host unit tests (WSL gcc)
    out_test = wsl(
        f"gcc -O2 -Wall -Wextra -Werror -I'{here_wsl}' "
        f"'{here_wsl}/test_btn_host.c' -o /tmp/o1btn_host_test "
        "&& /tmp/o1btn_host_test"
    )
    print(out_test.strip())

    # 2. Cross-compile freestanding ARM64 o1btn.sys in WSL
    build_sh = f"""
set -euo pipefail
BLD=/tmp/o1btn_bld
rm -rf "$BLD" && mkdir -p "$BLD"
cat > "$BLD/ntoskrnl.def" <<'EOF'
{NTOS_DEF}EOF
cat > "$BLD/hidclass.def" <<'EOF'
{HID_DEF}EOF
lld-link /dll /noentry /machine:arm64 /def:"$BLD/ntoskrnl.def" /out:"$BLD/ntos_d.dll" /implib:"$BLD/ntoskrnl.lib"
lld-link /dll /noentry /machine:arm64 /def:"$BLD/hidclass.def" /out:"$BLD/hid_d.dll" /implib:"$BLD/hidclass.lib"
clang --target=aarch64-pc-windows-msvc -O2 -ffreestanding -mgeneral-regs-only \\
      -fno-stack-protector -fno-stack-check -fno-builtin -Wall -Wextra -Werror \\
      -c '{here_wsl}/o1btn.c' -o "$BLD/o1btn.obj"
lld-link /dll /driver /nodefaultlib /subsystem:native /entry:DriverEntry /machine:arm64 /base:0x140000000 \\
         /out:'{out_wsl}/o1btn.sys' \\
         "$BLD/o1btn.obj" "$BLD/ntoskrnl.lib" "$BLD/hidclass.lib"
"""
    wsl(build_sh)

    # 3. Verify imports + zero SIMD/FP instructions
    imp_out = wsl(f"llvm-readobj --coff-imports '{out_wsl}/o1btn.sys'")
    dlls = sorted(set(re.findall(r"Name:\s+(\S+)", imp_out)))
    print(f"[PASS] o1btn.sys imported DLLs: {dlls}")
    assert {d.lower() for d in dlls} == {"ntoskrnl.exe", "hidclass.sys"}, f"Unexpected DLLs: {dlls}"

    dis = wsl(f"llvm-objdump -d '{out_wsl}/o1btn.sys'")
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fmul|movi|ld1|st1)\b")
    bad = []
    for line in dis.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t", 2)
        if len(parts) < 3:
            continue
        if simd_re.search(parts[1] + " " + parts[2]):
            bad.append(line.strip())
    if bad:
        print(f"ERROR: Found {len(bad)} SIMD/FP instructions in o1btn.sys:", bad[:5])
        sys.exit(1)
    print("[PASS] Zero SIMD/FP instructions verified in o1btn.sys")

    # 4. Copy INF and sign o1btn.sys + o1btn.cat
    out_sys = OUT / "o1btn.sys"
    out_inf = OUT / "o1btn.inf"
    out_cat = OUT / "o1btn.cat"
    out_inf.write_bytes((HERE / "o1btn.inf").read_bytes())

    if THUMBPRINT:
        sys.path.insert(0, str(SIGNER_DIR))
        import o1_cat_signer as signer
        signer.O1_THUMBPRINT = THUMBPRINT
        signer.sign_authenticode_sha256(out_sys)
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
        print(f"[OK] {out_sys} ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
        print(f"[OK] {out_cat} ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")
    else:
        print(f"[OK] {out_sys} ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()} (unsigned; set O1_THUMBPRINT to sign)")


if __name__ == "__main__":
    main()
