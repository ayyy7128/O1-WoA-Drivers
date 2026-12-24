#!/usr/bin/env python3
r"""
Build & offline verifier for Stage C:
  1) Native ARM64 Windows Khronos Vulkan 1.1 ICD: vulkan_o1gpu.dll + o1gpu_vk_icd.json
  2) Native ARM64 Windows Vulkan hardware test:   o1gpu_vktest.exe
  3) Mesa PanVK Win32 kernel backend host check:  panvk_o1gpu/o1gpu_kmod.c
Output: F:\WOA\jinghu_woa\v2_reboot\out\p1_pkg\o1gpu_vk\
"""
import hashlib
import json
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent
SRC_DIR = ROOT / "src"
MALI_REF = ROOT.parent / "refs" / "UniXNU-xring-o1-common" / "drivers" / "XringMaliCsf"

OUT_DIR = ROOT / "out" / "p1_pkg" / "o1gpu_vk"
BUILD_DIR = ROOT / "out" / "build" / "o1gpu_vk"
OUT_DIR.mkdir(parents=True, exist_ok=True)
BUILD_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"

KERNEL32_DEF = """LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateEventW
CreateFileW
DeviceIoControl
ExitProcess
FreeLibrary
GetCommandLineW
GetLastError
GetProcAddress
GetProcessHeap
GetStdHandle
HeapAlloc
HeapFree
LoadLibraryA
QueryPerformanceCounter
QueryPerformanceFrequency
ResetEvent
WaitForSingleObject
WriteFile
"""

HOST_TEST_C = r"""
#define O1GPU_VK_HOST_TEST 1
#define O1GPU_BRIDGE_HOST_TEST 1
#include "o1gpu_vk_icd.c"
#include "panvk_o1gpu/o1gpu_kmod.c"
#include <stdio.h>
#include <string.h>
#include <assert.h>

int main(void) {
    XringMaliAbiDeviceInfo dev;
    memset(&dev, 0, sizeof(dev));
    dev.gpu_id = 0xD8300015u;
    dev.csf_id = 0x04200412u;
    dev.shader_present = 0x05770677ULL;
    dev.thread_max_workgroup_size = 1024u;
    dev.timestamp_frequency = 38400000ULL;

    VkPhysicalDeviceProperties props;
    o1vk_fill_phys_props(&props, &dev);
    assert(props.apiVersion == VK_API_VERSION_1_1);
    assert(props.vendorID == 0x13B5u);
    assert(props.deviceID == 0xD8300015u);
    assert(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
    assert(strstr(props.deviceName, "Immortalis-G925 MC16") != NULL);
    assert(props.limits.maxComputeWorkGroupInvocations == 1024u);

    O1GPU_PAN_PROPS_MAP pmap;
    memset(&pmap, 0, sizeof(pmap));
    o1gpu_kmod_translate_props(&dev, &pmap);
    assert(pmap.gpu_id == 0xD8300015u && pmap.gpu_variant == 1u && pmap.gpu_revision == 5u);
    assert(pmap.shader_present == 0x05770677ULL);
    assert(sizeof(O1VK_VALHALL_MODULE_HDR) == 24u);
    printf("[PASS] Stage C Vulkan 1.1 ICD props/ABI & Mesa PanVK o1gpu_kmod backend verified\n");
    return 0;
}
"""


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print("FAILED:", " ".join(map(str, cmd)))
        if r.stdout:
            print(r.stdout)
        if r.stderr:
            print(r.stderr)
        sys.exit(r.returncode)
    return r


def main():
    # 1. Host TDD
    tc = BUILD_DIR / "test_o1gpu_vk.c"
    tc.write_text(HOST_TEST_C, encoding="utf-8")
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra -Wno-unused-function "
        "-I/mnt/f/WOA/jinghu_woa/v2_reboot/src "
        "-I/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf "
        "/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/o1gpu_vk/test_o1gpu_vk.c "
        "/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf/XringMaliCsfCore.c "
        "-o /tmp/o1gpu_vk_test && /tmp/o1gpu_vk_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        sys.exit(p.returncode)
    print(p.stdout.decode("utf-8", "replace").strip())

    # 2. kernel32.lib import lib for ARM64
    k32_def = BUILD_DIR / "kernel32.def"
    k32_lib = BUILD_DIR / "kernel32.lib"
    k32_def.write_text(KERNEL32_DEF, encoding="ascii")
    run([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{k32_def}", f"/out:{BUILD_DIR / 'k32_dummy.dll'}", f"/implib:{k32_lib}",
    ])

    cflags = [
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
        f"-I{SRC_DIR}", f"-I{MALI_REF}",
    ]

    # 3. Build vulkan_o1gpu.dll + compile-verify o1gpu_kmod.c for ARM64 Windows!
    obj_icd = BUILD_DIR / "o1gpu_vk_icd.obj"
    obj_core = BUILD_DIR / "XringMaliCsfCore_vk.obj"
    obj_kmod = BUILD_DIR / "o1gpu_kmod.obj"
    obj_test = BUILD_DIR / "o1gpu_vktest.obj"
    run(cflags + ["-c", str(SRC_DIR / "o1gpu_vk_icd.c"), "-o", str(obj_icd)])
    run(cflags + ["-c", str(MALI_REF / "XringMaliCsfCore.c"), "-o", str(obj_core)])
    run(cflags + ["-c", str(SRC_DIR / "panvk_o1gpu" / "o1gpu_kmod.c"), "-o", str(obj_kmod)])
    run(cflags + ["-c", str(SRC_DIR / "o1gpu_vktest.c"), "-o", str(obj_test)])

    out_dll = OUT_DIR / "vulkan_o1gpu.dll"
    run([
        str(LLD_LINK), "/dll", "/fixed:no", "/dynamicbase",
        "/entry:DllMainCRTStartup", "/machine:arm64", "/nodefaultlib",
        f"/out:{out_dll}", str(obj_icd), str(obj_core), str(k32_lib),
    ])

    out_exe = OUT_DIR / "o1gpu_vktest.exe"
    run([
        str(LLD_LINK), "/subsystem:console", "/entry:o1gpu_vktest_entry",
        "/machine:arm64", "/nodefaultlib",
        f"/out:{out_exe}", str(obj_test), str(obj_core), str(k32_lib),
    ])

    # 4. Verify Khronos ICD exports on vulkan_o1gpu.dll
    exps_out = run([str(LLVM_READOBJ), "--coff-exports", str(out_dll)]).stdout
    exps = {l.split(":", 1)[1].strip() for l in exps_out.splitlines() if l.strip().startswith("Name:")}
    req_exps = {
        "vk_icdNegotiateLoaderICDInterfaceVersion",
        "vk_icdGetInstanceProcAddr",
        "vk_icdGetPhysicalDeviceProcAddr",
    }
    assert req_exps <= exps, f"Missing Khronos ICD exports: {req_exps - exps}"
    print(f"[PASS] vulkan_o1gpu.dll Khronos ICD v5 exports verified: {sorted(exps)}")

    # 5. Write Khronos ICD JSON manifest
    icd_json = OUT_DIR / "o1gpu_vk_icd.json"
    icd_json.write_text(json.dumps({
        "file_format_version": "1.0.0",
        "ICD": {
            "library_path": ".\\vulkan_o1gpu.dll",
            "api_version": "1.1.0",
        },
    }, indent=2) + "\n", encoding="utf-8")

    dll_sha = hashlib.sha256(out_dll.read_bytes()).hexdigest()
    exe_sha = hashlib.sha256(out_exe.read_bytes()).hexdigest()
    print(f"[OK] vulkan_o1gpu.dll ({out_dll.stat().st_size} B) sha256={dll_sha}")
    print(f"[OK] o1gpu_vktest.exe ({out_exe.stat().st_size} B) sha256={exe_sha}")
    print(f"[OK] o1gpu_vk_icd.json ({icd_json.stat().st_size} B) + o1gpu_kmod.obj ARM64 compiled OK")
    print("=== ALL STAGE C VULKAN 1.1 ICD & PANVK KMOD GATES PASSED ===")


if __name__ == "__main__":
    main()
