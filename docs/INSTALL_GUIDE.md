# 小米玄戒 XRING O1 双系统安装概览

## 前置条件

1. 已解锁 Bootloader，且 Android `_a` 槽拥有 Root 权限（推荐 KernelSU）。
2. 完整备份个人数据与全部 4 个 UFS LUN 的 GPT 原始数据（运行 `scripts/backup_4lun_gpt.py`）。
3. 准备 Windows 11 ARM64 25H2 (Build 26200) 安装镜像（`install.wim` / `install.swm`）及已编译好的：
   - `Mu-XringO1` 生成的 `Mu-<device>.img`
   - `O1-WoA-Drivers` 生成的本机 LBA 绑定版 `storufs` 安全驱动与 `o1dpu`、`o1touch`、`o1disp`、`o1wifi` 等驱动包

## 核心流程（非活动槽 `_b` 方案）

1. **先验证 UEFI（零分区改动）**
   - 将 `Mu-<device>.img` 写入 `boot_b` 并回读校验 SHA-256。
   - 进 Fastboot 执行 `fastboot -s <SERIAL> set_active b && fastboot -s <SERIAL> reboot`，确认能亮起 Silicium Logo 且按键可操作。
   - 确认无误后通过 Fastboot 切回 `a` 槽回到 Android。
2. **安全分区与离线格式化**
   - 严格按 `GPT_AND_WINPE_SAFETY.md` 缩小 `userdata`，在末尾新增 `esp`（4 GiB）与 `win` 分区，并立刻生成 `gpt_post_baseline.json` 供后续所有脚本做 PRE/POST 门禁。
   - 在 Android 下格式化 `esp` 为 4K 扇区 FAT32、`win` 为 4K 簇 NTFS。
3. **制作带安全防火墙的 WinPE 安装环境**
   - 将绑定你本机 `[esp.FirstLBA, win.LastLBA]` 的 `storufs` 补丁驱动与 `o1dpu` 集成进 WinPE `boot.wim`，并开启 `TESTSIGNING`。
   - 在 `esp` 部署 `bootmgfw.efi`、`boot.sdi`、`boot.wim` 与 `BCD`。
4. **切 `_b` 槽进 WinPE 释放系统**
   - **严禁在 WinPE 中操作分区表**；直接使用 `dism /apply-image` 将 Windows 11 ARM64 释放至 `win` 分区，注入安全 `storufs` 与 `o1dpu` 驱动，再用 `bcdboot` 生成正式桌面引导项。
5. **热部署已验证驱动与双系统选单**
   - 进入 Windows 11 桌面完成 OOBE 后，切回 Android `_a` 槽，将 `O1-WoA-Drivers` 实机已验证的驱动（含从本机 `/vendor/firmware/` 提取的 MT6639 固件）部署至 `win` 分区并 RO 回读校验。
   - 刷入带 `O1MultiBootMenuLib` 的最新 UEFI 到 `boot_b`，此后开机即可在 UEFI 菜单中选择进入 Windows 11 或一键切回 Android `_a`。
