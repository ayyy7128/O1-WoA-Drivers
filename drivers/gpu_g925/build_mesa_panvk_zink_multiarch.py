#!/usr/bin/env python3
"""
Build Upstream Mesa 26.3.2 PanVK v13 (Vulkan 1.4) + Zink (OpenGL 4.6 on Vulkan WGL ICD)
for Windows 11 ARM64 (aarch64), WOW64 32-bit x86 (i686 -> FurMark v1.39 / 32-bit GL/VK),
and Prism 64-bit x64 (x86_64) targeting Xiaomi Pad 7 Ultra (jinghu / XRING O1 / Immortalis-G925 MC16).

Outputs:
  out/p1_pkg/panvk_win64/vulkan_panfrost.dll      (ARM64 Vulkan 1.4 ICD)
  out/p1_pkg/panvk_win64/panvk_icd.aarch64.json
  out/p1_pkg/panvk_win64/o1gl_zink_arm64.dll      (ARM64 OpenGL 4.6 WGL ICD -> Zink -> PanVK)
  out/p1_pkg/panvk_win64/vulkan_panfrost_x64.dll  (x86_64 Vulkan 1.4 ICD)
  out/p1_pkg/panvk_win64/panvk_icd.x86_64.json
  out/p1_pkg/panvk_win32/vulkan_panfrost_x86.dll  (x86 32-bit WOW64 Vulkan 1.4 ICD)
  out/p1_pkg/panvk_win32/panvk_icd.x86.json
  out/p1_pkg/panvk_win32/o1gl_zink_x86.dll        (x86 32-bit WOW64 OpenGL 4.6 WGL ICD -> FurMark!)
"""
import importlib.util
import os
import shutil
import subprocess
import sys
from pathlib import Path

MESA = Path.home() / "mesa_build" / "mesa-26.3.2"
MINGW = Path.home() / "mesa_build" / "llvm-mingw"
HOST_BUILD = Path.home() / "mesa_build" / "build_host_clc"
HOST_CLC_BIN = HOST_BUILD / "src" / "compiler"
SCRIPTS_DIR = Path("/mnt/f/WOA/jinghu_woa/v2_reboot/scripts")
OUT_WIN64 = Path("/mnt/f/WOA/jinghu_woa/v2_reboot/out/p1_pkg/panvk_win64")
OUT_WIN32 = Path("/mnt/f/WOA/jinghu_woa/v2_reboot/out/p1_pkg/panvk_win32")


def load_base_builder():
    spec = importlib.util.spec_from_file_location("base_panvk", SCRIPTS_DIR / "patch_and_build_panvk_win_arm64.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def setup_mingw_dx_stubs_all():
    for triple in ["aarch64-w64-mingw32", "i686-w64-mingw32", "x86_64-w64-mingw32"]:
        inc = MINGW / triple / "include"
        if not inc.exists():
            continue
        dx_dir = inc / "directx"
        dx_dir.mkdir(exist_ok=True)
        for h in ["d3d12.h", "d3d12sdklayers.h", "d3dcommon.h", "dxgiformat.h", "dxgicommon.h"]:
            src = inc / h
            dst = dx_dir / h
            if src.exists() and not dst.exists():
                dst.symlink_to(src)
        guid_dir = inc / "dxguids"
        guid_dir.mkdir(exist_ok=True)
        (guid_dir / "dxguids.h").write_text(
            "#pragma once\n#include <initguid.h>\n#include <dxgi1_4.h>\n#include <d3d12.h>\n",
            encoding="utf-8",
        )
    print("  [OK] llvm-mingw directx/dxguids header shims ready (aarch64/i686/x86_64)")


def apply_zink_win32_patches():
    # 1. wsi_common_win32.cpp: advertise VK_PRESENT_MODE_IMMEDIATE_KHR in GDI mode for Zink kopper
    wsi_p = MESA / "src/vulkan/wsi/wsi_common_win32.cpp"
    wsi_t = wsi_p.read_text(encoding="utf-8")
    if "O1GPU_WIN32_GDI_IMMEDIATE" not in wsi_t:
        old = "static const VkPresentModeKHR present_modes_gdi[] = {\n   VK_PRESENT_MODE_FIFO_KHR,\n};"
        new = (
            "/* O1GPU_WIN32_GDI_IMMEDIATE */\n"
            "static const VkPresentModeKHR present_modes_gdi[] = {\n"
            "   VK_PRESENT_MODE_IMMEDIATE_KHR,\n"
            "   VK_PRESENT_MODE_FIFO_KHR,\n"
            "};"
        )
        if old not in wsi_t:
            raise RuntimeError("present_modes_gdi pattern not found in wsi_common_win32.cpp")
        wsi_p.write_text(wsi_t.replace(old, new, 1), encoding="utf-8")
        print("  [PATCH] src/vulkan/wsi/wsi_common_win32.cpp (GDI IMMEDIATE present mode)")
    else:
        print("  [SKIP] already patched: src/vulkan/wsi/wsi_common_win32.cpp")

    # 2. zink_kopper.c: safe fallback if IMMEDIATE present mode isn't listed
    kop_p = MESA / "src/gallium/drivers/zink/zink_kopper.c"
    kop_t = kop_p.read_text(encoding="utf-8")
    if "O1GPU_ZINK_WIN32_PRESENT_FALLBACK" not in kop_t:
        old = (
            "#if DETECT_OS_WINDOWS\n"
            "    // not hooked up yet so let's not sabotage benchmarks\n"
            "    cdt->present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;\n"
            "#else"
        )
        new = (
            "/* O1GPU_ZINK_WIN32_PRESENT_FALLBACK */\n"
            "#if DETECT_OS_WINDOWS\n"
            "    if (cdt->present_modes & BITFIELD_BIT(VK_PRESENT_MODE_IMMEDIATE_KHR))\n"
            "       cdt->present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;\n"
            "    else\n"
            "       cdt->present_mode = VK_PRESENT_MODE_FIFO_KHR;\n"
            "#else"
        )
        if old not in kop_t:
            raise RuntimeError("zink_kopper DETECT_OS_WINDOWS pattern not found")
        kop_p.write_text(kop_t.replace(old, new, 1), encoding="utf-8")
        print("  [PATCH] src/gallium/drivers/zink/zink_kopper.c (Win32 present mode fallback)")
    else:
        print("  [SKIP] already patched: src/gallium/drivers/zink/zink_kopper.c")


def write_cross_file(triple: str, cpu_family: str, cpu: str) -> Path:
    cross = Path.home() / "mesa_build" / f"{triple}.cross"
    extra_c = []
    if cpu_family == "x86":
        extra_c = ["-march=pentium4", "-msse2"]
    c_args = ["-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00", "-mno-ms-bitfields", "-Wno-error", "-Wno-deprecated-declarations"] + extra_c
    c_args_str = ", ".join(f"'{a}'" for a in c_args)
    content = f"""[binaries]
c = '{MINGW}/bin/{triple}-clang'
cpp = '{MINGW}/bin/{triple}-clang++'
ar = '{MINGW}/bin/{triple}-ar'
strip = '{MINGW}/bin/{triple}-strip'
windres = '{MINGW}/bin/{triple}-windres'
dlltool = '{MINGW}/bin/{triple}-dlltool'
pkg-config = 'false'
mesa_clc = '{HOST_CLC_BIN}/clc/mesa_clc'
vtn_bindgen2 = '{HOST_CLC_BIN}/spirv/vtn_bindgen2'
panfrost_compile = '{HOST_BUILD}/src/panfrost/clc/panfrost_compile'

[built-in options]
c_args = [{c_args_str}]
cpp_args = [{c_args_str}]
c_link_args = ['-static-libgcc']
cpp_link_args = ['-static-libgcc', '-static-libstdc++']

[host_machine]
system = 'windows'
cpu_family = '{cpu_family}'
cpu = '{cpu}'
endian = 'little'
"""
    if not cross.exists() or cross.read_text(encoding="utf-8") != content:
        cross.write_text(content, encoding="utf-8")
    return cross


def build_arch(
    env: dict,
    name: str,
    triple: str,
    cpu_family: str,
    cpu: str,
    build_zink: bool,
    wgl_dll_name: str,
    out_dir: Path,
    vk_dll_name: str,
    icd_json_name: str,
    clean: bool,
):
    build_dir = Path.home() / "mesa_build" / f"build_panvk_zink_{name}"
    cross = write_cross_file(triple, cpu_family, cpu)

    if clean and build_dir.exists():
        shutil.rmtree(build_dir)

    if not (build_dir / "build.ninja").exists():
        cmd = [
            "meson", "setup", str(build_dir), str(MESA),
            "--cross-file", str(cross),
            "--wrap-mode=nodownload",
            "-Dbuildtype=release",
            "-Dplatforms=windows",
            f"-Dgallium-drivers={'zink' if build_zink else ''}",
            "-Dvulkan-drivers=panfrost",
            "-Dglx=disabled",
            "-Degl=disabled",
            "-Dgles1=disabled",
            "-Dgles2=disabled",
            f"-Dopengl={'true' if build_zink else 'false'}",
            f"-Dgallium-wgl-dll-name={wgl_dll_name}",
            "-Dllvm=disabled",
            "-Dmesa-clc=system",
            "-Dprecomp-compiler=system",
            "-Dzlib=disabled",
            "-Dzstd=disabled",
            "-Dshader-cache=disabled",
            "-Dxmlconfig=disabled",
            "-Dvalgrind=disabled",
            "-Dlibunwind=disabled",
            "-Dperfetto=false",
            "-Dvulkan-layers=",
        ]
        print(f"=== [{name}] Meson Cross-Configure (PanVK + {'Zink WGL' if build_zink else 'VK-only'}) ===")
        r = subprocess.run(cmd, env=env)
        if r.returncode != 0:
            raise RuntimeError(f"meson setup failed for {name}")

    targets = ["src/panfrost/vulkan/libvulkan_panfrost.dll"]
    if build_zink:
        targets.append(f"src/gallium/targets/wgl/{wgl_dll_name}.dll")

    print(f"=== [{name}] Ninja Build: {targets} ===")
    r = subprocess.run(["ninja", "-k", "10", "-C", str(build_dir)] + targets, env=env)
    if r.returncode != 0:
        raise RuntimeError(f"ninja build failed for {name}")

    out_dir.mkdir(parents=True, exist_ok=True)
    vk_src = build_dir / "src/panfrost/vulkan/libvulkan_panfrost.dll"
    shutil.copy2(vk_src, out_dir / vk_dll_name)
    print(f"  [OK] {out_dir / vk_dll_name} ({vk_src.stat().st_size} B)")

    (out_dir / icd_json_name).write_text(
        f'{{\n  "file_format_version": "1.0.0",\n  "ICD": {{\n    "library_path": ".\\\\{vk_dll_name}",\n    "api_version": "1.4.309"\n  }}\n}}\n',
        encoding="utf-8",
    )
    print(f"  [OK] {out_dir / icd_json_name}")

    if build_zink:
        wgl_src = build_dir / f"src/gallium/targets/wgl/{wgl_dll_name}.dll"
        shutil.copy2(wgl_src, out_dir / f"{wgl_dll_name}.dll")
        print(f"  [OK] {out_dir / (wgl_dll_name + '.dll')} ({wgl_src.stat().st_size} B)")


def main():
    base = load_base_builder()
    setup_mingw_dx_stubs_all()
    base.copy_o1gpu_sources()
    base.apply_mesa_patches()
    apply_zink_win32_patches()

    env = os.environ.copy()
    sysroot = Path.home() / "mesa_build" / "host_sysroot"
    env["PATH"] = f"{Path.home() / 'mesa_venv' / 'bin'}:{HOST_CLC_BIN / 'clc'}:{HOST_CLC_BIN / 'spirv'}:{HOST_BUILD / 'src/panfrost/clc'}:{MINGW / 'bin'}:{env.get('PATH', '')}"
    env["LD_LIBRARY_PATH"] = f"{sysroot}/usr/lib/x86_64-linux-gnu:/usr/lib/llvm-18/lib:{env.get('LD_LIBRARY_PATH', '')}"

    clean = "--clean" in sys.argv
    wanted = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not wanted:
        wanted = ["arm64", "x86", "x64"]

    specs = {
        "arm64": ("aarch64-w64-mingw32", "aarch64", "aarch64", True, "o1gl_zink_arm64", OUT_WIN64, "vulkan_panfrost.dll", "panvk_icd.aarch64.json"),
        "x86":   ("i686-w64-mingw32",    "x86",     "i686",    True, "o1gl_zink_x86",   OUT_WIN32, "vulkan_panfrost_x86.dll", "panvk_icd.x86.json"),
        "x64":   ("x86_64-w64-mingw32",  "x86_64",  "x86_64",  False, "o1gl_zink_x64",  OUT_WIN64, "vulkan_panfrost_x64.dll", "panvk_icd.x86_64.json"),
    }

    for arch in wanted:
        if arch not in specs:
            raise SystemExit(f"Unknown arch: {arch}")
        triple, cf, cpu, bz, wgl_name, out_dir, vk_name, json_name = specs[arch]
        build_arch(env, arch, triple, cf, cpu, bz, wgl_name, out_dir, vk_name, json_name, clean)

    print("=== ALL REQUESTED MULTI-ARCH MESA PANVK + ZINK BUILDS SUCCEEDED ===")


if __name__ == "__main__":
    main()
