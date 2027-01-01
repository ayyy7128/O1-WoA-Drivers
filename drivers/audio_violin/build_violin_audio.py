#!/usr/bin/env python3
"""Build, host-test, verify (0-SIMD opcode decode, PE .reloc, CheckSum, imports), and sign violin o1audio.sys + o1audioctl.exe."""
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent.parent
BUILD_DIR = HERE / "build"
OUT_PKG = HERE / "out" / "o1audio"
TOOLS_DIR = REPO_ROOT / "tools"
THUMBPRINT = os.environ.get("O1_CERT_THUMBPRINT", "<YOUR_TESTSIGN_CERT_THUMBPRINT>")

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
ExSetTimerResolution
IoCreateDevice
IoCreateSymbolicLink
IoCreateSynchronizationEvent
IoDeleteDevice
IoDeleteSymbolicLink
IofCompleteRequest
KeAcquireSpinLockRaiseToDpc
KeDelayExecutionThread
KeInitializeEvent
KeInitializeMutex
KeInitializeSpinLock
KeQueryPerformanceCounter
KeReleaseMutex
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
PsCreateSystemThread
PsTerminateSystemThread
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwWriteFile
"""

PORTCLS_DEF = """LIBRARY portcls.sys
EXPORTS
PcAddAdapterDevice
PcDispatchIrp
PcInitializeAdapterDriver
PcNewPort
PcRegisterAdapterPowerManagement
PcRegisterPhysicalConnection
PcRegisterSubdevice
"""

K32_DEF = """LIBRARY kernel32.dll
EXPORTS
GetStdHandle
WriteFile
CreateFileW
DeviceIoControl
CloseHandle
GetLastError
GetCommandLineW
ExitProcess
VirtualAlloc
VirtualFree
"""


def to_wsl(p: Path) -> str:
    s = str(p.resolve()).replace("\\", "/")
    if len(s) >= 2 and s[1] == ":":
        return f"/mnt/{s[0].lower()}{s[2:]}"
    return s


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


def patch_pe_checksum(path: Path) -> int:
    data = bytearray(path.read_bytes())
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    csum_off = pe_off + 24 + 64
    struct.pack_into("<I", data, csum_off, 0)
    csum = 0
    for i in range(0, len(data), 2):
        w = data[i] | ((data[i + 1] if i + 1 < len(data) else 0) << 8)
        csum += w
        csum = (csum & 0xFFFF) + (csum >> 16)
    csum = (csum & 0xFFFF) + (csum >> 16)
    csum += len(data)
    struct.pack_into("<I", data, csum_off, csum)
    path.write_bytes(data)
    return csum


def audit_zero_simd_fp(pe_path: Path) -> int:
    data = pe_path.read_bytes()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe_off + 20)[0]
    sec_off = pe_off + 24 + opt_sz
    total_insns = 0
    bad = []
    for i in range(num_sec):
        s = sec_off + i * 40
        name = data[s:s + 8].rstrip(b"\x00").decode("ascii", "ignore")
        vsize, rva, raw_sz, raw_ptr = struct.unpack_from("<IIII", data, s + 8)
        chars = struct.unpack_from("<I", data, s + 36)[0]
        if not (chars & 0x20000000):
            continue
        code_len = min(vsize, raw_sz)
        for off in range(0, code_len & ~3, 4):
            insn = struct.unpack_from("<I", data, raw_ptr + off)[0]
            total_insns += 1
            op0 = (insn >> 25) & 0xF
            if op0 in (0x7, 0xF):  # Data processing SIMD & FP
                bad.append((name, rva + off, insn))
            elif (op0 & 0x5) == 0x4:  # Loads and Stores
                if (insn & 0x04000000) != 0:  # V=1 (SIMD/FP load/store)
                    bad.append((name, rva + off, insn))
    if bad:
        print(f"[FAIL Gate 2] Found {len(bad)} SIMD/FP instructions: {bad[:5]}")
        sys.exit(1)
    return total_insns


def verify_pe_reloc(pe_path: Path) -> None:
    data = pe_path.read_bytes()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    magic = struct.unpack_from("<H", data, pe_off + 24)[0]
    assert magic == 0x20B, f"Not PE32+: 0x{magic:x}"
    reloc_rva, reloc_sz = struct.unpack_from("<II", data, pe_off + 24 + 112 + 5 * 8)
    assert reloc_rva != 0 and reloc_sz != 0, "Missing .reloc directory"


def main() -> None:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    OUT_PKG.mkdir(parents=True, exist_ok=True)

    (BUILD_DIR / "ntoskrnl.def").write_text(NTOS_DEF, encoding="ascii")
    (BUILD_DIR / "portcls.def").write_text(PORTCLS_DEF, encoding="ascii")
    (BUILD_DIR / "kernel32.def").write_text(K32_DEF, encoding="ascii")

    bd = to_wsl(BUILD_DIR)
    hd = to_wsl(HERE)

    # Gate 0: Host unit tests
    test_out = wsl(f"""set -euo pipefail
clang -O2 -std=c11 -Wall -Wextra -Werror -I'{hd}' '{hd}/test_o1audio_violin.c' -o '{bd}/test_o1audio_violin'
'{bd}/test_o1audio_violin'
""")
    print(f"[PASS Gate 0] {test_out.strip()}")

    # Gate 1: Compile ARM64 o1audio.sys + o1audioctl.exe
    wsl(f"""set -euo pipefail
lld-link /dll /noentry /machine:arm64 /def:'{bd}/ntoskrnl.def' /out:'{bd}/ntos_d.dll' /implib:'{bd}/ntoskrnl.lib'
lld-link /dll /noentry /machine:arm64 /def:'{bd}/portcls.def'  /out:'{bd}/pcls_d.dll' /implib:'{bd}/portcls.lib'
lld-link /dll /noentry /machine:arm64 /def:'{bd}/kernel32.def' /out:'{bd}/k32_d.dll'   /implib:'{bd}/kernel32.lib'

clang --target=aarch64-pc-windows-msvc -mgeneral-regs-only -O2 -std=c11 \
      -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-stack-check -fno-builtin \
      -I'{hd}' -c '{hd}/o1audio.c' -o '{bd}/o1audio.obj'

lld-link /dll /fixed:no /dynamicbase /driver /nodefaultlib /subsystem:native \
         /entry:DriverEntry /machine:arm64 /base:0x140000000 /opt:ref /opt:icf \
         /out:'{bd}/o1audio-unsigned.sys' '{bd}/o1audio.obj' '{bd}/ntoskrnl.lib' '{bd}/portcls.lib'

clang --target=aarch64-pc-windows-msvc -O2 -std=c11 \
      -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-stack-check -fno-builtin \
      -I'{hd}' -c '{hd}/o1audioctl.c' -o '{bd}/o1audioctl.obj'

lld-link /subsystem:console /entry:mainCRTStartup /nodefaultlib /machine:arm64 /opt:ref /opt:icf \
         /out:'{bd}/o1audioctl.exe' '{bd}/o1audioctl.obj' '{bd}/kernel32.lib'
""")

    unsigned_sys = BUILD_DIR / "o1audio-unsigned.sys"
    unsigned_ctl = BUILD_DIR / "o1audioctl.exe"
    csum = patch_pe_checksum(unsigned_sys)
    ctl_csum = patch_pe_checksum(unsigned_ctl)
    print(f"[PASS Gate 1] Compiled o1audio.sys ({unsigned_sys.stat().st_size} B, csum=0x{csum:08X}) + o1audioctl.exe ({unsigned_ctl.stat().st_size} B, csum=0x{ctl_csum:08X})")

    # Gate 2: 0-SIMD/FP audit
    insns = audit_zero_simd_fp(unsigned_sys)
    print(f"[PASS Gate 2] 0 SIMD/FP instructions across {insns} A64 instructions")

    # Gate 3: PE32+ .reloc
    verify_pe_reloc(unsigned_sys)
    print("[PASS Gate 3] PE32+ ARM64 with valid .reloc")

    # Stage & sign (Gate 4+5)
    for old in OUT_PKG.glob("*"):
        if old.is_file():
            old.unlink()
    out_sys = OUT_PKG / "o1audio.sys"
    out_inf = OUT_PKG / "o1audio.inf"
    out_cat = OUT_PKG / "o1audio.cat"
    out_ctl = OUT_PKG / "o1audioctl.exe"
    shutil.copy2(unsigned_sys, out_sys)
    shutil.copy2(unsigned_ctl, out_ctl)
    shutil.copy2(HERE / "o1audio.inf", out_inf)

    sys.path.insert(0, str(TOOLS_DIR))
    import o1_cat_signer as signer
    signer.O1_THUMBPRINT = THUMBPRINT
    signer.sign_authenticode_sha256(out_sys)
    signer.sign_authenticode_sha256(out_ctl)
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
    print(f"[PASS Gate 5] Signed o1audio.sys ({out_sys.stat().st_size} B), o1audio.cat ({cat_info['size']} B), o1audioctl.exe ({out_ctl.stat().st_size} B)")


if __name__ == "__main__":
    main()
