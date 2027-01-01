# O1-WoA-Drivers (Windows on ARM64 Drivers & Guides for Xiaomi XRING O1)

本仓库仅收录 **已在实机（小米 Pad 7 Ultra `jinghu` / 小米 15S Pro `dijun` / 小米 Pad 7S Pro `violin`）通过启动或功能验证的 Windows 11 ARM64 驱动源码与构建脚手架**。未经过实机验证或仍处于早期实验/半成品阶段的驱动（如手写笔、CPU 调频等）暂不合入主分支，待单模块实机验收后再逐步合入。

> **合规说明**：本仓库不包含任何微软闭源二进制（如原版 `storufs.sys`、`ntoskrnl.exe`、`ndis.sys`）、不包含任何 OEM 闭源固件（如 `WIFI_*MT6639*.bin`、`o1touch_fw.bin`）与厂商内核模块源码，也不包含测试签名私钥。所有依赖固件均需用户从本机 Android `/vendor/firmware/`、`/odm/firmware/` 或 Windows 11 ARM64 镜像自行提取。

## 当前驱动适配进度总览（仅实机已验证模块）

| 模块 | 驱动 / 目录 | ACPI `_HID` | 小米 Pad 7 Ultra (`jinghu`) | 小米 15S Pro (`dijun`) | 小米 Pad 7S Pro (`violin`) | 当前状态与已知限制 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **UFS 存储与写保护防火墙** | `drivers/ufs_patcher/` (`storufs v37k` 补丁脚本) | `QCOM24A5` | ✅ 已实机验证 | ✅ 已实机验证 | ✅ 已实机验证 | 基于用户自备原版 `storufs.sys` 生成：修复 32-bit DMA / HS-G5 保活，并内置 **LUN2 LBA 白名单写防火墙**（拦截一切越界写，保护 GPT 与 Android 分区） |
| **DPU 看门狗喂狗 & 服务注册** | `drivers/dpu_watchdog/` (`o1dpu`) | Boot-start | ✅ 已实机验证 | ✅ 已实机验证 | ✅ 已实机验证 | 稳定喂狗防止重启；开机幂等注册 `O1DrvSvc` 自动安装服务 |
| **多点触控屏 (120Hz)** | `drivers/touch/goodix_7997f_jinghu/` (`o1touch v1.0.0.8`)<br>`drivers/touch/synaptics_s3910_dijun/` (`o1touch v1.0.0.2`)<br>`drivers/touch/novatek_nt36536_violin/` (`o1touch v1.0.0.6`) | `XRNG9916` (`jinghu`)<br>`XRNG3910` (`dijun`)<br>`XRNG3653` (`violin`) | ✅ 120Hz 流畅可用 | ✅ 可用 | ✅ 120Hz 流畅可用 | `jinghu` 为 Goodix 7997F 纯 THP 15.36MHz SPI9；`dijun` 为 Synaptics S3910 TCM v1 SPI9；`violin` 为 Novatek NT36536 TDDI SPI9（`v1.0.0.6` 新增磁吸合盖实时抬点屏蔽、5×5 掌压/保护套共模抑制与 4× 基线加速自愈，需自行从设备 `/odm/firmware/` 提取固件） |
| **内屏高刷与硬件调光 / 外接 DP 双屏** | `drivers/display_kmdod/` (`o1disp v1.0.0.8`，`jinghu` 默认稳定版)<br>`drivers/display_kmdod_dijun/` (`o1disp v1.0.0.7`，`dijun`)<br>`drivers/display_kmdod_violin/` (`o1disp v1.0.0.13`，`violin`)<br>`drivers/display_wddm25/` (`o1disp_wddm25 v2.5.0.3`，实验备选) | `XRNGD001` | ✅ 120/90/60Hz + 调光已验证 | ✅ 内屏 120Hz + 外接 DP 双屏高刷已验证 | ✅ 120Hz + 调光 + 0/90/180/270° 旋转已验证 | `jinghu` 正式包默认采用实测稳定的 **`o1disp v1.0.0.8` KMDOD**（120/90/60Hz + `BRIGHTNESS_V3` Nits 调光，同时保留实验性 `o1disp_wddm25` 源码）；`dijun` (`v1.0.0.7`) 实机验证内屏 1440×3200 OLED 120/90/60Hz + 硬件亮度调节与外接 DP DPU Pipe 1 双屏独立输出（Bridge v2 读取 4 块 EDID，实测 60/120/144/240/270Hz 实时切换 0 欠载 0 蓝屏，需配套含 `XRNGD001` 的 `dijunPkg` UEFI 与 `o1dp v1.0.0.19+`）；`violin` 为 3200×2136@120Hz LCD KMDOD + 双 I2C KTZ8866A 硬件背光（`v1.0.0.13` 加入 65 点对数 LUT 感知曲线与完整 `0°/90°/180°/270°` 旋转支持） |
| **MT6639 原生 WDI Wi-Fi 7** | `drivers/wifi_mt6639_wdi/` (`o1wifi v1.0.2.13`)<br>`drivers/wifi_mt6639/` (NDIS 6.30 参考基线) | `XRNG6639` | ✅ 原生 WDI 压测通过 | ✅ 已实机验证通过 | ✅ 已实机验证联网 | 纯 C 零 WDF 实现 WDI 1.1.12 下沿（`NdisMRegisterWdiMiniportDriver` + `wdiwifi.sys`），接入系统原生 WLAN 开关与控制中心，并实现与 `o1bt` 的 Connsys v3 双无线共启防撞（`O1SpmiFfaSync`）；`v1.0.2.13` 在 WPA3-SAE / 802.1X / PMF / OWE RSN 基础上新增 BT+Wi-Fi 共存退化自动恢复、`WF_RST_N` 独立复位（不掉共享 PMIC）、定向 `wdi_abort_scan_tx` 与安全同步开机逻辑；`jinghu` 64 线程 9m52s 压测 **13.00 GB** / 峰值 **399.06 Mbps** / 均速 **191.44 Mbps**，0 断线 0 蓝屏（首发框架由 `@ChaYeWuu` 贡献） |
| **MT6639 原生蓝牙 5.4 (BTHX)** | `drivers/bluetooth_mt6639/` (`o1bt v1.0.1.1` + `o1btctl`) | `XRNG663B` | ✅ 原生蓝牙配对与耳机连接通过 | ✅ 已实机验证通过 | ✅ 已实机验证通过 | 纯 C 零 WDF 实现 Windows 原生蓝牙 BTHX 下层过滤传输驱动（`Include=bth.inf` + `BthMini.sys` + `BthPort.sys` + `LowerFilters=o1bt`）：DW-APB UART3 3 Mbps 硬件流控、Android 原版 `dma_flag=1` 5 段固件加载 + `connfem (0x55)`、`DISPATCH_LEVEL` 安全异步 TX/RX（EVT/ACL 分队列）；`v1.0.1.1` 加固 `\BaseNamedObjects\O1SpmiFfaSync` 开机重试创建消除并发竞态；`jinghu` 实机连接 `Technics EAH-AZ80` 耳机（含电量显示），`violin` 实机 `BthMini`/`BthPort`/`RFCOMM`/`BTHLE` 全绿且与 Wi-Fi 7 共启 0 蓝屏（需自行提取 `BT_RAM_CODE_MT6639_x12_dx3_1_hdr.bin`） |
| **GPU (Immortalis-G925 MC16)** | `drivers/gpu_g925/` (`o1gpu_wddm v3.1.2.0` + `panvk_win32/` + `build_mesa_panvk_zink_multiarch.py`) | `XRNG0925` | ✅ WDDM 2.5 + Vulkan 1.4 + OpenGL 实机通过 | ✅ 已实机验证通过 | ✅ WDDM 2.5 + Vulkan 实机通过 | WDDM 2.5 Render-Only KMD（GpuMmu `0x8078` + 3D/Copy/Compute 三节点 + 任务管理器实时负载 + TDR `0x119` 免疫）；桥接上游 **Mesa 26.3.2 PanVK v13（Vulkan 1.4.363）+ Zink OpenGL**（ARM64/x64/x86 全架构）；`jinghu` 3D Raymarched 甜甜圈实测 **104.2 FPS**，`violin` 实机 WDDM 2.5 + 任务管理器 GPU 引擎 + `o1gpu_vktest` 4096 线程计算零错误通过 |
| **电池与快充管理** | `drivers/battery/` (`o1batt v1.0.0.31` + `o1battctl`) | `XRNG2756` | ✅ 实机通过 | ✅ 实机通过（含 OTG/DP 5V 防误报） | ✅ 实机通过（120W MIPPS/PPS 自动快充 + Hub OTG 修复） | `bq27z561` + `SC6601A` 电量百分比、充放电热插拔切换灵敏无蓝屏，与 `o1dp` 共用 `\BaseNamedObjects\O1I2c6Sync` 互斥锁；`v1.0.0.30` 合入 `violin`（`O81A_10610mah_120w`）**默认自动 MIPPS / PD 3.0 PPS 双 SC8585 120W 电荷泵快充**（全温控/JEITA/VBAT 迟滞、4:1→2:1 回退、拔线/休眠保护），并整合 SC6601A OTG Buck 隔离（`dijun` C-to-DP 防压降）与无源 USB Hub 拔插防误报/防 2s 闪烁冷却机制 |
| **USB-C DP Alt-Mode** | `drivers/dp_altmode/` (`o1dp v1.0.0.19` + `o1dpctl`) | `XRNGD101` | ✅ I2C6 共存实机无冲突 | ✅ 4-Lane HBR2 双屏高刷 + 正反插热插拔全通 | ⏳ 待单测 | SC6601A PD / HL5281 / PS5169（`jinghu`）/ ComboPHY TCA（`dijun` 直驱）完整链路，接入 `\BaseNamedObjects\O1I2c6Sync` 与 `o1batt` 零竞态；`v1.0.0.19` 修复 DPTX TU/HBI 与 VINPUT 极性、支持 4 块 512B E-DDC EDID 与 Bridge v2 动态 PLL 切频（实测 HBR2 4L 60/240/270Hz 全通、正反插 300ms 快速热插拔零蓝屏） |
| **实体按键 (音量/电源)** | `drivers/buttons/` (`o1btn v1.0.0.5` + `o1btnslide`, `jinghu`/`dijun`/`violin`)<br>`drivers/buttons_violin/` (`o1btn v1.0.0.1`, legacy) | `XRNG0B01` | ✅ 音量 + 锁屏 + 滑动关机全通过 | ✅ 同架构支持 | ✅ 已移植 (`O1BTN_TARGET_VIOLIN`) | 基于 XRING SPMI PMIC 的三集合 HID Minidriver（Consumer + System Control + Keyboard，带 `\BaseNamedObjects\O1SpmiFfaSync` 锁）：支持**短按锁屏/唤醒 (`Win+L`)**、**长按 ≥1.2s 调起原生 `SlideToShutDown.exe`**（配套零 CPU 无窗口助手 `o1btnslide.exe`）及音量 +/- / 静音组合键；`v1.0.0.5` 新增 `O1BTN_TARGET_VIOLIN` (`PID 0x0B03`) |
| **磁吸 POGO 键盘与触控板** | `drivers/pogo_keyboard_violin/` (`o1pogo v1.0.0.8`) | `XRNG8030` | ✅ 已适配（与 `violin` 硬件引脚一致） | — | ✅ 已实机验证 | 小米 Pad 7 Ultra (`jinghu`) 与 Pad 7S Pro (`violin`) 通用官方磁吸键盘 Nanosic WN8030 驱动，支持键盘打字、Fn 媒体键、背光与触控板（需从本机 `/odm/firmware/MCU_Upgrade.bin` 提取为 `o1pogo_fw.bin`） |
| **磁吸霍尔保护套传感器** | `drivers/hall_violin/` (`o1hall v1.0.0.1` + `o1hallctl`) | `XRNG0D01` | ⏳ 待单测 | — | ✅ 已实机验证 | 纯 C 零 WDF HID Minidriver：监听 LPIS GPIO_004（合盖）与 GPIO_010（背面翻折，严格满足 PRJ-060 `< 0x800` 安全红线），实现合盖自动 `Win+L` 锁屏/休眠与开盖唤醒，并联动 `o1touch v1.0.0.6` 合盖防误触 |
| **重力 / 陀螺仪（自动旋转）** | `drivers/sensor_violin/` (`o1sensor v1.0.0.23` + `o1sensorctl` + `o1sensor_install`) | `ROOT\O1SENSOR` | ⏳ 待单测 | ⏳ 待单测 | ✅ 四向自动旋转已实机验证 | 纯 C 零 WDF HID Sensor Collection Minidriver（3D 加速度计 + 3D 陀螺仪）：直连 `LPIS_IPC_NS` (`0xE1509000`) 与 SensorHub `app_router`，原生兼容 **HyperOS 4.0（4B `u32` ID）与 HyperOS 3.0（16B UUID）双协议**，内置纯整数 IEEE-754 解码（0 SIMD/FP）与 `ORIENTATION_270`→Windows 横屏重力坐标变换，配合 `o1disp v1.0.0.13` 实机验证 0°/90°/180°/270° 四向自动旋转与热更新 0 蓝屏 |
| **指纹识别 (Windows Hello / WBF) & MiTEE** | `drivers/tee_violin/` (`o1tee` + `o1teectl`)<br>`drivers/fingerprint_violin/` (`o1fp v1.0.0.5` + `o1fp_adapter.dll`) | `ROOT\O1FP` + `o1tee` | ⏳ 待单测 | ⏳ 待单测 | ✅ 原生 Windows Hello 录入与锁屏解锁已实机验证 | 纯 C 零 WDF 实现 ARM FF-A SP `0x8003`（HyperOS 4.0 MiTEE）传输驱动 `o1tee.sys` + WBDI 内核驱动 `o1fp.sys` + WBF V1.0 Sensor/Engine 适配器 `o1fp_adapter.dll`（`/INTEGRITYCHECK`），经 Goodix Milan Dubai (`0x2E`) TA 采集 `132×32` 灰度脊线图，内置多角度粗到精 ZNCC + 三段一致性匹配算法，对接微软内置 `WinBioStorageAdapter.dll` 加密持久化存储（需从本机 Android 提取 Goodix TA 与模型文件） |
| **音频链路 (原生 PortCls WaveRT + DSP)** | `drivers/audio/` (`o1audio v1.0.4.1` + `o1audioctl`, `jinghu`/`dijun`)<br>`drivers/audio_violin/` (`o1audio v1.0.2.7` + `o1audioctl`, `violin`) | `XRNG0A01` | ✅ 8 扬声器原生外放实机全通 | ✅ 双扬声器 2× CS35L43 + Halo DSP 实机全通 | ✅ 6 扬声器 + CS47L92 内置麦克风实机全通 | 纯 C 零 WDF 实现 Windows 原生 `portcls.sys` WaveRT 音频栈 + ADSP 邮箱直通：`jinghu` 为 8 颗 Cirrus Halo DSP（4× CS35L43 + 4× CS35L45，需提取 15 个固件/校准文件至 `C:\Windows\O1Drivers\o1audio\fw\`）；`dijun` (`v1.0.4.1`) 实机验证双扬声器 2× CS35L43 + Halo DSP 零欠载并修复破音；`violin` (`v1.0.2.7`) 为 HiFi5 ADSP + TDM7/TDM8 6× CS35L43 外放 + **CS47L92（I2C2 `0x1A` 经 xsp1 FF-A 安全 pinctrl + LMS_CRG 12.288 MHz MCLK1 + TDM9_TX）原生 WaveRT 麦克风录音**完整闭环 |
| **NPU (XRING HPC/VDSP)** | `drivers/npu_hpc/` (`o1npu v1.0.1.1` + `o1npuctl`) | `XRNG0400` | ⚠️ 安全遥测已通（无算力栈） | ⚠️ 安全遥测已通（无算力栈） | ⏳ 待单测 | 设备管理器归类“神经处理器 (`ComputeAccelerator`)”，Stage 1..3 只读遥测 0-SEA 稳定启动；**已知限制：暂未实现 MCDM/推理执行栈** |
| **PMIC RTC & 温控遥测** | `drivers/rtc_thermal/` (`o1rtctherm` + `o1rtcthermctl`) | `XRNG0C01` | ⏳ 待单测 | ✅ 已实机验证 | ⏳ 待单测 | `dijun` 实机稳定采集温度与 CPU 频率（`36~42°C`）无崩溃，已加固 SPMI 互斥锁 |
| **自动安装服务、签名工具与 Windows 驱动更新工具** | `tools/` (`o1drvsvc.c`, `o1_cat_signer.py`, `tools/O1DriverUpdater/`) | — | ✅ 已实机验证 | ✅ 已实机验证 | ✅ 已实机验证 | 纯 Python 生成并签名 `.cat` 目录文件；SYSTEM 服务自动导入证书并 `pnputil` 安装驱动；内置 **O1DriverUpdater (v1.2.1)** Windows ARM64 图形化驱动更新工具（支持 GitHub Release 自动检查/多国内镜像回退/离线导入驱动包、机型强校验、ESP 固件自动交接吸收与自动清理、防误装 `storufs.sys` 门禁） |

## 暂未合入（开发中 / 半成品）模块清单

以下模块虽有离线原型代码，但尚未在实机完成完整功能闭环，暂不随本仓库主分支发布：
- CPU 调频（`o1cpufreq`）、Pad 触控笔（`o1pen`）

## 致谢 (Acknowledgements)

- **[@ChaYeWuu](https://github.com/ChaYeWuu)**（PR [#1](https://github.com/ayyy7128/O1-WoA-Drivers/pull/1)、[#2](https://github.com/ayyy7128/O1-WoA-Drivers/pull/2)、[#3](https://github.com/ayyy7128/O1-WoA-Drivers/pull/3)）：贡献了小米平板 7S Pro（`violin` / `O81A`）全套实机验证驱动（Novatek NT36536 触控、LCD KMDOD + KTZ8866A 感知背光曲线、6 扬声器 WaveRT 音频、SC8585 高压 PD 快充、实体按键 `o1btn v1.0.0.5`、官方磁吸 POGO 键盘与触控板），并**首次实现零 WDF 的原生 Windows WDI 1.1.12 MT6639 Wi-Fi 7 驱动框架及 `v1.0.2.5`/`v1.0.2.8` 家用/企业网 WPA3/PMF/OWE RSN 修复**，为玄戒 O1 全系机型适配做出了关键贡献！

## 编译环境要求

- LLVM / Clang + `lld-link`（支持 `--target=aarch64-pc-windows-msvc`）
- Python 3.10+（用于构建脚本、宿主机单元测试与 `.cat` 签名）
- WSL2 GCC（用于各驱动自带的宿主机单元测试）
- 用户需在本机创建自签测试证书，并按构建脚本提示替换证书指纹（如设置环境变量 `O1_THUMBPRINT`）与参考导出库路径（Windows 11 ARM64 `ntoskrnl.exe` / `ndis.sys`）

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
