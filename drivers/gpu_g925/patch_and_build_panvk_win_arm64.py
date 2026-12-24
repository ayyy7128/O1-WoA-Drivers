#!/usr/bin/env python3
"""
Automate patching & cross-compiling upstream Mesa 26.3.2 PanVK v13
(ARM Immortalis-G925 MC16, Vulkan 1.4 + VK_KHR_win32_surface)
for Windows 11 ARM64 (jinghu / XRING O1) inside WSL2 using llvm-mingw.
"""
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

MESA = Path.home() / "mesa_build" / "mesa-26.3.2"
BUILD = Path.home() / "mesa_build" / "build_panvk_win_arm64"
MINGW = Path.home() / "mesa_build" / "llvm-mingw"
HOST_BUILD = Path.home() / "mesa_build" / "build_host_clc"
HOST_CLC_BIN = HOST_BUILD / "src" / "compiler"
WIN_SRC = Path("/mnt/f/WOA/jinghu_woa/v2_reboot/src")
MALI_REF = Path("/mnt/f/WOA/jinghu_woa/refs/UniXNU-xring-o1-common/drivers/XringMaliCsf")
OUT_WIN = Path("/mnt/f/WOA/jinghu_woa/v2_reboot/out/p1_pkg/panvk_win64")


def patch_file(path: Path, replacements: list[tuple[str, str]], marker: str):
    txt = path.read_text(encoding="utf-8")
    if marker in txt:
        print(f"  [SKIP] already patched: {path.relative_to(MESA)}")
        return
    for old, new in replacements:
        if old not in txt:
            raise RuntimeError(f"Pattern not found in {path}:\n{old[:200]}")
        txt = txt.replace(old, new, 1)
    path.write_text(txt, encoding="utf-8")
    print(f"  [PATCH] {path.relative_to(MESA)}")


def setup_mingw_dx_stubs():
    inc = MINGW / "aarch64-w64-mingw32" / "include"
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
    print("  [OK] llvm-mingw directx/dxguids header shims ready")


def copy_o1gpu_sources():
    kmod_dir = MESA / "src" / "panfrost" / "lib" / "kmod"
    files_to_copy = [
        WIN_SRC / "panvk_win32" / "o1gpu_win32_drm_shim.h",
        WIN_SRC / "panvk_win32" / "o1gpu_pan_kmod.c",
        WIN_SRC / "o1gpu_ioctl.h",
        WIN_SRC / "o1gpu_win_bridge.h",
        MALI_REF / "XringMaliCsfABI.h",
        MALI_REF / "XringMaliCsfRegs.h",
    ]
    for f in files_to_copy:
        shutil.copy2(f, kmod_dir / f.name)
    # Also place shim in include/ so vk_drm_syncobj.c and panvk/ find it trivially
    shutil.copy2(WIN_SRC / "panvk_win32" / "o1gpu_win32_drm_shim.h", MESA / "include" / "o1gpu_win32_drm_shim.h")
    print("  [OK] Copied o1gpu PanVK Win32 backend sources into Mesa tree")


def apply_mesa_patches():
    # 0. include/drm-uapi/drm.h: allow _WIN32 without <sys/ioccom.h>
    patch_file(
        MESA / "include/drm-uapi/drm.h",
        [(
            "#if defined(__GNU__)\n#include <sys/ioctl.h>\n#else\n#include <sys/ioccom.h>\n#endif",
            "/* O1GPU_WIN32_DRM_H */\n#if defined(__GNU__)\n#include <sys/ioctl.h>\n#elif defined(_WIN32)\n#include \"o1gpu_win32_drm_shim.h\"\n#else\n#include <sys/ioccom.h>\n#endif",
        )],
        "O1GPU_WIN32_DRM_H",
    )

    # 0b. src/util/os_mman.h + src/panfrost/genxml/decode*.c for _WIN32
    os_mman_p = MESA / "src/util/os_mman.h"
    om_txt = os_mman_p.read_text(encoding="utf-8")
    if "O1GPU_WIN32_OS_MMAN" not in om_txt:
        om_txt = om_txt.replace(
            "#if DETECT_OS_POSIX\n#  include <sys/mman.h>\n#else\n#  error Unsupported OS\n#endif",
            "/* O1GPU_WIN32_OS_MMAN */\n#if DETECT_OS_POSIX\n#  include <sys/mman.h>\n#elif defined(_WIN32)\n#  include \"o1gpu_win32_drm_shim.h\"\n#else\n#  error Unsupported OS\n#endif",
            1,
        )
        om_txt = om_txt.replace(
            "#if DETECT_OS_ANDROID && !defined(__LP64__)",
            "#if defined(_WIN32)\nstatic inline void *os_mmap(void *addr, size_t length, int prot, int flags, int fd, int64_t offset) {\n   (void)addr; (void)length; (void)prot; (void)flags; (void)fd; (void)offset;\n   return MAP_FAILED;\n}\nstatic inline int os_munmap(void *addr, size_t length) {\n   return o1gpu_bo_munmap_addr(addr, length);\n}\n#elif DETECT_OS_ANDROID && !defined(__LP64__)",
            1,
        )
        os_mman_p.write_text(om_txt, encoding="utf-8")
        print("  [PATCH] src/util/os_mman.h")

    for rel in ["src/panfrost/genxml/decode.c", "src/panfrost/genxml/decode_common.c"]:
        fp = MESA / rel
        t = fp.read_text(encoding="utf-8")
        if "O1GPU_WIN32_DECODE_MMAN_V2" not in t:
            t = t.replace(
                "#ifndef _WIN32\n#include <sys/mman.h>\n#endif",
                "#ifndef _WIN32\n#include <sys/mman.h>\n#else\n#include \"o1gpu_win32_drm_shim.h\"\n#endif",
            )
            t = t.replace(
                "#include <sys/mman.h>",
                "#ifndef _WIN32\n#include <sys/mman.h>\n#else\n#include \"o1gpu_win32_drm_shim.h\"\n#endif",
            )
            t = "/* O1GPU_WIN32_DECODE_MMAN_V2 */\n" + t
            fp.write_text(t, encoding="utf-8")
            print(f"  [PATCH] {rel}")

    # 0c. src/panfrost/compiler/midgard/midgard_compile.c: no <err.h> / <sys/mman.h> on Win32
    mid_p = MESA / "src/panfrost/compiler/midgard/midgard_compile.c"
    mid_t = mid_p.read_text(encoding="utf-8")
    if "O1GPU_WIN32_MIDGARD_MMAN" not in mid_t:
        mid_t = "/* O1GPU_WIN32_MIDGARD_MMAN */\n" + mid_t.replace(
            "#include <err.h>",
            "#ifndef _WIN32\n#include <err.h>\n#endif",
            1,
        ).replace(
            "#include <sys/mman.h>",
            "#ifndef _WIN32\n#include <sys/mman.h>\n#endif",
            1,
        )
        mid_p.write_text(mid_t, encoding="utf-8")
        print("  [PATCH] src/panfrost/compiler/midgard/midgard_compile.c")

    # 0d. src/vulkan/runtime/vk_image.h & vk_image.c: expose drm_format_mod field on Windows for PanVK
    for rel in ["src/vulkan/runtime/vk_image.h", "src/vulkan/runtime/vk_image.c"]:
        fp = MESA / rel
        t = fp.read_text(encoding="utf-8")
        if "O1GPU_WIN32_VK_IMG_MOD" not in t:
            t = "/* O1GPU_WIN32_VK_IMG_MOD */\n" + t.replace(
                "#if DETECT_OS_LINUX || DETECT_OS_BSD\n   /* VK_EXT_drm_format_modifier",
                "#if DETECT_OS_LINUX || DETECT_OS_BSD || DETECT_OS_WINDOWS\n   /* VK_EXT_drm_format_modifier",
                1,
            ).replace(
                "#if DETECT_OS_LINUX || DETECT_OS_BSD\n   image->drm_format_mod =",
                "#if DETECT_OS_LINUX || DETECT_OS_BSD || DETECT_OS_WINDOWS\n   image->drm_format_mod =",
                1,
            )
            fp.write_text(t, encoding="utf-8")
            print(f"  [PATCH] {rel}")

    # 0e. src/panfrost/vulkan/panvk_vX_physical_device.c: no <sys/sysmacros.h> / major / minor on Win32
    pvx_p = MESA / "src/panfrost/vulkan/panvk_vX_physical_device.c"
    pvx_t = pvx_p.read_text(encoding="utf-8")
    if "O1GPU_WIN32_VX_PHYS_V2" not in pvx_t:
        pvx_t = pvx_t.replace(
            "#ifndef _WIN32\n#include <sys/sysmacros.h>\n#endif",
            "#ifndef _WIN32\n#include <sys/sysmacros.h>\n#else\n#define major(x) 0\n#define minor(x) 0\n#endif",
            1,
        ).replace(
            "#include <sys/sysmacros.h>",
            "#ifndef _WIN32\n#include <sys/sysmacros.h>\n#else\n#define major(x) 0\n#define minor(x) 0\n#endif",
            1,
        )
        pvx_t = "/* O1GPU_WIN32_VX_PHYS_V2 */\n" + pvx_t
        pvx_p.write_text(pvx_t, encoding="utf-8")
        print("  [PATCH] src/panfrost/vulkan/panvk_vX_physical_device.c")

    # 0f. src/util/meson.build: Windows ARM64 has SCTLR_EL1.UCT=0/UCI=0, so mrs CTR_EL0 / dc civac
    #     raises STATUS_ILLEGAL_INSTRUCTION (0xC000001D) in EL0! Use cache_ops_null.c on Windows so
    #     pan_kmod routes cache syncs cleanly through o1gpu_kmod_flush_bo_map_syncs (IOCTL_O1GPU_BO_CPU_SYNC).
    patch_file(
        MESA / "src/util/meson.build",
        [(
            "if host_machine.cpu_family() == 'aarch64' and cc.get_id() != 'msvc'\n  files_mesa_util += files('cache_ops_aarch64.c')",
            "# O1GPU_WIN32_NO_EL0_CTR_EL0\nif host_machine.cpu_family() == 'aarch64' and cc.get_id() != 'msvc' and host_machine.system() != 'windows'\n  files_mesa_util += files('cache_ops_aarch64.c')",
        )],
        "O1GPU_WIN32_NO_EL0_CTR_EL0",
    )

    # 1. src/panfrost/model/pan_model.c: add jinghu XRING O1 Immortalis-G925 MC16 (0xD830 = PAN_PROD_ID(13, 8, 3))
    patch_file(
        MESA / "src/panfrost/model/pan_model.c",
        [(
            '   FIFTHGEN_MODEL(PAN_PROD_ID(13, 8, 0), 4, "G925-Immortalis", "G725", MODEL_ANISO(ALL),  MODEL_TB_SIZES(65536, 65536),\n'
            '                                              MODEL_RATES_X(4, 8, 32, 128, 128, 16),\n'
            '                                              .min_core_count = 10,\n'
            '                                              .required_gpu_features = GPU_FEAT_RAY_INTERSECTION),',
            '   /* O1GPU_JINGHU_G925_MODEL: Xiaomi Pad 7 Ultra XRING O1 (gpu_id 0xD8300015 -> prod 13.8.3) */\n'
            '   FIFTHGEN_MODEL(PAN_PROD_ID(13, 8, 3), 4, "G925-Immortalis", "G725", MODEL_ANISO(ALL),  MODEL_TB_SIZES(65536, 65536),\n'
            '                                              MODEL_RATES_X(4, 8, 32, 128, 128, 16),\n'
            '                                              .min_core_count = 1),\n'
            '   FIFTHGEN_MODEL(PAN_PROD_ID(13, 8, 0), 4, "G925-Immortalis", "G725", MODEL_ANISO(ALL),  MODEL_TB_SIZES(65536, 65536),\n'
            '                                              MODEL_RATES_X(4, 8, 32, 128, 128, 16),\n'
            '                                              .min_core_count = 10,\n'
            '                                              .required_gpu_features = GPU_FEAT_RAY_INTERSECTION),',
        )],
        "O1GPU_JINGHU_G925_MODEL",
    )

    # 2. src/panfrost/lib/kmod/meson.build
    patch_file(
        MESA / "src/panfrost/lib/kmod/meson.build",
        [(
            "libpankmod_lib_code = [\n  'pan_kmod.c',\n  'panfrost_kmod.c',\n  'panthor_kmod.c',\n]",
            "# O1GPU_WIN32_KMOD\nif host_machine.system() == 'windows'\n"
            "  libpankmod_lib_code = [\n    'pan_kmod.c',\n    'o1gpu_pan_kmod.c',\n  ]\n"
            "else\n"
            "  libpankmod_lib_code = [\n    'pan_kmod.c',\n    'panfrost_kmod.c',\n    'panthor_kmod.c',\n  ]\n"
            "endif",
        )],
        "O1GPU_WIN32_KMOD",
    )

    # 3. src/panfrost/lib/kmod/pan_kmod.h
    patch_file(
        MESA / "src/panfrost/lib/kmod/pan_kmod.h",
        [(
            "#include <fcntl.h>\n#include <inttypes.h>\n#include <unistd.h>\n#include <xf86drm.h>",
            "/* O1GPU_WIN32_SHIM */\n#include <fcntl.h>\n#include <inttypes.h>\n#ifndef _WIN32\n#include <unistd.h>\n#include <xf86drm.h>\n#else\n#include \"o1gpu_win32_drm_shim.h\"\n#endif",
        )],
        "O1GPU_WIN32_SHIM",
    )

    # 4. src/panfrost/lib/kmod/pan_kmod.c
    patch_file(
        MESA / "src/panfrost/lib/kmod/pan_kmod.c",
        [(
            "#include <string.h>\n#include <xf86drm.h>",
            "/* O1GPU_WIN32_KMOD_C */\n#include <string.h>\n#ifndef _WIN32\n#include <xf86drm.h>\n#else\n#include \"o1gpu_win32_drm_shim.h\"\n#endif",
        ), (
            "extern const struct pan_kmod_ops panfrost_kmod_ops;\nextern const struct pan_kmod_ops panthor_kmod_ops;",
            "#ifdef _WIN32\nextern const struct pan_kmod_ops o1gpu_kmod_ops;\n#else\nextern const struct pan_kmod_ops panfrost_kmod_ops;\nextern const struct pan_kmod_ops panthor_kmod_ops;\n#endif",
        ), (
            '   {\n      "panfrost",\n      &panfrost_kmod_ops,\n   },\n   {\n      "panthor",\n      &panthor_kmod_ops,\n   },',
            '#ifdef _WIN32\n   {\n      "o1gpu",\n      &o1gpu_kmod_ops,\n   },\n#else\n   {\n      "panfrost",\n      &panfrost_kmod_ops,\n   },\n   {\n      "panthor",\n      &panthor_kmod_ops,\n   },\n#endif',
        )],
        "O1GPU_WIN32_KMOD_C",
    )

    # 5. src/vulkan/runtime/meson.build + vk_drm_syncobj.c
    patch_file(
        MESA / "src/vulkan/runtime/meson.build",
        [(
            "if dep_libdrm.found()\n  vulkan_lite_runtime_files += files('vk_drm_syncobj.c')\n  vulkan_lite_runtime_deps += dep_libdrm\nendif",
            "# O1GPU_WIN32_SYNCOBJ\nif dep_libdrm.found() or host_machine.system() == 'windows'\n  vulkan_lite_runtime_files += files('vk_drm_syncobj.c')\n  vulkan_lite_runtime_deps += dep_libdrm\nendif",
        )],
        "O1GPU_WIN32_SYNCOBJ",
    )
    vk_sync_p = MESA / "src/vulkan/runtime/vk_drm_syncobj.c"
    vk_sync_txt = vk_sync_p.read_text(encoding="utf-8")
    if "O1GPU_WIN32_SYNCOBJ_C" not in vk_sync_txt:
        vk_sync_txt = vk_sync_txt.replace(
            "#include <sched.h>\n#include <xf86drm.h>",
            "/* O1GPU_WIN32_SYNCOBJ_C */\n#ifndef _WIN32\n#include <sched.h>\n#include <xf86drm.h>\n#else\n#include \"o1gpu_win32_drm_shim.h\"\n#endif",
            1,
        )
        vk_sync_txt = vk_sync_txt.replace(
            "#include \"util/libsync.h\"",
            "#ifndef _WIN32\n#include \"util/libsync.h\"\n#endif",
            1,
        )
        vk_sync_txt = vk_sync_txt.replace(
            "util_sync_provider_drm(drm_fd)",
            "o1gpu_get_sync_provider(drm_fd)",
        )
        # Guard sync_file export/import calls if any
        vk_sync_p.write_text(vk_sync_txt, encoding="utf-8")
        print("  [PATCH] src/vulkan/runtime/vk_drm_syncobj.c")

    # 6. src/panfrost/vulkan/meson.build: Windows compiles arch 13 only + WIN32 WSI + gdi32/user32 + vulkan_api_def
    pvk_meson = MESA / "src/panfrost/vulkan/meson.build"
    pm_txt = pvk_meson.read_text(encoding="utf-8")
    if "O1GPU_WIN32_PANVK_MESON_V3" not in pm_txt:
        pm_txt = pm_txt.replace("  vs_module_defs : host_machine.system() == 'windows' ? vulkan_api_def : [],\n", "")
        pm_txt = "# O1GPU_WIN32_PANVK_MESON_V3\n" + pm_txt
        pm_txt = pm_txt.replace(
            "foreach arch : [6, 7, 10, 11, 12, 13, 14]",
            "panvk_build_archs = host_machine.system() == 'windows' ? [13] : [6, 7, 10, 11, 12, 13, 14]\nforeach arch : panvk_build_archs",
            1,
        )
        if "PANVK_WIN32_ONLY_V13" not in pm_txt:
            pm_txt = pm_txt.replace(
                "if with_platform_android\n  libpanvk_files += files('panvk_android.c')\nendif",
                "if with_platform_android\n  libpanvk_files += files('panvk_android.c')\nendif\n"
                "if host_machine.system() == 'windows'\n"
                "  panvk_flags += ['-DPANVK_WIN32_ONLY_V13=1', '-DPANVK_USE_WSI_PLATFORM=1', '-DVK_USE_PLATFORM_WIN32_KHR=1']\n"
                "  panvk_deps += [cc.find_library('gdi32'), cc.find_library('user32')]\n"
                "endif",
                1,
            )
        pm_txt = pm_txt.replace(
            "    '--device-prefix', 'panvk_v6', '--device-prefix', 'panvk_v7',\n"
            "    '--device-prefix', 'panvk_v9', '--device-prefix', 'panvk_v10',\n"
            "    '--device-prefix', 'panvk_v11', '--device-prefix', 'panvk_v12',\n"
            "    '--device-prefix', 'panvk_v13', '--device-prefix', 'panvk_v14',",
            "    '--device-prefix', 'panvk_v13',",
            1,
        )
        pm_txt = pm_txt.replace(
            "  link_depends: vulkan_icd_link_depends,\n  gnu_symbol_visibility : 'hidden',",
            "  link_depends: vulkan_icd_link_depends,\n  vs_module_defs : host_machine.system() == 'windows' ? vulkan_api_def : [],\n  gnu_symbol_visibility : 'hidden',",
            1,
        )
        pvk_meson.write_text(pm_txt, encoding="utf-8")
        print("  [PATCH] src/panfrost/vulkan/meson.build (shared_library vs_module_defs)")

    # 7. src/panfrost/vulkan/panvk_instance.h & panvk_instance.c
    patch_file(
        MESA / "src/panfrost/vulkan/panvk_instance.h",
        [(
            "#if defined(VK_USE_PLATFORM_WAYLAND_KHR) || \\\n    defined(VK_USE_PLATFORM_XCB_KHR) || \\",
            "/* O1GPU_WIN32_WSI_HDR */\n#if defined(VK_USE_PLATFORM_WIN32_KHR) || \\\n    defined(VK_USE_PLATFORM_WAYLAND_KHR) || \\\n    defined(VK_USE_PLATFORM_XCB_KHR) || \\",
        )],
        "O1GPU_WIN32_WSI_HDR",
    )

    patch_file(
        MESA / "src/panfrost/vulkan/panvk_instance.c",
        [(
            "#ifdef VK_USE_PLATFORM_WAYLAND_KHR\n   .KHR_wayland_surface = true,\n#endif",
            "/* O1GPU_WIN32_INST */\n#ifdef VK_USE_PLATFORM_WIN32_KHR\n   .KHR_win32_surface = true,\n#endif\n#ifdef VK_USE_PLATFORM_WAYLAND_KHR\n   .KHR_wayland_surface = true,\n#endif",
        ), (
            "static VkResult\npanvk_physical_device_try_create(",
            "#ifdef _WIN32\nstatic VkResult\npanvk_enumerate_physical_devices_win32(struct vk_instance *vk_instance)\n{\n"
            "   struct panvk_instance *instance = container_of(vk_instance, struct panvk_instance, vk);\n"
            "   struct panvk_physical_device *device = vk_zalloc(&instance->vk.alloc, sizeof(*device), 8, VK_SYSTEM_ALLOCATION_SCOPE_INSTANCE);\n"
            "   if (!device) return panvk_error(instance, VK_ERROR_OUT_OF_HOST_MEMORY);\n"
            "   VkResult res = panvk_physical_device_init(device, instance, NULL);\n"
            "   if (res != VK_SUCCESS) { vk_free(&instance->vk.alloc, device); return res == VK_ERROR_INCOMPATIBLE_DRIVER ? VK_SUCCESS : res; }\n"
            "   list_addtail(&device->vk.link, &vk_instance->physical_devices.list);\n"
            "   return VK_SUCCESS;\n}\n#endif\n\nstatic VkResult\npanvk_physical_device_try_create(",
        ), (
            "   const struct build_id_note *note =\n      build_id_find_nhdr_for_addr(panvk_CreateInstance);\n"
            "   if (!note) {\n      return panvk_errorf(NULL, VK_ERROR_INITIALIZATION_FAILED,\n                          \"Failed to find build-id\");\n   }\n\n"
            "   unsigned build_id_len = build_id_length(note);\n   if (build_id_len < BUILD_ID_EXPECTED_HASH_LENGTH) {\n"
            "      return panvk_errorf(NULL, VK_ERROR_INITIALIZATION_FAILED,\n                          \"build-id too short.  It needs to be a SHA\");\n   }",
            "#ifndef _WIN32\n   const struct build_id_note *note =\n      build_id_find_nhdr_for_addr(panvk_CreateInstance);\n"
            "   if (!note) {\n      return panvk_errorf(NULL, VK_ERROR_INITIALIZATION_FAILED,\n                          \"Failed to find build-id\");\n   }\n\n"
            "   unsigned build_id_len = build_id_length(note);\n   if (build_id_len < BUILD_ID_EXPECTED_HASH_LENGTH) {\n"
            "      return panvk_errorf(NULL, VK_ERROR_INITIALIZATION_FAILED,\n                          \"build-id too short.  It needs to be a SHA\");\n   }\n#endif",
        ), (
            "   instance->vk.physical_devices.try_create_for_drm =\n      panvk_physical_device_try_create;",
            "#ifdef _WIN32\n   instance->vk.physical_devices.enumerate = panvk_enumerate_physical_devices_win32;\n#else\n   instance->vk.physical_devices.try_create_for_drm =\n      panvk_physical_device_try_create;\n#endif",
        ), (
            "   copy_build_id_to_sha1(instance->driver_build_sha, note);",
            "#ifdef _WIN32\n   memset(instance->driver_build_sha, 0x92, sizeof(instance->driver_build_sha));\n#else\n   copy_build_id_to_sha1(instance->driver_build_sha, note);\n#endif",
        )],
        "O1GPU_WIN32_INST",
    )

    # 8. src/panfrost/vulkan/panvk_physical_device.c + panvk_wsi.c + os_munmap hooks
    patch_file(
        MESA / "src/panfrost/vulkan/panvk_wsi.c",
        [(
            "static bool\npanvk_can_present_on_device(VkPhysicalDevice pdevice, int fd)\n{\n"
            "   drmDevicePtr device;\n   if (drmGetDevice2(fd, 0, &device) != 0)\n      return false;\n"
            "   /* Allow on-device presentation for all devices with bus type PLATFORM.\n"
            "    * Other device types such as PCI or USB should use the PRIME blit path. */\n"
            "   bool match = device->bustype == DRM_BUS_PLATFORM;\n\n   drmFreeDevice(&device);\n\n   return match;\n}",
            "/* O1GPU_WIN32_WSI */\nstatic bool\npanvk_can_present_on_device(VkPhysicalDevice pdevice, int fd)\n{\n"
            "#ifdef _WIN32\n   (void)pdevice; (void)fd;\n   return true;\n#else\n"
            "   drmDevicePtr device;\n   if (drmGetDevice2(fd, 0, &device) != 0)\n      return false;\n"
            "   bool match = device->bustype == DRM_BUS_PLATFORM;\n   drmFreeDevice(&device);\n   return match;\n#endif\n}",
        ), (
            "&(struct wsi_device_options){.sw_device = false});",
            "#ifdef _WIN32\n                            &(struct wsi_device_options){.sw_device = true});\n#else\n                            &(struct wsi_device_options){.sw_device = false});\n#endif",
        )],
        "O1GPU_WIN32_WSI",
    )

    # Patch panvk_physical_device.c for _WIN32 + PANVK_WIN32_ONLY_V13
    pphys = MESA / "src/panfrost/vulkan/panvk_physical_device.c"
    ptxt = pphys.read_text(encoding="utf-8")
    if "O1GPU_WIN32_PHYS" not in ptxt:
        ptxt = "/* O1GPU_WIN32_PHYS */\n" + ptxt
        ptxt = ptxt.replace(
            "#include <xf86drm.h>",
            "#ifndef _WIN32\n#include <xf86drm.h>\n#else\n#include \"o1gpu_win32_drm_shim.h\"\n#endif",
        )
        ptxt = ptxt.replace(
            "#include <sys/stat.h>",
            "#ifndef _WIN32\n#include <sys/stat.h>\n#endif",
        )
        ptxt = ptxt.replace(
            "#include <sys/sysmacros.h>",
            "#ifndef _WIN32\n#include <sys/sysmacros.h>\n#endif",
        )
        ptxt = ptxt.replace(
            "static VkResult\ncreate_kmod_dev(struct panvk_physical_device *device,\n"
            "                const struct panvk_instance *instance, drmDevicePtr drm_device)\n{\n"
            "   const char *path = drm_device->nodes[DRM_NODE_RENDER];\n"
            "   int fd = open(path, O_RDWR | O_CLOEXEC);\n"
            "   if (fd < 0) {\n"
            "      return panvk_errorf(instance, VK_ERROR_INCOMPATIBLE_DRIVER,\n"
            "                          \"failed to open device '%s'\", path);\n"
            "   }\n\n"
            "   uint32_t flags = PAN_KMOD_DEV_FLAG_OWNS_FD;",
            "static VkResult\ncreate_kmod_dev(struct panvk_physical_device *device,\n"
            "                const struct panvk_instance *instance, drmDevicePtr drm_device)\n{\n"
            "#ifdef _WIN32\n"
            "   (void)drm_device;\n"
            "   const char *path = \"o1gpu\";\n"
            "   int fd = -1;\n"
            "   uint32_t flags = 0;\n"
            "#else\n"
            "   const char *path = drm_device->nodes[DRM_NODE_RENDER];\n"
            "   int fd = open(path, O_RDWR | O_CLOEXEC);\n"
            "   if (fd < 0) {\n"
            "      return panvk_errorf(instance, VK_ERROR_INCOMPATIBLE_DRIVER,\n"
            "                          \"failed to open device '%s'\", path);\n"
            "   }\n\n"
            "   uint32_t flags = PAN_KMOD_DEV_FLAG_OWNS_FD;\n"
            "#endif",
            1,
        )
        ptxt = ptxt.replace(
            "static VkResult\nget_drm_device_ids(struct panvk_physical_device *device,\n"
            "                   const struct panvk_instance *instance,\n"
            "                   drmDevicePtr drm_device)\n{",
            "static VkResult\nget_drm_device_ids(struct panvk_physical_device *device,\n"
            "                   const struct panvk_instance *instance,\n"
            "                   drmDevicePtr drm_device)\n{\n#ifdef _WIN32\n   (void)device; (void)instance; (void)drm_device;\n   return VK_SUCCESS;\n#else",
            1,
        )
        ptxt = ptxt.replace(
            "   return VK_SUCCESS;\n}\n\nstatic void\ninit_shader_caches(",
            "   return VK_SUCCESS;\n#endif\n}\n\nstatic void\ninit_shader_caches(",
            1,
        )
        pphys.write_text(ptxt, encoding="utf-8")
        print("  [PATCH] src/panfrost/vulkan/panvk_physical_device.c")

    # Patch panvk_macros.h so panvk_arch_dispatch only links v13 when PANVK_WIN32_ONLY_V13
    pmac = MESA / "src/panfrost/vulkan/panvk_macros.h"
    mtxt = pmac.read_text(encoding="utf-8")
    if "O1GPU_WIN32_ARCH13_DISPATCH_V2" not in mtxt:
        idx_start = mtxt.index("#define panvk_arch_dispatch(")
        idx_end = mtxt.index("#ifdef PAN_ARCH")
        orig_block = mtxt[idx_start:idx_end]
        v13_only = (
            "/* O1GPU_WIN32_ARCH13_DISPATCH_V2 */\n"
            "#ifdef PANVK_WIN32_ONLY_V13\n"
            "#define panvk_arch_dispatch(arch, name, ...) \\\n"
            "   do { if ((arch) == 13) { panvk_arch_name(name, v13)(__VA_ARGS__); } else { UNREACHABLE(\"Unsupported arch\"); } } while (0)\n"
            "#define panvk_arch_dispatch_ret(arch, name, ret, ...) \\\n"
            "   do { if ((arch) == 13) { ret = panvk_arch_name(name, v13)(__VA_ARGS__); } else { UNREACHABLE(\"Unsupported arch\"); } } while (0)\n"
            "#else\n"
            + orig_block
            + "#endif\n\n"
        )
        mtxt = mtxt[:idx_start] + v13_only + mtxt[idx_end:]
        pmac.write_text(mtxt, encoding="utf-8")
        print("  [PATCH] src/panfrost/vulkan/panvk_macros.h (v13-only dispatch)")

    # Ensure old conflicting #define os_munmap prefix is removed (os_mman.h already calls o1gpu_bo_munmap_addr!)
    old_munmap_hdr = "/* O1GPU_WIN32_MUNMAP */\n#ifdef _WIN32\n#include \"o1gpu_win32_drm_shim.h\"\n#define os_munmap o1gpu_bo_munmap_addr\n#endif\n"
    for rel in [
        "src/panfrost/vulkan/panvk_priv_bo.c",
        "src/panfrost/vulkan/panvk_device_memory.c",
        "src/panfrost/vulkan/csf/panvk_vX_gpu_queue.c",
    ]:
        fp = MESA / rel
        t = fp.read_text(encoding="utf-8")
        if old_munmap_hdr in t:
            t = t.replace(old_munmap_hdr, "")
            fp.write_text(t, encoding="utf-8")
            print(f"  [CLEAN] {rel} (os_mman.h handles os_munmap)")

    # Patch panvk_device.c / panvk_vX_device.c if they call dup(drm_fd) or close(drm_fd)
    for rel in ["src/panfrost/vulkan/panvk_vX_device.c", "src/panfrost/vulkan/panvk_physical_device.c"]:
        fp = MESA / rel
        if not fp.exists():
            continue
        t = fp.read_text(encoding="utf-8")
        if "O1GPU_WIN32_DUPFD" not in t and "os_dupfd_cloexec" in t:
            t = "/* O1GPU_WIN32_DUPFD */\n" + t.replace(
                "os_dupfd_cloexec(pdev->kmod.dev->fd)",
                "pdev->kmod.dev->fd",
            )
            fp.write_text(t, encoding="utf-8")
            print(f"  [PATCH] {rel} (os_dupfd_cloexec -> pass-through fd)")


def write_cross_file() -> Path:
    cross = Path.home() / "mesa_build" / "aarch64-w64-mingw32.cross"
    content = (
        f"""[binaries]
c = '{MINGW}/bin/aarch64-w64-mingw32-clang'
cpp = '{MINGW}/bin/aarch64-w64-mingw32-clang++'
ar = '{MINGW}/bin/aarch64-w64-mingw32-ar'
strip = '{MINGW}/bin/aarch64-w64-mingw32-strip'
windres = '{MINGW}/bin/aarch64-w64-mingw32-windres'
dlltool = '{MINGW}/bin/aarch64-w64-mingw32-dlltool'
pkg-config = 'false'
mesa_clc = '{HOST_CLC_BIN}/clc/mesa_clc'
vtn_bindgen2 = '{HOST_CLC_BIN}/spirv/vtn_bindgen2'
panfrost_compile = '{HOST_BUILD}/src/panfrost/clc/panfrost_compile'

[built-in options]
c_args = ['-D_WIN32_WINNT=0x0A00', '-DWINVER=0x0A00', '-mno-ms-bitfields', '-Wno-error', '-Wno-deprecated-declarations']
cpp_args = ['-D_WIN32_WINNT=0x0A00', '-DWINVER=0x0A00', '-mno-ms-bitfields', '-Wno-error', '-Wno-deprecated-declarations']
c_link_args = ['-static-libgcc']
cpp_link_args = ['-static-libgcc', '-static-libstdc++']

[host_machine]
system = 'windows'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
"""
    )
    if not cross.exists() or cross.read_text(encoding="utf-8") != content:
        cross.write_text(content, encoding="utf-8")
    return cross


def main():
    setup_mingw_dx_stubs()
    copy_o1gpu_sources()
    apply_mesa_patches()
    cross = write_cross_file()

    env = os.environ.copy()
    sysroot = Path.home() / "mesa_build" / "host_sysroot"
    env["PATH"] = f"{Path.home() / 'mesa_venv' / 'bin'}:{HOST_CLC_BIN / 'clc'}:{HOST_CLC_BIN / 'spirv'}:{HOST_BUILD / 'src' / 'panfrost' / 'clc'}:{MINGW / 'bin'}:{env.get('PATH', '')}"
    env["LD_LIBRARY_PATH"] = f"{sysroot}/usr/lib/x86_64-linux-gnu:/usr/lib/llvm-18/lib:{env.get('LD_LIBRARY_PATH', '')}"

    if "--clean" in sys.argv and BUILD.exists():
        shutil.rmtree(BUILD)

    if not (BUILD / "build.ninja").exists():
        cmd = [
            "meson", "setup", str(BUILD), str(MESA),
            "--cross-file", str(cross),
            "--wrap-mode=nodownload",
            "-Dbuildtype=release",
            "-Dplatforms=windows",
            "-Dgallium-drivers=",
            "-Dvulkan-drivers=panfrost",
            "-Dglx=disabled",
            "-Degl=disabled",
            "-Dgles1=disabled",
            "-Dgles2=disabled",
            "-Dopengl=false",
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
        print("=== Running Meson Cross-Configure ===")
        r = subprocess.run(cmd, env=env)
        if r.returncode != 0:
            sys.exit(r.returncode)

    print("=== Running Ninja Build for libvulkan_panfrost.dll ===")
    r = subprocess.run(
        ["ninja", "-k", "20", "-C", str(BUILD), "src/panfrost/vulkan/libvulkan_panfrost.dll", "src/panfrost/vulkan/panfrost_icd.aarch64.json"],
        env=env,
    )
    if r.returncode != 0:
        sys.exit(r.returncode)

    OUT_WIN.mkdir(parents=True, exist_ok=True)
    for cand in ["vulkan_panfrost.dll", "libvulkan_panfrost.dll"]:
        src_dll = BUILD / "src" / "panfrost" / "vulkan" / cand
        if src_dll.exists():
            shutil.copy2(src_dll, OUT_WIN / "vulkan_panfrost.dll")
            print(f"=== [SUCCESS] Built ARM64 Windows Mesa 26.3.2 PanVK v13: {OUT_WIN / 'vulkan_panfrost.dll'} ({src_dll.stat().st_size} B) ===")
            break
    (OUT_WIN / "panvk_icd.aarch64.json").write_text(
        '{\n  "file_format_version": "1.0.0",\n  "ICD": {\n    "library_path": ".\\\\vulkan_panfrost.dll",\n    "api_version": "1.4.309"\n  }\n}\n',
        encoding="utf-8",
    )
    sys.exit(0)


if __name__ == "__main__":
    main()
