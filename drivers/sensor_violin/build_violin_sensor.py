#!/usr/bin/env python3
"""Build, host-test, verify (0 SIMD/FP + Build 26200 imports + .reloc + CheckSum), and optionally sign violin o1sensor."""
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent.parent
BUILD = HERE / "build"
OUT = HERE / "out" / "o1sensor"
SIGNER_DIR = REPO_ROOT / "tools"
THUMBPRINT = os.environ.get("O1_THUMBPRINT", "")

ALLOWED_IMPORTS = {
    "ntoskrnl.exe": {
        "ExAllocatePool2", "ExFreePoolWithTag", "RtlInitUnicodeString",
        "IoCreateDevice", "IoDeleteDevice", "IoCreateSymbolicLink", "IoDeleteSymbolicLink",
        "IofCompleteRequest", "IofCallDriver", "IoAcquireCancelSpinLock", "IoReleaseCancelSpinLock",
        "IoCreateSynchronizationEvent", "PoStartNextPowerIrp", "PoCallDriver",
        "KeInitializeSpinLock", "KeAcquireSpinLockRaiseToDpc", "KeReleaseSpinLock",
        "KeInitializeEvent", "KeSetEvent", "KeWaitForSingleObject", "KeDelayExecutionThread",
        "KeStallExecutionProcessor", "PsCreateSystemThread", "PsTerminateSystemThread",
        "ObReferenceObjectByHandle", "ObfDereferenceObject", "ZwClose",
        "ZwCreateFile", "ZwWriteFile", "MmMapIoSpaceEx", "MmUnmapIoSpace",
    },
    "HIDCLASS.SYS": {
        "HidRegisterMinidriver",
    },
}

SIMD_FP_RE = re.compile(
    r"\b(?:fmov|fadd|fsub|fmul|fdiv|fcmp|fcvt\w*|scvtf|ucvtf|ldr\s+[qdsbh]\d+|str\s+[qdsbh]\d+|"
    r"ldp\s+[qdsbh]\d+|stp\s+[qdsbh]\d+|movi|dup|ins|umov|smov|eor\s+v\d+|orr\s+v\d+|"
    r"and\s+v\d+|add\s+v\d+|sub\s+v\d+|cnt\s+v\d+|uaddlv)\b",
    re.IGNORECASE,
)


def wsl_path(p: Path) -> str:
    s = str(p.resolve())
    return "/mnt/" + s[0].lower() + s[2:].replace("\\", "/")


def wsl(cmd_str: str) -> str:
    res = subprocess.run(
        ["wsl", "-d", "Ubuntu-24.04", "--", "bash", "-lc", cmd_str],
        capture_output=True, text=True, encoding="utf-8", errors="replace",
    )
    if res.returncode != 0:
        print("WSL FAILED:", cmd_str)
        if res.stdout:
            print(res.stdout)
        if res.stderr:
            print(res.stderr)
        sys.exit(res.returncode)
    return res.stdout


def make_def(path: Path, lib_name: str, exports: list[str]) -> None:
    path.write_text(
        f"LIBRARY {lib_name}\nEXPORTS\n" + "".join(f"    {sym}\n" for sym in exports),
        encoding="ascii", newline="\n",
    )


def check_pe_gates(sys_path: Path) -> None:
    w_sys = wsl_path(sys_path)
    dis = wsl(f"llvm-objdump -d '{w_sys}'")
    bad = [l.strip() for l in dis.splitlines() if SIMD_FP_RE.search(l)]
    if bad:
        print("ERROR: SIMD/FP instructions found in o1sensor.sys:")
        for l in bad[:20]:
            print("  ", l)
        sys.exit(1)
    print("[GATE] 0 SIMD/FP instructions: PASS")

    imp_txt = wsl(f"llvm-readobj --coff-imports '{w_sys}'")
    cur_dll = None
    found_imps: dict[str, set[str]] = {}
    for l in imp_txt.splitlines():
        m = re.search(r"Name:\s*(\S+)", l)
        if m and m.group(1).lower().endswith((".exe", ".sys", ".dll")):
            cur_dll = m.group(1)
            found_imps.setdefault(cur_dll, set())
        m2 = re.search(r"Symbol:\s*(\S+)", l)
        if m2 and cur_dll:
            found_imps[cur_dll].add(m2.group(1))
    for dll, syms in found_imps.items():
        if dll not in ALLOWED_IMPORTS:
            print(f"ERROR: Disallowed import DLL: {dll}")
            sys.exit(1)
        extra = syms - ALLOWED_IMPORTS[dll]
        if extra:
            print(f"ERROR: Disallowed imports from {dll}: {extra}")
            sys.exit(1)
    print(f"[GATE] Build 26200 imports only ({sum(len(v) for v in found_imps.values())} syms): PASS")

    data = sys_path.read_bytes()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off:pe_off + 4] == b"PE\0\0"
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    checksum = struct.unpack_from("<I", data, opt_off + 64)[0]
    sec_off = opt_off + opt_sz
    has_reloc = False
    for i in range(num_sec):
        so = sec_off + i * 40
        name = data[so:so + 8].rstrip(b"\0").decode("ascii", errors="ignore")
        vsize = struct.unpack_from("<I", data, so + 8)[0]
        if name == ".reloc" and vsize > 0:
            has_reloc = True
    if not has_reloc:
        print("ERROR: Missing or empty .reloc section!")
        sys.exit(1)
    if checksum == 0:
        print("ERROR: PE CheckSum is 0!")
        sys.exit(1)
    print(f"[GATE] Valid .reloc + non-zero PE CheckSum (0x{checksum:08X}): PASS")


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


def main() -> None:
    BUILD.mkdir(parents=True, exist_ok=True)
    OUT.mkdir(parents=True, exist_ok=True)

    w_src = wsl_path(HERE)
    w_bld = wsl_path(BUILD)

    # 1. Host unit tests
    out = wsl(
        f"gcc -O2 -Wall -Wextra -Werror -o '{w_bld}/test_o1sensor_host' "
        f"'{w_src}/test_o1sensor_host.c' && '{w_bld}/test_o1sensor_host'"
    )
    print(out.strip())

    # 2. Generate ARM64 import libraries (.def -> .lib via llvm-dlltool)
    make_def(BUILD / "ntoskrnl.def", "ntoskrnl.exe", sorted(ALLOWED_IMPORTS["ntoskrnl.exe"]))
    make_def(BUILD / "hidclass.def", "HIDCLASS.SYS", sorted(ALLOWED_IMPORTS["HIDCLASS.SYS"]))
    make_def(BUILD / "kernel32.def", "kernel32.dll", [
        "GetStdHandle", "WriteFile", "GetCommandLineA", "GetCommandLineW",
        "CreateFileW", "DeviceIoControl", "CloseHandle", "GetLastError",
        "Sleep", "ExitProcess",
    ])
    make_def(BUILD / "setupapi.def", "setupapi.dll", [
        "SetupDiCreateDeviceInfoList", "SetupDiGetClassDevsW", "SetupDiEnumDeviceInfo",
        "SetupDiGetDeviceRegistryPropertyW", "SetupDiCreateDeviceInfoW",
        "SetupDiSetDeviceRegistryPropertyW", "SetupDiCallClassInstaller",
        "SetupDiDestroyDeviceInfoList",
    ])
    make_def(BUILD / "newdev.def", "newdev.dll", [
        "UpdateDriverForPlugAndPlayDevicesW",
    ])

    wsl(
        f"cd '{w_bld}' && "
        f"llvm-dlltool -m arm64 -d ntoskrnl.def -l ntoskrnl.lib && "
        f"llvm-dlltool -m arm64 -d hidclass.def -l hidclass.lib && "
        f"llvm-dlltool -m arm64 -d kernel32.def -l kernel32.lib && "
        f"llvm-dlltool -m arm64 -d setupapi.def -l setupapi.lib && "
        f"llvm-dlltool -m arm64 -d newdev.def -l newdev.lib"
    )

    # 3. Cross-compile o1sensor.sys (pure freestanding C11, 0 SIMD/FP)
    wsl(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding "
        f"-mgeneral-regs-only -fno-stack-protector -fno-stack-check -fno-builtin "
        f"-Wall -Wextra -Werror -c '{w_src}/o1sensor.c' -o '{w_bld}/o1sensor.obj' && "
        f"lld-link /dll /driver /fixed:no /subsystem:native /machine:arm64 /base:0x140000000 "
        f"/entry:DriverEntry /nodefaultlib /integritycheck /dynamicbase /nxcompat /release "
        f"/out:'{w_bld}/o1sensor.sys' '{w_bld}/o1sensor.obj' "
        f"'{w_bld}/ntoskrnl.lib' '{w_bld}/hidclass.lib'"
    )

    # 4. Cross-compile o1sensorctl.exe & o1sensor_install.exe (freestanding ARM64)
    wsl(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding "
        f"-mgeneral-regs-only -fno-stack-protector -fno-stack-check -fno-builtin "
        f"-Wall -Wextra -Werror -c '{w_src}/o1sensorctl.c' -o '{w_bld}/o1sensorctl.obj' && "
        f"lld-link /subsystem:console /machine:arm64 /entry:mainCRTStartup "
        f"/nodefaultlib /dynamicbase /nxcompat /release "
        f"/out:'{w_bld}/o1sensorctl.exe' '{w_bld}/o1sensorctl.obj' '{w_bld}/kernel32.lib'"
    )
    wsl(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding "
        f"-mgeneral-regs-only -fno-stack-protector -fno-stack-check -fno-builtin "
        f"-Wall -Wextra -Werror -c '{w_src}/o1sensor_install.c' -o '{w_bld}/o1sensor_install.obj' && "
        f"lld-link /subsystem:console /machine:arm64 /entry:mainCRTStartup "
        f"/nodefaultlib /dynamicbase /nxcompat /release "
        f"/out:'{w_bld}/o1sensor_install.exe' '{w_bld}/o1sensor_install.obj' "
        f"'{w_bld}/kernel32.lib' '{w_bld}/setupapi.lib' '{w_bld}/newdev.lib'"
    )

    # 5. Stage outputs
    for fname in ("o1sensor.sys", "o1sensorctl.exe", "o1sensor_install.exe"):
        shutil.copy2(BUILD / fname, OUT / fname)
    inf_txt = (HERE / "o1sensor.inf").read_text(encoding="utf-8")
    (OUT / "o1sensor.inf").write_bytes(inf_txt.replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8"))

    # 6. Optionally sign binaries & generate .cat (set O1_THUMBPRINT to sign)
    out_sys = OUT / "o1sensor.sys"
    out_inf = OUT / "o1sensor.inf"
    out_cat = OUT / "o1sensor.cat"
    if THUMBPRINT:
        sys.path.insert(0, str(SIGNER_DIR))
        import o1_cat_signer as signer
        signer.O1_THUMBPRINT = THUMBPRINT
        signer.sign_authenticode_sha256(out_sys)
        signer.sign_authenticode_sha256(OUT / "o1sensorctl.exe")
        signer.sign_authenticode_sha256(OUT / "o1sensor_install.exe")
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
        print(f"[SIGN] o1sensor.cat ({cat_info['size']} B) members={list(cat_info['member_hashes'].keys())}")
    else:
        print("[INFO] Unsigned build (set O1_THUMBPRINT to sign o1sensor.sys/.cat/tools)")

    # 7. Run PE binary gates on final o1sensor.sys
    check_pe_gates(out_sys)

    print("\n=== o1sensor Build Summary ===")
    for fname in ("o1sensor.sys", "o1sensor.inf", "o1sensorctl.exe", "o1sensor_install.exe"):
        p = OUT / fname
        print(f"  {fname:22s}  {p.stat().st_size:7d} bytes  SHA256={sha256(p)[:16]}")


if __name__ == "__main__":
    main()
