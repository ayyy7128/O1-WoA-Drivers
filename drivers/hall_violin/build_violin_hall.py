#!/usr/bin/env python3
"""Build, host-test, verify (ARM64 PE + .reloc + 0 SIMD/FP + Build 26200 exports), and sign violin o1hall v1.0.0.1."""
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent.parent
OUT = HERE / "out" / "o1hall"
BUILD = HERE / "build"
SIGNER_DIR = REPO_ROOT / "tools"
NTOS_REF = Path(os.environ.get("O1_NTOS_REF", ""))
THUMBPRINT = os.environ.get("O1_THUMBPRINT", "")

OUT.mkdir(parents=True, exist_ok=True)
BUILD.mkdir(parents=True, exist_ok=True)

NTOS_EXPORTS = [
    "IoCreateDevice",
    "IoCreateSymbolicLink",
    "IoDeleteDevice",
    "IoDeleteSymbolicLink",
    "IoReleaseCancelSpinLock",
    "IofCallDriver",
    "IofCompleteRequest",
    "KeAcquireSpinLockRaiseToDpc",
    "KeDelayExecutionThread",
    "KeInitializeEvent",
    "KeInitializeSpinLock",
    "KeReleaseSpinLock",
    "KeSetEvent",
    "KeWaitForSingleObject",
    "MmMapIoSpace",
    "MmUnmapIoSpace",
    "ObDereferenceObject",
    "ObReferenceObjectByHandle",
    "PoCallDriver",
    "PoStartNextPowerIrp",
    "PsCreateSystemThread",
    "PsTerminateSystemThread",
    "RtlInitUnicodeString",
    "ZwClose",
    "ZwCreateFile",
    "ZwOpenKey",
    "ZwQueryValueKey",
    "ZwWriteFile",
]

NTOS_DEF = "LIBRARY ntoskrnl.exe\nEXPORTS\n" + "\n".join(NTOS_EXPORTS) + "\n"

HID_DEF = """LIBRARY HIDCLASS.SYS
EXPORTS
HidRegisterMinidriver
"""

K32_DEF = """LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateFileW
DeviceIoControl
ExitProcess
GetCommandLineW
GetLastError
GetStdHandle
Sleep
WriteFile
"""


def wsl_path(p: Path) -> str:
    s = str(p.resolve())
    return "/mnt/" + s[0].lower() + s[2:].replace("\\", "/")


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
        sys.exit(1)
    return p.stdout


def patch_pe_checksum(path: Path) -> int:
    data = bytearray(path.read_bytes())
    pe_off = int.from_bytes(data[0x3C:0x40], "little")
    csum_off = pe_off + 24 + 64
    data[csum_off:csum_off + 4] = b"\x00\x00\x00\x00"
    csum = 0
    for i in range(0, len(data), 2):
        w = data[i] | ((data[i + 1] if i + 1 < len(data) else 0) << 8)
        csum += w
        csum = (csum & 0xFFFF) + (csum >> 16)
    csum = (csum & 0xFFFF) + (csum >> 16)
    csum += len(data)
    data[csum_off:csum_off + 4] = csum.to_bytes(4, "little")
    path.write_bytes(bytes(data))
    return csum


def verify_exports_against_ntos(sys_path: Path) -> None:
    imp_txt = wsl(f"llvm-readobj --coff-imports '{wsl_path(sys_path)}'")
    imports: dict[str, list[str]] = {}
    cur_dll = None
    for line in imp_txt.splitlines():
        s = line.strip()
        if s.startswith("Name:"):
            cur_dll = s.split(":", 1)[1].strip()
            imports.setdefault(cur_dll, [])
        elif s.startswith("Symbol:") and cur_dll:
            sym = s.split(":", 1)[1].strip().split()[0]
            imports[cur_dll].append(sym)

    assert set(imports.keys()) == {"ntoskrnl.exe", "HIDCLASS.SYS"}, f"Unexpected DLL imports: {imports}"
    assert imports["HIDCLASS.SYS"] == ["HidRegisterMinidriver"], f"Unexpected HIDCLASS imports: {imports['HIDCLASS.SYS']}"

    if NTOS_REF.is_file():
        exp_txt = wsl(f"llvm-readobj --coff-exports '{wsl_path(NTOS_REF)}'")
        ntos_syms = set(re.findall(r"Name:\s+(\S+)", exp_txt))
        missing = [s for s in imports["ntoskrnl.exe"] if s not in ntos_syms]
        assert not missing, f"Missing ntoskrnl Build 26200 exports: {missing}"
        print(f"[PASS Gate 4] All {len(imports['ntoskrnl.exe'])} ntoskrnl.exe imports verified against Build 26200 ntoskrnl.exe + HIDCLASS.SYS(HidRegisterMinidriver)")
    else:
        print(f"[WARN Gate 4] Reference ntoskrnl.exe not found at {NTOS_REF}; imports={imports}")


def main() -> None:
    (BUILD / "ntoskrnl.def").write_text(NTOS_DEF, encoding="ascii")
    (BUILD / "hidclass.def").write_text(HID_DEF, encoding="ascii")
    (BUILD / "kernel32.def").write_text(K32_DEF, encoding="ascii")

    w_src = wsl_path(HERE)
    w_bld = wsl_path(BUILD)
    w_out = wsl_path(OUT)

    # 1. Host unit tests (WSL gcc)
    ht_out = wsl(
        f"gcc -std=c11 -O2 -Wall -Wextra -Werror -I'{w_src}' "
        f"'{w_src}/test_o1hall_host.c' -o '{w_bld}/test_o1hall_host' && "
        f"'{w_bld}/test_o1hall_host'"
    )
    print(ht_out.strip())

    # 2. Import libs
    wsl(
        f"lld-link /dll /noentry /machine:arm64 /def:'{w_bld}/ntoskrnl.def' /out:'{w_bld}/ntos_d.dll' /implib:'{w_bld}/ntoskrnl.lib' && "
        f"lld-link /dll /noentry /machine:arm64 /def:'{w_bld}/hidclass.def' /out:'{w_bld}/hid_d.dll' /implib:'{w_bld}/hidclass.lib' && "
        f"lld-link /dll /noentry /machine:arm64 /def:'{w_bld}/kernel32.def' /out:'{w_bld}/k32_d.dll' /implib:'{w_bld}/kernel32.lib'"
    )

    # 3. Compile & link o1hall.sys (freestanding ARM64, 0 SIMD/FP)
    wsl(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -mgeneral-regs-only "
        f"-fno-stack-protector -fno-stack-check -fno-builtin -Wall -Wextra -Werror "
        f"-I'{w_src}' -c '{w_src}/o1hall.c' -o '{w_bld}/o1hall.obj' && "
        f"lld-link /dll /driver /nodefaultlib /subsystem:native /entry:DriverEntry /machine:arm64 /base:0x140000000 "
        f"'{w_bld}/o1hall.obj' '{w_bld}/ntoskrnl.lib' '{w_bld}/hidclass.lib' /out:'{w_bld}/o1hall_raw.sys'"
    )

    # 4. Verify 0 SIMD/FP + .reloc + exports
    dis = wsl(f"llvm-objdump -d '{w_bld}/o1hall_raw.sys'")
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fsub|fmul|fdiv|movi|ld1|st1|cnt|uzp|zip|dup|tbl)\b")
    insns = 0
    bad = []
    for line in dis.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t", 2)
        if len(parts) < 3:
            continue
        insns += 1
        if simd_re.search(parts[1].strip() + " " + parts[2].strip()):
            bad.append(line.strip())
    assert not bad, f"SIMD/FP found: {bad[:5]}"

    secs = wsl(f"llvm-readobj --sections '{w_bld}/o1hall_raw.sys'")
    assert ".reloc" in secs, "Missing .reloc section"
    print(f"[PASS Gate 2/3] o1hall.sys: 0 SIMD/FP across {insns} A64 insns, valid .reloc")

    verify_exports_against_ntos(BUILD / "o1hall_raw.sys")

    # 5. Compile & link o1hallctl.exe (console, freestanding ARM64, kernel32.dll only)
    wsl(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -mgeneral-regs-only "
        f"-fno-stack-protector -fno-stack-check -fno-builtin -Wall -Wextra -Werror "
        f"-I'{w_src}' -c '{w_src}/o1hallctl.c' -o '{w_bld}/o1hallctl.obj' && "
        f"lld-link /nodefaultlib /subsystem:console /entry:o1hallctl_entry /machine:arm64 "
        f"'{w_bld}/o1hallctl.obj' '{w_bld}/kernel32.lib' /out:'{w_out}/o1hallctl.exe'"
    )

    out_sys = OUT / "o1hall.sys"
    out_inf = OUT / "o1hall.inf"
    out_cat = OUT / "o1hall.cat"
    out_ctl = OUT / "o1hallctl.exe"

    out_sys.write_bytes((BUILD / "o1hall_raw.sys").read_bytes())
    csum_sys = patch_pe_checksum(out_sys)
    csum_ctl = patch_pe_checksum(out_ctl)

    inf_txt = (HERE / "o1hall.inf").read_text(encoding="utf-8")
    out_inf.write_bytes(inf_txt.replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8"))

    # 6. Optionally sign binaries & build + sign .cat (set O1_THUMBPRINT to sign)
    if THUMBPRINT:
        sys.path.insert(0, str(SIGNER_DIR))
        import o1_cat_signer as signer
        signer.O1_THUMBPRINT = THUMBPRINT
        signer.sign_authenticode_sha256(out_sys)
        signer.sign_authenticode_sha256(out_ctl)
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
        print(f"[PASS Gate 5] o1hall.cat ({cat_info['size']} B) members={list(cat_info['member_hashes'].keys())}")
    else:
        print("[INFO Gate 5] Unsigned build (set O1_THUMBPRINT to sign o1hall.sys/.cat/o1hallctl.exe)")

    print(f"[PASS Gate 5] o1hall.sys ({out_sys.stat().st_size} B, csum=0x{csum_sys:08X}) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()[:16]}")
    print(f"[PASS Gate 5] o1hallctl.exe ({out_ctl.stat().st_size} B, csum=0x{csum_ctl:08X})")


if __name__ == "__main__":
    main()
