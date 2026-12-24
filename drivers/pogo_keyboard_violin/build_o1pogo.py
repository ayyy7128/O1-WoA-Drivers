#!/usr/bin/env python3
"""Cross-compile o1pogo.sys (ARM64 Windows HID minidriver) in WSL Ubuntu-24.04."""
import hashlib
import subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE / "out"
BLD = HERE / "build"
OUT.mkdir(parents=True, exist_ok=True)
BLD.mkdir(parents=True, exist_ok=True)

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
ZwQueryInformationFile
ZwReadFile
ZwWriteFile
"""

HID_DEF = """LIBRARY HIDCLASS.SYS
EXPORTS
HidRegisterMinidriver
"""

(BLD / "ntoskrnl.def").write_text(NTOS_DEF, encoding="ascii")
(BLD / "hidclass.def").write_text(HID_DEF, encoding="ascii")

for name in ("ntoskrnl", "hidclass"):
    subprocess.check_call([
        "lld-link", "/dll", "/noentry", "/machine:arm64",
        f"/def:{BLD / (name + '.def')}",
        f"/out:{BLD / (name + '_d.dll')}",
        f"/implib:{BLD / (name + '.lib')}",
    ])

subprocess.check_call([
    "clang", "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
    "-mgeneral-regs-only", "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
    "-Wall", "-Wextra", "-Werror",
    "-c", str(HERE / "o1pogo.c"), "-o", str(BLD / "o1pogo.obj"),
])

sys_out = OUT / "o1pogo.sys"
subprocess.check_call([
    "lld-link", "/dll", "/driver", "/nodefaultlib", "/subsystem:native",
    "/entry:DriverEntry", "/machine:arm64", "/base:0x140000000",
    f"/out:{sys_out}", str(BLD / "o1pogo.obj"),
    str(BLD / "ntoskrnl.lib"), str(BLD / "hidclass.lib"),
])

(OUT / "o1pogo.inf").write_bytes((HERE / "o1pogo.inf").read_bytes())
print(f"[OK] {sys_out} ({sys_out.stat().st_size} B) sha256={hashlib.sha256(sys_out.read_bytes()).hexdigest()}")
