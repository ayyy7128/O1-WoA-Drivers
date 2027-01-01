#!/usr/bin/env python3
"""Host-test, cross-compile (WSL Ubuntu-24.04 clang), verify 0 SIMD & imports, and sign o1disp.sys."""
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent.parent
OUT = HERE / "out" / "o1disp"
SIGNER_DIR = REPO_ROOT / "tools"
THUMBPRINT = os.environ.get("O1_CERT_THUMBPRINT", "<YOUR_TESTSIGN_CERT_THUMBPRINT>")

OUT.mkdir(parents=True, exist_ok=True)

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExAllocateTimer
ExDeleteTimer
ExFreePoolWithTag
ExSetTimer
IoBuildDeviceIoControlRequest
IoGetDeviceObjectPointer
IofCallDriver
KeCancelTimer
KeDelayExecutionThread
KeInitializeDpc
KeInitializeEvent
KeInitializeTimer
KeQueryPerformanceCounter
KeSetEvent
KeSetTimerEx
KeStallExecutionProcessor
KeWaitForSingleObject
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwLoadDriver
ZwWriteFile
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
    # 1. Host unit tests (WSL gcc)
    out_test = wsl(
        "gcc -O2 -Wall -Wextra -Werror -I/mnt/d/violin_woa/work/drivers/violin_disp "
        "/mnt/d/violin_woa/work/drivers/violin_disp/test_disp_host.c -o /tmp/o1disp_host_test "
        "&& /tmp/o1disp_host_test"
    )
    print(out_test.strip())

    w_here = "/mnt/" + str(HERE.resolve())[0].lower() + str(HERE.resolve())[2:].replace("\\", "/")
    w_out = "/mnt/" + str(OUT.resolve())[0].lower() + str(OUT.resolve())[2:].replace("\\", "/")

    # 2. Cross-compile freestanding ARM64 o1disp.sys in WSL
    build_sh = f"""
set -euo pipefail
BLD=/tmp/o1disp_bld
rm -rf "$BLD" && mkdir -p "$BLD"
cat > "$BLD/ntoskrnl.def" <<'EOF'
{NTOS_DEF}EOF
lld-link /dll /noentry /machine:arm64 /def:"$BLD/ntoskrnl.def" /out:"$BLD/ntos_d.dll" /implib:"$BLD/ntoskrnl.lib"
clang --target=aarch64-pc-windows-msvc -O2 -ffreestanding -mgeneral-regs-only \
      -fno-stack-protector -fno-stack-check -fno-builtin -Wall -Wextra -Werror \
      -c "{w_here}/o1disp.c" -o "$BLD/o1disp.obj"
lld-link /dll /driver /fixed:no /nodefaultlib /subsystem:native /entry:DriverEntry /machine:arm64 /base:0x140000000 \
         /integritycheck /dynamicbase /nxcompat /release \
         /out:"{w_out}/o1disp.sys" \
         "$BLD/o1disp.obj" "$BLD/ntoskrnl.lib"
"""
    wsl(build_sh)

    # 3. Verify imports + zero SIMD/FP instructions
    imp_out = wsl(f"llvm-readobj --coff-imports '{w_out}/o1disp.sys'")
    dlls = sorted(set(re.findall(r"Name:\s+(\S+)", imp_out)))
    print(f"[PASS] o1disp.sys imported DLLs: {dlls}")
    assert {d.lower() for d in dlls} == {"ntoskrnl.exe"}, f"Unexpected DLLs: {dlls}"

    dis = wsl(f"llvm-objdump -d '{w_out}/o1disp.sys'")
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
        print(f"ERROR: Found {len(bad)} SIMD/FP instructions in o1disp.sys:", bad[:5])
        sys.exit(1)
    print("[PASS] Zero SIMD/FP instructions verified in o1disp.sys")

    # 4. Copy INF and optionally sign o1disp.sys + o1disp.cat
    out_sys = OUT / "o1disp.sys"
    out_inf = OUT / "o1disp.inf"
    out_cat = OUT / "o1disp.cat"
    out_inf.write_bytes((HERE / "o1disp.inf").read_bytes())

    if THUMBPRINT and "<YOUR_" not in THUMBPRINT:
        sys.path.insert(0, str(SIGNER_DIR))
        import o1_cat_signer as signer
        signer.O1_THUMBPRINT = THUMBPRINT
        signer.sign_authenticode_sha256(out_sys)
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
        print(f"[OK] {out_cat} ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")
    else:
        print("[INFO] Skipping Authenticode/.cat signing (set O1_CERT_THUMBPRINT to sign)")

    # 5. Verify valid .reloc section & non-zero PE CheckSum on o1disp.sys
    import struct
    pe_data = out_sys.read_bytes()
    pe_off = struct.unpack_from("<I", pe_data, 0x3C)[0]
    num_sec = struct.unpack_from("<H", pe_data, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", pe_data, pe_off + 20)[0]
    opt_off = pe_off + 24
    checksum = struct.unpack_from("<I", pe_data, opt_off + 64)[0]
    sec_off = opt_off + opt_sz
    has_reloc = any(
        pe_data[sec_off + i * 40:sec_off + i * 40 + 8].rstrip(b"\0") == b".reloc"
        and struct.unpack_from("<I", pe_data, sec_off + i * 40 + 8)[0] > 0
        for i in range(num_sec)
    )
    assert has_reloc, "Missing or empty .reloc section in o1disp.sys!"
    assert checksum != 0, "PE CheckSum is 0 in o1disp.sys!"
    print(f"[PASS] Valid .reloc + non-zero PE CheckSum (0x{checksum:08X}) verified in o1disp.sys")
    print(f"[OK] {out_sys} ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
