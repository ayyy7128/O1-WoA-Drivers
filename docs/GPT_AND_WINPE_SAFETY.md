# 玄戒 XRING O1 GPT 双重校验与 WinPE 动分区表防砖指南

玄戒 O1（`jinghu` / `dijun`）的 UFS 分区表与常见高通骁龙机型有本质区别，**直接用常规 `parted`、`gdisk`、`diskpart` 或 Windows 安装程序修改分区表会直接触发引导校验失败变砖**。在进行任何分区或安装 Windows 操作前，请务必逐条核对以下红线。

---

## 1. 玄戒 O1 GPT 双重校验机制与红线

1. **标准 GPT + OEM 专有校验/保护区共存**
   - 主数据盘（`LUN 2`，逻辑扇区大小 **4096 字节 / 4K**）不仅包含 LBA 1（主 GPT 头）、LBA 2..4（GPT 分区项数组）以及盘尾的 Backup GPT（最后 7 个 LBA），还在 **LBA 0（Protective MBR）与 LBA 5..7 等区域存在玄戒引导链敏感元数据/双重校验约束**。
   - 常规 Linux `sgdisk`/`parted` 或 Windows `diskpart` 在重写 GPT 时，常常会改写 `HeaderSize`、`FirstUsableLBA`、`LastUsableLBA`、LBA 0、LBA 5..7 或重新排序分区项，**一旦破坏双重校验，设备在 XBL/BL2 阶段就会直接拒启**。
2. **禁止触碰的绝对红线区域**
   - **严禁触碰 `LUN 0`、`LUN 1`（两个 4 MiB 启动 LUN）和 `LUN 3`（320 MiB）** 的任意字节。
   - **严禁触碰 `LUN 2` 的 `LBA 0` 与 `LBA 5..7`**，也禁止修改 `#0..#78`（`userdata` 之前的所有原厂分区）。
   - **严禁刷写 `boot_a`、`uefi_a`、`uefi_b`**；玄戒 O1 无 `fastboot boot`，UEFI 必须且只能刷入非活动槽 **`boot_b`**，确保随时可切回 `_a` 槽进 Android。
3. **不要写死 `/dev/block/sda..sdd`**
   - 内核每次启动时 UFS LUN 对应的 SCSI 盘符可能漂移（尤其在异常重启后）。所有脚本必须按 **物理字节容量** 动态分类（两个 `4 MiB` = 启动 LUN，`320 MiB` = LUN3，`> 200 GiB` = 主 LUN2），再结合 `/dev/block/by-name/*` 二次核验。
4. **分区前必须做双副本全量备份**
   - 使用 `scripts/backup_4lun_gpt.py` 完整备份 `LUN 0` 全盘、`LUN 1` 全盘、`LUN 2` 前 64 LBA + 尾 64 LBA、`LUN 3` 前 64 LBA + 尾 64 LBA 及原厂 `boot_b`，并在另一处保存副本与 SHA-256 清单。
5. **仅缩小 `userdata` 并在末尾追加 `esp` 与 `win`**
   - 修改分区时必须保持原厂所有分区项顺序与属性不变，仅缩小末尾 `userdata` 的 `LastLBA`（需 4K 对齐，保留其原有属性位），随后在其后的可用空间内新建 `esp`（建议 4 GiB，FAT32，4K 扇区）和 `win`（剩余空间，NTFS，4K 簇）。
   - **推荐使用本仓库自带的纯离线工具 `scripts/o1_gpt_partitioner.py`**：
     ```bash
     # 1. 先跑内置自测（含负向篡改校验）
     python scripts/o1_gpt_partitioner.py self-test
     # 2. 检查本机原厂备份
     python scripts/o1_gpt_partitioner.py inspect --pri lu2_LBA0_33.bin --tail lu2_tail_last7.bin
     # 3. 离线规划并自动跑 26 项独立校验（生成 slices/pri_LBA1_4.bin、slices/bak_4LBA.bin 与 plan.json）
     python scripts/o1_gpt_partitioner.py plan --pri lu2_LBA0_33.bin --tail lu2_tail_last7.bin --out gpt_plan --userdata-gib 240 --esp-gib 4
     ```
   - 仅当全部 **26/26 项检查 PASS** 后，才可谨慎把 `slices/pri_LBA1_4.bin`（严格 4 个扇区，写入 `seek=1`）和 `slices/bak_4LBA.bin`（严格 4 个扇区，写入 `seek=backup_entry_lba`）写入 LUN2，并立刻回读校验 SHA-256。

---

## 2. WinPE 与 Windows 安装程序动分区表的致命陷阱（真实踩坑总结）

即使你在 Android 下已经完美分好了区，**在 WinPE 或 Windows 安装过程中仍极易被 Windows 自己改坏 GPT！** 以下是必须严格规避的 4 个高危场景：

### 陷阱 A：在 Windows 安装界面 / WinPE `diskpart` 中操作分区
- **严禁**在 Windows 图形安装界面点击“删除 / 新建 / 格式化”分区，**严禁**在 WinPE 中运行 `diskpart clean`、`create partition`、`delete partition`、`convert gpt`、`assign`（部分操作会触发 `partmgr` 回写磁盘签名或 GPT 属性位）。
- **正确做法**：所有分区与格式化（`esp` 4K FAT32、`win` 4K NTFS）**一律在 Android root 环境下提前完成**；进 WinPE 后只允许通过 `dism /apply-image` 往已存在的 `win` 分区释放系统，以及用 `bcdboot` 往 `esp` 写引导文件。

### 陷阱 B：没有 LBA 写防火墙的 `storufs.sys`
- Windows 启动期间和 WinPE 的即插即用/存储子系统可能会对 LUN0/1/2/3 发送意外写请求（例如初始化 MBR/GPT 签名、修改分区属性、写入卷元数据）。
- **必须强制启用 `O1-WoA-Drivers` 中 `storufs v37k` 补丁自带的硬件级 LBA 写防火墙**：
  - 仅放行落在 **`[esp.FirstLBA, win.LastLBA]` 闭区间内** 的 LUN2 写入请求；
  - 对 LUN2 区间外（包括 `LBA 0..33` 主 GPT、原厂 Android 分区、`userdata`、盘尾 Backup GPT）以及 `LUN 0/1/3` 的任何写命令全部在驱动层直接拦截拒绝。
  - **注意**：不同机型、不同分区方案的 `[esp.FirstLBA, win.LastLBA]` 不同，**切勿直接套用他人编好的 `storufs.sys`**，必须根据你本机实际的 `esp`/`win` LBA 范围重新打补丁并运行仿真测试验证！

### 陷阱 C：Android 侧 `mount.ntfs` 写脏卷导致 Windows 注册表交叉链接
- 如果 Windows 发生异常掉电或蓝屏，NTFS 卷会处于脏状态（`$LogFile` / `$Bitmap` 未干净落盘）。
- **严禁在 Android 下执行 `ntfsfix -d` 后直接 `mount.ntfs -o rw` 写入文件！** `ntfsfix -d` 仅清脏标志而不完整重建 `$Bitmap`，随后 RW 写入极易把新文件簇交叉覆盖进 `Windows\System32\config\SYSTEM` 注册表 Hive，导致 Windows 重启卡死在 `Preparing Automatic Repair`。
- **正确做法**：
  1. 发现脏卷直接 fail-closed 拒绝写入，先正常进一次 Windows 让 `chkdsk` 干净修复后再回 Android 部署；
  2. 每次 Android 侧写 `win` 分区前后，校验 `SYSTEM / SOFTWARE / SAM / SECURITY / DEFAULT` 5 个注册表 Hive 的 `regf` 魔数、4096 对齐大小与 SHA-256 未被破坏；
  3. 每次写入后必须先 `sync` 并 `umount`，再以独立 `ro` 只读重新挂载并逐文件校验 SHA-256。

### 陷阱 D：每次写盘前后的 PRE / POST 全 4-LUN GPT 门禁
- 任何涉及刷 `boot_b` 或挂载写入 `esp`/`win` 的自动化脚本，**在开始前（PRE）与结束后（POST）都必须调用 `o1_gpt_guard.py`** 比对全部 4 个 LUN 的 GPT SHA-256 基线。只要出现哪怕 1 字节偏差，立刻中止并排查，绝不盲目重启。
