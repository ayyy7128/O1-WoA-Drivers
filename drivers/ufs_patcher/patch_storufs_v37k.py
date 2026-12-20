#!/usr/bin/env python3
r"""
构建并签名 dijun 专属 storufs-o1-dijun-safe.sys (v37d)，
内置纯 Python AArch64 指令级 CPU 仿真器对签名后二进制执行全量安全边界与总线枚举仿真测试。

v37d 关键修复：
- 针对 16GB RAM + 32-bit DMA (Dma64BitAddresses=0) 下 HAL Bounce Buffer 覆盖
  纯软件合成 REPORT LUNS (0xA0) 响应的问题，改为对 Path=0, Target=0, Lun in {0, 2}
  且 SRB_FLAGS_DATA_OUT==0 的 REPORT LUNS 直接放行到 storufs 真硬件 DMA；
- LUN 0/1/3 及一切非 LUN 2 的 INQUIRY/读/写/擦除命令仍 100% 拦截返回
  SRB_STATUS_NO_DEVICE (0x08)，零硬件写入、零 PDO 创建；
- LUN 2 保持 21 条只读白名单 + 4 条写白名单严格限定于 [esp_start, win_end_excl)
  半开区间 + IOCTL 固件/BootLun 封禁不变。
"""
import hashlib
import json
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ORIG_SYS = Path(r"F:\WOA\jinghu_woa\out\v6e_work\storufs-orig.sys")
PLAN_JSON = Path(r"F:\WOA\jinghu_woa\v2_reboot\out\gpt_plan\plan.json")
BUILD_DIR = Path(r"F:\WOA\jinghu_woa\v2_reboot\out\build")
BUILD_DIR.mkdir(parents=True, exist_ok=True)
DST_SYS = BUILD_DIR / "storufs-o1-jinghu-safe-v37k.sys"

TEXT_VA = 0x1000
TEXT_RAW = 0x400


def off(rva: int) -> int:
    return TEXT_RAW + (rva - TEXT_VA)


def bl(pc: int, target: int) -> int:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 27) <= delta < (1 << 27)
    return 0x94000000 | ((delta >> 2) & 0x03FFFFFF)


def b_imm(pc: int, target: int) -> int:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 27) <= delta < (1 << 27)
    return 0x14000000 | ((delta >> 2) & 0x03FFFFFF)


def movz_x(rd: int, imm16: int, shift: int = 0) -> int:
    hw = shift // 16
    assert 0 <= rd < 31 and 0 <= imm16 <= 0xFFFF and hw in (0, 1, 2, 3)
    return 0xD2800000 | (hw << 21) | (imm16 << 5) | rd


def movk_x(rd: int, imm16: int, shift: int = 16) -> int:
    hw = shift // 16
    assert 0 <= rd < 31 and 0 <= imm16 <= 0xFFFF and hw in (0, 1, 2, 3)
    return 0xF2800000 | (hw << 21) | (imm16 << 5) | rd


def movz_w(rd: int, imm16: int, shift: int = 0) -> int:
    hw = shift // 16
    assert 0 <= rd < 31 and 0 <= imm16 <= 0xFFFF and hw in (0, 1)
    return 0x52800000 | (hw << 21) | (imm16 << 5) | rd


def movk_w(rd: int, imm16: int, shift: int = 16) -> int:
    hw = shift // 16
    assert 0 <= rd < 31 and 0 <= imm16 <= 0xFFFF and hw in (0, 1)
    return 0x72800000 | (hw << 21) | (imm16 << 5) | rd


def adrp(rd: int, pc: int, target_page: int) -> int:
    assert (target_page & 0xFFF) == 0 and 0 <= rd < 31
    delta_pages = (target_page >> 12) - (pc >> 12)
    assert -(1 << 20) <= delta_pages < (1 << 20)
    imm = delta_pages & 0x1FFFFF
    immlo = imm & 0x3
    immhi = (imm >> 2) & 0x7FFFF
    return 0x90000000 | (immlo << 29) | (immhi << 5) | rd


def ldr_w_uimm(rt: int, rn: int, byte_off: int) -> int:
    assert byte_off % 4 == 0 and 0 <= byte_off < 0x4000
    return 0xB9400000 | ((byte_off // 4) << 10) | (rn << 5) | rt


def str_w_uimm(rt: int, rn: int, byte_off: int) -> int:
    assert byte_off % 4 == 0 and 0 <= byte_off < 0x4000
    return 0xB9000000 | ((byte_off // 4) << 10) | (rn << 5) | rt


def str_x_uimm(rt: int, rn: int, byte_off: int) -> int:
    assert byte_off % 8 == 0 and 0 <= byte_off < 0x8000
    return 0xF9000000 | ((byte_off // 8) << 10) | (rn << 5) | rt


def add_w_imm(rd: int, rn: int, imm12: int) -> int:
    assert 0 <= imm12 <= 0xFFF
    return 0x11000000 | (imm12 << 10) | (rn << 5) | rd


def add_x_imm(rd: int, rn: int, imm12: int) -> int:
    assert 0 <= imm12 <= 0xFFF
    return 0x91000000 | (imm12 << 10) | (rn << 5) | rd


def orr_w_lsl(rd: int, rn: int, rm: int, shift: int) -> int:
    assert 0 <= shift < 32
    return 0x2A000000 | (rm << 16) | (shift << 10) | (rn << 5) | rd


def lslv_w(rd: int, rn: int, rm: int) -> int:
    assert 0 <= rd < 31 and 0 <= rn < 31 and 0 <= rm < 31
    return 0x1AC02000 | (rm << 16) | (rn << 5) | rd


def mov_x(rd: int, rm: int) -> int:
    assert 0 <= rd < 31 and 0 <= rm < 31
    return 0xAA0003E0 | (rm << 16) | rd


def stp_x_pre(rt1: int, rt2: int, rn: int, imm_bytes: int) -> int:
    assert imm_bytes % 8 == 0 and -512 <= imm_bytes <= 504
    imm7 = (imm_bytes // 8) & 0x7F
    return 0xA9800000 | (imm7 << 15) | (rt2 << 10) | (rn << 5) | rt1


def stp_x_off(rt1: int, rt2: int, rn: int, imm_bytes: int) -> int:
    assert imm_bytes % 8 == 0 and -512 <= imm_bytes <= 504
    imm7 = (imm_bytes // 8) & 0x7F
    return 0xA9000000 | (imm7 << 15) | (rt2 << 10) | (rn << 5) | rt1


def ldp_x_off(rt1: int, rt2: int, rn: int, imm_bytes: int) -> int:
    assert imm_bytes % 8 == 0 and -512 <= imm_bytes <= 504
    imm7 = (imm_bytes // 8) & 0x7F
    return 0xA9400000 | (imm7 << 15) | (rt2 << 10) | (rn << 5) | rt1


def ldp_x_post(rt1: int, rt2: int, rn: int, imm_bytes: int) -> int:
    assert imm_bytes % 8 == 0 and -512 <= imm_bytes <= 504
    imm7 = (imm_bytes // 8) & 0x7F
    return 0xA8C00000 | (imm7 << 15) | (rt2 << 10) | (rn << 5) | rt1


def tbz_w(rt: int, bit: int, pc: int, target: int) -> int:
    delta = target - pc
    assert 0 <= bit < 32 and delta % 4 == 0 and -(1 << 15) <= delta < (1 << 15)
    return 0x36000000 | (bit << 19) | (((delta >> 2) & 0x3FFF) << 5) | (rt & 0x1F)


def blr_reg(rn: int) -> int:
    assert 0 <= rn < 31
    return 0xD63F0000 | (rn << 5)


RET_INS = 0xD65F03C0


def b_cond(pc: int, target: int, cond: int) -> int:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 20) <= delta < (1 << 20)
    return 0x54000000 | (((delta >> 2) & 0x7FFFF) << 5) | (cond & 0xF)


def cbz_w(rt: int, pc: int, target: int) -> int:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 20) <= delta < (1 << 20)
    return 0x34000000 | (((delta >> 2) & 0x7FFFF) << 5) | (rt & 0x1F)


def cbnz_w(rt: int, pc: int, target: int) -> int:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 20) <= delta < (1 << 20)
    return 0x35000000 | (((delta >> 2) & 0x7FFFF) << 5) | (rt & 0x1F)


def cbz_x(rt: int, pc: int, target: int) -> int:
    delta = target - pc
    assert delta % 4 == 0 and -(1 << 20) <= delta < (1 << 20)
    return 0xB4000000 | (((delta >> 2) & 0x7FFFF) << 5) | (rt & 0x1F)


def tbnz_w(rt: int, bit: int, pc: int, target: int) -> int:
    delta = target - pc
    assert 0 <= bit < 32 and delta % 4 == 0 and -(1 << 15) <= delta < (1 << 15)
    return 0x37000000 | (bit << 19) | (((delta >> 2) & 0x3FFF) << 5) | (rt & 0x1F)


def cmp_w_imm(rn: int, imm12: int) -> int:
    assert 0 <= rn < 31 and 0 <= imm12 <= 0xFFF
    return 0x7100001F | (imm12 << 10) | (rn << 5)


def cmp_w_reg(rn: int, rm: int) -> int:
    assert 0 <= rn < 31 and 0 <= rm < 31
    return 0x6B00001F | (rm << 16) | (rn << 5)


COND_EQ = 0x0
COND_NE = 0x1
COND_HS = 0x2
COND_LO = 0x3
COND_HI = 0x8

DATA_PAGE_RVA = 0x18000
TEL_BASE_OFF  = 0x300
TEL_MAGIC     = 0x37463733  # "37F7"
TEL_OFF_MAGIC    = TEL_BASE_OFF + 0x00
TEL_OFF_WP_CNT   = TEL_BASE_OFF + 0x04
TEL_OFF_ILL_CNT  = TEL_BASE_OFF + 0x08
TEL_OFF_WOK_CNT  = TEL_BASE_OFF + 0x0C
TEL_OFF_WP_LBA   = TEL_BASE_OFF + 0x10
TEL_OFF_WP_BLK   = TEL_BASE_OFF + 0x18
TEL_OFF_WP_LEN   = TEL_BASE_OFF + 0x1C
TEL_OFF_WP_INFO  = TEL_BASE_OFF + 0x20
TEL_OFF_ILL_INFO = TEL_BASE_OFF + 0x24
TEL_OFF_MS_CNT   = TEL_BASE_OFF + 0x28
TEL_OFF_WOK_LBA  = TEL_BASE_OFF + 0x2C

FOTHK_RVA = 0x15000
FOTHK_RAW = 0x14200
V37G_STUB_RVA = 0x15200
V37G_DATA_VSZ = 0x300
V37G_MAGIC = 0x47333756  # "V73G"
V37G_TEL_BASE = 0x2B0
V37G_OFF_MAGIC = V37G_TEL_BASE + 0x00
V37G_OFF_WP_CNT = V37G_TEL_BASE + 0x04
V37G_OFF_ILL_CNT = V37G_TEL_BASE + 0x08
V37G_OFF_WOK_CNT = V37G_TEL_BASE + 0x0C
V37G_OFF_WP_LBA = V37G_TEL_BASE + 0x10
V37G_OFF_WP_BLK = V37G_TEL_BASE + 0x18
V37G_OFF_WP_LEN = V37G_TEL_BASE + 0x1C
V37G_OFF_WP_INFO = V37G_TEL_BASE + 0x20
V37G_OFF_ILL_INFO = V37G_TEL_BASE + 0x24
V37G_OFF_WOK_BLK = V37G_TEL_BASE + 0x28
V37G_OFF_WOK_LBA = V37G_TEL_BASE + 0x2C
V37G_OFF_WOK_LEN = V37G_TEL_BASE + 0x30
V37G_OFF_WOK_INFO = V37G_TEL_BASE + 0x34

V37H_STUB_RVA = 0x15600
V37H_DATA_VSZ = 0x300

# v37i: move the entire firewall into fothk (do not overwrite the real .text
# function at 0xD3C0..0xD947), and load the LBA bounds from three independent
# copies in read-only .rdata with a fail-closed consistency self-check.
FRAME_BOUNDS_RVA = 0x171C0
FRAME_BOUNDS_PAGE = 0x17000
FRAME_BOUNDS_RAW_END = 0x17200
FRAME_BOUNDS_VSZ = 0x1200
FRAME_BOUNDS_MAGIC = 0x49373756  # "V77I"
V37I_FW_CAVE = 0x15080
V37I_DOORBELL_CAVE = 0x15380
V37I_STUB_RVA = 0x15400
V37I_OFF_BOUND_START = 0x2E8
V37I_OFF_BOUND_END = 0x2EC

# v37j: inherits v37i firewall & .rdata bounds verbatim, and adds zero-race
# UFS link/MMIO/counter telemetry in fothk @ 0x15700 -> .data @ 0x18300..0x1835F.
V37J_PROBE_RVA = 0x15700
V37J_DATA_VSZ = 0x380
V37J_MAGIC = 0x4A373356  # "V37J"
V37J_TEL_BASE = 0x300
V37J_OFF_MAGIC             = V37J_TEL_BASE + 0x00
V37J_OFF_INIT_CNT          = V37J_TEL_BASE + 0x04
V37J_OFF_LINKUP_RETRY_CNT  = V37J_TEL_BASE + 0x08
V37J_OFF_RESETBUS_CNT      = V37J_TEL_BASE + 0x0C
V37J_OFF_D3C0_CNT          = V37J_TEL_BASE + 0x10
V37J_OFF_ADAPTER_CTRL_MASK = V37J_TEL_BASE + 0x14
V37J_OFF_INIT_W20          = V37J_TEL_BASE + 0x18
V37J_OFF_DME_FAIL_MASK     = V37J_TEL_BASE + 0x1C
V37J_OFF_PA_PWRMODE        = V37J_TEL_BASE + 0x20
V37J_OFF_PA_TXGEAR         = V37J_TEL_BASE + 0x24
V37J_OFF_PA_RXGEAR         = V37J_TEL_BASE + 0x28
V37J_OFF_PA_TXLANES        = V37J_TEL_BASE + 0x2C
V37J_OFF_PA_RXLANES        = V37J_TEL_BASE + 0x30
V37J_OFF_PA_HSSERIES       = V37J_TEL_BASE + 0x34
V37J_OFF_MMIO_HCS          = V37J_TEL_BASE + 0x38
V37J_OFF_MMIO_HCE          = V37J_TEL_BASE + 0x3C
V37J_OFF_MMIO_AHIT         = V37J_TEL_BASE + 0x40
V37J_OFF_MMIO_HCLKDIV      = V37J_TEL_BASE + 0x44
V37J_OFF_MMIO_UTRIACR      = V37J_TEL_BASE + 0x48
V37J_OFF_MMIO_UECPA        = V37J_TEL_BASE + 0x4C
V37J_OFF_MMIO_UECDL        = V37J_TEL_BASE + 0x50
V37J_OFF_MMIO_CAP          = V37J_TEL_BASE + 0x54
V37J_OFF_HBA_FF            = V37J_TEL_BASE + 0x58
V37J_OFF_PROBE_DONE_CNT    = V37J_TEL_BASE + 0x5C

DME_GET_SYM = 0x94B0


def off_fothk(rva: int) -> int:
    return FOTHK_RAW + (rva - FOTHK_RVA)


def assemble_fw_cave(
    base_rva: int,
    buildio_pass: int,
    buildio_complete: int,
    esp_start: int,
    win_end_excl: int,
    telemetry: bool = True,
    wp_target_rvas: list[int] | None = None,
    wp_self_target_rva: int | None = None,
    bounds_from_rodata: bool = False,
    wok_target_rva: int | None = None,
    return_labels: bool = False,
) -> list[int] | tuple[list[int], dict[str, int]]:
    """Two-pass symbolic AArch64 assembler for UfsBuildIo v37d firewall cave."""
    items: list[tuple[str, object]] = []

    def label(name: str) -> None:
        items.append(("L", name))

    def emit(word_or_fn: object) -> None:
        items.append(("I", word_or_fn))

    # Entry: restore overwritten mov w21, #0; stamp v37f telemetry magic; check PathId|TargetId == 0
    emit(0x52800015)  # mov w21, #0
    if telemetry:
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(movz_w(13, TEL_MAGIC & 0xFFFF, 0))
        emit(movk_w(13, (TEL_MAGIC >> 16) & 0xFFFF, 16))
        emit(str_w_uimm(13, 12, TEL_OFF_MAGIC))
    emit(0x39401668)  # ldrb w8, [x19, #5]   (PathId)
    emit(0x39401A6A)  # ldrb w10, [x19, #6]  (TargetId)
    emit(0x2A0A0108)  # orr w8, w8, w10
    emit(lambda pc, L: cbnz_w(8, pc, L["no_device"]))
    emit(0x39401E6A)  # ldrb w10, [x19, #7]  (Lun)
    emit(0x39412269)  # ldrb w9, [x19, #72]  (CDB[0], restored for BUILDIO_PASS)

    # REPORT LUNS (0xA0): allow real-DMA pass-through on LUN 0 or LUN 2 (DATA_OUT must be 0)
    emit(cmp_w_imm(9, 0xA0))
    emit(lambda pc, L: b_cond(pc, L["check_lun2"], COND_NE))
    emit(lambda pc, L: cbz_w(10, pc, L["ro_check"]))
    emit(cmp_w_imm(10, 2))
    emit(lambda pc, L: b_cond(pc, L["ro_check"], COND_EQ))
    emit(lambda pc, L: b_imm(pc, L["no_device"]))

    # All non-REPORT-LUNS commands are strictly isolated to LUN 2 only
    label("check_lun2")
    emit(cmp_w_imm(10, 2))
    emit(lambda pc, L: b_cond(pc, L["no_device"], COND_NE))

    # Read-only / sync SCSI opcode whitelist on LUN 2 (20 opcodes + 0xA0 above = 21 total);
    # count MODE SENSE(6/10) separately for read-only diagnostics
    if telemetry:
        for ms_op in (0x1A, 0x5A):
            emit(cmp_w_imm(9, ms_op))
            emit(lambda pc, L: b_cond(pc, L["ms_ro_check"], COND_EQ))
    ro_ops = (
        (0x00, 0x03, 0x08, 0x12, 0x1B, 0x25, 0x28, 0x2F, 0x35,
         0x3C, 0x4D, 0x88, 0x8F, 0x91, 0x9E, 0xA2, 0xA3, 0xA8)
        if telemetry else
        (0x00, 0x03, 0x08, 0x12, 0x1A, 0x1B, 0x25, 0x28, 0x2F, 0x35,
         0x3C, 0x4D, 0x5A, 0x88, 0x8F, 0x91, 0x9E, 0xA2, 0xA3, 0xA8)
    )
    for op in ro_ops:
        emit(cmp_w_imm(9, op))
        emit(lambda pc, L: b_cond(pc, L["ro_check"], COND_EQ))

    # Write SCSI opcode whitelist on LUN 2 (strictly range-checked below)
    for op10 in (0x2A, 0x2E):
        emit(cmp_w_imm(9, op10))
        emit(lambda pc, L: b_cond(pc, L["write10"], COND_EQ))
    for op16 in (0x8A, 0x8E):
        emit(cmp_w_imm(9, op16))
        emit(lambda pc, L: b_cond(pc, L["write16"], COND_EQ))
    emit(lambda pc, L: b_imm(pc, L["illegal_req"]))

    if telemetry:
        label("ms_ro_check")
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(ldr_w_uimm(13, 12, TEL_OFF_MS_CNT))
        emit(add_w_imm(13, 13, 1))
        emit(str_w_uimm(13, 12, TEL_OFF_MS_CNT))

    # Read-only direction check: reject forged SRB_FLAGS_DATA_OUT (bit 7 = 0x80)
    label("ro_check")
    emit(0xB9400E6C)  # ldr w12, [x19, #12]  (SrbFlags)
    emit(lambda pc, L: tbnz_w(12, 7, pc, L["illegal_req"]))
    emit(lambda pc, L: b_imm(pc, L["exit_pass"]))

    # WRITE(10) / WRITE AND VERIFY(10): CdbLength >= 10, parse big-endian LBA32 (CDB[2..5]) & blocks16 (CDB[7..8])
    label("write10")
    emit(0x39402A6C)  # ldrb w12, [x19, #10] (CdbLength)
    emit(cmp_w_imm(12, 10))
    emit(lambda pc, L: b_cond(pc, L["illegal_req"], COND_LO))
    emit(0x7940966A)  # ldrh w10, [x19, #74]
    emit(0x79409A6C)  # ldrh w12, [x19, #76]
    emit(0x2A0C414A)  # orr w10, w10, w12, lsl #16
    emit(0x5AC0094A)  # rev w10, w10
    emit(0x39413E6B)  # ldrb w11, [x19, #79]
    emit(0x3941426C)  # ldrb w12, [x19, #80]
    emit(0x2A0B218B)  # orr w11, w12, w11, lsl #8
    emit(lambda pc, L: b_imm(pc, L["check_write_range"]))

    # WRITE(16) / WRITE AND VERIFY(16): CdbLength >= 16, parse big-endian LBA64 (CDB[2..9]) & blocks32 (CDB[10..13])
    label("write16")
    emit(0x39402A6C)  # ldrb w12, [x19, #10] (CdbLength)
    emit(cmp_w_imm(12, 16))
    emit(lambda pc, L: b_cond(pc, L["illegal_req"], COND_LO))
    emit(0x7940966A)  # ldrh w10, [x19, #74]
    emit(0xB9404E6C)  # ldr w12, [x19, #76]
    emit(0x7940A26D)  # ldrh w13, [x19, #80]
    emit(0xAA0C414A)  # orr x10, x10, x12, lsl #16
    emit(0xAA0DC14A)  # orr x10, x10, x13, lsl #48
    emit(0xDAC00D4A)  # rev x10, x10
    emit(0x7940A66B)  # ldrh w11, [x19, #82]
    emit(0x7940AA6C)  # ldrh w12, [x19, #84]
    emit(0x2A0C416B)  # orr w11, w11, w12, lsl #16
    emit(0x5AC0096B)  # rev w11, w11

    # Strict write window enforcement: [esp_start, win_end_excl) in 4KiB LBAs + DATA_IN==0 + DataTransferLength <= blocks*4096
    label("check_write_range")
    emit(0xB9400E6F)  # ldr w15, [x19, #12]  (SrbFlags)
    emit(lambda pc, L: tbnz_w(15, 6, pc, L["illegal_req"]))  # reject DATA_IN on write opcodes
    if bounds_from_rodata:
        assert wp_self_target_rva is not None
        # Load three copies of start/end from .rdata. Any mismatch, bad magic,
        # or start >= end fails closed as a write-protect rejection (reason 5).
        emit(lambda pc, L: adrp(14, pc, FRAME_BOUNDS_PAGE))
        emit(ldr_w_uimm(12, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE))
        emit(ldr_w_uimm(15, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE + 4))
        emit(cmp_w_reg(12, 15))
        emit(lambda pc, L: b_cond(pc, wp_self_target_rva, COND_NE))
        emit(ldr_w_uimm(15, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE + 8))
        emit(cmp_w_reg(12, 15))
        emit(lambda pc, L: b_cond(pc, wp_self_target_rva, COND_NE))
        emit(ldr_w_uimm(13, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE + 12))
        emit(ldr_w_uimm(15, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE + 16))
        emit(cmp_w_reg(13, 15))
        emit(lambda pc, L: b_cond(pc, wp_self_target_rva, COND_NE))
        emit(ldr_w_uimm(15, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE + 20))
        emit(cmp_w_reg(13, 15))
        emit(lambda pc, L: b_cond(pc, wp_self_target_rva, COND_NE))
        emit(ldr_w_uimm(15, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE + 24))
        emit(ldr_w_uimm(14, 14, FRAME_BOUNDS_RVA - FRAME_BOUNDS_PAGE + 28))
        emit(cmp_w_reg(15, 14))
        emit(lambda pc, L: b_cond(pc, wp_self_target_rva, COND_NE))
        emit(cmp_w_reg(12, 13))
        emit(lambda pc, L: b_cond(pc, wp_self_target_rva, COND_HS))
    else:
        emit(movz_x(12, esp_start & 0xFFFF, 0))
        emit(movk_x(12, (esp_start >> 16) & 0xFFFF, 16))
        emit(movz_x(13, win_end_excl & 0xFFFF, 0))
        emit(movk_x(13, (win_end_excl >> 16) & 0xFFFF, 16))
    emit(0xEB0C015F)  # cmp x10, x12
    if wp_target_rvas is not None:
        assert len(wp_target_rvas) == 4
        emit(lambda pc, L: b_cond(pc, wp_target_rvas[0], COND_LO))
    elif telemetry:
        emit(lambda pc, L: b_cond(pc, L["wp_r1"], COND_LO))
    else:
        emit(lambda pc, L: b_cond(pc, L["write_protect"], COND_LO))
    emit(0xEB0D015F)  # cmp x10, x13
    if wp_target_rvas is not None:
        emit(lambda pc, L: b_cond(pc, wp_target_rvas[1], COND_HS))
    elif telemetry:
        emit(lambda pc, L: b_cond(pc, L["wp_r2"], COND_HS))
    else:
        emit(lambda pc, L: b_cond(pc, L["write_protect"], COND_HS))
    emit(0xCB0A01AE)  # sub x14, x13, x10
    emit(0xEB0E017F)  # cmp x11, x14
    if wp_target_rvas is not None:
        emit(lambda pc, L: b_cond(pc, wp_target_rvas[2], COND_HI))
    elif telemetry:
        emit(lambda pc, L: b_cond(pc, L["wp_r3"], COND_HI))
    else:
        emit(lambda pc, L: b_cond(pc, L["write_protect"], COND_HI))
    if bounds_from_rodata:
        emit(orr_w_lsl(16, 31, 12, 0))  # preserve validated start bound across w12 reuse
    emit(0xB940126C)  # ldr w12, [x19, #16]  (DataTransferLength)
    emit(0xD374CD6F)  # lsl x15, x11, #12    (blocks * 4096)
    emit(0xEB0F019F)  # cmp x12, x15
    if wp_target_rvas is not None:
        emit(lambda pc, L: b_cond(pc, wp_target_rvas[3], COND_HI))
    elif telemetry:
        emit(lambda pc, L: b_cond(pc, L["wp_r4"], COND_HI))
    else:
        emit(lambda pc, L: b_cond(pc, L["write_protect"], COND_HI))
    if telemetry:
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(ldr_w_uimm(13, 12, TEL_OFF_WOK_CNT))
        emit(add_w_imm(13, 13, 1))
        emit(str_w_uimm(13, 12, TEL_OFF_WOK_CNT))
        emit(str_w_uimm(10, 12, TEL_OFF_WOK_LBA))
    if wok_target_rva is not None:
        emit(lambda pc, L: b_imm(pc, wok_target_rva))
    else:
        emit(lambda pc, L: b_imm(pc, L["exit_pass"]))

    # Complete with SRB_STATUS_NO_DEVICE (0x08), zero transfer length
    label("no_device")
    emit(0xB900127F)  # str wzr, [x19, #16]  (DataTransferLength = 0)
    emit(0x3900127F)  # strb wzr, [x19, #4]  (ScsiStatus = 0)
    emit(0x52800108)  # mov w8, #0x08        (SRB_STATUS_NO_DEVICE)
    emit(lambda pc, L: b_imm(pc, L["exit_complete"]))

    # Complete with CHECK CONDITION + ILLEGAL REQUEST (SenseKey=0x05, ASC=0x20)
    label("illegal_req")
    if telemetry:
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(ldr_w_uimm(13, 12, TEL_OFF_ILL_CNT))
        emit(add_w_imm(13, 13, 1))
        emit(str_w_uimm(13, 12, TEL_OFF_ILL_CNT))
        emit(0xB9400E6D)  # ldr w13, [x19, #12]  (SrbFlags)
        emit(0x12003DAD)  # and w13, w13, #0xFFFF
        emit(0x39401E6E)  # ldrb w14, [x19, #7]  (Lun)
        emit(orr_w_lsl(13, 13, 14, 16))
        emit(orr_w_lsl(13, 13, 9, 24))
        emit(str_w_uimm(13, 12, TEL_OFF_ILL_INFO))
    emit(0x528000AE)  # mov w14, #0x05
    emit(0x5280040F)  # mov w15, #0x20
    emit(lambda pc, L: b_imm(pc, L["sense_complete"]))

    if telemetry:
        label("wp_r1")
        emit(movz_w(8, 1))
        emit(lambda pc, L: b_imm(pc, L["write_protect"]))
        label("wp_r2")
        emit(movz_w(8, 2))
        emit(lambda pc, L: b_imm(pc, L["write_protect"]))
        label("wp_r3")
        emit(movz_w(8, 3))
        emit(lambda pc, L: b_imm(pc, L["write_protect"]))
        label("wp_r4")
        emit(movz_w(8, 4))

    # Complete with CHECK CONDITION + DATA PROTECT (SenseKey=0x07, ASC=0x00)
    label("write_protect")
    if telemetry:
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(ldr_w_uimm(13, 12, TEL_OFF_WP_CNT))
        emit(add_w_imm(13, 13, 1))
        emit(str_w_uimm(13, 12, TEL_OFF_WP_CNT))
        emit(str_x_uimm(10, 12, TEL_OFF_WP_LBA))
        emit(str_w_uimm(11, 12, TEL_OFF_WP_BLK))
        emit(0xB940126D)  # ldr w13, [x19, #16]  (DataTransferLength)
        emit(str_w_uimm(13, 12, TEL_OFF_WP_LEN))
        emit(0x39401E6D)  # ldrb w13, [x19, #7]  (Lun)
        emit(0x39402A6E)  # ldrb w14, [x19, #10] (CdbLength)
        emit(orr_w_lsl(13, 13, 14, 8))
        emit(orr_w_lsl(13, 13, 8, 16))
        emit(orr_w_lsl(13, 13, 9, 24))
        emit(str_w_uimm(13, 12, TEL_OFF_WP_INFO))
    emit(0x528000EE)  # mov w14, #0x07
    emit(0x5280000F)  # mov w15, #0x00

    label("sense_complete")
    emit(0xB900127F)  # str wzr, [x19, #16]  (DataTransferLength = 0)
    emit(0x52800048)  # mov w8, #0x02        (SCSISTAT_CHECK_CONDITION)
    emit(0x39001268)  # strb w8, [x19, #4]
    emit(0x52800088)  # mov w8, #0x04        (SRB_STATUS_ERROR)
    emit(0xF940126B)  # ldr x11, [x19, #32]  (SenseInfoBuffer)
    emit(lambda pc, L: cbz_x(11, pc, L["exit_complete"]))
    emit(0x39402E6C)  # ldrb w12, [x19, #11] (SenseInfoBufferLength)
    emit(cmp_w_imm(12, 18))
    emit(lambda pc, L: b_cond(pc, L["exit_complete"], COND_LO))
    emit(0x5280000D)  # mov w13, #0
    label("sense_zero_loop")
    emit(0x382D697F)  # strb wzr, [x11, x13]
    emit(0x110005AD)  # add w13, w13, #1
    emit(cmp_w_imm(13, 18))
    emit(lambda pc, L: b_cond(pc, L["sense_zero_loop"], COND_LO))
    emit(0x52800E0D)  # mov w13, #0x70       (Fixed-format current error)
    emit(0x3900016D)  # strb w13, [x11, #0]
    emit(0x3900096E)  # strb w14, [x11, #2]  (SenseKey)
    emit(0x5280014D)  # mov w13, #10         (AdditionalSenseLength)
    emit(0x39001D6D)  # strb w13, [x11, #7]
    emit(0x3900316F)  # strb w15, [x11, #12] (ASC)
    emit(0x52801088)  # mov w8, #0x84        (SRB_STATUS_AUTOSENSE_VALID | SRB_STATUS_ERROR)
    emit(lambda pc, L: b_imm(pc, L["exit_complete"]))

    label("exit_pass")
    emit(lambda pc, L: b_imm(pc, buildio_pass))

    label("exit_complete")
    emit(lambda pc, L: b_imm(pc, buildio_complete))

    # Pass 1: resolve labels
    labels: dict[str, int] = {}
    pc = base_rva
    for kind, val in items:
        if kind == "L":
            assert val not in labels, f"Duplicate label: {val}"
            labels[str(val)] = pc
        else:
            pc += 4

    # Pass 2: encode instructions
    words: list[int] = []
    pc = base_rva
    for kind, val in items:
        if kind == "I":
            w = val(pc, labels) if callable(val) else int(val)
            words.append(w & 0xFFFFFFFF)
            pc += 4
    if return_labels:
        return words, labels
    return words


def assemble_v37g_stubs(base_rva: int) -> tuple[list[int], dict[str, int]]:
    items: list[tuple[str, object]] = []

    def label(name: str) -> None:
        items.append(("L", name))

    def emit(word_or_fn: object) -> None:
        items.append(("I", word_or_fn))

    def stamp_magic() -> None:
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(movz_w(13, V37G_MAGIC & 0xFFFF, 0))
        emit(movk_w(13, (V37G_MAGIC >> 16) & 0xFFFF, 16))
        emit(str_w_uimm(13, 12, V37G_OFF_MAGIC))

    def record_info(dst_off: int) -> None:
        emit(0xB9400E6D)  # ldr w13, [x19, #12]
        emit(0x12003DAD)  # and w13, w13, #0xFFFF
        emit(0x39401E6E)  # ldrb w14, [x19, #7]
        emit(orr_w_lsl(13, 13, 14, 16))
        emit(orr_w_lsl(13, 13, 9, 24))
        emit(str_w_uimm(13, 12, dst_off))

    label("wok")
    stamp_magic()
    emit(ldr_w_uimm(13, 12, V37G_OFF_WOK_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(str_w_uimm(13, 12, V37G_OFF_WOK_CNT))
    emit(str_w_uimm(10, 12, V37G_OFF_WOK_LBA))
    emit(str_w_uimm(11, 12, V37G_OFF_WOK_BLK))
    emit(0xB940126D)  # ldr w13, [x19, #16]
    emit(str_w_uimm(13, 12, V37G_OFF_WOK_LEN))
    record_info(V37G_OFF_WOK_INFO)
    emit(lambda pc, L: b_imm(pc, 0xD600))

    label("illegal")
    stamp_magic()
    emit(ldr_w_uimm(13, 12, V37G_OFF_ILL_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(str_w_uimm(13, 12, V37G_OFF_ILL_CNT))
    record_info(V37G_OFF_ILL_INFO)
    emit(movz_w(14, 5))
    emit(movz_w(15, 0x20))
    emit(lambda pc, L: b_imm(pc, 0xD5A8))

    label("wp")
    stamp_magic()
    emit(ldr_w_uimm(13, 12, V37G_OFF_WP_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(str_w_uimm(13, 12, V37G_OFF_WP_CNT))
    emit(str_x_uimm(10, 12, V37G_OFF_WP_LBA))
    emit(str_w_uimm(11, 12, V37G_OFF_WP_BLK))
    emit(0xB940126D)  # ldr w13, [x19, #16]
    emit(str_w_uimm(13, 12, V37G_OFF_WP_LEN))
    record_info(V37G_OFF_WP_INFO)
    emit(movz_w(14, 7))
    emit(movz_w(15, 0))
    emit(lambda pc, L: b_imm(pc, 0xD5A8))

    labels: dict[str, int] = {}
    pc = base_rva
    for kind, val in items:
        if kind == "L":
            assert val not in labels
            labels[str(val)] = pc
        else:
            pc += 4

    words: list[int] = []
    pc = base_rva
    for kind, val in items:
        if kind == "I":
            w = val(pc, labels) if callable(val) else int(val)
            words.append(w & 0xFFFFFFFF)
            pc += 4
    return words, labels


def assemble_v37h_stubs(base_rva: int, cave_labels: dict[str, int]) -> tuple[list[int], dict[str, int]]:
    items: list[tuple[str, object]] = []

    def label(name: str) -> None:
        items.append(("L", name))

    def emit(word_or_fn: object) -> None:
        items.append(("I", word_or_fn))

    def stamp_magic() -> None:
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(movz_w(13, V37G_MAGIC & 0xFFFF, 0))
        emit(movk_w(13, (V37G_MAGIC >> 16) & 0xFFFF, 16))
        emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_MAGIC))

    def record_info(dst_off: int) -> None:
        emit(0xB9400E6D)
        emit(0x12003DAD)
        emit(0x39401E6E)
        emit(orr_w_lsl(13, 13, 14, 16))
        emit(orr_w_lsl(13, 13, 9, 24))
        emit(lambda pc, L: str_w_uimm(13, 12, dst_off))

    label("wok")
    stamp_magic()
    emit(lambda pc, L: ldr_w_uimm(13, 12, V37G_OFF_WOK_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WOK_CNT))
    emit(lambda pc, L: str_w_uimm(10, 12, V37G_OFF_WOK_LBA))
    emit(lambda pc, L: str_w_uimm(11, 12, V37G_OFF_WOK_BLK))
    emit(lambda pc, L: ldr_w_uimm(13, 19, 0x10))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WOK_LEN))
    record_info(V37G_OFF_WOK_INFO)
    emit(lambda pc, L: b_imm(pc, cave_labels["exit_pass"]))

    label("illegal")
    stamp_magic()
    emit(lambda pc, L: ldr_w_uimm(13, 12, V37G_OFF_ILL_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_ILL_CNT))
    record_info(V37G_OFF_ILL_INFO)
    emit(movz_w(14, 5))
    emit(movz_w(15, 0x20))
    emit(lambda pc, L: b_imm(pc, cave_labels["sense_complete"]))

    label("wp_common")
    stamp_magic()
    emit(lambda pc, L: ldr_w_uimm(13, 12, V37G_OFF_WP_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WP_CNT))
    emit(lambda pc, L: str_x_uimm(10, 12, V37G_OFF_WP_LBA))
    emit(lambda pc, L: str_w_uimm(11, 12, V37G_OFF_WP_BLK))
    emit(lambda pc, L: ldr_w_uimm(13, 19, 0x10))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WP_LEN))
    emit(movk_w(8, 0x8000, 16))
    emit(lambda pc, L: str_w_uimm(8, 12, V37G_OFF_WOK_BLK))
    emit(lambda pc, L: str_w_uimm(10, 12, V37G_OFF_WOK_LBA))
    emit(lambda pc, L: str_w_uimm(16, 12, V37G_OFF_WOK_LEN))
    emit(lambda pc, L: str_w_uimm(11, 12, V37G_OFF_WOK_INFO))
    record_info(V37G_OFF_WP_INFO)
    emit(lambda pc, L: b_imm(pc, cave_labels["write_protect"]))

    for idx, src_reg in enumerate((12, 13, 14, 15), start=1):
        label(f"wp_r{idx}")
        emit(movz_w(8, idx, 0))
        emit(orr_w_lsl(16, 31, src_reg, 0))
        emit(lambda pc, L: b_imm(pc, L["wp_common"]))

    labels: dict[str, int] = {}
    pc = base_rva
    for kind, val in items:
        if kind == "L":
            assert val not in labels
            labels[str(val)] = pc
        else:
            pc += 4

    words: list[int] = []
    pc = base_rva
    for kind, val in items:
        if kind == "I":
            w = val(pc, labels) if callable(val) else int(val)
            words.append(w & 0xFFFFFFFF)
            pc += 4
    return words, labels


def assemble_v37i_stubs(base_rva: int, cave_labels: dict[str, int]) -> tuple[list[int], dict[str, int]]:
    items: list[tuple[str, object]] = []

    def label(name: str) -> None:
        items.append(("L", name))

    def emit(word_or_fn: object) -> None:
        items.append(("I", word_or_fn))

    def stamp_magic() -> None:
        emit(lambda pc, L: adrp(12, pc, DATA_PAGE_RVA))
        emit(movz_w(13, V37G_MAGIC & 0xFFFF, 0))
        emit(movk_w(13, (V37G_MAGIC >> 16) & 0xFFFF, 16))
        emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_MAGIC))

    def record_info(dst_off: int) -> None:
        emit(0xB9400E6D)
        emit(0x12003DAD)
        emit(0x39401E6E)
        emit(orr_w_lsl(13, 13, 14, 16))
        emit(orr_w_lsl(13, 13, 9, 24))
        emit(lambda pc, L: str_w_uimm(13, 12, dst_off))

    label("wok")
    emit(lambda pc, L: adrp(14, pc, DATA_PAGE_RVA))
    emit(lambda pc, L: str_w_uimm(16, 14, V37I_OFF_BOUND_START))
    emit(lambda pc, L: str_w_uimm(13, 14, V37I_OFF_BOUND_END))
    stamp_magic()
    emit(lambda pc, L: ldr_w_uimm(13, 12, V37G_OFF_WOK_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WOK_CNT))
    emit(lambda pc, L: str_w_uimm(10, 12, V37G_OFF_WOK_LBA))
    emit(lambda pc, L: str_w_uimm(11, 12, V37G_OFF_WOK_BLK))
    emit(lambda pc, L: ldr_w_uimm(13, 19, 0x10))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WOK_LEN))
    record_info(V37G_OFF_WOK_INFO)
    emit(lambda pc, L: b_imm(pc, cave_labels["exit_pass"]))

    label("illegal")
    stamp_magic()
    emit(lambda pc, L: ldr_w_uimm(13, 12, V37G_OFF_ILL_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_ILL_CNT))
    record_info(V37G_OFF_ILL_INFO)
    emit(movz_w(14, 5))
    emit(movz_w(15, 0x20))
    emit(lambda pc, L: b_imm(pc, cave_labels["sense_complete"]))

    label("wp_common")
    stamp_magic()
    emit(lambda pc, L: ldr_w_uimm(13, 12, V37G_OFF_WP_CNT))
    emit(add_w_imm(13, 13, 1))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WP_CNT))
    emit(lambda pc, L: str_x_uimm(10, 12, V37G_OFF_WP_LBA))
    emit(lambda pc, L: str_w_uimm(11, 12, V37G_OFF_WP_BLK))
    emit(lambda pc, L: ldr_w_uimm(13, 19, 0x10))
    emit(lambda pc, L: str_w_uimm(13, 12, V37G_OFF_WP_LEN))
    emit(movk_w(8, 0x8000, 16))
    emit(lambda pc, L: str_w_uimm(8, 12, V37G_OFF_WOK_BLK))
    emit(lambda pc, L: str_w_uimm(10, 12, V37G_OFF_WOK_LBA))
    emit(lambda pc, L: str_w_uimm(16, 12, V37G_OFF_WOK_LEN))
    emit(lambda pc, L: str_w_uimm(11, 12, V37G_OFF_WOK_INFO))
    record_info(V37G_OFF_WP_INFO)
    emit(lambda pc, L: b_imm(pc, cave_labels["write_protect"]))

    for idx, src_reg in enumerate((12, 13, 14, 15), start=1):
        label(f"wp_r{idx}")
        emit(movz_w(8, idx, 0))
        emit(orr_w_lsl(16, 31, src_reg, 0))
        emit(lambda pc, L: b_imm(pc, L["wp_common"]))

    label("wp_r5")
    emit(movz_w(8, 5, 0))
    emit(orr_w_lsl(16, 31, 31, 0))
    emit(lambda pc, L: b_imm(pc, L["wp_common"]))

    labels: dict[str, int] = {}
    pc = base_rva
    for kind, val in items:
        if kind == "L":
            assert val not in labels
            labels[str(val)] = pc
        else:
            pc += 4

    words: list[int] = []
    pc = base_rva
    for kind, val in items:
        if kind == "I":
            w = val(pc, labels) if callable(val) else int(val)
            words.append(w & 0xFFFFFFFF)
            pc += 4
    return words, labels


def assemble_v37j_probes(
    base_rva: int, uic_sync_rva: int, *, hook_post_is_add: bool = False
) -> tuple[list[int], dict[str, int]]:
    """Zero-race link/MMIO/counter telemetry probes placed in fothk for v37j/v37k."""
    items: list[tuple[str, object]] = []

    def label(name: str) -> None:
        items.append(("L", name))

    def emit(word_or_fn: object) -> None:
        items.append(("I", word_or_fn))

    def emit_inc_counter(off_in_data: int, tmp_page: int, tmp_val: int) -> None:
        emit(lambda pc, L: adrp(tmp_page, pc, DATA_PAGE_RVA))
        emit(ldr_w_uimm(tmp_val, tmp_page, off_in_data))
        emit(add_w_imm(tmp_val, tmp_val, 1))
        emit(str_w_uimm(tmp_val, tmp_page, off_in_data))

    # 1) UfsInitialize entry counter (replaces 0x7100: mov x19, x0; w8 is live!)
    label("cnt_init")
    emit(0xAA0003F3)  # mov x19, x0
    emit_inc_counter(V37J_OFF_INIT_CNT, 9, 10)
    emit(RET_INS)

    # 2) COND_LINKUP retry counter (replaces 0xE37C: b 0x2C80)
    label("cnt_linkup_retry")
    emit_inc_counter(V37J_OFF_LINKUP_RETRY_CNT, 9, 10)
    emit(lambda pc, L: b_imm(pc, uic_sync_rva))

    # 3) HwResetBus counter (replaces 0x6D20: mov x19, x0)
    label("cnt_resetbus")
    emit(0xAA0003F3)  # mov x19, x0
    emit_inc_counter(V37J_OFF_RESETBUS_CNT, 9, 10)
    emit(RET_INS)

    # 4) 0xD3C0 low-speed/recovery init path counter (replaces 0xD3F4: mov x20, x0)
    label("cnt_d3c0")
    emit(0xAA0003F4)  # mov x20, x0
    emit_inc_counter(V37J_OFF_D3C0_CNT, 10, 11)
    emit(RET_INS)

    # 5) HwAdapterControl control-code bitmask (replaces 0x1058: mov w26, w1)
    label("rec_adapter_ctrl")
    emit(0x2A0103FA)  # mov w26, w1
    emit(lambda pc, L: adrp(9, pc, DATA_PAGE_RVA))
    emit(ldr_w_uimm(10, 9, V37J_OFF_ADAPTER_CTRL_MASK))
    emit(movz_w(11, 1, 0))
    emit(lslv_w(11, 11, 26))
    emit(orr_w_lsl(10, 10, 11, 0))
    emit(str_w_uimm(10, 9, V37J_OFF_ADAPTER_CTRL_MASK))
    emit(RET_INS)

    # 6) UfsInitialize post-init probe (replaces 0x74E4: blr x8, BEFORE IE is enabled at 0x74F8)
    # v37j replaces 0x74E4 (blr x8); v37k leaves 0x74E4 untouched for DVRT and replaces 0x74E8 (add x8, x19, #0xda8).
    label("init_probe")
    emit(stp_x_pre(29, 30, 31, -48))
    emit(stp_x_off(23, 24, 31, 16))
    emit(stp_x_off(25, 26, 31, 32))
    if not hook_post_is_add:
        emit(blr_reg(8))  # execute original StorPortWriteRegisterUlong(x19, x22+0x20, -1)

    emit(lambda pc, L: adrp(23, pc, DATA_PAGE_RVA))
    emit(movz_w(9, V37J_MAGIC & 0xFFFF, 0))
    emit(movk_w(9, (V37J_MAGIC >> 16) & 0xFFFF, 16))
    emit(str_w_uimm(9, 23, V37J_OFF_MAGIC))
    emit(str_w_uimm(20, 23, V37J_OFF_INIT_W20))

    # Snapshot UFS HCI MMIO registers (x22) and HBA FeatureFlags ([x19, #0xE24])
    for mmio_off, dst_off in (
        (0x30, V37J_OFF_MMIO_HCS),
        (0x34, V37J_OFF_MMIO_HCE),
        (0x18, V37J_OFF_MMIO_AHIT),
        (0xFC, V37J_OFF_MMIO_HCLKDIV),
        (0x4C, V37J_OFF_MMIO_UTRIACR),
        (0x38, V37J_OFF_MMIO_UECPA),
        (0x3C, V37J_OFF_MMIO_UECDL),
        (0x00, V37J_OFF_MMIO_CAP),
    ):
        emit(ldr_w_uimm(9, 22, mmio_off))
        emit(str_w_uimm(9, 23, dst_off))
    emit(ldr_w_uimm(9, 19, 0xE24))
    emit(str_w_uimm(9, 23, V37J_OFF_HBA_FF))

    # Only issue DME_GET if HCE.bit0 == 1 and HCS.UCRDY (bit3) == 1
    emit(movz_w(24, 0, 0))  # dme_fail_mask
    emit(ldr_w_uimm(9, 23, V37J_OFF_MMIO_HCE))
    emit(lambda pc, L: tbz_w(9, 0, pc, L["probe_skip_dme"]))
    emit(ldr_w_uimm(9, 23, V37J_OFF_MMIO_HCS))
    emit(lambda pc, L: tbz_w(9, 3, pc, L["probe_skip_dme"]))

    dme_attrs = (
        (0x1571, V37J_OFF_PA_PWRMODE, 0),
        (0x1568, V37J_OFF_PA_TXGEAR, 1),
        (0x1583, V37J_OFF_PA_RXGEAR, 2),
        (0x1560, V37J_OFF_PA_TXLANES, 3),
        (0x1580, V37J_OFF_PA_RXLANES, 4),
        (0x156A, V37J_OFF_PA_HSSERIES, 5),
    )
    for attr_id, dst_off, bit_idx in dme_attrs:
        emit(mov_x(0, 19))
        emit(movz_w(1, attr_id, 0))
        emit(movz_w(2, 0, 0))
        emit(add_x_imm(3, 23, dst_off))
        emit(lambda pc, L: bl(pc, DME_GET_SYM))
        emit(lambda pc, L, b=bit_idx: cbz_w(0, pc, L[f"dme_ok_{b}"]))
        emit(movz_w(9, 1 << bit_idx, 0))
        emit(orr_w_lsl(24, 24, 9, 0))
        label(f"dme_ok_{bit_idx}")
    emit(lambda pc, L: b_imm(pc, L["probe_finish"]))

    label("probe_skip_dme")
    emit(movz_w(24, 0x00FF, 0))

    label("probe_finish")
    emit(str_w_uimm(24, 23, V37J_OFF_DME_FAIL_MASK))
    emit(ldr_w_uimm(9, 23, V37J_OFF_PROBE_DONE_CNT))
    emit(add_w_imm(9, 9, 1))
    emit(str_w_uimm(9, 23, V37J_OFF_PROBE_DONE_CNT))
    emit(ldp_x_off(25, 26, 31, 32))
    emit(ldp_x_off(23, 24, 31, 16))
    emit(ldp_x_post(29, 30, 31, 48))
    if hook_post_is_add:
        emit(0x9136A268)  # displaced 0x74E8: add x8, x19, #0xda8
    emit(RET_INS)

    labels: dict[str, int] = {}
    pc = base_rva
    for kind, val in items:
        if kind == "L":
            assert val not in labels
            labels[str(val)] = pc
        else:
            pc += 4

    words: list[int] = []
    pc = base_rva
    for kind, val in items:
        if kind == "I":
            w = val(pc, labels) if callable(val) else int(val)
            words.append(w & 0xFFFFFFFF)
            pc += 4
    return words, labels


def build_driver(
    esp_start: int,
    win_end_excl: int,
    *,
    telemetry: bool = True,
    dst_sys: Path = DST_SYS,
    variant: str = "v37f",
) -> None:
    assert 0 < esp_start < win_end_excl < (1 << 32)
    orig_bytes = ORIG_SYS.read_bytes()
    data = bytearray(orig_bytes)

    WRITE_HCE0 = 0x5D90
    BRANCH = 0x5DC4
    BRANCH_FALL = 0x5DC8
    TARGET = 0x5DE0
    HCE_ALREADY1_TARGET = 0x5E44
    TINY = 0xE368
    COND_LINKUP = 0xE370
    UIC_SYNC = 0x2C80
    CAVE = 0xD3C0
    DOORBELL_SYM = 0x4AB0
    LINKUP_CALL = 0x71A8
    DMA64_PCI = 0x5B0C
    ACPI_MMIO_TBZ = 0xCBB8
    SKIP_SPEED = 0x72E4
    SPEED_AFTER = 0x7320

    EPRESET_CALL = 0x6DC0
    DISABLE_HCE0 = 0x76B8
    DISABLE_RET = 0x76F8
    ABORT_CALL = 0x415C

    TUR_FLAGS = 0x88B4
    TUR_PRDTL = 0x88EC
    TUR_DD = 0x88F0
    TUR_DOORBELL = 0x8944

    DIAG_PRDTL = 0x862C
    DIAG_DD = 0x8630
    DIAG_FLAGS = 0x864C
    DIAG_DOORBELL = 0x8694

    PRDT1_LDR = 0x2F60
    PRDT1_STR = 0x2F80
    PRDT2_LDR = 0x3718
    PRDT2_STR = 0x3734

    FF_DUMP_LDR = 0x5A00
    FF_DUMP_STR = 0x5A08
    FF_CBNZ = 0x68FC
    FF_LDR = 0x6900
    FF_STR = 0x6904

    QREQ_ADD = 0x8FA8
    QREQ_AND = 0x8FAC
    QRSP_ADD = 0x9098
    QRSP_AND = 0x909C
    QRSP_REV = 0x90A0
    QRSP_UXT = 0x90A4

    CMD_TIMEOUT_MOV = 0x6BC8
    IOCTL_FWUPDATE_BEQ = 0xAB70
    IOCTL_SETBOOTLUN_BEQ = 0xAB94
    BUILDIO_HOOK = 0x4364
    BUILDIO_PASS = 0x436C
    BUILDIO_COMPLETE = 0x43BC
    FW_CAVE = 0xD3D0
    is_fothk_fw = variant in ("v37i", "v37j", "v37k")
    is_probe_variant = variant in ("v37j", "v37k")
    doorbell_cave = V37I_DOORBELL_CAVE if is_fothk_fw else CAVE

    UFS_INIT_CNT_HOOK = 0x7100
    UFS_INIT_PROBE_HOOK = 0x74E8 if variant == "v37k" else 0x74E4
    WRITE_HCE0_SKIP_AT = 0x5D7C
    WRITE_HCE0_SKIP_TO = 0x5D94
    DISABLE_HCE0_SKIP_AT = 0x76A4
    HW_RESETBUS_CNT_HOOK = 0x6D20
    D3C0_CNT_HOOK = 0xD3F4
    HW_ADAPTERCTRL_HOOK = 0x1058

    # Verify original instruction bytes before patching
    assert data[off(WRITE_HCE0):off(WRITE_HCE0) + 4] == bytes.fromhex("00013fd6")
    assert data[off(BRANCH):off(BRANCH) + 4] == bytes.fromhex("f3000036")
    assert data[off(BRANCH_FALL):off(BRANCH_FALL) + 4] == bytes.fromhex("18070011")
    assert data[off(LINKUP_CALL):off(LINKUP_CALL) + 4] == bytes.fromhex("b6eeff97")
    assert data[off(DMA64_PCI):off(DMA64_PCI) + 4] == bytes.fromhex("88420239")
    assert data[off(ACPI_MMIO_TBZ):off(ACPI_MMIO_TBZ) + 4] == bytes.fromhex("e800f036")
    assert data[off(SKIP_SPEED):off(SKIP_SPEED) + 4] == bytes.fromhex("e8010034")
    assert data[off(EPRESET_CALL):off(EPRESET_CALL) + 4] == bytes.fromhex("b0efff97")
    assert data[off(DISABLE_HCE0):off(DISABLE_HCE0) + 4] == bytes.fromhex("00013fd6")
    assert data[off(ABORT_CALL):off(ABORT_CALL) + 4] == bytes.fromhex("83140094")
    assert data[off(CMD_TIMEOUT_MOV):off(CMD_TIMEOUT_MOV) + 4] == struct.pack("<I", 0x5284E208)
    assert data[off(IOCTL_FWUPDATE_BEQ):off(IOCTL_FWUPDATE_BEQ) + 4] == struct.pack("<I", 0x540003C0)
    assert data[off(IOCTL_SETBOOTLUN_BEQ):off(IOCTL_SETBOOTLUN_BEQ) + 4] == struct.pack("<I", 0x540000A0)
    assert data[off(BUILDIO_HOOK):off(BUILDIO_HOOK) + 8] == struct.pack("<II", 0x39412269, 0x52800015)

    # Patches 1..10 (UFS 4.0 HS-G5 link preservation, UPIU/PRDT fixes, 32-bit DMA, IOCTL block)
    if variant == "v37k":
        assert struct.unpack_from("<I", orig_bytes, off(WRITE_HCE0_SKIP_AT))[0] == 0xB00000A8
        data[off(WRITE_HCE0_SKIP_AT):off(WRITE_HCE0_SKIP_AT) + 4] = struct.pack(
            "<I", b_imm(WRITE_HCE0_SKIP_AT, WRITE_HCE0_SKIP_TO)
        )
    else:
        data[off(WRITE_HCE0):off(WRITE_HCE0) + 4] = struct.pack("<I", 0xD503201F)
    # v37e: If HCE bit 0 is already 1, jump directly to 0x5E44 without writing HCE (+0x34) at 0x5E04;
    # only if HCE bit 0 is 0, branch via 0x5DC8 -> 0x5DE0 to write HCE=1.
    data[off(BRANCH):off(BRANCH) + 4] = struct.pack("<I", tbnz_w(19, 0, BRANCH, HCE_ALREADY1_TARGET))
    data[off(BRANCH_FALL):off(BRANCH_FALL) + 4] = struct.pack("<I", b_imm(BRANCH_FALL, TARGET))
    data[off(EPRESET_CALL):off(EPRESET_CALL) + 4] = struct.pack("<I", 0x52800000)
    if variant == "v37k":
        assert struct.unpack_from("<I", orig_bytes, off(DISABLE_HCE0_SKIP_AT))[0] == 0xF0000088
        data[off(DISABLE_HCE0_SKIP_AT):off(DISABLE_HCE0_SKIP_AT) + 4] = struct.pack(
            "<I", b_imm(DISABLE_HCE0_SKIP_AT, DISABLE_RET)
        )
    else:
        data[off(DISABLE_HCE0):off(DISABLE_HCE0) + 4] = struct.pack("<I", b_imm(DISABLE_HCE0, DISABLE_RET))
    data[off(ABORT_CALL):off(ABORT_CALL) + 4] = struct.pack("<I", 0x52800000)

    data[off(TINY):off(TINY) + 8] = struct.pack("<II", 0x52800000, 0xD65F03C0)
    # v37e conditional DME_LINKSTARTUP (0x16): on attempt 0 (w21==0), skip 0x16 so an already-UP link
    # (HCS & 1 == 1) is never disturbed; on retry attempts 1..4 (only reached if HCS & 1 == 0), tail-call 0x2C80.
    data[off(COND_LINKUP):off(COND_LINKUP) + 16] = struct.pack(
        "<IIII",
        cbnz_w(21, COND_LINKUP, COND_LINKUP + 12),
        0x52800000,  # mov w0, #0
        0xD65F03C0,  # ret
        b_imm(COND_LINKUP + 12, UIC_SYNC),
    )
    data[off(LINKUP_CALL):off(LINKUP_CALL) + 4] = struct.pack("<I", bl(LINKUP_CALL, COND_LINKUP))

    data[off(FF_DUMP_LDR):off(FF_DUMP_LDR) + 4] = struct.pack("<I", 0x528001C8)
    data[off(FF_CBNZ):off(FF_CBNZ) + 4] = struct.pack("<I", 0x528001C8)
    data[off(FF_LDR):off(FF_LDR) + 4] = struct.pack("<I", 0xD503201F)
    data[off(ACPI_MMIO_TBZ):off(ACPI_MMIO_TBZ) + 4] = struct.pack("<I", 0xD503201F)

    data[off(SKIP_SPEED):off(SKIP_SPEED) + 4] = struct.pack("<I", b_imm(SKIP_SPEED, SPEED_AFTER))

    if is_fothk_fw:
        doorbell_off = off_fothk(doorbell_cave)
        assert data[doorbell_off:doorbell_off + 8] == b"\x00" * 8
        data[doorbell_off:doorbell_off + 8] = struct.pack(
            "<II", 0x52800023, b_imm(doorbell_cave + 4, DOORBELL_SYM)
        )
    else:
        data[off(CAVE):off(CAVE) + 8] = struct.pack("<II", 0x52800023, b_imm(CAVE + 4, DOORBELL_SYM))
    data[off(TUR_FLAGS):off(TUR_FLAGS) + 4] = bytes.fromhex("3b008052")
    data[off(TUR_PRDTL):off(TUR_PRDTL) + 4] = bytes.fromhex("03008052")
    data[off(TUR_DD):off(TUR_DD) + 4] = bytes.fromhex("02008052")
    data[off(TUR_DOORBELL):off(TUR_DOORBELL) + 4] = struct.pack("<I", bl(TUR_DOORBELL, doorbell_cave))

    data[off(DIAG_PRDTL):off(DIAG_PRDTL) + 4] = bytes.fromhex("03008052")
    data[off(DIAG_DD):off(DIAG_DD) + 4] = bytes.fromhex("02008052")
    data[off(DIAG_FLAGS):off(DIAG_FLAGS) + 4] = struct.pack("<I", 0x52800028)
    data[off(DIAG_DOORBELL):off(DIAG_DOORBELL) + 4] = struct.pack("<I", bl(DIAG_DOORBELL, doorbell_cave))

    data[off(PRDT1_LDR):off(PRDT1_LDR) + 4] = struct.pack("<I", 0x52800009)
    data[off(PRDT1_STR):off(PRDT1_STR) + 4] = struct.pack("<I", 0x2901243F)
    data[off(PRDT2_LDR):off(PRDT2_LDR) + 4] = struct.pack("<I", 0x5280000A)
    data[off(PRDT2_STR):off(PRDT2_STR) + 4] = struct.pack("<I", 0x2901299F)

    data[off(QREQ_ADD):off(QREQ_ADD) + 4] = struct.pack("<I", 0x13071F4A)
    data[off(QREQ_AND):off(QREQ_AND) + 4] = struct.pack("<I", 0x0A0A0328)
    data[off(QRSP_ADD):off(QRSP_ADD) + 4] = struct.pack("<I", 0x5AC00508)
    data[off(QRSP_AND):off(QRSP_AND) + 4] = struct.pack("<I", 0x53003D08)
    data[off(QRSP_REV):off(QRSP_REV) + 4] = struct.pack("<I", 0x6B19011F)
    data[off(QRSP_UXT):off(QRSP_UXT) + 4] = struct.pack("<I", 0x1A999102)

    data[off(DMA64_PCI):off(DMA64_PCI) + 4] = bytes.fromhex("9f420239")
    data[off(CMD_TIMEOUT_MOV):off(CMD_TIMEOUT_MOV) + 4] = struct.pack("<I", 0x52807D08)
    data[off(IOCTL_FWUPDATE_BEQ):off(IOCTL_FWUPDATE_BEQ) + 4] = struct.pack("<I", 0xD503201F)
    data[off(IOCTL_SETBOOTLUN_BEQ):off(IOCTL_SETBOOTLUN_BEQ) + 4] = struct.pack("<I", 0xD503201F)

    # Patch 11: dijun-bound v37d LUN 2 isolation + Real-DMA REPORT LUNS + LBA write firewall [esp_start, win_end_excl)
    if is_fothk_fw:
        assert data[off(0xD3C0):off(0xD608)] == orig_bytes[off(0xD3C0):off(0xD608)]
        _, cave_labels = assemble_fw_cave(
            V37I_FW_CAVE, BUILDIO_PASS, BUILDIO_COMPLETE, esp_start, win_end_excl,
            telemetry=False,
            wp_target_rvas=[V37I_FW_CAVE] * 4,
            wp_self_target_rva=V37I_FW_CAVE,
            bounds_from_rodata=True,
            wok_target_rva=V37I_FW_CAVE,
            return_labels=True,
        )
        stub_words, stub_labels = assemble_v37i_stubs(V37I_STUB_RVA, cave_labels)
        fw_words = assemble_fw_cave(
            V37I_FW_CAVE, BUILDIO_PASS, BUILDIO_COMPLETE, esp_start, win_end_excl,
            telemetry=False,
            wp_target_rvas=[
                stub_labels["wp_r1"], stub_labels["wp_r2"],
                stub_labels["wp_r3"], stub_labels["wp_r4"],
            ],
            wp_self_target_rva=stub_labels["wp_r5"],
            bounds_from_rodata=True,
            wok_target_rva=stub_labels["wok"],
        )
        fw_blob = struct.pack(f"<{len(fw_words)}I", *fw_words)
        stub_blob = struct.pack(f"<{len(stub_words)}I", *stub_words)
        assert V37I_FW_CAVE + len(fw_blob) <= V37I_DOORBELL_CAVE
        assert V37I_DOORBELL_CAVE + 8 <= V37I_STUB_RVA
        stub_end_limit = V37J_PROBE_RVA if is_probe_variant else (FOTHK_RVA + 0x1000)
        assert V37I_STUB_RVA + len(stub_blob) <= stub_end_limit
        fw_off = off_fothk(V37I_FW_CAVE)
        stub_off = off_fothk(V37I_STUB_RVA)
        assert orig_bytes[fw_off:fw_off + len(fw_blob)] == b"\x00" * len(fw_blob)
        assert orig_bytes[stub_off:stub_off + len(stub_blob)] == b"\x00" * len(stub_blob)
        assert orig_bytes[off_fothk(V37I_DOORBELL_CAVE):off_fothk(V37I_DOORBELL_CAVE) + 8] == b"\x00" * 8
        data[fw_off:fw_off + len(fw_blob)] = fw_blob
        data[stub_off:stub_off + len(stub_blob)] = stub_blob
        data[off(BUILDIO_HOOK):off(BUILDIO_HOOK) + 8] = struct.pack(
            "<II", b_imm(BUILDIO_HOOK, V37I_FW_CAVE), 0xD503201F
        )
        illegal_rva = cave_labels["illegal_req"]
        assert data[off_fothk(illegal_rva):off_fothk(illegal_rva) + 4] == struct.pack("<I", 0x528000AE)
        data[off_fothk(illegal_rva):off_fothk(illegal_rva) + 4] = struct.pack(
            "<I", b_imm(illegal_rva, stub_labels["illegal"])
        )
        wok_branch_rva = cave_labels["no_device"] - 4
        assert struct.unpack_from("<I", data, off_fothk(wok_branch_rva))[0] == b_imm(
            wok_branch_rva, stub_labels["wok"]
        )

        if is_probe_variant:
            assert struct.unpack_from("<I", orig_bytes, off(UFS_INIT_CNT_HOOK))[0] == 0xAA0003F3
            expected_probe_orig = 0x9136A268 if variant == "v37k" else 0xD63F0100
            assert struct.unpack_from("<I", orig_bytes, off(UFS_INIT_PROBE_HOOK))[0] == expected_probe_orig
            assert struct.unpack_from("<I", orig_bytes, off(HW_RESETBUS_CNT_HOOK))[0] == 0xAA0003F3
            assert struct.unpack_from("<I", orig_bytes, off(D3C0_CNT_HOOK))[0] == 0xAA0003F4
            assert struct.unpack_from("<I", orig_bytes, off(HW_ADAPTERCTRL_HOOK))[0] == 0x2A0103FA
            probe_words, probe_labels = assemble_v37j_probes(
                V37J_PROBE_RVA, UIC_SYNC, hook_post_is_add=(variant == "v37k")
            )
            probe_blob = struct.pack(f"<{len(probe_words)}I", *probe_words)
            assert V37J_PROBE_RVA + len(probe_blob) <= FOTHK_RVA + 0x1000
            probe_off = off_fothk(V37J_PROBE_RVA)
            assert orig_bytes[probe_off:probe_off + len(probe_blob)] == b"\x00" * len(probe_blob)
            data[probe_off:probe_off + len(probe_blob)] = probe_blob
            data[off(UFS_INIT_CNT_HOOK):off(UFS_INIT_CNT_HOOK) + 4] = struct.pack(
                "<I", bl(UFS_INIT_CNT_HOOK, probe_labels["cnt_init"])
            )
            data[off(UFS_INIT_PROBE_HOOK):off(UFS_INIT_PROBE_HOOK) + 4] = struct.pack(
                "<I", bl(UFS_INIT_PROBE_HOOK, probe_labels["init_probe"])
            )
            data[off(COND_LINKUP + 12):off(COND_LINKUP + 16)] = struct.pack(
                "<I", b_imm(COND_LINKUP + 12, probe_labels["cnt_linkup_retry"])
            )
            data[off(HW_RESETBUS_CNT_HOOK):off(HW_RESETBUS_CNT_HOOK) + 4] = struct.pack(
                "<I", bl(HW_RESETBUS_CNT_HOOK, probe_labels["cnt_resetbus"])
            )
            data[off(D3C0_CNT_HOOK):off(D3C0_CNT_HOOK) + 4] = struct.pack(
                "<I", bl(D3C0_CNT_HOOK, probe_labels["cnt_d3c0"])
            )
            data[off(HW_ADAPTERCTRL_HOOK):off(HW_ADAPTERCTRL_HOOK) + 4] = struct.pack(
                "<I", bl(HW_ADAPTERCTRL_HOOK, probe_labels["rec_adapter_ctrl"])
            )

        pe_off_sec = struct.unpack_from("<I", data, 0x3C)[0]
        n_sec = struct.unpack_from("<H", data, pe_off_sec + 6)[0]
        opt_sz = struct.unpack_from("<H", data, pe_off_sec + 20)[0]
        sec_base = pe_off_sec + 24 + opt_sz
        rdata_checked = False
        for i in range(n_sec):
            sh = sec_base + i * 40
            if data[sh:sh + 6] == b".rdata":
                vsz, vaddr, rawsz, rawptr = struct.unpack_from("<IIII", data, sh + 8)
                assert vaddr == 0x16000 and vsz == 0x11B8 and rawptr == 0x15200 and rawsz == 0x1200
                bounds_off = rawptr + (FRAME_BOUNDS_RVA - vaddr)
                assert bounds_off + 32 <= rawptr + rawsz
                assert data[bounds_off:bounds_off + 32] == b"\x00" * 32
                struct.pack_into(
                    "<8I", data, bounds_off,
                    esp_start, esp_start, esp_start,
                    win_end_excl, win_end_excl, win_end_excl,
                    FRAME_BOUNDS_MAGIC, FRAME_BOUNDS_MAGIC,
                )
                assert FRAME_BOUNDS_RVA + 32 <= vaddr + FRAME_BOUNDS_VSZ
                struct.pack_into("<I", data, sh + 8, FRAME_BOUNDS_VSZ)
                rdata_checked = True
                break
        assert rdata_checked
    elif variant == "v37h":
        _, cave_labels = assemble_fw_cave(
            FW_CAVE, BUILDIO_PASS, BUILDIO_COMPLETE, esp_start, win_end_excl,
            telemetry=False,
            wp_target_rvas=[0x15000] * 4,
            wok_target_rva=0x15000,
            return_labels=True,
        )
        stub_words, stub_labels = assemble_v37h_stubs(V37H_STUB_RVA, cave_labels)
        fw_words = assemble_fw_cave(
            FW_CAVE, BUILDIO_PASS, BUILDIO_COMPLETE, esp_start, win_end_excl,
            telemetry=False,
            wp_target_rvas=[
                stub_labels["wp_r1"], stub_labels["wp_r2"],
                stub_labels["wp_r3"], stub_labels["wp_r4"],
            ],
            wok_target_rva=stub_labels["wok"],
        )
        assert FW_CAVE + 4 * len(fw_words) <= 0xD608
        data[off(BUILDIO_HOOK):off(BUILDIO_HOOK) + 8] = struct.pack("<II", b_imm(BUILDIO_HOOK, FW_CAVE), 0xD503201F)
        fw_blob = struct.pack(f"<{len(fw_words)}I", *fw_words)
        data[off(FW_CAVE):off(FW_CAVE) + len(fw_blob)] = fw_blob
        illegal_rva = cave_labels["illegal_req"]
        assert data[off(illegal_rva):off(illegal_rva) + 4] == struct.pack("<I", 0x528000AE)
        data[off(illegal_rva):off(illegal_rva) + 4] = struct.pack("<I", b_imm(illegal_rva, stub_labels["illegal"]))
        assert data[off(0xD5A0):off(0xD5A0) + 4] == struct.pack("<I", 0x528000EE)
        wok_branch_rva = cave_labels["no_device"] - 4
        assert struct.unpack_from("<I", data, off(wok_branch_rva))[0] == b_imm(wok_branch_rva, stub_labels["wok"])
        stub_blob = struct.pack(f"<{len(stub_words)}I", *stub_words)
        assert V37H_STUB_RVA + len(stub_blob) <= FOTHK_RVA + 0x1000
        stub_off = off_fothk(V37H_STUB_RVA)
        assert data[stub_off:stub_off + len(stub_blob)] == b"\x00" * len(stub_blob)
        data[stub_off:stub_off + len(stub_blob)] = stub_blob
    else:
        fw_words = assemble_fw_cave(
            FW_CAVE, BUILDIO_PASS, BUILDIO_COMPLETE, esp_start, win_end_excl, telemetry=telemetry
        )
        cave_limit = 0xD930 if telemetry else 0xD608
        assert FW_CAVE + 4 * len(fw_words) <= cave_limit

        data[off(BUILDIO_HOOK):off(BUILDIO_HOOK) + 8] = struct.pack("<II", b_imm(BUILDIO_HOOK, FW_CAVE), 0xD503201F)
        fw_blob = struct.pack(f"<{len(fw_words)}I", *fw_words)
        data[off(FW_CAVE):off(FW_CAVE) + len(fw_blob)] = fw_blob

        if variant == "v37g":
            assert data[off(0xD580):off(0xD580) + 4] == struct.pack("<I", b_imm(0xD580, 0xD600))
            assert data[off(0xD594):off(0xD594) + 4] == struct.pack("<I", 0x528000AE)
            assert data[off(0xD5A0):off(0xD5A0) + 4] == struct.pack("<I", 0x528000EE)
            stub_words, stub_labels = assemble_v37g_stubs(V37G_STUB_RVA)
            stub_blob = struct.pack(f"<{len(stub_words)}I", *stub_words)
            assert V37G_STUB_RVA + len(stub_blob) <= FOTHK_RVA + 0x1000
            stub_off = off_fothk(V37G_STUB_RVA)
            assert data[stub_off:stub_off + len(stub_blob)] == b"\x00" * len(stub_blob)
            data[off(0xD580):off(0xD580) + 4] = struct.pack("<I", b_imm(0xD580, stub_labels["wok"]))
            data[off(0xD594):off(0xD594) + 4] = struct.pack("<I", b_imm(0xD594, stub_labels["illegal"]))
            data[off(0xD5A0):off(0xD5A0) + 4] = struct.pack("<I", b_imm(0xD5A0, stub_labels["wp"]))
            data[stub_off:stub_off + len(stub_blob)] = stub_blob

    pe_off_sec = struct.unpack_from("<I", data, 0x3C)[0]
    n_sec = struct.unpack_from("<H", data, pe_off_sec + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe_off_sec + 20)[0]
    sec_base = pe_off_sec + 24 + opt_sz
    data_sec_checked = False
    for i in range(n_sec):
        sh = sec_base + i * 40
        if data[sh:sh + 5] == b".data":
            vsz, vaddr = struct.unpack_from("<II", data, sh + 8)
            assert vaddr == DATA_PAGE_RVA and vsz == 0x2A8
            if telemetry:
                struct.pack_into("<I", data, sh + 8, 0x340)
            elif variant in ("v37g", "v37h", "v37i"):
                struct.pack_into("<I", data, sh + 8, V37G_DATA_VSZ)
            elif is_probe_variant:
                struct.pack_into("<I", data, sh + 8, V37J_DATA_VSZ)
            data_sec_checked = True
            break
    assert data_sec_checked

    # Strip old Authenticode & recompute PE CheckSum
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    opt_off = pe_off + 24
    assert struct.unpack_from("<H", data, opt_off)[0] == 0x20B
    sec_dir_off = opt_off + 112 + 4 * 8
    cert_va, _ = struct.unpack_from("<II", data, sec_dir_off)
    if cert_va and cert_va < len(data):
        del data[cert_va:]
    struct.pack_into("<II", data, sec_dir_off, 0, 0)

    csum_off = opt_off + 64
    struct.pack_into("<I", data, csum_off, 0)
    s = 0
    buf = bytes(data) + (b"\x00" if len(data) % 2 else b"")
    for i in range(0, len(buf), 2):
        s += struct.unpack_from("<H", buf, i)[0]
        s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    struct.pack_into("<I", data, csum_off, s + len(data))

    dst_sys.write_bytes(data)
    ps_sign = (
        "$store = New-Object System.Security.Cryptography.X509Certificates.X509Store('My','CurrentUser'); "
        "$store.Open('ReadOnly'); "
        "$cert = $store.Certificates.Find('FindByThumbprint','<YOUR_TESTSIGN_CERT_THUMBPRINT>',$false) | Select-Object -First 1; "
        "$store.Close(); "
        "if (-not $cert) { throw 'Missing O1TestSign cert' }; "
        f"$res = Set-AuthenticodeSignature -FilePath '{dst_sys}' -Certificate $cert -HashAlgorithm SHA256; "
        "if ($res.SignerCertificate.Thumbprint -ne '<YOUR_TESTSIGN_CERT_THUMBPRINT>') { throw 'Sign failed' }"
    )
    import os as _os
    env = {k: v for k, v in _os.environ.items() if k.upper() != "PSMODULEPATH"}
    subprocess.check_call(["powershell", "-NoProfile", "-Command", ps_sign], env=env)


# ─── Minimal exact AArch64 instruction-level simulator for UfsBuildIo firewall ─
class Arm64Sim:
    def __init__(self, pe_bytes: bytes):
        self.pe = pe_bytes
        pe_off = struct.unpack_from("<I", pe_bytes, 0x3C)[0]
        n_sec = struct.unpack_from("<H", pe_bytes, pe_off + 6)[0]
        opt_sz = struct.unpack_from("<H", pe_bytes, pe_off + 20)[0]
        sec_base = pe_off + 24 + opt_sz
        self.sections = []
        for i in range(n_sec):
            sh = sec_base + i * 40
            vsz, vaddr, rawsz, rawptr = struct.unpack_from("<IIII", pe_bytes, sh + 8)
            self.sections.append((vaddr, vsz, rawptr, rawsz))
        self.regs = [0] * 32  # 0..30, 31=XZR
        self.n = self.z = self.c = self.v = 0
        self.mem = bytearray(0x4000)  # virtual RAM @ 0x20000000
        self.MEM_BASE = 0x20000000
        self.data_page = bytearray(0x1000)  # simulated .data page @ RVA 0x18000
        self.rodata = bytearray(0x40)
        for vaddr, vsz, rawptr, rawsz in self.sections:
            if vaddr <= FRAME_BOUNDS_RVA and FRAME_BOUNDS_RVA + len(self.rodata) <= vaddr + max(vsz, rawsz):
                off_in_sec = FRAME_BOUNDS_RVA - vaddr
                if off_in_sec + len(self.rodata) <= rawsz:
                    self.rodata[:] = pe_bytes[rawptr + off_in_sec:rawptr + off_in_sec + len(self.rodata)]
                break
        self.dc_cvac_addrs: list[int] = []
        self.dsb_after_dc: bool = False

    def fetch_word(self, rva: int) -> int:
        for vaddr, vsz, rawptr, rawsz in self.sections:
            if vaddr <= rva < vaddr + max(vsz, rawsz):
                off_in_sec = rva - vaddr
                if off_in_sec + 4 <= rawsz:
                    return struct.unpack_from("<I", self.pe, rawptr + off_in_sec)[0]
                return 0
        raise AssertionError(f"RVA {rva:#x} not mapped")

    def r(self, idx: int, is64: bool = True) -> int:
        if idx == 31:
            return 0
        val = self.regs[idx]
        return val & (0xFFFFFFFFFFFFFFFF if is64 else 0xFFFFFFFF)

    def w(self, idx: int, val: int, is64: bool = True) -> None:
        if idx == 31:
            return
        mask = 0xFFFFFFFFFFFFFFFF if is64 else 0xFFFFFFFF
        self.regs[idx] = val & mask

    def m_read(self, addr: int, size: int) -> int:
        if DATA_PAGE_RVA <= addr and addr + size <= DATA_PAGE_RVA + len(self.data_page):
            o = addr - DATA_PAGE_RVA
            return int.from_bytes(self.data_page[o:o + size], "little")
        if FRAME_BOUNDS_RVA <= addr and addr + size <= FRAME_BOUNDS_RVA + len(self.rodata):
            o = addr - FRAME_BOUNDS_RVA
            return int.from_bytes(self.rodata[o:o + size], "little")
        o = addr - self.MEM_BASE
        assert 0 <= o and o + size <= len(self.mem), f"OOB read @ {addr:#x}"
        return int.from_bytes(self.mem[o:o + size], "little")

    def m_write(self, addr: int, size: int, val: int) -> None:
        if DATA_PAGE_RVA <= addr and addr + size <= DATA_PAGE_RVA + len(self.data_page):
            o = addr - DATA_PAGE_RVA
            self.data_page[o:o + size] = (val & ((1 << (size * 8)) - 1)).to_bytes(size, "little")
            return
        o = addr - self.MEM_BASE
        assert 0 <= o and o + size <= len(self.mem), f"OOB write @ {addr:#x}"
        self.mem[o:o + size] = (val & ((1 << (size * 8)) - 1)).to_bytes(size, "little")

    def set_nzcv_sub(self, a: int, b: int, is64: bool) -> int:
        bits = 64 if is64 else 32
        mask = (1 << bits) - 1
        a &= mask
        b &= mask
        res_full = a + (~b & mask) + 1
        res = res_full & mask
        self.n = (res >> (bits - 1)) & 1
        self.z = 1 if res == 0 else 0
        self.c = 1 if res_full > mask else 0  # AArch64: C=1 when no borrow (a >= b unsigned)
        sa = a >> (bits - 1)
        sb = b >> (bits - 1)
        sr = self.n
        self.v = 1 if (sa != sb and sr != sa) else 0
        return res

    def cond_ok(self, cond: int) -> bool:
        c_base = cond >> 1
        if c_base == 0:
            ok = self.z == 1       # EQ / NE
        elif c_base == 1:
            ok = self.c == 1       # CS(HS) / CC(LO)
        elif c_base == 4:
            ok = (self.c == 1 and self.z == 0)  # HI / LS
        elif c_base == 7:
            return True
        else:
            raise NotImplementedError(f"cond {cond:#x}")
        return (not ok) if (cond & 1) and c_base != 7 else ok

    @staticmethod
    def sxt(val: int, bits: int) -> int:
        if val & (1 << (bits - 1)):
            val -= 1 << bits
        return val

    @staticmethod
    def decode_bitmask(n_bit: int, imms: int, immr: int, is64: bool) -> int:
        bits = 64 if is64 else 32
        len_field = (n_bit << 6) | (~imms & 0x3F)
        highest = len_field.bit_length() - 1
        assert highest >= 1, f"Invalid bitmask N={n_bit} imms={imms:#x}"
        esize = 1 << highest
        levels = esize - 1
        s = imms & levels
        r = immr & levels
        assert s != levels, "Reserved all-ones bitmask"
        welem = (1 << (s + 1)) - 1
        rot = ((welem >> r) | ((welem << (esize - r)) & ((1 << esize) - 1))) if r else welem
        mask = 0
        for shift in range(0, bits, esize):
            mask |= rot << shift
        return mask & ((1 << bits) - 1)

    def run_firewall(self, srb_addr: int) -> str:
        self.dc_cvac_addrs = []
        self.dsb_after_dc = False
        self.w(19, srb_addr, True)
        pc = 0x4364
        for _ in range(2000):
            if pc == 0x436C:
                return "PASS"
            if pc == 0x43BC:
                # Execute strb w8, [x19, #3] at 0x43BC so SrbStatus is stored just like hardware!
                self.m_write(self.r(19) + 3, 1, self.r(8, False))
                return "COMPLETE"
            ins = self.fetch_word(pc)
            next_pc = pc + 4

            if ins == 0xD503201F:  # NOP
                pass
            elif ins == 0xD5033F9F:  # DSB SY
                if self.dc_cvac_addrs:
                    self.dsb_after_dc = True
            elif (ins & 0x9F000000) == 0x90000000:  # ADRP
                immlo = (ins >> 29) & 0x3
                immhi = (ins >> 5) & 0x7FFFF
                imm = self.sxt((immhi << 2) | immlo, 21)
                self.w(ins & 0x1F, ((pc & ~0xFFF) + (imm << 12)) & 0xFFFFFFFFFFFFFFFF, True)
            elif (ins & 0xFFFFFFE0) == 0xD50B7A20:  # DC CVAC, Xt
                self.dc_cvac_addrs.append(self.r(ins & 0x1F, True))
                self.dsb_after_dc = False
            elif (ins >> 26) == 0b000101:  # B imm26
                next_pc = pc + (self.sxt(ins & 0x3FFFFFF, 26) << 2)
            elif (ins & 0xFF000010) == 0x54000000:  # B.cond
                if self.cond_ok(ins & 0xF):
                    next_pc = pc + (self.sxt((ins >> 5) & 0x7FFFF, 19) << 2)
            elif (ins & 0x7E000000) == 0x34000000:  # CBZ / CBNZ
                is64 = (ins >> 31) & 1
                op_nz = (ins >> 24) & 1
                rt = ins & 0x1F
                val = self.r(rt, bool(is64))
                if (val != 0) if op_nz else (val == 0):
                    next_pc = pc + (self.sxt((ins >> 5) & 0x7FFFF, 19) << 2)
            elif (ins & 0x7E000000) == 0x36000000:  # TBZ / TBNZ
                op_nz = (ins >> 24) & 1
                bpos = (((ins >> 31) & 1) << 5) | ((ins >> 19) & 0x1F)
                rt = ins & 0x1F
                bit = (self.r(rt, True) >> bpos) & 1
                if (bit == 1) if op_nz else (bit == 0):
                    next_pc = pc + (self.sxt((ins >> 5) & 0x3FFF, 14) << 2)
            elif (ins & 0x7F800000) == 0x52800000:  # MOVZ
                is64 = bool((ins >> 31) & 1)
                hw = (ins >> 21) & 3
                imm16 = (ins >> 5) & 0xFFFF
                self.w(ins & 0x1F, imm16 << (hw * 16), is64)
            elif (ins & 0x7F800000) == 0x72800000:  # MOVK
                is64 = bool((ins >> 31) & 1)
                hw = (ins >> 21) & 3
                imm16 = (ins >> 5) & 0xFFFF
                rd = ins & 0x1F
                cur = self.r(rd, is64) & ~(0xFFFF << (hw * 16))
                self.w(rd, cur | (imm16 << (hw * 16)), is64)
            elif (ins & 0xFFC00000) == 0x39400000:  # LDRB imm12
                imm12 = (ins >> 10) & 0xFFF
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.m_read(self.r(rn) + imm12, 1), False)
            elif (ins & 0xFFC00000) == 0x39000000:  # STRB imm12
                imm12 = (ins >> 10) & 0xFFF
                rn = (ins >> 5) & 0x1F
                self.m_write(self.r(rn) + imm12, 1, self.r(ins & 0x1F, False))
            elif (ins & 0xFFE0FC00) == 0x38206800:  # STRB Wt, [Xn, Xm]
                rm = (ins >> 16) & 0x1F
                rn = (ins >> 5) & 0x1F
                self.m_write(self.r(rn) + self.r(rm), 1, self.r(ins & 0x1F, False))
            elif (ins & 0xFFC00000) == 0x79400000:  # LDRH imm12
                imm12 = ((ins >> 10) & 0xFFF) * 2
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.m_read(self.r(rn) + imm12, 2), False)
            elif (ins & 0xFFC00000) == 0xB9400000:  # LDR Wt imm12
                imm12 = ((ins >> 10) & 0xFFF) * 4
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.m_read(self.r(rn) + imm12, 4), False)
            elif (ins & 0xFFC00000) == 0xB9000000:  # STR Wt imm12
                imm12 = ((ins >> 10) & 0xFFF) * 4
                rn = (ins >> 5) & 0x1F
                self.m_write(self.r(rn) + imm12, 4, self.r(ins & 0x1F, False))
            elif (ins & 0xFFC00000) == 0xF9400000:  # LDR Xt imm12
                imm12 = ((ins >> 10) & 0xFFF) * 8
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.m_read(self.r(rn) + imm12, 8), True)
            elif (ins & 0xFFC00000) == 0xF9000000:  # STR Xt imm12
                imm12 = ((ins >> 10) & 0xFFF) * 8
                rn = (ins >> 5) & 0x1F
                self.m_write(self.r(rn) + imm12, 8, self.r(ins & 0x1F, True))
            elif (ins & 0x7F800000) == 0x11000000:  # ADD imm
                is64 = bool((ins >> 31) & 1)
                sh = 12 if ((ins >> 22) & 1) else 0
                imm12 = ((ins >> 10) & 0xFFF) << sh
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.r(rn, is64) + imm12, is64)
            elif (ins & 0x7F800000) == 0x51000000:  # SUB imm
                is64 = bool((ins >> 31) & 1)
                sh = 12 if ((ins >> 22) & 1) else 0
                imm12 = ((ins >> 10) & 0xFFF) << sh
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.r(rn, is64) - imm12, is64)
            elif (ins & 0xFFE0E000) == 0x8B204000:  # ADD Xd, Xn, Wm, UXTW {#imm3}
                rm = (ins >> 16) & 0x1F
                imm3 = (ins >> 10) & 0x7
                assert imm3 <= 4
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.r(rn, True) + (self.r(rm, False) << imm3), True)
            elif (ins & 0x7F800000) == 0x71000000:  # SUBS / CMP imm
                is64 = bool((ins >> 31) & 1)
                sh = 12 if ((ins >> 22) & 1) else 0
                imm12 = ((ins >> 10) & 0xFFF) << sh
                rn = (ins >> 5) & 0x1F
                res = self.set_nzcv_sub(self.r(rn, is64), imm12, is64)
                self.w(ins & 0x1F, res, is64)
            elif (ins & 0x7FE00000) == 0x6B000000:  # SUBS / CMP shifted reg
                is64 = bool((ins >> 31) & 1)
                rm = (ins >> 16) & 0x1F
                imm6 = (ins >> 10) & 0x3F
                rn = (ins >> 5) & 0x1F
                res = self.set_nzcv_sub(self.r(rn, is64), self.r(rm, is64) << imm6, is64)
                self.w(ins & 0x1F, res, is64)
            elif (ins & 0x7FE00000) == 0x4B000000:  # SUB shifted reg
                is64 = bool((ins >> 31) & 1)
                rm = (ins >> 16) & 0x1F
                imm6 = (ins >> 10) & 0x3F
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.r(rn, is64) - (self.r(rm, is64) << imm6), is64)
            elif (ins & 0x7F200000) == 0x2A000000:  # ORR shifted reg
                is64 = bool((ins >> 31) & 1)
                rm = (ins >> 16) & 0x1F
                imm6 = (ins >> 10) & 0x3F
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.r(rn, is64) | (self.r(rm, is64) << imm6), is64)
            elif (ins & 0x7F800000) == 0x12000000:  # AND (immediate)
                is64 = bool((ins >> 31) & 1)
                n_bit = (ins >> 22) & 1
                immr = (ins >> 16) & 0x3F
                imms = (ins >> 10) & 0x3F
                rn = (ins >> 5) & 0x1F
                imm = self.decode_bitmask(n_bit, imms, immr, is64)
                self.w(ins & 0x1F, self.r(rn, is64) & imm, is64)
            elif (ins & 0x7FE00C00) == 0x1A800000:  # CSEL
                is64 = bool((ins >> 31) & 1)
                rm = (ins >> 16) & 0x1F
                cond = (ins >> 12) & 0xF
                rn = (ins >> 5) & 0x1F
                self.w(ins & 0x1F, self.r(rn, is64) if self.cond_ok(cond) else self.r(rm, is64), is64)
            elif ins & 0xFFFFFC00 == 0x5AC00800:  # REV32 (W)
                rn = (ins >> 5) & 0x1F
                v = self.r(rn, False)
                self.w(ins & 0x1F, int.from_bytes(v.to_bytes(4, "little"), "big"), False)
            elif ins & 0xFFFFFC00 == 0xDAC00C00:  # REV64 (X)
                rn = (ins >> 5) & 0x1F
                v = self.r(rn, True)
                self.w(ins & 0x1F, int.from_bytes(v.to_bytes(8, "little"), "big"), True)
            elif (ins & 0xFFC00000) == 0xD3400000:  # UBFM (LSL Xd, Xn, #shift)
                immr = (ins >> 16) & 0x3F
                imms = (ins >> 10) & 0x3F
                rn = (ins >> 5) & 0x1F
                shift = (64 - immr) & 63
                assert imms + shift == 63
                self.w(ins & 0x1F, self.r(rn, True) << shift, True)
            else:
                raise NotImplementedError(f"Unhandled ins {ins:#010x} @ {pc:#x}")

            pc = next_pc
        raise RuntimeError("Simulation step limit exceeded!")


def make_srb(
    sim: Arm64Sim,
    *,
    path: int = 0,
    target: int = 0,
    lun: int = 2,
    cdb: bytes = b"\x00" * 6,
    srb_flags: int = 0x40,
    xfer_len: int = 0,
    has_databuf: bool = True,
    sense_len: int = 18,
    dbuf_off: int = 0x400,
) -> tuple[int, int, int]:
    sim.mem[:] = b"\x00" * len(sim.mem)
    srb = sim.MEM_BASE + 0x100
    dbuf = sim.MEM_BASE + dbuf_off if has_databuf else 0
    sbuf = sim.MEM_BASE + 0x800 if sense_len else 0
    if dbuf:
        sim.mem[dbuf_off:dbuf_off + 0x40] = b"\xAA" * 0x40
    if sbuf:
        sim.mem[0x800:0x820] = b"\xCC" * 0x20
    sim.m_write(srb + 3, 1, 0xFF)
    sim.m_write(srb + 4, 1, 0xFF)
    sim.m_write(srb + 5, 1, path)
    sim.m_write(srb + 6, 1, target)
    sim.m_write(srb + 7, 1, lun)
    sim.m_write(srb + 10, 1, len(cdb))
    sim.m_write(srb + 11, 1, sense_len)
    sim.m_write(srb + 12, 4, srb_flags)
    sim.m_write(srb + 16, 4, xfer_len)
    sim.m_write(srb + 24, 8, dbuf)
    sim.m_write(srb + 32, 8, sbuf)
    for i, bval in enumerate(cdb):
        sim.m_write(srb + 72 + i, 1, bval)
    return srb, dbuf, sbuf


def cdb_write10(op: int, lba32: int, blocks16: int) -> bytes:
    return struct.pack(">BBIBHB", op, 0, lba32, 0, blocks16, 0)


def cdb_read10(op: int, lba32: int, blocks16: int) -> bytes:
    return struct.pack(">BBIBHB", op, 0, lba32, 0, blocks16, 0)


def cdb_write16(op: int, lba64: int, blocks32: int) -> bytes:
    return struct.pack(">BBQIBB", op, 0, lba64, blocks32, 0, 0)


def run_v37d_tests(
    pe_bytes: bytes,
    esp_start: int,
    win_end_excl: int,
    *,
    telemetry: bool = True,
) -> int:
    sim = Arm64Sim(pe_bytes)
    passed = 0

    def ok(cond: bool, desc: str) -> None:
        nonlocal passed
        if not cond:
            raise AssertionError(f"SIM TEST FAILED: {desc}")
        passed += 1

    # 1. v37d REPORT LUNS (0xA0) real-DMA pass-through on LUN 0 and LUN 2 only (never software-forged!)
    for lun, flags in ((0, 0x00080150), (0, 0x48), (2, 0x00080150), (2, 0x12340048)):
        sim.w(21, 1, False)
        sim.w(9, 0, False)
        srb, _, _ = make_srb(sim, lun=lun, cdb=b"\xA0\x00\x00\x00\x00\x00\x00\x00\x00\x40\x00\x00", srb_flags=flags, xfer_len=64)
        r = sim.run_firewall(srb)
        ok(r == "PASS" and sim.r(21, False) == 0 and sim.r(9, False) == 0xA0
           and sim.m_read(srb + 12, 4) == flags and sim.m_read(srb + 16, 4) == 64
           and bytes(sim.mem[0x400:0x410]) == b"\xAA" * 16,
           f"REPORT LUNS on LUN {lun} (flags={flags:#x}) passes directly to real UFS DMA with w21=0, w9=0xA0, DataBuffer untouched")

    # Forged REPORT LUNS carrying SRB_FLAGS_DATA_OUT (0x80) must be blocked as ILLEGAL REQUEST
    for lun in (0, 2):
        srb, _, _ = make_srb(sim, lun=lun, cdb=b"\xA0" + b"\x00" * 11, srb_flags=0x80, xfer_len=64)
        ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x84
           and sim.mem[0x802] == 0x05 and sim.mem[0x80C] == 0x20,
           f"Forged REPORT LUNS with SRB_FLAGS_DATA_OUT on LUN {lun} blocked")

    # REPORT LUNS on LUN 1 / 3 / 4 / W-LUN 0xC1 blocked with SRB_STATUS_NO_DEVICE
    for bad_lun in (1, 3, 4, 0xC1):
        srb, _, _ = make_srb(sim, lun=bad_lun, cdb=b"\xA0" + b"\x00" * 11, srb_flags=0x48, xfer_len=64)
        ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x08
           and sim.m_read(srb + 16, 4) == 0,
           f"REPORT LUNS on LUN {bad_lun:#x} returns SRB_STATUS_NO_DEVICE")

    # 2. Full storport bus-scan sequence simulation:
    #    (a) Target 0 LUN 0 REPORT LUNS -> PASS (hardware DMA populates LunBitmap={0,1,2,3})
    #    (b) ProbeLun INQUIRY on LUN 0, 1, 3 -> SRB_STATUS_NO_DEVICE (0 PDOs created)
    #    (c) ProbeLun INQUIRY on LUN 2 -> PASS (single DiskDrive PDO!)
    srb, _, _ = make_srb(sim, lun=0, cdb=b"\xA0\x00\x00\x00\x00\x00\x00\x00\x00\x28\x00\x00", srb_flags=0x80150, xfer_len=40)
    ok(sim.run_firewall(srb) == "PASS", "Bus-scan step 1: LUN 0 REPORT LUNS passes to hardware DMA")
    for probe_lun in (0, 1, 2, 3):
        srb, _, _ = make_srb(sim, lun=probe_lun, cdb=b"\x12\x00\x00\x00\x24\x00", srb_flags=0x80150, xfer_len=36)
        r = sim.run_firewall(srb)
        if probe_lun == 2:
            ok(r == "PASS", "Bus-scan step 2: LUN 2 INQUIRY passes (creates sole DiskDrive PDO)")
        else:
            ok(r == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x08 and sim.m_read(srb + 16, 4) == 0,
               f"Bus-scan step 2: LUN {probe_lun} INQUIRY rejected with SRB_STATUS_NO_DEVICE (no PDO)")

    # 3. Physical LUN 0 / 1 / 3 / W-LUN / bad Path/Target complete isolation (including writes)
    for bad_lun in (0, 1, 3, 4, 0xC1):
        srb, _, _ = make_srb(sim, lun=bad_lun, cdb=b"\x12\x00\x00\x00\x24\x00", xfer_len=36)
        ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x08,
           f"INQUIRY on LUN {bad_lun:#x} blocked with SRB_STATUS_NO_DEVICE")
        srb, _, _ = make_srb(sim, lun=bad_lun, cdb=cdb_write10(0x2A, esp_start, 1), srb_flags=0x80, xfer_len=4096)
        ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x08,
           f"WRITE(10) on LUN {bad_lun:#x} (even at valid LBA) blocked with SRB_STATUS_NO_DEVICE")
    for p, t in ((1, 0), (0, 1)):
        srb, _, _ = make_srb(sim, path=p, target=t, lun=2, cdb=b"\x00" * 6)
        ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x08,
           f"Non-zero Path={p}/Target={t} blocked")
        srb, _, _ = make_srb(sim, path=p, target=t, lun=0, cdb=b"\xA0" + b"\x00" * 11, srb_flags=0x48, xfer_len=64)
        ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x08,
           f"Non-zero Path={p}/Target={t} REPORT LUNS blocked")

    # 14..33: All 20 read-only / sync SCSI CDBs on LUN 2 pass when DATA_OUT is clear
    ro_ops = [0x00, 0x03, 0x08, 0x12, 0x1A, 0x1B, 0x25, 0x28, 0x2F, 0x35,
              0x3C, 0x4D, 0x5A, 0x88, 0x8F, 0x91, 0x9E, 0xA2, 0xA3, 0xA8]
    for op in ro_ops:
        srb, _, _ = make_srb(sim, lun=2, cdb=bytes([op]) + b"\x00" * 15, srb_flags=0x48, xfer_len=4096)
        ok(sim.run_firewall(srb) == "PASS" and sim.m_read(srb + 12, 4) == 0x48,
           f"Read-only CDB {op:#04x} allowed on LUN 2 with SrbFlags untouched")

    # 34: Forged READ(10) carrying SRB_FLAGS_DATA_OUT (0x80) must be blocked as ILLEGAL_REQUEST
    srb, _, _ = make_srb(sim, lun=2, cdb=b"\x28" + b"\x00" * 9, srb_flags=0x80, xfer_len=4096)
    ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x84
       and sim.mem[0x802] == 0x05 and sim.mem[0x80C] == 0x20,
       "Forged READ(10) with SRB_FLAGS_DATA_OUT blocked")

    # 35..41: Destructive / erase / config SCSI CDBs blocked with SenseKey=0x05 ASC=0x20
    for bad_op in (0x04, 0x0A, 0x15, 0x41, 0x42, 0x48, 0x55, 0x93, 0xAA):
        srb, _, _ = make_srb(sim, lun=2, cdb=bytes([bad_op]) + b"\x00" * 15, srb_flags=0x80, xfer_len=4096)
        ok(sim.run_firewall(srb) == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x84
           and sim.mem[0x802] == 0x05 and sim.mem[0x80C] == 0x20,
           f"Dangerous CDB {bad_op:#04x} blocked")

    # Helper for checking WRITE_PROTECTED rejection (SenseKey=0x07, ASC=0x00, SrbStatus=0x84)
    def expect_wp(srb_addr: int, label: str) -> None:
        res = sim.run_firewall(srb_addr)
        ok(res == "COMPLETE" and sim.m_read(srb_addr + 3, 1) == 0x84 and sim.m_read(srb_addr + 4, 1) == 0x02
           and sim.mem[0x800] == 0x70 and sim.mem[0x802] == 0x07 and sim.mem[0x80C] == 0x00,
           label)

    # 44..50: Out-of-bounds writes strictly rejected with SenseKey=0x07 (DATA_PROTECT)
    for lba, blks, desc in [
        (0, 1, "LBA 0 Protective MBR write blocked"),
        (1, 4, "LBA 1..4 Primary GPT write blocked"),
        (5, 3, "LBA 5..7 Reserved zero zone write blocked"),
        (3439112, 8, "Android userdata start write blocked"),
        (esp_start - 1, 1, "Last LBA of Android userdata (esp_start - 1) write blocked"),
        (esp_start - 1, 2, "Cross-boundary write [esp_start - 1, esp_start] blocked"),
        (win_end_excl - 1, 2, "Cross-boundary write touching backup GPT [win_end, win_end+1] blocked"),
        (win_end_excl, 1, f"First LBA past win ({win_end_excl}) write blocked"),
        (win_end_excl + 7, 1, f"Backup GPT header LBA {win_end_excl + 7} write blocked"),
    ]:
        srb, _, _ = make_srb(sim, lun=2, cdb=cdb_write10(0x2A, lba, blks), srb_flags=0x80, xfer_len=blks * 4096)
        expect_wp(srb, f"WRITE(10): {desc}")
        srb, _, _ = make_srb(sim, lun=2, cdb=cdb_write16(0x8A, lba, blks), srb_flags=0x80, xfer_len=blks * 4096)
        expect_wp(srb, f"WRITE(16): {desc}")

    # 64-bit wraparound & byte-length mismatch checks
    srb, _, _ = make_srb(sim, lun=2, cdb=cdb_write16(0x8A, 0xFFFFFFFFFFFFFFFF, 4), srb_flags=0x80, xfer_len=16384)
    expect_wp(srb, "WRITE(16) 64-bit max LBA overflow blocked")
    srb, _, _ = make_srb(sim, lun=2, cdb=cdb_write16(0x8A, (1 << 32) | esp_start, 1), srb_flags=0x80, xfer_len=4096)
    expect_wp(srb, "WRITE(16) high-32-bit alias spoof blocked")
    srb, _, _ = make_srb(sim, lun=2, cdb=cdb_write10(0x2A, esp_start, 1), srb_flags=0x80, xfer_len=8192)
    expect_wp(srb, "WRITE(10) DataTransferLength > blocks*4096 blocked")

    # Valid writes strictly inside [esp_start, win_end_excl) must PASS
    for lba, blks, desc in [
        (esp_start, 1, f"First LBA of ESP ({esp_start})"),
        (esp_start, 256, "1 MiB chunk inside ESP"),
        ((esp_start + win_end_excl) // 2, 1024, "4 MiB chunk inside WIN midpoint"),
        (win_end_excl - 1, 1, f"Exact last LBA of WIN ({win_end_excl - 1})"),
        (win_end_excl - 64, 64, f"Last 64 LBAs ending exactly at {win_end_excl - 1}"),
    ]:
        for op10 in (0x2A, 0x2E):
            srb, _, _ = make_srb(sim, lun=2, cdb=cdb_write10(op10, lba, blks), srb_flags=0x80, xfer_len=blks * 4096)
            ok(sim.run_firewall(srb) == "PASS", f"Valid CDB {op10:#04x}: {desc}")
        for op16 in (0x8A, 0x8E):
            srb, _, _ = make_srb(sim, lun=2, cdb=cdb_write16(op16, lba, blks), srb_flags=0x80, xfer_len=blks * 4096)
            ok(sim.run_firewall(srb) == "PASS", f"Valid CDB {op16:#04x}: {desc}")

    # Verify IOCTL patches in signed binary
    ok(struct.unpack_from("<I", pe_bytes, off(0xAB70))[0] == 0xD503201F, "UfsSrbFirmwareUpdate IOCTL NOP-blocked")
    ok(struct.unpack_from("<I", pe_bytes, off(0xAB94))[0] == 0xD503201F, "UfsSrbSetBootLun IOCTL NOP-blocked")
    ok(struct.unpack_from("<I", pe_bytes, off(0x5DC4))[0] == tbnz_w(19, 0, 0x5DC4, 0x5E44), "v37e zero-disturb HCE=1 check verified")
    ok(struct.unpack_from("<I", pe_bytes, off(0x5DC8))[0] == b_imm(0x5DC8, 0x5DE0), "v37e HCE=0 fallback branch verified")
    ok(struct.unpack_from("<I", pe_bytes, off(0x71A8))[0] == bl(0x71A8, 0xE370), "v37e conditional DME_LINKSTARTUP hook verified")

    if telemetry:
        # Verify v37f telemetry counters accumulated accurately in simulated .data page
        tel_magic = sim.m_read(DATA_PAGE_RVA + TEL_OFF_MAGIC, 4)
        tel_wp = sim.m_read(DATA_PAGE_RVA + TEL_OFF_WP_CNT, 4)
        tel_ill = sim.m_read(DATA_PAGE_RVA + TEL_OFF_ILL_CNT, 4)
        tel_wok = sim.m_read(DATA_PAGE_RVA + TEL_OFF_WOK_CNT, 4)
        tel_ms = sim.m_read(DATA_PAGE_RVA + TEL_OFF_MS_CNT, 4)
        tel_wok_lba = sim.m_read(DATA_PAGE_RVA + TEL_OFF_WOK_LBA, 4)
        ok(tel_magic == TEL_MAGIC, f"v37f telemetry magic == {TEL_MAGIC:#x}")
        ok(tel_wp == 21, f"v37f telemetry wp_cnt == 21 (got {tel_wp})")
        ok(tel_ill == 12, f"v37f telemetry ill_cnt == 12 (got {tel_ill})")
        ok(tel_wok == 20, f"v37f telemetry wok_cnt == 20 (got {tel_wok})")
        ok(tel_ms == 2, f"v37f telemetry ms_cnt == 2 (got {tel_ms})")
        ok(tel_wok_lba == win_end_excl - 64, f"v37f telemetry last wok_lba == {win_end_excl - 64:#x}")

        for r_code, cdb_b, lba_v, blk_v, len_v in [
            (1, cdb_write10(0x2A, 1, 1), 1, 1, 4096),
            (2, cdb_write10(0x2A, win_end_excl, 1), win_end_excl, 1, 4096),
            (3, cdb_write10(0x2A, win_end_excl - 1, 2), win_end_excl - 1, 2, 8192),
            (4, cdb_write10(0x2A, esp_start, 1), esp_start, 1, 8192),
        ]:
            srb, _, _ = make_srb(sim, lun=2, cdb=cdb_b, srb_flags=0x80, xfer_len=len_v)
            expect_wp(srb, f"v37f reason {r_code} wp rejected")
            ok(sim.m_read(DATA_PAGE_RVA + TEL_OFF_WP_LBA, 8) == lba_v, f"v37f r{r_code} last_wp_lba")
            ok(sim.m_read(DATA_PAGE_RVA + TEL_OFF_WP_BLK, 4) == blk_v, f"v37f r{r_code} last_wp_blk")
            ok(sim.m_read(DATA_PAGE_RVA + TEL_OFF_WP_LEN, 4) == len_v, f"v37f r{r_code} last_wp_len")
            exp_info = (0x2A << 24) | (r_code << 16) | (10 << 8) | 2
            ok(sim.m_read(DATA_PAGE_RVA + TEL_OFF_WP_INFO, 4) == exp_info, f"v37f r{r_code} last_wp_info")

    return passed


def run_v37g_telemetry_tests(pe_bytes: bytes, esp_start: int, win_end_excl: int) -> int:
    sim = Arm64Sim(pe_bytes)
    passed = 0

    def ok(cond: bool, desc: str) -> None:
        nonlocal passed
        if not cond:
            raise AssertionError(f"SIM TEST FAILED: {desc}")
        passed += 1

    srb, _, _ = make_srb(
        sim, lun=2, cdb=cdb_write10(0x2A, esp_start, 2), srb_flags=0x80, xfer_len=8192
    )
    ok(sim.run_firewall(srb) == "PASS", "v37g valid WRITE(10) passes")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_MAGIC, 4) == V37G_MAGIC, "v37g magic stamped")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_CNT, 4) == 1, "v37g WOK count 1")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LBA, 4) == esp_start, "v37g WOK last LBA")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_BLK, 4) == 2, "v37g WOK last blocks")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LEN, 4) == 8192, "v37g WOK last bytes")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_INFO, 4) == ((0x2A << 24) | (2 << 16) | 0x80),
        "v37g WOK opcode/lun/flags",
    )

    last_lba = win_end_excl - 1
    srb, _, _ = make_srb(
        sim, lun=2, cdb=cdb_write16(0x8A, last_lba, 1), srb_flags=0x80, xfer_len=4096
    )
    ok(sim.run_firewall(srb) == "PASS", "v37g valid WRITE(16) passes")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_CNT, 4) == 2, "v37g WOK count 2")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LBA, 4) == last_lba, "v37g WOK WRITE(16) LBA")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_INFO, 4) == ((0x8A << 24) | (2 << 16) | 0x80),
        "v37g WOK WRITE(16) info",
    )

    srb, _, _ = make_srb(
        sim, lun=2, cdb=cdb_read10(0x28, esp_start, 1), srb_flags=0x40, xfer_len=4096
    )
    ok(sim.run_firewall(srb) == "PASS", "v37g normal READ(10) passes")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_CNT, 4) == 2, "v37g READ does not increment WOK")

    srb, _, _ = make_srb(
        sim, lun=2, cdb=cdb_write10(0x2A, 3439112, 8), srb_flags=0x80, xfer_len=32768
    )
    ok(sim.run_firewall(srb) == "COMPLETE", "v37g userdata write rejected")
    ok(sim.m_read(srb + 3, 1) == 0x84 and sim.mem[0x802] == 7, "v37g WP sense/status")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_CNT, 4) == 1, "v37g WP count 1")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_LBA, 8) == 3439112, "v37g WP full LBA")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_BLK, 4) == 8, "v37g WP blocks")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_LEN, 4) == 32768, "v37g WP transfer length")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_INFO, 4) == ((0x2A << 24) | (2 << 16) | 0x80),
        "v37g WP opcode/lun/flags",
    )

    srb, _, _ = make_srb(
        sim, lun=2, cdb=b"\x28" + b"\x00" * 9, srb_flags=0x80, xfer_len=4096
    )
    ok(sim.run_firewall(srb) == "COMPLETE", "v37g forged READ with DATA_OUT rejected")
    ok(sim.m_read(srb + 3, 1) == 0x84 and sim.mem[0x802] == 5, "v37g ILL sense/status")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_ILL_CNT, 4) == 1, "v37g ILL count 1")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37G_OFF_ILL_INFO, 4) == ((0x28 << 24) | (2 << 16) | 0x80),
        "v37g ILL opcode/lun/flags",
    )
    return passed


def run_v37h_telemetry_tests(pe_bytes: bytes, esp_start: int, win_end_excl: int) -> int:
    sim = Arm64Sim(pe_bytes)
    passed = 0
    mid_lba = (esp_start + win_end_excl) // 2

    def ok(cond: bool, desc: str) -> None:
        nonlocal passed
        if not cond:
            raise AssertionError(f"SIM TEST FAILED: {desc}")
        passed += 1

    srb, _, _ = make_srb(
        sim, lun=2, cdb=cdb_write10(0x2A, mid_lba, 1), srb_flags=0x382, xfer_len=4096
    )
    ok(sim.run_firewall(srb) == "PASS", "v37h exact $MFTMirr-like in-range WRITE(10) passes")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_MAGIC, 4) == V37G_MAGIC, "v37h magic stamped")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_CNT, 4) == 1, "v37h WOK count 1")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_CNT, 4) == 0, "v37h WP count 0 after valid write")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LBA, 4) == mid_lba, "v37h WOK LBA")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_BLK, 4) == 1, "v37h WOK blocks")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LEN, 4) == 4096, "v37h WOK bytes")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_INFO, 4) == ((0x2A << 24) | (2 << 16) | 0x382),
        "v37h WOK opcode/lun/flags",
    )

    for reason, expected_right, expected_blocks, lba, blks, xfer_len in [
        (1, esp_start, 1, 0, 1, 4096),
        (2, win_end_excl, 1, win_end_excl, 1, 4096),
        (3, 1, 2, win_end_excl - 1, 2, 8192),
        (4, 4096, 1, esp_start, 1, 8192),
    ]:
        srb, _, _ = make_srb(
            sim, lun=2, cdb=cdb_write10(0x2A, lba, blks), srb_flags=0x382, xfer_len=xfer_len
        )
        r = sim.run_firewall(srb)
        ok(r == "COMPLETE" and sim.m_read(srb + 3, 1) == 0x84, f"v37h reason {reason} rejection")
        ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_CNT, 4) == reason, f"v37h WP count {reason}")
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_BLK, 4) == (0x80000000 | reason),
            f"v37h reason marker {reason}",
        )
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LEN, 4) == expected_right,
            f"v37h reason {reason} right operand {expected_right:#x}",
        )
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_INFO, 4) == expected_blocks,
            f"v37h reason {reason} blocks {expected_blocks}",
        )
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LBA, 4) == (lba & 0xFFFFFFFF),
            f"v37h reason {reason} left LBA {lba:#x}",
        )
        ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_LBA, 8) == lba, f"v37h reason {reason} WP_LBA")
        ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_BLK, 4) == blks, f"v37h reason {reason} WP_BLK")
        ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_LEN, 4) == xfer_len, f"v37h reason {reason} WP_LEN")
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_INFO, 4) == ((0x2A << 24) | (2 << 16) | 0x382),
            f"v37h reason {reason} WP_INFO",
        )

    srb, _, _ = make_srb(
        sim, lun=2, cdb=bytes([0x42]) + b"\x00" * 15, srb_flags=0x80, xfer_len=4096
    )
    ok(sim.run_firewall(srb) == "COMPLETE", "v37h UNMAP rejected")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_ILL_CNT, 4) == 1, "v37h ILL count 1")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37G_OFF_ILL_INFO, 4) == ((0x42 << 24) | (2 << 16) | 0x80),
        "v37h ILL opcode/lun/flags",
    )
    return passed


def run_v37i_telemetry_tests(pe_bytes: bytes, esp_start: int, win_end_excl: int) -> int:
    sim = Arm64Sim(pe_bytes)
    passed = 0
    mid_lba = (esp_start + win_end_excl) // 2

    def ok(cond: bool, desc: str) -> None:
        nonlocal passed
        if not cond:
            raise AssertionError(f"SIM TEST FAILED: {desc}")
        passed += 1

    expected_ro = (
        esp_start, esp_start, esp_start,
        win_end_excl, win_end_excl, win_end_excl,
        FRAME_BOUNDS_MAGIC, FRAME_BOUNDS_MAGIC,
    )
    ok(struct.unpack("<8I", sim.rodata[:32]) == expected_ro, "v37i rodata triple bounds/magic")

    srb, _, _ = make_srb(
        sim, lun=2, cdb=cdb_write10(0x2A, mid_lba, 1), srb_flags=0x382, xfer_len=4096
    )
    ok(sim.run_firewall(srb) == "PASS", "v37i exact $MFTMirr-like WRITE(10) passes")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_CNT, 4) == 1, "v37i WOK count 1")
    ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_CNT, 4) == 0, "v37i WP count 0")
    ok(sim.m_read(DATA_PAGE_RVA + V37I_OFF_BOUND_START, 4) == esp_start, "v37i observed start bound")
    ok(sim.m_read(DATA_PAGE_RVA + V37I_OFF_BOUND_END, 4) == win_end_excl, "v37i observed end bound")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_INFO, 4) == ((0x2A << 24) | (2 << 16) | 0x382),
        "v37i WOK opcode/lun/flags",
    )

    for reason, expected_right, expected_blocks, lba, blks, xfer_len in [
        (1, esp_start, 1, 0, 1, 4096),
        (2, win_end_excl, 1, win_end_excl, 1, 4096),
        (3, 1, 2, win_end_excl - 1, 2, 8192),
        (4, 4096, 1, esp_start, 1, 8192),
    ]:
        srb, _, _ = make_srb(
            sim, lun=2, cdb=cdb_write10(0x2A, lba, blks), srb_flags=0x382, xfer_len=xfer_len
        )
        ok(sim.run_firewall(srb) == "COMPLETE", f"v37i reason {reason} rejection")
        ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_CNT, 4) == reason, f"v37i WP count {reason}")
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_BLK, 4) == (0x80000000 | reason),
            f"v37i reason marker {reason}",
        )
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_LEN, 4) == expected_right,
            f"v37i reason {reason} right operand {expected_right:#x}",
        )
        ok(
            sim.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_INFO, 4) == expected_blocks,
            f"v37i reason {reason} blocks {expected_blocks}",
        )
        ok(sim.m_read(DATA_PAGE_RVA + V37G_OFF_WP_LBA, 8) == lba, f"v37i reason {reason} WP_LBA")

    for off in (0, 4, 8, 12, 16, 20, 24, 28):
        tampered = Arm64Sim(pe_bytes)
        tampered.rodata[off] ^= 0x01
        srb, _, _ = make_srb(
            tampered, lun=2, cdb=cdb_write10(0x2A, mid_lba, 1), srb_flags=0x382, xfer_len=4096
        )
        ok(tampered.run_firewall(srb) == "COMPLETE", f"v37i tamper offset {off} rejected")
        ok(
            tampered.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_BLK, 4) == 0x80000005,
            f"v37i tamper offset {off} reason 5",
        )
        ok(tampered.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_CNT, 4) == 0, f"v37i tamper {off} no WOK")

    reversed_bounds = Arm64Sim(pe_bytes)
    struct.pack_into("<3I", reversed_bounds.rodata, 0, win_end_excl, win_end_excl, win_end_excl)
    struct.pack_into("<3I", reversed_bounds.rodata, 12, esp_start, esp_start, esp_start)
    srb, _, _ = make_srb(
        reversed_bounds, lun=2, cdb=cdb_write10(0x2A, mid_lba, 1), srb_flags=0x382, xfer_len=4096
    )
    ok(reversed_bounds.run_firewall(srb) == "COMPLETE", "v37i inverted bounds rejected")
    ok(
        reversed_bounds.m_read(DATA_PAGE_RVA + V37G_OFF_WOK_BLK, 4) == 0x80000005,
        "v37i inverted bounds reason 5",
    )

    unsupported = Arm64Sim(pe_bytes)
    srb, _, _ = make_srb(
        unsupported, lun=2, cdb=bytes([0x42]) + b"\x00" * 15, srb_flags=0x80, xfer_len=4096
    )
    ok(unsupported.run_firewall(srb) == "COMPLETE", "v37i UNMAP rejected")
    ok(unsupported.m_read(DATA_PAGE_RVA + V37G_OFF_ILL_CNT, 4) == 1, "v37i ILL count 1")
    return passed


def verify_no_dvrt_sym8_collisions(orig_bytes: bytes, patched_bytes: bytes) -> int:
    """Assert zero overlap between patched .text RVAs and DVRT Symbol 8 (ARM64 import call transfer)."""
    pe = struct.unpack_from("<I", patched_bytes, 0x3C)[0]
    nsec = struct.unpack_from("<H", patched_bytes, pe + 6)[0]
    opt_sz = struct.unpack_from("<H", patched_bytes, pe + 20)[0]
    opt = pe + 24
    sh_base = opt + opt_sz
    secs: list[tuple[int, int, int, int]] = []
    for i in range(nsec):
        s = sh_base + i * 40
        vsz, va, rsz, rptr = struct.unpack_from("<IIII", patched_bytes, s + 8)
        secs.append((va, vsz, rptr, rsz))

    def rva_to_off(rva: int) -> int:
        for va, vsz, rptr, rsz in secs:
            if va <= rva < va + max(vsz, rsz):
                return rptr + (rva - va)
        raise ValueError(hex(rva))

    lc_rva = struct.unpack_from("<I", patched_bytes, opt + 112 + 10 * 8)[0]
    lc_off = rva_to_off(lc_rva)
    dyn_off = struct.unpack_from("<I", patched_bytes, lc_off + 0xE0)[0]
    dyn_sec = struct.unpack_from("<H", patched_bytes, lc_off + 0xE4)[0]
    assert dyn_sec >= 1
    reloc_raw = secs[dyn_sec - 1][2]
    dvrt_base = reloc_raw + dyn_off
    ver, dvrt_sz = struct.unpack_from("<II", patched_bytes, dvrt_base)
    assert ver == 1 and dvrt_sz > 0
    pos = dvrt_base + 8
    end = pos + dvrt_sz
    sym8_rvas: set[int] = set()
    while pos < end:
        sym, bsz = struct.unpack_from("<QI", patched_bytes, pos)
        p2 = pos + 12
        e2 = p2 + bsz
        if sym == 8:
            while p2 < e2:
                page_rva, blk_sz = struct.unpack_from("<II", patched_bytes, p2)
                if blk_sz == 0:
                    break
                for k in range(8, blk_sz, 4):
                    ent = struct.unpack_from("<I", patched_bytes, p2 + k)[0]
                    sym8_rvas.add(page_rva + ((ent & 0x3FF) << 2))
                p2 += blk_sz
        pos = e2
    assert len(sym8_rvas) >= 400
    collisions: list[int] = []
    text_va, text_vsz, _, _ = secs[0]
    for rva in range(text_va, text_va + (text_vsz & ~3), 4):
        w1 = struct.unpack_from("<I", orig_bytes, rva_to_off(rva))[0]
        w2 = struct.unpack_from("<I", patched_bytes, rva_to_off(rva))[0]
        if w1 != w2 and rva in sym8_rvas:
            collisions.append(rva)
    if collisions:
        raise AssertionError(f"DVRT Symbol 8 collision(s) at RVAs: {[hex(x) for x in collisions]}")
    return len(sym8_rvas)


def run_v37j_probe_tests(pe_bytes: bytes, *, is_v37k: bool = False) -> int:
    """Instruction-level AArch64 simulation for all v37j/v37k telemetry and DVRT-safe hooks."""
    sim = Arm64Sim(pe_bytes)
    passed = 0

    def ok(cond: bool, desc: str) -> None:
        nonlocal passed
        if not cond:
            raise AssertionError(f"SIM TEST FAILED: {desc}")
        passed += 1

    # Local mini-executor reusing Arm64Sim memory/register state, supporting BL/BLR/RET/STP/LDP/LSLV/ADD64/TBZ
    def exec_until(start_pc: int, stop_pcs: set[int], hooks: dict[int, object] | None = None, max_steps: int = 500) -> int:
        pc = start_pc
        hooks = hooks or {}
        for _ in range(max_steps):
            if pc in stop_pcs:
                return pc
            if pc in hooks:
                pc = hooks[pc](sim)
                continue
            ins = sim.fetch_word(pc)
            next_pc = pc + 4
            if ins == 0xD503201F:
                pass
            elif ins == RET_INS:
                next_pc = sim.r(30, True)
            elif (ins & 0xFFFFFC1F) == 0xD63F0000:  # BLR Xn
                rn = (ins >> 5) & 0x1F
                sim.w(30, pc + 4, True)
                next_pc = sim.r(rn, True)
            elif (ins >> 26) == 0b100101:  # BL imm26
                sim.w(30, pc + 4, True)
                next_pc = pc + (sim.sxt(ins & 0x3FFFFFF, 26) << 2)
            elif (ins >> 26) == 0b000101:  # B imm26
                next_pc = pc + (sim.sxt(ins & 0x3FFFFFF, 26) << 2)
            elif (ins & 0x9F000000) == 0x90000000:  # ADRP
                immlo = (ins >> 29) & 0x3
                immhi = (ins >> 5) & 0x7FFFF
                imm = sim.sxt((immhi << 2) | immlo, 21)
                sim.w(ins & 0x1F, ((pc & ~0xFFF) + (imm << 12)) & 0xFFFFFFFFFFFFFFFF, True)
            elif (ins & 0x7E000000) == 0x34000000:  # CBZ / CBNZ
                is64 = bool((ins >> 31) & 1)
                op_nz = (ins >> 24) & 1
                val = sim.r(ins & 0x1F, is64)
                if (val != 0) if op_nz else (val == 0):
                    next_pc = pc + (sim.sxt((ins >> 5) & 0x7FFFF, 19) << 2)
            elif (ins & 0x7E000000) == 0x36000000:  # TBZ / TBNZ
                op_nz = (ins >> 24) & 1
                bpos = (((ins >> 31) & 1) << 5) | ((ins >> 19) & 0x1F)
                bit = (sim.r(ins & 0x1F, True) >> bpos) & 1
                if (bit == 1) if op_nz else (bit == 0):
                    next_pc = pc + (sim.sxt((ins >> 5) & 0x3FFF, 14) << 2)
            elif (ins & 0x7F800000) == 0x52800000:  # MOVZ
                is64 = bool((ins >> 31) & 1)
                hw = (ins >> 21) & 3
                sim.w(ins & 0x1F, ((ins >> 5) & 0xFFFF) << (hw * 16), is64)
            elif (ins & 0x7F800000) == 0x72800000:  # MOVK
                is64 = bool((ins >> 31) & 1)
                hw = (ins >> 21) & 3
                rd = ins & 0x1F
                cur = sim.r(rd, is64) & ~(0xFFFF << (hw * 16))
                sim.w(rd, cur | (((ins >> 5) & 0xFFFF) << (hw * 16)), is64)
            elif (ins & 0x7F000000) == 0x11000000:  # ADD imm12 (32/64)
                is64 = bool((ins >> 31) & 1)
                imm12 = (ins >> 10) & 0xFFF
                rn = (ins >> 5) & 0x1F
                base = sim.regs[31] if rn == 31 else sim.r(rn, is64)
                sim.w(ins & 0x1F, base + imm12, is64)
            elif (ins & 0x7F200000) == 0x2A000000:  # ORR shifted reg (32/64)
                is64 = bool((ins >> 31) & 1)
                rm = (ins >> 16) & 0x1F
                shift = (ins >> 10) & 0x3F
                rn = (ins >> 5) & 0x1F
                sim.w(ins & 0x1F, sim.r(rn, is64) | (sim.r(rm, is64) << shift), is64)
            elif (ins & 0xFFE0FC00) == 0x1AC02000:  # LSLV Wd, Wn, Wm
                rm = (ins >> 16) & 0x1F
                rn = (ins >> 5) & 0x1F
                sim.w(ins & 0x1F, sim.r(rn, False) << (sim.r(rm, False) & 31), False)
            elif (ins & 0xFFC00000) == 0xB9400000:  # LDR W imm12
                imm = ((ins >> 10) & 0xFFF) * 4
                rn = (ins >> 5) & 0x1F
                sim.w(ins & 0x1F, sim.m_read(sim.r(rn, True) + imm, 4), False)
            elif (ins & 0xFFC00000) == 0xB9000000:  # STR W imm12
                imm = ((ins >> 10) & 0xFFF) * 4
                rn = (ins >> 5) & 0x1F
                sim.m_write(sim.r(rn, True) + imm, 4, sim.r(ins & 0x1F, False))
            elif (ins & 0xFFC00000) in (0xA9800000, 0xA9000000, 0xA9400000, 0xA8C00000):  # STP/LDP X
                op = ins & 0xFFC00000
                imm = sim.sxt((ins >> 15) & 0x7F, 7) * 8
                rt2 = (ins >> 10) & 0x1F
                rn = (ins >> 5) & 0x1F
                rt1 = ins & 0x1F
                base = sim.regs[31] if rn == 31 else sim.r(rn, True)
                if op == 0xA9800000:  # STP pre
                    addr = base + imm
                    sim.m_write(addr, 8, sim.r(rt1, True))
                    sim.m_write(addr + 8, 8, sim.r(rt2, True))
                    if rn == 31:
                        sim.regs[31] = addr
                    else:
                        sim.w(rn, addr, True)
                elif op == 0xA9000000:  # STP off
                    addr = base + imm
                    sim.m_write(addr, 8, sim.r(rt1, True))
                    sim.m_write(addr + 8, 8, sim.r(rt2, True))
                elif op == 0xA9400000:  # LDP off
                    addr = base + imm
                    sim.w(rt1, sim.m_read(addr, 8), True)
                    sim.w(rt2, sim.m_read(addr + 8, 8), True)
                else:  # LDP post
                    sim.w(rt1, sim.m_read(base, 8), True)
                    sim.w(rt2, sim.m_read(base + 8, 8), True)
                    if rn == 31:
                        sim.regs[31] = base + imm
                    else:
                        sim.w(rn, base + imm, True)
            else:
                raise NotImplementedError(f"v37j sim unhandled ins {ins:#010x} @ {pc:#x}")
            pc = next_pc
        raise AssertionError(f"v37j sim did not stop from {start_pc:#x}")

    # Setup simulated stack, HBA extension, and UFS HCI MMIO page in sim.mem
    hba_addr = sim.MEM_BASE + 0x1000
    mmio_addr = sim.MEM_BASE + 0x2000
    sp_init = sim.MEM_BASE + 0x3800
    sim.regs[31] = sp_init
    sim.m_write(hba_addr + 0xE24, 4, 0x0000000E)
    sim.m_write(mmio_addr + 0x00, 4, 0x0387031F)  # CAP
    sim.m_write(mmio_addr + 0x18, 4, 0x00000000)  # AHIT
    sim.m_write(mmio_addr + 0x30, 4, 0x0000010F)  # HCS (UCRDY=1, DP=1)
    sim.m_write(mmio_addr + 0x34, 4, 0x00000001)  # HCE=1
    sim.m_write(mmio_addr + 0x38, 4, 0x80000001)  # UECPA
    sim.m_write(mmio_addr + 0x3C, 4, 0x00000002)  # UECDL
    sim.m_write(mmio_addr + 0x4C, 4, 0x00000000)  # UTRIACR
    sim.m_write(mmio_addr + 0xFC, 4, 0x000001A2)  # HCLKDIV (418)

    # Test 1: UfsInitialize entry counter @ 0x7100 preserves x8 and sets x19=x0
    sim.w(0, hba_addr, True)
    sim.w(8, 0x11223344, True)
    ok(exec_until(0x7100, {0x7104}) == 0x7104, "v37j cnt_init returns to 0x7104")
    ok(sim.r(19, True) == hba_addr and sim.r(8, False) == 0x11223344, "v37j cnt_init sets x19 and preserves w8")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_INIT_CNT, 4) == 1, "v37j init_cnt == 1")

    # Test 2: COND_LINKUP attempt 0 skips UIC_SYNC, attempt 1 increments linkup_retry_cnt and enters 0x2C80
    sim.w(21, 0, False)
    sim.w(30, 0x71AC, True)
    ok(exec_until(0xE370, {0x71AC, 0x2C80}) == 0x71AC, "v37j attempt 0 skips linkup")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_LINKUP_RETRY_CNT, 4) == 0, "v37j attempt 0 retry_cnt == 0")
    sim.w(21, 1, False)
    ok(exec_until(0xE370, {0x71AC, 0x2C80}) == 0x2C80, "v37j attempt 1 enters 0x2C80")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_LINKUP_RETRY_CNT, 4) == 1, "v37j attempt 1 retry_cnt == 1")

    # Test 3: HwResetBus counter @ 0x6D20
    sim.w(0, hba_addr, True)
    ok(exec_until(0x6D20, {0x6D24}) == 0x6D24, "v37j cnt_resetbus returns to 0x6D24")
    ok(sim.r(19, True) == hba_addr and sim.m_read(DATA_PAGE_RVA + V37J_OFF_RESETBUS_CNT, 4) == 1, "v37j resetbus_cnt == 1")

    # Test 4: 0xD3C0 counter @ 0xD3F4
    sim.w(0, hba_addr, True)
    ok(exec_until(0xD3F4, {0xD3F8}) == 0xD3F8, "v37j cnt_d3c0 returns to 0xD3F8")
    ok(sim.r(20, True) == hba_addr and sim.m_read(DATA_PAGE_RVA + V37J_OFF_D3C0_CNT, 4) == 1, "v37j d3c0_cnt == 1")

    # Test 5: HwAdapterControl bitmask @ 0x1058 (control codes 0, 1, 2, 16)
    for code in (0, 1, 2, 16):
        sim.w(1, code, False)
        ok(exec_until(0x1058, {0x105C}) == 0x105C, f"v37j rec_adapter_ctrl code {code}")
        ok(sim.r(26, False) == code, f"v37j w26 == {code}")
    ok(
        sim.m_read(DATA_PAGE_RVA + V37J_OFF_ADAPTER_CTRL_MASK, 4) == ((1 << 0) | (1 << 1) | (1 << 2) | (1 << 16)),
        "v37j adapter_ctrl_mask matches",
    )

    # Test 6: UfsInitialize post-init probe @ 0x74E4 (mock WriteRegister & DME_GET)
    dme_values = {0x1571: 0x22, 0x1568: 1, 0x1583: 1, 0x1560: 2, 0x1580: 2, 0x156A: 2}
    dme_seen: list[int] = []

    def fake_dme_get(s: Arm64Sim) -> int:
        assert s.r(0, True) == hba_addr and s.r(2, False) == 0
        attr = s.r(1, False)
        dme_seen.append(attr)
        s.m_write(s.r(3, True), 4, dme_values[attr])
        s.w(0, 0 if attr != 0x156A else 1, False)  # simulate 1 failure on bit 5 to test dme_fail_mask
        return s.r(30, True)

    sim.w(19, hba_addr, True)
    sim.w(20, 0, False)
    sim.w(22, mmio_addr, True)
    sim.w(23, 0xCAFEBABE, True)
    sim.w(24, 0xDEADBEEF, True)
    sim.w(25, 0x12345678, True)
    sim.w(26, 0x87654321, True)
    if is_v37k:
        ok(sim.fetch_word(0x5D90) == 0xD63F0100, "v37k leaves DVRT-managed 0x5D90 untouched")
        ok(exec_until(0x5D7C, {0x5D94, 0x5D90}) == 0x5D94, "v37k 0x5D7C skips HCE=0 at 0x5D90")
        ok(sim.fetch_word(0x76B8) == 0xD63F0100, "v37k leaves DVRT-managed 0x76B8 untouched")
        ok(exec_until(0x76A4, {0x76F8, 0x76B8}) == 0x76F8, "v37k 0x76A4 skips DISABLE_HCE0 at 0x76B8")
        ok(sim.fetch_word(0x74E4) == 0xD63F0100, "v37k leaves DVRT-managed 0x74E4 untouched")
        sim.w(8, 0, True)
        ok(
            exec_until(0x74E8, {0x74EC}, {DME_GET_SYM: fake_dme_get}) == 0x74EC,
            "v37k init_probe @0x74E8 returns cleanly to 0x74EC",
        )
        ok(sim.r(8, True) == hba_addr + 0xDA8, "v37k displaced add x8, x19, #0xda8 executed")
    else:
        write_reg_stub = 0x30000000
        write_calls: list[tuple[int, int, int]] = []

        def fake_write_reg(s: Arm64Sim) -> int:
            write_calls.append((s.r(0, True), s.r(1, True), s.r(2, False)))
            return s.r(30, True)

        sim.w(0, hba_addr, True)
        sim.w(1, mmio_addr + 0x20, True)
        sim.w(2, 0xFFFFFFFF, False)
        sim.w(8, write_reg_stub, True)
        ok(
            exec_until(0x74E4, {0x74E8}, {write_reg_stub: fake_write_reg, DME_GET_SYM: fake_dme_get}) == 0x74E8,
            "v37j init_probe returns cleanly to 0x74E8",
        )
        ok(write_calls == [(hba_addr, mmio_addr + 0x20, 0xFFFFFFFF)], "v37j original IS=-1 write preserved")
    ok(dme_seen == [0x1571, 0x1568, 0x1583, 0x1560, 0x1580, 0x156A], "v37j all 6 DME_GET attributes queried")
    ok(sim.regs[31] == sp_init, "v37j SP restored")
    ok(
        sim.r(19, True) == hba_addr and sim.r(20, False) == 0 and sim.r(22, True) == mmio_addr
        and sim.r(23, True) == 0xCAFEBABE and sim.r(24, True) == 0xDEADBEEF
        and sim.r(25, True) == 0x12345678 and sim.r(26, True) == 0x87654321,
        "v37j callee-saved registers x19..x26 preserved",
    )
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_MAGIC, 4) == V37J_MAGIC, "v37j magic")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_DME_FAIL_MASK, 4) == (1 << 5), "v37j dme_fail_mask bit5")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_PA_PWRMODE, 4) == 0x22, "v37j pa_pwrmode")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_PA_TXGEAR, 4) == 1, "v37j pa_txgear")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_PA_RXGEAR, 4) == 1, "v37j pa_rxgear")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_PA_TXLANES, 4) == 2, "v37j pa_txlanes")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_PA_RXLANES, 4) == 2, "v37j pa_rxlanes")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_MMIO_HCS, 4) == 0x0000010F, "v37j mmio_hcs")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_MMIO_HCLKDIV, 4) == 0x000001A2, "v37j mmio_hclkdiv")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_MMIO_UECPA, 4) == 0x80000001, "v37j mmio_uecpa")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_HBA_FF, 4) == 0x0E, "v37j hba_ff")
    ok(sim.m_read(DATA_PAGE_RVA + V37J_OFF_PROBE_DONE_CNT, 4) == 1, "v37j probe_done_cnt == 1")
    return passed


def main() -> None:
    import argparse

    ap = argparse.ArgumentParser()
    ap.add_argument("--variant", choices=("v37f", "v37e", "v37g", "v37h", "v37i", "v37j", "v37k"), default="v37k")
    ap.add_argument("--plan-json", default=str(PLAN_JSON), help="Path to jinghu GPT plan.json")
    ap.add_argument("--out-sys", default="", help="Optional explicit output path for signed .sys")
    args = ap.parse_args()
    telemetry = args.variant == "v37f"
    dst_sys = Path(args.out_sys) if args.out_sys else (BUILD_DIR / f"storufs-o1-jinghu-safe-{args.variant}.sys")
    dst_sys.parent.mkdir(parents=True, exist_ok=True)

    plan_path = Path(args.plan_json)
    plan = json.loads(plan_path.read_text(encoding="utf-8"))
    wl = plan["storufs_write_whitelist_half_open"]
    esp_start = int(wl["lba_start"])
    win_end_excl = int(wl["lba_end_excl"])
    assert 0x100000 <= esp_start < win_end_excl < 0x80000000, f"Invalid LBA range: [{esp_start}, {win_end_excl})"
    assert (win_end_excl - esp_start) >= 10 * 262144, "Write window suspiciously small (<10 GiB)"
    assert esp_start == int(plan["partitions"]["esp"]["lba_start"])
    assert win_end_excl == int(plan["partitions"]["win"]["lba_end"]) + 1

    build_driver(
        esp_start, win_end_excl, telemetry=telemetry, dst_sys=dst_sys, variant=args.variant
    )
    signed_bytes = dst_sys.read_bytes()
    assert 100000 <= len(signed_bytes) <= 115000, f"Unexpected signed driver size: {len(signed_bytes)}"

    total_passed = run_v37d_tests(signed_bytes, esp_start, win_end_excl, telemetry=telemetry)
    if args.variant == "v37g":
        total_passed += run_v37g_telemetry_tests(signed_bytes, esp_start, win_end_excl)
    elif args.variant == "v37h":
        total_passed += run_v37h_telemetry_tests(signed_bytes, esp_start, win_end_excl)
    elif args.variant == "v37i":
        original = ORIG_SYS.read_bytes()
        assert signed_bytes[off(0xD3C0):off(0xD608)] == original[off(0xD3C0):off(0xD608)]
        assert signed_bytes[off_fothk(V37I_FW_CAVE):off_fothk(V37I_FW_CAVE) + 4] != b"\x00\x00\x00\x00"
        total_passed += run_v37i_telemetry_tests(signed_bytes, esp_start, win_end_excl)
    elif args.variant in ("v37j", "v37k"):
        original = ORIG_SYS.read_bytes()
        # Only 0xD3F4 (4 bytes, cnt_d3c0 hook) differs in 0xD3C0..0xD608; firewall remains in fothk
        assert signed_bytes[off(0xD3C0):off(0xD3F4)] == original[off(0xD3C0):off(0xD3F4)]
        assert signed_bytes[off(0xD3F8):off(0xD608)] == original[off(0xD3F8):off(0xD608)]
        assert signed_bytes[off_fothk(V37I_FW_CAVE):off_fothk(V37I_FW_CAVE) + 4] != b"\x00\x00\x00\x00"
        assert signed_bytes[off_fothk(V37J_PROBE_RVA):off_fothk(V37J_PROBE_RVA) + 4] != b"\x00\x00\x00\x00"
        total_passed += run_v37i_telemetry_tests(signed_bytes, esp_start, win_end_excl)
        total_passed += run_v37j_probe_tests(signed_bytes, is_v37k=(args.variant == "v37k"))
        if args.variant == "v37k":
            dvrt_checked = verify_no_dvrt_sym8_collisions(original, signed_bytes)
            print(f"DVRT Sym8     : 0 collisions across all {dvrt_checked} ARM64 import-call transfer entries!")
        else:
            dvrt_checked = 0
    else:
        dvrt_checked = 0
    sha = hashlib.sha256(signed_bytes).hexdigest()
    manifest = {
        "variant": args.variant,
        "plan_json": str(plan_path),
        "sys_path": str(dst_sys),
        "size": len(signed_bytes),
        "sha256": sha,
        "esp_start": esp_start,
        "win_end_excl": win_end_excl,
        "dvrt_sym8_checked": dvrt_checked,
        "sim_tests_passed": total_passed,
    }
    (dst_sys.with_suffix(".manifest.json")).write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(f"Built & signed: {dst_sys} ({len(signed_bytes)} bytes) [{args.variant}]")
    print(f"SHA-256       : {sha}")
    print(f"Write window  : LBA [{esp_start}, {win_end_excl}) = [0x{esp_start:08X}, 0x{win_end_excl:08X})")
    print(f"AArch64 Sim   : {total_passed}/{total_passed} instruction-level firewall tests PASSED!")


if __name__ == "__main__":
    main()
