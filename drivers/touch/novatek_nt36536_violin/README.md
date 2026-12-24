# o1touch — 小米平板 7S Pro（violin / O81A）Novatek NT36536 触控 HID 小驱动

Windows 11 ARM64 的 HID 小驱动（`hidclass` 小驱动，SPI9），面向小米平板 7S Pro（`violin` / `O81A`，玄戒 O1）。结构沿用 `drivers/touch/goodix_7997f_jinghu`（`o1touch` v1.0.0.8），协议层按 Novatek NT36536 重写。**当前状态：已在小米平板 7S Pro (`violin`) Windows 11 ARM64 实机验证 120Hz 多点触控可用（v1.0.0.5）。**

> **固件说明**：本目录不包含 OEM 闭源固件 `o1touch_fw.bin`。请自行从本机 Android `/odm/firmware/novatek_nt36536_violin_fw_tm00.bin` 提取，重命名为 `fw/o1touch_fw.bin` 后再构建/安装。

## 1. 硬件事实（来源：`device/touch_node.txt`、`device/hw_summary.txt`、`device/dmesg.txt`、UniXNU-violin）

| 项 | 值 |
| :--- | :--- |
| 芯片 | Novatek NT36536 TDDI Cascade（NVT-36536） |
| SPI 控制器 | SPI9 @ `0xE1507000`（DW APB SSI），`spi-max-frequency = 0x124f800`（19.2 MHz） |
| CS | GPIO_080（GPIO2 `0xE000C100` bit16，DR1） |
| IRQ | GPIO_076（GPIO2 bit12），下降沿/低有效，电平触发 |
| 复位 | GPIO_074（GPIO2 bit10） |
| LCD_ID 引脚 | GPIO_091（gpio@`0xEC128000` pin10，`novatek,lcd_id-gpio = 0x62 0xa 0`） |
| 上电 | FF-A v1.0 xsp1（`0x8001`）+ EL3 SMC `0xC3002C00`（SPI pinmux）+ SPMI 1.8V/3.3V 轨 + LPIS 锁 |
| 面板 | `dsi_panel_o81a_0a_dualdsi_dsc_lcd_video`，3200x2136 双 DSI DSC LCD video |
| 原生触控坐标 | 竖屏 `abs_x_max=2136` × `abs_y_max=3200`（`touch-orient=4`，公开资料未给出 0..7 定义） |
| 固件 | `novatek_nt36536_violin_fw_tm00.bin`，253952 B，PID `0x59A0`，4 分区，cascade |
| ACPI `_HID` | 假定 `XRNG3653`（与 jinghu `XRNG9916`/dijun `XRNG3910` 同族；以 UEFI DSDT 为准） |

`touch_node` 中 `novatek,irq-gpio = 0x34 0xc 0` → phandle `0x34` 即 `gpio@E000C100`（基址 64）pin12 = GPIO_076；
`novatek,lcd_id-gpio = 0x62 0xa` → phandle `0x62` 即 `gpio@EC128000`（基址 81）pin10 = GPIO_091。

## 2. 目录

```
violin_touch/
├─ o1touch.c              # 拼装产物（由 _segments + _parts 生成，勿手改）
├─ o1touch.inf            # HIDClass INF，ACPI\XRNG3653，服务 o1touch
├─ fw/o1touch_fw.bin      # 从设备 /odm/firmware 拉取的固件（no-flash 模式每次上电下发）
├─ test_host.c            # 宿主单元测试（gcc -DO1TOUCH_HOST_TEST）
├─ assemble.py            # 拼装脚本：segA+types+segF+pure+segB+novatek+segC+worker+segD
├─ build_o1touch.py       # clang + lld-link 构建（可选 --sign 生成 .cat）
├─ _segments/             # 骨架：ABI/HID、硬件层、队列、分发、坐标滤波（取自 jinghu 结构）
└─ _parts/                # Novatek 类型、协议、纯逻辑、工作线程
```

## 3. 构建

```bash
# WSL Ubuntu 24.04（clang 18 / lld-link）
cd drivers/touch/novatek_nt36536_violin
python3 build_o1touch.py     # -> out/o1touch.sys（未签名）、out/o1touch.inf

# 宿主自测（Windows 或 WSL 的 gcc 均可）
gcc -O1 -Wall -Wextra -o out/test_host.exe test_host.c
./out/test_host.exe

# 签名（仅 Windows，需测试证书）
set O1_THUMBPRINT=<测试证书指纹>
python build_o1touch.py --sign
```

## 4. 安装（Windows 11 ARM64，外部介质场景）

```powershell
bcdedit /set testsigning on          # 需 Secure Boot 关闭或自定义密钥
bcdedit /set nointegritychecks on    # 可选
certutil -addstore -f Root o1testsign.cer
certutil -addstore -f TrustedPublisher o1testsign.cer
pnputil /add-driver o1touch.inf /install
```

`o1touch_fw.bin` 由 INF `CopyFiles` 复制到 `C:\Windows\System32\drivers\o1touch_fw.bin`。
`tools/o1drvsvc.exe` 会自动执行 `pnputil /add-driver ... /install`（见 `refs/O1-WoA-Drivers/tools`）。
日志：`C:\Windows\O1Drivers\o1touch.log`。

## 5. 注册表参数（`HKLM\SYSTEM\CurrentControlSet\Services\o1touch\Parameters`）

| 值 | 默认 | 含义 |
| :--- | :--- | :--- |
| `Rotation` | `0xFFFFFFFF`（自动） | 0..3 = 0/90/180/270° CCW；自动：`abs_x<abs_y` → 3（竖屏输入转横屏输出） |
| `SwapXY` | 0 | 先交换 X/Y |
| `InvertX` / `InvertY` | 0 | 反相 |
| `EdgeGripFilter` | 0 | 边缘抓握抑制 |

若实际触摸方向/镜像不符：先试 `Rotation=1`（与 3 相反方向），再配合 `InvertX`/`InvertY`/`SwapXY`。
`touch-orient=4` 在公开源码中未找到定义，不能直接映射为 0..3。

## 6. 协议要点（详见 `../_scratch/nvt_proto_notes.md`）

- 寻址：`0xFF` 设页（128B/页，`addr>>15`、`addr>>7`），页内 7 位；写 `{(addr&0x7F)|0x80, ...}`；无 ACK。
- 读帧：`len<=256` 单次 `len+1` 字节（dummy 1，数据从 `rbuf[2]` 起）；`len>256` 先 1B dummy 再收，数据从 `rbuf[1]` 起。
- 点包：读 `EVENT_BUF_ADDR=0x130900` 共 297 B；6B/指，`pos=1+6*i`；`id=b>>3`（1..10），`status=b&7`（1=down，2=move）；
  `X=(b[p+1]<<4)|(b[p+3]>>4)`，`Y=(b[p+2]<<4)|(b[p+3]&0xF)`，`w=b[p+4]`；校验 `Σp[0..63] → (u8)(0-sum)==p[64]`。
- o81a Android 实际走 THP（op_mode=2）；Windows 需通过 `0xBF sub 0x01` 设 `op_mode=1` 才拿标准点包（**推断，待实机验证**）。
- fw info：`set_page(0x130900|0x78)` 读 39 B → `buf[1]=fw_ver`、`buf[14]=fw_type`、`buf[35..36]=PID`。
- 每次上电必须 no-flash 下载固件：identify → CRC banks → cascade → 写 SRAM（写 size+1 字节）→ BOOT_RDY → 等 reset 0xA0..0xAF → 验 PID。
- 恢复标记：前 6 字节全 `0x77`（ESD）/ `0xFD`/`0xFE`（WDT）。

## 7. 未验证项与探测命令

- 实机验证 `op_mode=1` 是否返回标准 297B 点包；若返回 0x04C3/0x050D 原始 THP 帧，需回退到 THP 解码。
- 核实 `spi-max-frequency` 19.2 MHz 下驱动实际 `BAUDR` 分频（`in_hz=491.52 MHz`）。
- `_HID` 以 UEFI DSDT 为准；若 UEFI 无 `XRNG3653` 节点，驱动不会绑定。
- 探测：`adb shell dmesg | grep -i -E "nvt|novatek|36536"`；`adb shell cat /sys/bus/spi/devices/*/modalias`；
  `adb shell getevent -lp`；`adb shell "xxd /odm/firmware/novatek_nt36536_violin_fw_tm00.bin | head"`。

## 8. 风险

- 未实机加载；`ZwReadFile` 读取固件、FF-A/SPMI 上电序列与 Goodix 版本相同但未经 violin 实测。
- 触控在 Windows 中是唯一输入设备时，驱动失败将无法操作；先确保 USB 键盘/鼠标可用。
- 仅 `TESTSIGNING` 环境可加载未签名驱动。
