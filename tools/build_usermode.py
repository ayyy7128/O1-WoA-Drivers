#!/usr/bin/env python3
r"""
编译小米 Pad 7 Ultra 原生 ARM64 用户态组件：
  - o1drvsvc.exe  (SYSTEM 后台自动安装服务)
  - o1wifictl.exe (WiFi连接器.exe：原生 Win32 中文 GUI + CLI)
"""
import hashlib
import shutil
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent
SRC_DIR = ROOT / "src"
BUILD_DIR = ROOT / "out" / "build" / "p0_user"
OUT_PKG = ROOT / "out" / "p0_pkg"
BUILD_DIR.mkdir(parents=True, exist_ok=True)
OUT_PKG.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"

DEFS = {
    "kernel32": """LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateFileW
CreateProcessW
DeviceIoControl
ExitProcess
GetCommandLineW
GetExitCodeProcess
GetFileAttributesW
GetLastError
GetModuleHandleW
GetStdHandle
MultiByteToWideChar
ReadFile
SetFilePointer
Sleep
WaitForSingleObject
WideCharToMultiByte
WriteFile
""",
    "advapi32": """LIBRARY advapi32.dll
EXPORTS
RegCloseKey
RegOpenKeyExW
RegQueryValueExW
RegSetValueExW
RegisterServiceCtrlHandlerW
SetServiceStatus
StartServiceCtrlDispatcherW
""",
    "user32": """LIBRARY user32.dll
EXPORTS
CreateWindowExW
DefWindowProcW
DispatchMessageW
GetMessageW
GetWindowTextW
KillTimer
LoadCursorW
MessageBoxW
PostQuitMessage
RegisterClassExW
SendMessageW
SetProcessDPIAware
SetTimer
SetWindowTextW
ShowWindow
TranslateMessage
UpdateWindow
""",
    "gdi32": """LIBRARY gdi32.dll
EXPORTS
CreateFontW
""",
}


def make_implibs() -> dict[str, Path]:
    libs: dict[str, Path] = {}
    for name, content in DEFS.items():
        def_p = BUILD_DIR / f"{name}.def"
        lib_p = BUILD_DIR / f"{name}.lib"
        def_p.write_text(content, encoding="ascii")
        subprocess.check_call([
            str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
            f"/def:{def_p}", f"/out:{BUILD_DIR / (name + '_dummy.dll')}", f"/implib:{lib_p}",
        ])
        libs[name] = lib_p
    return libs


def build_exe(src_name: str, out_name: str, entry: str, subsys: str, lib_list: list[Path]) -> Path:
    src_c = SRC_DIR / src_name
    obj = BUILD_DIR / (Path(src_name).stem + ".obj")
    out_exe = OUT_PKG / out_name
    subprocess.check_call([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra",
        "-c", str(src_c), "-o", str(obj),
    ])
    subprocess.check_call([
        str(LLD_LINK), "/nodefaultlib", f"/subsystem:{subsys}", f"/entry:{entry}",
        "/machine:arm64", f"/out:{out_exe}", str(obj), *[str(p) for p in lib_list],
    ])
    hdr = subprocess.check_output([str(LLVM_READOBJ), "--file-headers", str(out_exe)], text=True)
    assert "IMAGE_FILE_MACHINE_ARM64" in hdr, f"Not ARM64 PE: {out_exe}"
    sha = hashlib.sha256(out_exe.read_bytes()).hexdigest()
    print(f"[OK] {out_exe.name} ({out_exe.stat().st_size} B) sha256={sha}")
    return out_exe


def main() -> None:
    libs = make_implibs()
    build_exe("o1drvsvc.c", "o1drvsvc.exe", "o1drvsvc_entry", "console", [libs["kernel32"], libs["advapi32"]])
    ctl = build_exe("o1wifictl.c", "o1wifictl.exe", "o1wifictl_entry", "windows",
                    [libs["kernel32"], libs["advapi32"], libs["user32"], libs["gdi32"]])
    gui_copy = OUT_PKG / "WiFi连接器.exe"
    shutil.copyfile(ctl, gui_copy)
    print(f"[OK] {gui_copy.name} copied ({gui_copy.stat().st_size} B)")


if __name__ == "__main__":
    main()
