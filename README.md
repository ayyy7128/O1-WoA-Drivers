# O1-WoA-Drivers (Windows on ARM64 Drivers & Guides for Xiaomi XRING O1)

本仓库仅收录 **已在实机（小米 Pad 7 Ultra `jinghu` / 小米 15S Pro `dijun` / 小米 Pad 7S Pro `violin`）通过启动或功能验证的 Windows 11 ARM64 驱动源码与构建脚手架**。未经过实机验证或仍处于早期实验/半成品阶段的驱动（如 DP Alt-Mode、蓝牙、电池、音频、手写笔、霍尔传感器等）暂不合入主分支，待单模块实机验收后再逐步合入。

> **合规说明**：本仓库不包含任何微软闭源二进制（如原版 `storufs.sys`、`ntoskrnl.exe`、`ndis.sys`）、不包含任何 OEM 闭源固件（如 `WIFI_*MT6639*.bin`）与厂商内核模块源码，也不包含测试签名私钥。所有依赖固件均需用户从本机 Android `/vendor/firmware/` 或 Windows 11 ARM64 镜像自行提取。

## 当前驱动适配进度总览（仅实机已验证模块）

| 模块 | 驱动 / 目录 | ACPI `_HID` | 小米 Pad 7 Ultra (`jinghu`) | 小米 15S Pro (`dijun`) | 小米 Pad 7S Pro (`violin`) | 当前状态与已知限制 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **UFS 存储与写保护防火墙** | `drivers/ufs_patcher/` (`storufs v37k` 补丁脚本) | `QCOM24A5` | ✅ 已实机验证 | ✅ 已实机验证 | —（外置 USB 启动） | 基于用户自备原版 `storufs.sys` 生成：修复 32-bit DMA / HS-G5 保活，并内置 **LUN2 LBA 白名单写防火墙**（拦截一切越界写，保护 GPT 与 Android 分区） |
| **DPU 看门狗喂狗 & 服务注册** | `drivers/dpu_watchdog/` (`o1dpu`) | Boot-start | ✅ 已实机验证 | ✅ 已实机验证 | ✅ 已实机验证 | 稳定喂狗防止重启；开机幂等注册 `O1DrvSvc` 自动安装服务 |
| **多点触控屏 (120Hz)** | `drivers/touch/goodix_7997f_jinghu/` (`o1touch v1.0.0.8`)<br>`drivers/touch/synaptics_s3910_dijun/` (`o1touch v1.0.0.2`)<br>`drivers/touch/novatek_nt36536_violin/` (`o1touch v1.0.0.5`) | `XRNG9916` (`jinghu`)<br>`XRNG3910` (`dijun`)<br>`XRNG3653` (`violin`) | ✅ 120Hz 流畅可用 | ✅ 可用 | ✅ 120Hz 流畅可用 | `jinghu` 为 Goodix 7997F 纯 THP 15.36MHz SPI9；`dijun` 为 Synaptics S3910 TCM v1 SPI9；`violin` 为 Novatek NT36536 TDDI SPI9（需自行从设备 `/odm/firmware/` 提取固件） |
| **内屏高刷与硬件调光** | `drivers/display_wddm25/` (`o1disp_wddm25 v2.5.0.3`)<br>`drivers/display_kmdod/` (`o1disp v1.0.0.8`)<br>`drivers/display_kmdod_violin/` (`o1disp v1.0.0.10`) | `XRNGD001` | ✅ WDDM 2.5 已验证 | ⏳ 待单测 | ✅ LCD 调光已验证 | `jinghu` 采用 Full WDDM 2.5 + 14-bit DBV OLED 调光；`violin` 为 3200×2136 LCD KMDOD + KTZ8866A I2C11 硬件背光（`BRIGHTNESS_V3`） |
| **MT6639 Wi-Fi 7 (以太网仿真)** | `drivers/wifi_mt6639/` (`o1wifi v1.0.0.22/23` + `o1wifictl`) | `XRNG6639` | ⚠️ 可联网（吞吐待优化） | ⚠️ 可联网（吞吐待优化） | ✅ 可联网 | NDIS 6.30 以太网仿真 Miniport + 配套中文 GUI/CLI `WiFi连接器.exe`；当前可扫描并连接 2.4G/5G 热点上网 |
| **MT6639 原生 WDI Wi-Fi 7** | `drivers/wifi_mt6639_wdi/` (`o1wifi v1.0.2.0`) | `XRNG6639` | ⏳ 待单测 | ⏳ 待单测 | ✅ 已实机验证联网 | 纯 C 零 WDF 实现 WDI 1.1.12 下沿（`NdisMRegisterWdiMiniportDriver` + `wdiwifi.sys`），原生设置/控制中心 WLAN 开关与扫描、WPA2-PSK 握手、双向 802.11+LLC/SNAP 数据通路及正常联网已实机验证（含 200 项宿主单测与 6 重硬门禁） |
| **实体按键 (音量/电源)** | `drivers/buttons_violin/` (`o1btn v1.0.0.1`) | `XRNG0B01` | ⏳ 待单测 | ⏳ 待单测 | ✅ 已实机验证 | 基于 XRING SPMI PMIC + GPIO 的 HID Minidriver，支持音量+/-与电源键 |
| **磁吸 POGO 键盘与触控板** | `drivers/pogo_keyboard_violin/` (`o1pogo v1.0.0.8`) | `XRNG8030` | — | — | ✅ 已实机验证 | 小米 Pad 7S Pro 官方磁吸键盘 UART HID 驱动，键盘打字、Fn 媒体键、背光与触控板均已实机验证可用 |
| **GPU (Immortalis-G925 MC16)** | `drivers/gpu_g925/` (`o1gpu v2.1.0.1` + `o1gpuctl`) | `XRNG0925` | ⚠️ 基础 Bringup 已通（无 3D UMD） | ⏳ 待单测 | ⏳ 待单测 | 设备管理器归类“显示适配器”，Mali CSF v13 固件加载、供电与硬件自检 8/8 PASS；**已知限制：仅内核态 KMD 基础初始化，无 Vulkan/D3D12 用户态驱动，任务管理器性能页暂不显示** |
| **NPU (XRING HPC/VDSP)** | `drivers/npu_hpc/` (`o1npu v1.0.1.1` + `o1npuctl`) | `XRNG0400` | ⚠️ 安全遥测已通（无算力栈） | ⏳ 待单测 | ⏳ 待单测 | 设备管理器归类“神经处理器 (`ComputeAccelerator`)”，Stage 1..3 只读遥测 0-SEA 稳定启动；**已知限制：暂未实现 MCDM/推理执行栈** |
| **PMIC RTC & 温控遥测** | `drivers/rtc_thermal/` (`o1rtctherm` + `o1rtcthermctl`) | `XRNG0C01` | ⏳ 待单测 | ✅ 已实机验证 | ⏳ 待单测 | `dijun` 实机稳定采集温度与 CPU 频率（`36~42°C`）无崩溃，已加固 SPMI 互斥锁 |
| **自动安装服务与签名工具** | `tools/` (`o1drvsvc.c`, `o1_cat_signer.py`) | — | ✅ 已实机验证 | ✅ 已实机验证 | ✅ 已实机验证 | 纯 Python 生成并签名 `.cat` 目录文件；SYSTEM 服务自动导入证书并 `pnputil` 安装驱动 |

## 暂未合入（开发中 / 半成品）模块清单

以下模块虽有离线原型代码，但尚未在实机完成完整功能闭环，暂不随本仓库主分支发布：
- USB-C DisplayPort Alt-Mode 外接屏（`o1dp`）
- 电池电量计与快充管理（`o1batt`）、CPU 调频（`o1cpufreq`）、MT6639 蓝牙（`o1bt`）、音频链路（`o1audio`）
- 霍尔传感器（`o1hall`）、自动旋转传感器（`o1sensor`）、Pad 触控笔（`o1pen`）

## 编译环境要求

- LLVM / Clang + `lld-link`（支持 `--target=aarch64-pc-windows-msvc`）
- Python 3.10+（用于构建脚本、宿主机单元测试与 `.cat` 签名）
- WSL2 GCC（用于各驱动自带的宿主机单元测试）
- 用户需在本机创建自签测试证书，并按构建脚本提示替换证书指纹与参考导出库路径（Windows 11 ARM64 `ntoskrnl.exe` / `ndis.sys`）

## 安装指南与 GPT 安全工具（原 `O1-WoA-Guides` 已合并）

- `docs/GPT_AND_WINPE_SAFETY.md`：玄戒 O1 4-LUN GPT 双重校验与 WinPE 分区安全须知
- `docs/INSTALL_GUIDE.md`：Windows 11 ARM64 双系统安装指南
- `scripts/o1_gpt_partitioner.py`：离线 GPT 分区修改与双重校验生成工具
- `scripts/o1_gpt_guard.py`：4-LUN GPT 完整性校验脚本
- `scripts/backup_4lun_gpt.py`：4-LUN GPT 备份脚本
- `scripts/switch_slot.ps1`：A/B 槽位切换辅助脚本

## 关联仓库

- UEFI 固件源码：[ayyy7128/Mu-XringO1](https://github.com/ayyy7128/Mu-XringO1)

## 安全与免责声明

- **开源协议**：本项目采用 `MIT` 协议开源，详见 [LICENSE](LICENSE)。
- **免责声明**：本仓库所有内核驱动与用户态工具均为**早期实验性质**的社区逆向开发成果，需在 Windows 启用 `TESTSIGNING` 后加载，**不提供任何稳定性、兼容性或安全性担保**。驱动处于持续迭代阶段（部分模块为早期 Bringup 或存在吞吐/功能限制），可能触发蓝屏（BSOD）、系统挂死、数据损坏或硬件异常。使用前请务必完整备份个人数据与全部 4 个 UFS LUN 的 GPT 分区表；一切风险与后果由使用者自行承担，作者及贡献者不对任何直接或间接损失负责。本项目与小米集团、联发科、汇顶、新思、ARM、Microsoft 无任何官方关联。
