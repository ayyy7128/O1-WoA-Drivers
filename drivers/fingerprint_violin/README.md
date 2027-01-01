# Xiaomi Pad 7S Pro (`violin`) Windows Hello (WBF) 指纹识别驱动栈

本目录与 `../tee_violin/` 共同实现小米平板 7S Pro（`violin` / XRING O1 / HyperOS 4.0 MiTEE）侧面电源键电容指纹（Goodix Milan Dubai `0x2E`，`132×32`）对 **Windows 11 ARM64 原生 Windows Hello (WBF)** 的完整支持（多指录入、重启持久化与锁屏指纹解锁）。

## 架构概览

1. **`../tee_violin/` (`o1tee.sys` + `o1teectl.exe`)**
   - 纯 C 零 WDF ARM64 内核驱动（0 SIMD/FP），直连 ARM FF-A v1.0 SP `0x8003`（MiTEE），负责静态 4 MiB SHM 池、SPMI `hldo7` 供电、`xsp1` Pinctrl、`GPIO_162` 复位与 `GPIO_005` 中断电平读取，对外提供 `\\.\O1Tee` 控制接口。
   - `o1teectl.exe` 为独立诊断工具，包含 HyperOS 4.0 `OPEN_SESSION`（8 字节 `hash_len` 头）与 `REE_FS fcmd 11/12` 支持。
2. **`drivers/fingerprint_violin/` (`o1fp.sys` + `o1fp_adapter.dll` + `o1fp_install.exe` + `o1fp_test.exe`)**
   - `o1fp.sys`：极简纯 C WBDI 内核驱动（`ROOT\O1FP`，0 SIMD/FP，支持 `[ClassInstall32]` 注册 `Biometric` 设备类），暴露 `GUID_DEVINTERFACE_BIOMETRIC_READER`。
   - `o1fp_adapter.dll`（强制 `/INTEGRITYCHECK`）：WBF V1.0 Sensor Adapter + Engine Adapter，通过 `\\.\O1Tee` 加载 Goodix TA、上传 ASP/Palm 模型并以 `TEST_BMP_DATA (1068)` 采集 Goodix 校准后的 `132×32` 灰度脊线图；内置多角度粗到精 ZNCC + 三段一致性匹配算法（`o1fp_match.c`，实机约 6 ms/对，同指 548~774 / 阈值 460）；对接微软内置 `WinBioStorageAdapter.dll` 实现加密持久化多指/多用户模板存储。

## 依赖固件提取说明（需用户从本机 Android 自行提取）

本仓库不包含任何 OEM 闭源 TA 或模型文件。部署前请从本机 HyperOS 4.0 Android 分区提取以下文件并放到 Windows 平板 `C:\Windows\O1Drivers\o1tee_ta_os4\`：

- `7b30b820-a9ea-11e5-b1780002a5d5c51b.ta`（位于 Android `/vendor/firmware/` 或 `/vendor/app/mitee/`）
- Goodix ASP / Palm 模型二进制（可从本机 `/vendor/lib64/libgf_hal.so` 对应只读段提取，或由设备厂商固件提供）：
  - `gf_asp_a_1.bin`（`791,016` B）、`gf_asp_a_2.bin`（`1,198,152` B）
  - `gf_palm_2e.bin`（`298,120` B）

## 编译与安装

```powershell
# 1. 设置测试证书指纹（若跳过签名可不设）
$env:O1_THUMBPRINT = "<YOUR_TEST_CERT_SHA1>"

# 2. 编译 o1tee 与 o1fp（自动运行宿主机单元测试与 Gate 1/2/3/5 检查）
python drivers/tee_violin/build_o1tee.py
python drivers/fingerprint_violin/build_o1fp.py
```

在已启用 `TESTSIGNING` 的目标平板管理员终端中安装：

```powershell
# 1. 注册并设为开机自启 o1tee.sys
Copy-Item o1tee.sys C:\Windows\System32\drivers\o1tee.sys
sc.exe create o1tee type= kernel start= auto binPath= C:\Windows\System32\drivers\o1tee.sys
sc.exe start o1tee

# 2. 创建 ROOT\O1FP 设备并安装 WBDI 驱动 + WBF 适配器
.\o1fp_install.exe
pnputil /add-driver .\o1fp.inf /install

# 3. 配置 WbioSrvc 依赖 o1tee（保证重启时 o1tee.sys 先于 WbioSrvc 就绪）并验证
sc.exe config WbioSrvc depend= RpcSs/o1tee
Set-Service WbioSrvc -StartupType Automatic
Restart-Service WbioSrvc
.\o1fp_test.exe winbio   # 预期输出 WinBioEnumBiometricUnits hr=0x00000000 count=1
```

随后打开 **设置 → 账户 → 登录选项 → 指纹识别 (Windows Hello)** 即可录入指纹并用于锁屏解锁。
