#!/usr/bin/env python3
"""
build_o1fp.py - Build, host-test, verify (Gate 1/2/3/5), and optionally sign:
  - o1fp.sys         (ARM64 WBDI kernel driver, 0 SIMD/FP)
  - o1fp_adapter.dll (ARM64 WBF Sensor + Engine Adapter, /INTEGRITYCHECK)
  - o1fp_install.exe (ROOT\\O1FP PnP creator)
  - o1fp_test.exe    (WinBio enum + live 132x32 frame capture test)
  - o1fp.cat + o1fp.inf
Outputs into ./out/o1fp/. Set O1_THUMBPRINT=<cert_sha1> to sign.
"""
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
BUILD_DIR = HERE / "build"
OUT_DIR = HERE / "out" / "o1fp"
TOOLS_DIR = REPO_ROOT / "tools"
THUMBPRINT = os.environ.get("O1_THUMBPRINT", "")

ALLOWED_KM_IMPORTS = {
    "ntoskrnl.exe": {
        "IoCreateDevice", "IoDeleteDevice", "IoAttachDeviceToDeviceStack", "IoDetachDevice",
        "IoRegisterDeviceInterface", "IoSetDeviceInterfaceState", "RtlFreeUnicodeString",
        "IofCompleteRequest", "IofCallDriver", "PoStartNextPowerIrp", "PoCallDriver",
    }
}

SIMD_FP_RE = re.compile(
    r"\b(?:fmov|fadd|fsub|fmul|fdiv|fcmp|fcvt\w*|scvtf|ucvtf|ldr\s+[qdsbh]\d+|str\s+[qdsbh]\d+|"
    r"ldp\s+[qdsbh]\d+|stp\s+[qdsbh]\d+|movi|dup|ins|umov|smov|eor\s+v\d+|orr\s+v\d+|"
    r"and\s+v\d+|add\s+v\d+|sub\s+v\d+|cnt\s+v\d+|uaddlv)\b",
    re.IGNORECASE,
)


def to_wsl(p: Path) -> str:
    s = str(p.resolve()).replace("\\", "/")
    if len(s) >= 2 and s[1] == ":":
        return f"/mnt/{s[0].lower()}{s[2:]}"
    return s


def wsl(cmd_str: str) -> None:
    res = subprocess.run(["wsl", "-d", "Ubuntu-24.04", "--", "bash", "-lc", cmd_str])
    if res.returncode != 0:
        sys.exit(res.returncode)


def make_def(path: Path, lib_name: str, exports: list[str]) -> None:
    path.write_text(
        f"LIBRARY {lib_name}\nEXPORTS\n" + "".join(f"    {sym}\n" for sym in exports),
        encoding="ascii", newline="\n",
    )


def fix_pe_checksum(path: Path) -> int:
    data = bytearray(path.read_bytes())
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    csum_off = pe_off + 24 + 64
    struct.pack_into("<I", data, csum_off, 0)
    csum = 0
    for i in range(0, len(data) - (len(data) & 1), 2):
        csum += struct.unpack_from("<H", data, i)[0]
        csum = (csum & 0xFFFF) + (csum >> 16)
    if len(data) & 1:
        csum += data[-1]
        csum = (csum & 0xFFFF) + (csum >> 16)
    csum = (csum & 0xFFFF) + (csum >> 16)
    csum = (csum + len(data)) & 0xFFFFFFFF
    struct.pack_into("<I", data, csum_off, csum)
    path.write_bytes(data)
    return csum


def check_km_gates(sys_path: Path) -> None:
    w_sys = to_wsl(sys_path)
    dis = subprocess.check_output(
        ["wsl", "-d", "Ubuntu-24.04", "--", "llvm-objdump", "-d", w_sys],
        text=True,
    )
    bad = [l.strip() for l in dis.splitlines() if SIMD_FP_RE.search(l)]
    if bad:
        print("ERROR: SIMD/FP instructions found in o1fp.sys:", bad[:10])
        sys.exit(1)
    print("[PASS Gate 2] 0 SIMD/FP instructions in o1fp.sys")

    imp_txt = subprocess.check_output(
        ["wsl", "-d", "Ubuntu-24.04", "--", "llvm-readobj", "--coff-imports", w_sys],
        text=True,
    )
    cur_dll, found = None, {}
    for l in imp_txt.splitlines():
        m = re.search(r"Name:\s*(\S+)", l)
        if m and m.group(1).lower().endswith((".exe", ".sys", ".dll")):
            cur_dll = m.group(1)
            found.setdefault(cur_dll, set())
        m2 = re.search(r"Symbol:\s*(\S+)", l)
        if m2 and cur_dll:
            found[cur_dll].add(m2.group(1))
    for dll, syms in found.items():
        if dll not in ALLOWED_KM_IMPORTS or (syms - ALLOWED_KM_IMPORTS[dll]):
            print(f"ERROR: Disallowed KM imports in {dll}: {syms}")
            sys.exit(1)
    print(f"[PASS Gate 2b] KM imports verified ({sum(len(v) for v in found.values())} syms)")

    data = sys_path.read_bytes()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe_off + 20)[0]
    sec_off = pe_off + 24 + opt_sz
    has_reloc = any(
        data[sec_off + i * 40:sec_off + i * 40 + 8].rstrip(b"\0") == b".reloc"
        and struct.unpack_from("<I", data, sec_off + i * 40 + 8)[0] > 0
        for i in range(num_sec)
    )
    assert has_reloc, "Missing .reloc in o1fp.sys"
    print("[PASS Gate 3] Valid PE32+ ARM64 .reloc")


def main() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    w_src = to_wsl(HERE)
    w_bld = to_wsl(BUILD_DIR)
    w_out = to_wsl(OUT_DIR)

    # 1. Host unit test for o1fp_match.c
    wsl(
        f"gcc -O2 -Wall -Wextra -Werror -I'{w_src}' "
        f"-o '{w_bld}/test_o1fp_host' '{w_src}/test_o1fp_host.c' '{w_src}/o1fp_match.c' -lm "
        f"&& '{w_bld}/test_o1fp_host'"
    )

    # 2. Generate ARM64 import libraries
    make_def(BUILD_DIR / "ntoskrnl.def", "ntoskrnl.exe", sorted(ALLOWED_KM_IMPORTS["ntoskrnl.exe"]))
    make_def(BUILD_DIR / "kernel32.def", "kernel32.dll", [
        "GetStdHandle", "WriteFile", "ReadFile", "CreateFileA", "DeviceIoControl", "CloseHandle",
        "GetLastError", "GetFileSize", "SetFilePointer", "SetEndOfFile", "CreateDirectoryA",
        "DeleteFileA", "MoveFileExA", "VirtualAlloc", "VirtualFree", "GetCommandLineA",
        "Sleep", "ExitProcess", "GetTickCount", "GetProcessHeap", "HeapAlloc", "HeapFree",
        "CreateEventW", "SetEvent", "ResetEvent", "CreateThread", "WaitForSingleObject",
        "InitializeCriticalSection", "DeleteCriticalSection", "EnterCriticalSection", "LeaveCriticalSection",
    ])
    make_def(BUILD_DIR / "setupapi.def", "setupapi.dll", [
        "SetupDiGetClassDevsW", "SetupDiEnumDeviceInfo", "SetupDiGetDeviceRegistryPropertyW",
        "SetupDiCreateDeviceInfoList", "SetupDiCreateDeviceInfoW",
        "SetupDiSetDeviceRegistryPropertyW", "SetupDiCallClassInstaller", "SetupDiDestroyDeviceInfoList",
    ])
    make_def(BUILD_DIR / "winbio.def", "winbio.dll", [
        "WinBioEnumBiometricUnits", "WinBioFree",
    ])
    make_def(BUILD_DIR / "o1fp_adapter.def", "o1fp_adapter.dll", [
        "WbioQuerySensorInterface", "WbioQueryEngineInterface",
    ])

    cmds = ["set -e"]
    for m in ("ntoskrnl", "kernel32", "setupapi", "winbio"):
        cmds.append(f"llvm-dlltool -m arm64 -d '{w_bld}/{m}.def' -l '{w_bld}/{m}.lib'")

    cmds.append(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -ffreestanding -fno-builtin "
        f"-fno-stack-protector -fno-stack-check -mgeneral-regs-only -O2 -Wall -Wextra -Werror "
        f"-c '{w_src}/o1fp.c' -o '{w_bld}/o1fp.obj'"
    )
    cmds.append(
        f"lld-link /DLL /DRIVER /SUBSYSTEM:NATIVE /MACHINE:ARM64 /ENTRY:DriverEntry "
        f"/NODEFAULTLIB /BASE:0x140000000 /FIXED:NO /INTEGRITYCHECK /DYNAMICBASE /NXCOMPAT /RELEASE "
        f"/OUT:'{w_out}/o1fp.sys' '{w_bld}/o1fp.obj' '{w_bld}/ntoskrnl.lib'"
    )
    for fn in ("o1fp_tee", "o1fp_match", "o1fp_adapter"):
        cmds.append(
            f"clang --target=aarch64-pc-windows-msvc -std=c11 -ffreestanding -fno-builtin "
            f"-fno-stack-protector -O2 -Wall -Wextra -Werror -c '{w_src}/{fn}.c' -o '{w_bld}/{fn}.obj'"
        )
    cmds.append(
        f"lld-link /DLL /SUBSYSTEM:WINDOWS /MACHINE:ARM64 /ENTRY:DllMainCRTStartup "
        f"/NODEFAULTLIB /INTEGRITYCHECK /DYNAMICBASE /NXCOMPAT /RELEASE /DEF:'{w_bld}/o1fp_adapter.def' "
        f"/OUT:'{w_out}/o1fp_adapter.dll' "
        f"'{w_bld}/o1fp_adapter.obj' '{w_bld}/o1fp_tee.obj' '{w_bld}/o1fp_match.obj' '{w_bld}/kernel32.lib'"
    )
    cmds.append(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -ffreestanding -fno-builtin "
        f"-fno-stack-protector -fno-stack-check -O2 -Wall -Wextra -Werror "
        f"-c '{w_src}/o1fp_install.c' -o '{w_bld}/o1fp_install.obj'"
    )
    cmds.append(
        f"lld-link /SUBSYSTEM:CONSOLE /MACHINE:ARM64 /ENTRY:mainCRTStartup /NODEFAULTLIB "
        f"/DYNAMICBASE /NXCOMPAT /RELEASE "
        f"/OUT:'{w_out}/o1fp_install.exe' '{w_bld}/o1fp_install.obj' "
        f"'{w_bld}/kernel32.lib' '{w_bld}/setupapi.lib'"
    )
    cmds.append(
        f"clang --target=aarch64-pc-windows-msvc -std=c11 -ffreestanding -fno-builtin "
        f"-fno-stack-protector -O2 -Wall -Wextra -Werror "
        f"-c '{w_src}/o1fp_test.c' -o '{w_bld}/o1fp_test.obj'"
    )
    cmds.append(
        f"lld-link /SUBSYSTEM:CONSOLE /MACHINE:ARM64 /ENTRY:mainCRTStartup /NODEFAULTLIB "
        f"/DYNAMICBASE /NXCOMPAT /RELEASE "
        f"/OUT:'{w_out}/o1fp_test.exe' '{w_bld}/o1fp_test.obj' "
        f"'{w_bld}/o1fp_tee.obj' '{w_bld}/o1fp_match.obj' '{w_bld}/kernel32.lib' '{w_bld}/winbio.lib'"
    )
    wsl(" && ".join(cmds))

    sys_p = OUT_DIR / "o1fp.sys"
    dll_p = OUT_DIR / "o1fp_adapter.dll"
    ins_p = OUT_DIR / "o1fp_install.exe"
    tst_p = OUT_DIR / "o1fp_test.exe"
    inf_p = OUT_DIR / "o1fp.inf"
    cat_p = OUT_DIR / "o1fp.cat"
    shutil.copy2(HERE / "o1fp.inf", inf_p)

    for p in (sys_p, dll_p, ins_p, tst_p):
        c = fix_pe_checksum(p)
        print(f"[PASS Gate 1] {p.name} ({p.stat().st_size} B, csum=0x{c:08X})")

    check_km_gates(sys_p)

    if THUMBPRINT:
        sys.path.insert(0, str(TOOLS_DIR))
        import o1_cat_signer as signer
        signer.O1_THUMBPRINT = THUMBPRINT
        for p in (sys_p, dll_p, ins_p, tst_p):
            signer.sign_authenticode_sha256(p)
        cat_info = signer.build_and_sign_cat(cat_p, [inf_p, sys_p, dll_p])
        print(f"[PASS Gate 5] Signed o1fp.cat ({cat_info['size']} B) members={list(cat_info['member_hashes'].keys())}")
    else:
        print("[SKIP Gate 5] Set O1_THUMBPRINT=<SHA1> to Authenticode-sign outputs and generate o1fp.cat.")


if __name__ == "__main__":
    main()
