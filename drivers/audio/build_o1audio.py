#!/usr/bin/env python3
r"""
Build, Host-Unit-Test (native Windows x64 via DevEco LLVM), Verify (ARM64 PE + .reloc +
0 SIMD/FP + Build 26200 ntoskrnl.exe exports), Sign & Package P3-B o1audio.sys:
  staging\p3_audio\out\jinghu\o1audio\{o1audio.sys, o1audio.inf, o1audio.cat}
  staging\p3_audio\out\dijun\o1audio\{o1audio.sys, o1audio.inf, o1audio.cat}
  staging\p3_audio\out\o1audioctl.exe
"""
import argparse
import hashlib
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parent
STAGING = ROOT.parent
TOOLS_DIR = STAGING / "p3_tools"
sys.path.insert(0, str(TOOLS_DIR))
import o1_cat_signer as signer

SRC_DIR = ROOT / "src"
SRC_C = SRC_DIR / "o1audio.c"
SRC_CTL_C = SRC_DIR / "o1audioctl.c"
SRC_INF = SRC_DIR / "o1audio.inf"
BUILD_DIR = ROOT / "build"
OUT_DIR = ROOT / "out"
BUILD_DIR.mkdir(parents=True, exist_ok=True)
OUT_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

REF_NTOS_EXE = Path(r"F:\WOA\jinghu_woa\v2_reboot\out\build\stock_p1\ntoskrnl.exe")
CACHED_NTOS_EXPORTS = TOOLS_DIR / "ntoskrnl_26200_exports.txt"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
IoAttachDeviceToDeviceStack
IoCreateDevice
IoCreateSymbolicLink
IoDeleteDevice
IoDeleteSymbolicLink
IoDetachDevice
IoRegisterShutdownNotification
IoUnregisterShutdownNotification
IofCallDriver
IofCompleteRequest
KeDelayExecutionThread
KeInitializeEvent
KeInitializeMutex
KeReleaseMutex
KeSetEvent
KeStallExecutionProcessor
KeWaitForSingleObject
MmAllocateContiguousMemorySpecifyCache
MmFreeContiguousMemorySpecifyCache
MmGetPhysicalAddress
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
ObReferenceObjectByHandle
PoCallDriver
PoStartNextPowerIrp
PsCreateSystemThread
PsTerminateSystemThread
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwWriteFile
"""

KERNEL32_DEF = """LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateFileW
DeviceIoControl
ExitProcess
GetCommandLineW
GetLastError
GetStdHandle
WriteFile
"""

HOST_TEST_C = r"""
#define O1AUDIO_HOST_TEST 1
#include "o1audio_smartpa.h"

int printf(const char *fmt, ...);
void ExitProcess(unsigned int code);

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        printf("[FAIL] %s (line %d)\n", (msg), __LINE__); \
        g_failures++; \
    } \
} while (0)

typedef struct {
    uint8_t  bus;
    uint8_t  addr7;
    uint32_t reg;
    uint32_t val;
    uint32_t is_write;
} I2cLogEntry;

typedef struct {
    uint32_t pa_devid[2][128];
    uint32_t pa_revid[2][128];
    uint32_t pa_irq1[2][128];
    uint32_t pa_vol[2][128];
    uint32_t pa_gain[2][128];
    uint32_t pa_pwr1[2][128];
    uint32_t pa_pwr2[2][128];
    uint32_t pa_hpf[2][128];
    uint32_t pa_vpbr[2][128];
    uint32_t pa_hiz[2][128];
    uint32_t pa_ipk[2][128];

    uint32_t codec_devid;
    uint32_t codec_revid;
    uint32_t codec_in_en;
    uint32_t codec_tx_en;
    uint32_t codec_out_en;
    uint32_t codec_micbias2;
    uint32_t codec_in1l_ctrl;

    uint8_t  hl_regs[32];
    uint32_t hl_bbm_step;
    uint32_t hl_bbm_delay_seen;
    uint32_t hl_bbm_valid_count;

    uint32_t total_delay_us;
    uint32_t mmio_bad_hits;
    uint32_t mmio_ok_hits;
    uint32_t forbidden_i2c_hits;
    uint32_t log_cnt;
    I2cLogEntry log[512];
} MockAudioHw;

static MockAudioHw g_hw;

static void mock_hw_reset(void) {
    volatile uint8_t *p = (volatile uint8_t *)&g_hw;
    for (size_t i = 0; i < sizeof(g_hw); ++i) p[i] = 0u;
    g_hw.codec_devid = CS47L92_DEVID_EXPECTED;
    g_hw.codec_revid = 0x0003u;
    g_hw.hl_regs[HL5281_REG_DEV_ID]    = 0x09u;
    g_hw.hl_regs[HL5281_REG_SW_ENABLE] = HL5281_EN_USB_DEFAULT;
    g_hw.hl_regs[HL5281_REG_SW_SELECT] = HL5281_SEL_USB_DEFAULT;
    g_hw.hl_regs[HL5281_REG_SW_STATUS1]= 0x05u;
}

static uint32_t mock_mmio_rd32(void *c, O1AudMmioBlock blk, uint32_t off) {
    MockAudioHw *h = (MockAudioHw *)c;
    if (!o1aud_mmio_offset_is_safe(blk, off)) { h->mmio_bad_hits++; return 0xDEAD0600u; }
    h->mmio_ok_hits++;
    return 0x12340000u | (off & 0xFFFFu);
}

static void mock_mmio_wr32(void *c, O1AudMmioBlock blk, uint32_t off, uint32_t val) {
    MockAudioHw *h = (MockAudioHw *)c;
    (void)val;
    if (!o1aud_mmio_offset_is_safe(blk, off)) { h->mmio_bad_hits++; return; }
    h->mmio_ok_hits++;
}

static int mock_i2c_rd8(void *c, uint8_t bus, uint8_t addr7, uint8_t reg, uint8_t *out) {
    MockAudioHw *h = (MockAudioHw *)c;
    if (bus == 13u && addr7 == O1AUD_I2C_ADDR_HL5281 && reg < 32u) {
        *out = h->hl_regs[reg];
        return 0;
    }
    return -1;
}

static int mock_i2c_wr8(void *c, uint8_t bus, uint8_t addr7, uint8_t reg, uint8_t val) {
    MockAudioHw *h = (MockAudioHw *)c;
    if (bus == 13u && addr7 == O1AUD_I2C_ADDR_HL5281 && reg < 32u) {
        h->hl_regs[reg] = val;
        if (reg == HL5281_REG_SW_ENABLE && val == HL5281_EN_BBM_OPEN) {
            h->hl_bbm_step = 1u;
            h->hl_bbm_delay_seen = 0u;
        } else if (reg == HL5281_REG_SW_SELECT && h->hl_bbm_step == 1u) {
            h->hl_bbm_step = 2u;
        } else if (reg == HL5281_REG_SW_ENABLE && h->hl_bbm_step == 2u && h->hl_bbm_delay_seen >= 55u) {
            h->hl_bbm_step = 3u;
            h->hl_bbm_valid_count++;
        }
        return 0;
    }
    return -1;
}

static int mock_i2c_rd32_be(void *c, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t *out) {
    MockAudioHw *h = (MockAudioHw *)c;
    if (bus == 2u && addr7 == O1AUD_I2C_ADDR_CS47L92) {
        if (reg32 == MADERA_REG_SW_RESET) { *out = h->codec_devid; return 0; }
        if (reg32 == MADERA_REG_HW_REV)   { *out = h->codec_revid; return 0; }
        *out = 0u;
        return 0;
    }
    if (bus < 2u && addr7 < 128u) {
        if (reg32 == CS35L_REG_DEVID)       { *out = h->pa_devid[bus][addr7]; return (*out != 0u) ? 0 : -1; }
        if (reg32 == CS35L43_REG_REVID || reg32 == CS35L45_REG_REVID) {
            *out = h->pa_revid[bus][addr7];
            return 0;
        }
        if (reg32 == CS35L_REG_IRQ1_STATUS1) { *out = h->pa_irq1[bus][addr7]; return 0; }
        *out = 0u;
        return 0;
    }
    h->forbidden_i2c_hits++;
    return -1;
}

static int mock_i2c_wr32_be(void *c, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t val) {
    MockAudioHw *h = (MockAudioHw *)c;
    if (h->log_cnt < 512u) {
        h->log[h->log_cnt].bus = bus;
        h->log[h->log_cnt].addr7 = addr7;
        h->log[h->log_cnt].reg = reg32;
        h->log[h->log_cnt].val = val;
        h->log[h->log_cnt].is_write = 1u;
        h->log_cnt++;
    }
    if (bus == 2u && addr7 == O1AUD_I2C_ADDR_CS47L92) {
        if (reg32 == MADERA_REG_INPUT_ENABLES)    h->codec_in_en = val;
        if (reg32 == MADERA_REG_AIF1_TX_ENABLES)  h->codec_tx_en = val;
        if (reg32 == MADERA_REG_OUTPUT_ENABLES_1) h->codec_out_en = val;
        if (reg32 == MADERA_REG_MIC_BIAS_CTRL_2)  h->codec_micbias2 = val;
        if (reg32 == MADERA_REG_IN1L_CONTROL)     h->codec_in1l_ctrl = val;
        return 0;
    }
    if (bus < 2u && addr7 < 128u) {
        if (reg32 == CS35L_REG_AMP_DIG_VOL_CTRL) h->pa_vol[bus][addr7] = val;
        if (reg32 == CS35L_REG_AMP_GAIN_CTRL)    h->pa_gain[bus][addr7] = val;
        if (reg32 == CS35L_REG_PWR_CTRL1)        h->pa_pwr1[bus][addr7] = val;
        if (reg32 == CS35L_REG_PWR_CTRL2)        h->pa_pwr2[bus][addr7] = val;
        if (reg32 == CS35L_REG_AMP_PCM_HPF_CTRL) h->pa_hpf[bus][addr7] = val;
        if (reg32 == CS35L_REG_VPBR_CFG)         h->pa_vpbr[bus][addr7] = val;
        if (reg32 == CS35L_REG_ASP_CONTROL3)     h->pa_hiz[bus][addr7] = val;
        if (reg32 == CS35L_REG_BSTCVRT_PEAK_CUR) h->pa_ipk[bus][addr7] = val;
        return 0;
    }
    h->forbidden_i2c_hits++;
    return -1;
}

static void mock_delay_us(void *c, uint32_t us) {
    MockAudioHw *h = (MockAudioHw *)c;
    h->total_delay_us += us;
    if (h->hl_bbm_step == 2u) h->hl_bbm_delay_seen += us;
}

static void make_mock_ops(O1AudOps *ops) {
    ops->ctx        = &g_hw;
    ops->mmio_rd32  = mock_mmio_rd32;
    ops->mmio_wr32  = mock_mmio_wr32;
    ops->i2c_rd8    = mock_i2c_rd8;
    ops->i2c_wr8    = mock_i2c_wr8;
    ops->i2c_rd32_be= mock_i2c_rd32_be;
    ops->i2c_wr32_be= mock_i2c_wr32_be;
    ops->gpio_set   = NULL;
    ops->delay_us   = mock_delay_us;
}

/* Test 1: PRJ-060 TrustZone MMIO Firewall & Per-Board I2C Allowlist */
static void test_prj060_and_i2c_allowlist(void) {
    mock_hw_reset();
    O1AudOps ops;
    make_mock_ops(&ops);

    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_PERI_CRG, 0x000u) == 1, "PERI_CRG +0x000 safe");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_PERI_CRG, 0x7FCu) == 1, "PERI_CRG +0x7FC safe");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_PERI_CRG, 0x800u) == 0, "PERI_CRG +0x800 PRJ-060 blocked");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_PERI_IOM, 0x800u) == 0, "PERI_IOM +0x800 PRJ-060 blocked");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_PERIL_IOC, 0x900u) == 0, "PERIL_IOC +0x900 PRJ-060 blocked");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_PERIR_IOC, 0x804u) == 0, "PERIR_IOC +0x804 PRJ-060 blocked");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_PERI_CRG, 0x002u) == 0, "Unaligned MMIO blocked");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_AUDIF, 0xFFCu) == 1, "AUDIF +0xFFC safe");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_AUDIF, 0x1000u) == 0, "AUDIF +0x1000 OOB blocked");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_AXI_DMAC, 0x3FFCu) == 1, "DMAC +0x3FFC safe");
    CHECK(o1aud_mmio_offset_is_safe(O1AUD_BLK_AXI_DMAC, 0x4000u) == 0, "DMAC +0x4000 OOB blocked");

    CHECK(o1aud_wr32(&ops, O1AUD_BLK_PERI_CRG, 0x800u, 0x1u) == O1AUD_ERR_PRJ060_BLOCKED, "o1aud_wr32 blocks >=0x800");
    CHECK(o1aud_rd32(&ops, O1AUD_BLK_PERI_CRG, 0x800u) == 0xDEAD0600u, "o1aud_rd32 blocks >=0x800");
    CHECK(g_hw.mmio_bad_hits == 0u, "Firewall prevented unsafe MMIO from reaching callback");
    CHECK(o1aud_wr32(&ops, O1AUD_BLK_PERI_CRG, 0x100u, 0x1u) == O1AUD_OK, "Safe PERI_CRG <0x800 succeeds");

    /* Per-board I2C Allowlist */
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_DIJUN, 0u, 0x40u) == 1, "dijun I2C0 0x40 PA allowed");
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_DIJUN, 0u, 0x42u) == 1, "dijun I2C0 0x42 PA allowed");
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_DIJUN, 0u, 0x43u) == 0, "dijun I2C0 0x43 CS40L26A haptic BLOCKED");
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_DIJUN, 1u, 0x42u) == 0, "dijun I2C1 disabled -> BLOCKED");
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_DIJUN, 2u, 0x75u) == 0, "dijun I2C2 0x75 buckboost2 BLOCKED");
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_JINGHU, 2u, 0x75u) == 0, "jinghu I2C2 0x75 buckboost2 BLOCKED");
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_JINGHU, 0u, 0x30u) == 1, "jinghu I2C0 0x30 CS35L45 allowed");
    CHECK(o1aud_i2c_target_is_allowed(O1AUDIO_TARGET_ID_JINGHU, 1u, 0x43u) == 1, "jinghu I2C1 0x43 CS35L43 allowed");

    printf("[PASS] PRJ-060 TrustZone MMIO firewall (<0x800) & per-board I2C allowlist verified\n");
}

/* Test 2: SmartPA Anti-Burn Guardrails on BOTH jinghu (8x PA) & dijun (2x PA) */
static void test_smartpa_antiburn_guardrails(void) {
    O1AudOps ops;
    make_mock_ops(&ops);

    /* --- jinghu (4x CS35L43 Woofers + 4x CS35L45 Tweeters) --- */
    mock_hw_reset();
    static O1AudState jst;
    o1aud_state_init(&jst, O1AUDIO_TARGET_ID_JINGHU);
    CHECK(jst.pa_count == 8u && jst.master_muted == 1u, "jinghu starts with 8 PAs & master_muted=1");

    g_hw.pa_devid[0][0x40] = CS35L43_DEVID_EXPECTED; g_hw.pa_revid[0][0x40] = 0xB2u;
    g_hw.pa_devid[0][0x41] = CS35L43_DEVID_EXPECTED; g_hw.pa_revid[0][0x41] = 0xB2u;
    g_hw.pa_devid[0][0x30] = CS35L45_DEVID_EXPECTED; g_hw.pa_revid[0][0x30] = 0xB0u;
    g_hw.pa_devid[0][0x31] = CS35L45_DEVID_EXPECTED; g_hw.pa_revid[0][0x31] = 0xB0u;
    g_hw.pa_devid[1][0x42] = CS35L43_DEVID_EXPECTED; g_hw.pa_revid[1][0x42] = 0xB2u;
    g_hw.pa_devid[1][0x43] = CS35L43_DEVID_EXPECTED; g_hw.pa_revid[1][0x43] = 0xB2u;
    g_hw.pa_devid[1][0x32] = CS35L45_DEVID_EXPECTED; g_hw.pa_revid[1][0x32] = 0xB0u;
    g_hw.pa_devid[1][0x33] = CS35L45_DEVID_EXPECTED; g_hw.pa_revid[1][0x33] = 0xB0u;

    for (uint32_t i = 0; i < jst.pa_count; ++i) {
        CHECK(o1aud_smartpa_init_one(&ops, &jst, i) == O1AUD_OK, "jinghu PA init succeeds");
        CHECK(jst.pa[i].present == 1u && jst.pa[i].muted == 1u && jst.pa[i].amp_enabled == 0u,
              "PA stays muted & powered down after init");
        CHECK(g_hw.pa_hpf[jst.pa[i].bus_id][jst.pa[i].addr7] == 1u, "PA DC HPF enabled");
        CHECK(g_hw.pa_vpbr[jst.pa[i].bus_id][jst.pa[i].addr7] == 1u, "PA VPBR brownout enabled");
        CHECK(g_hw.pa_hiz[jst.pa[i].bus_id][jst.pa[i].addr7] == 3u, "PA ASP SDOUT HiZ=3");
    }
    CHECK(jst.pa_present_mask == 0xFFu, "All 8 jinghu PAs detected");

    /* Attempt dangerous +12 dB (+96 eighth-dB) and analog_gain=20! */
    CHECK(o1aud_smartpa_set_volume(&ops, &jst, +96, 20u, 0, 0) == O1AUD_OK, "Clamped unmute succeeds");
    CHECK(jst.safety_clamp_hits > 0u, "Safety clamp hits recorded");
    for (uint32_t i = 0; i < jst.pa_count; ++i) {
        if (jst.pa[i].chip_type == O1AUDIO_PA_CS35L43_WOOFER) {
            CHECK(jst.pa[i].dig_vol_eighth_db == O1AUDIO_CS35L43_MAX_DIG_EIGHTH_DB,
                  "CS35L43 volume hard-clamped to -15.0 dB (-120)");
            CHECK(jst.pa[i].analog_gain == O1AUDIO_CS35L43_MAX_ANALOG_GAIN,
                  "CS35L43 analog gain hard-clamped to 6");
            CHECK(jst.pa[i].amp_enabled == 1u && jst.pa[i].muted == 0u, "CS35L43 woofer unmuted safely");
        } else {
            /* IRON LAW: ALL 4 CS35L45 tweeters MUST stay LOCKED MUTED & powered down! */
            CHECK(jst.pa[i].muted == 1u && jst.pa[i].amp_enabled == 0u &&
                  jst.pa[i].dig_vol_eighth_db == -1024 && jst.pa[i].analog_gain == 0u,
                  "CS35L45 tweeter LOCKED HARDWARE MUTED & standby!");
            CHECK(g_hw.pa_pwr1[jst.pa[i].bus_id][jst.pa[i].addr7] == 0u &&
                  g_hw.pa_pwr2[jst.pa[i].bus_id][jst.pa[i].addr7] == 0u,
                  "CS35L45 hardware PWR_CTRL1/2 remain 0");
        }
    }

    /* Inject thermal/OCP fault on WUL (I2C0 0x40) -> auto-mute ALL + refuse re-unmute! */
    g_hw.pa_irq1[0][0x40] = 0x00000004u; /* TEMP_ERR */
    CHECK(o1aud_smartpa_check_faults(&ops, &jst) == 1, "Fault watchdog detects TEMP_ERR");
    CHECK(jst.master_muted == 1u && jst.fault_auto_mute_cnt == 1u, "Fault triggered immediate auto-mute");
    for (uint32_t i = 0; i < jst.pa_count; ++i) {
        CHECK(jst.pa[i].muted == 1u && jst.pa[i].amp_enabled == 0u, "Every PA muted after fault");
        CHECK(g_hw.pa_pwr1[jst.pa[i].bus_id][jst.pa[i].addr7] == 0u, "Every PA GLOBAL_EN=0");
    }
    CHECK(o1aud_smartpa_set_volume(&ops, &jst, -144, 6u, 0, 0) == O1AUD_ERR_PA_FAULT,
          "Refuses unmute while hardware fault latched");

    /* --- dijun (2x CS35L43 @ 0x40 B + 0x42 T, haptic 0x43 untouched) --- */
    mock_hw_reset();
    static O1AudState dst;
    o1aud_state_init(&dst, O1AUDIO_TARGET_ID_DIJUN);
    CHECK(dst.pa_count == 2u && dst.micbias2_mv == 1800u, "dijun has 2 PAs & MICBIAS2=1.8V");
    g_hw.pa_devid[0][0x40] = CS35L43_DEVID_EXPECTED;
    g_hw.pa_devid[0][0x42] = CS35L43_DEVID_EXPECTED;
    CHECK(o1aud_smartpa_init_one(&ops, &dst, 0u) == O1AUD_OK, "dijun PA B init");
    CHECK(o1aud_smartpa_init_one(&ops, &dst, 1u) == O1AUD_OK, "dijun PA T init");
    /* Verify earpiece mode mutes Bottom (0) and caps Top (1) analog_gain <= 2 */
    CHECK(o1aud_smartpa_set_volume(&ops, &dst, -144, 6u, 0, 1) == O1AUD_OK, "dijun earpiece mode ok");
    CHECK(dst.pa[0].muted == 1u && dst.pa[0].amp_enabled == 0u, "dijun earpiece keeps Bottom PA muted");
    CHECK(dst.pa[1].muted == 0u && dst.pa[1].analog_gain <= 2u, "dijun earpiece caps Top PA analog gain <= 2");
    /* Verify BST_IPK ceiling */
    uint32_t clamp_cnt = 0u;
    CHECK(o1aud_clamp_bst_ipk(O1AUDIO_PA_CS35L43_WOOFER, 4000u, &clamp_cnt) == O1AUDIO_CS35L43_MAX_BST_IPK_MA,
          "CS35L43 BST_IPK clamped 4000mA -> 2500mA");
    CHECK(o1aud_clamp_bst_ipk(O1AUDIO_PA_CS35L45_TWEETER, 3000u, &clamp_cnt) == O1AUDIO_CS35L45_MAX_BST_IPK_MA,
          "CS35L45 BST_IPK clamped 3000mA -> 1600mA");
    /* Verify exit/unload mute-all */
    o1aud_smartpa_mute_all_and_powerdown(&ops, &dst);
    CHECK(dst.master_muted == 1u && dst.pa[0].amp_enabled == 0u && dst.pa[1].amp_enabled == 0u,
          "Exit mute_all powers down all PAs");
    CHECK(g_hw.forbidden_i2c_hits == 0u, "Zero forbidden I2C accesses");

    printf("[PASS] SmartPA anti-burn guardrails (jinghu 8x PA + tweeter mute lock + dijun 2x PA + fault auto-mute) verified\n");
}

/* Test 3: CS47L92 Madera Codec Mic Capture & HL5281/FSA4480 BBM + DP Alt-Mode Guard */
static void test_codec_and_hl5281_switch(void) {
    mock_hw_reset();
    O1AudOps ops;
    make_mock_ops(&ops);
    static O1AudState st;
    o1aud_state_init(&st, O1AUDIO_TARGET_ID_JINGHU);

    CHECK(o1aud_codec_probe_init(&ops, &st) == O1AUD_OK, "CS47L92 probe DEVID=0x6370 ok");
    CHECK(st.codec_present == 1u && g_hw.codec_out_en == 0u && g_hw.codec_in_en == 0u, "CS47L92 defaults muted");

    CHECK(o1aud_codec_set_mic(&ops, &st, O1AUDIO_MIC_ARRAY_QUAD) == O1AUD_OK, "Quad mic array route ok");
    CHECK(g_hw.codec_in_en == 0xF0u && g_hw.codec_tx_en == 0x0Fu, "All 4 ADC inputs & AIF1TX1..4 enabled");
    CHECK(g_hw.codec_micbias2 == 0x000001C1u, "jinghu MICBIAS2 configured for 2.8V");

    CHECK(o1aud_codec_set_mic(&ops, &st, O1AUDIO_MIC_WIRED_HEADSET) == O1AUD_OK, "Wired headset mic route ok");
    CHECK((g_hw.codec_in1l_ctrl & (1u << 15)) != 0u, "Wired headset selects IN1L Analog Mux B");

    CHECK(o1aud_codec_set_mic(&ops, &st, O1AUDIO_MIC_OFF) == O1AUD_OK, "Mic off succeeds");
    CHECK(g_hw.codec_in_en == 0u && g_hw.codec_tx_en == 0u, "Mic off powers down inputs & AIF1TX");

    /* HL5281 BBM Switch */
    CHECK(o1aud_hl5281_probe(&ops, &st) == O1AUD_OK, "HL5281 probe ok");
    CHECK(st.usbc_mode == O1AUDIO_USBC_MODE_USB_DEFAULT, "HL5281 starts in USB default mode");
    CHECK(o1aud_hl5281_set_mode(&ops, &st, O1AUDIO_USBC_MODE_ANALOG_CC1, 0) == O1AUD_OK, "HL5281 switch CC1 ok");
    CHECK(g_hw.hl_bbm_valid_count == 1u, "HL5281 obeyed Break-Before-Make (0x80 -> sel -> >=55us -> 0x9F)");
    CHECK(g_hw.hl_regs[HL5281_REG_SW_ENABLE] == HL5281_EN_ANALOG_AUDIO &&
          g_hw.hl_regs[HL5281_REG_SW_SELECT] == HL5281_SEL_ANALOG_CC1, "HL5281 CC1 regs programmed");

    /* Simulate o1dp.sys owning DP Alt-Mode (reg 0x04 == 0xF8) */
    g_hw.hl_regs[HL5281_REG_SW_ENABLE] = HL5281_EN_DP_ALT_MODE;
    CHECK(o1aud_hl5281_set_mode(&ops, &st, O1AUDIO_USBC_MODE_ANALOG_CC2, 0) == O1AUD_ERR_DP_ALT_ACTIVE,
          "HL5281 refuses to clobber active o1dp.sys DP Alt-Mode (0xF8)");
    CHECK(g_hw.hl_regs[HL5281_REG_SW_ENABLE] == HL5281_EN_DP_ALT_MODE, "DP Alt-Mode reg 0xF8 preserved intact");
    CHECK(o1aud_hl5281_set_mode(&ops, &st, O1AUDIO_USBC_MODE_USB_DEFAULT, 1) == O1AUD_OK,
          "Explicit force_override=1 transitions HL5281 back to USB default via BBM");
    CHECK(g_hw.hl_bbm_valid_count == 2u, "Second BBM sequence verified");

    printf("[PASS] CS47L92 codec/mic profiles & HL5281/FSA4480 BBM + DP Alt-Mode coexistence verified\n");
}

/* Test 4: PCM Ring Buffer Wrap-Around, DC Blocker, Peak Limiter & Integer Sine Generator */
static void test_pcm_ring_sanitizer_and_sine(void) {
    static uint8_t ring_mem[1024];
    static uint8_t src[600];
    static uint8_t dst[600];
    O1AudPcmRing r;
    o1aud_ring_init(&r, ring_mem, sizeof(ring_mem));

    for (uint32_t i = 0; i < sizeof(src); ++i) src[i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
    CHECK(o1aud_ring_write(&r, src, 600u) == 600u, "Write 600/1024 ok");
    CHECK(o1aud_ring_avail(&r) == 600u && o1aud_ring_free(&r) == 424u, "Avail/free exact");
    /* Overflow write clamps to remaining 424B and increments xruns */
    CHECK(o1aud_ring_write(&r, src, 600u) == 424u && r.xruns == 1u, "Overflow clamped + xrun incremented");
    CHECK(o1aud_ring_read(&r, dst, 600u) == 600u, "Read first 600B ok");
    for (uint32_t i = 0; i < 600u; ++i) {
        if (dst[i] != src[i]) { CHECK(0, "Ring FIFO byte mismatch before wrap"); break; }
    }
    /* Write 500B wrapping across 1024B boundary */
    CHECK(o1aud_ring_write(&r, src, 500u) == 500u, "Wrap-around write 500B ok");
    CHECK(o1aud_ring_read(&r, dst, 424u) == 424u, "Drain second chunk");
    CHECK(o1aud_ring_read(&r, dst, 500u) == 500u, "Read wrapped 500B chunk");
    for (uint32_t i = 0; i < 500u; ++i) {
        if (dst[i] != src[i]) { CHECK(0, "Ring FIFO byte mismatch after wrap"); break; }
    }
    CHECK(o1aud_ring_avail(&r) == 0u, "Ring completely drained");
    CHECK(o1aud_ring_read(&r, dst, 16u) == 0u && r.xruns == 2u, "Underrun returns 0 + xrun incremented");

    /* Constant-DC rail rejection (anti-burn!) */
    O1AudPcmSanitizer san;
    o1aud_sanitizer_init(&san, O1AUDIO_SAFE_PCM_PEAK_PLAYBACK);
    static int16_t pcm[1024]; /* 512 stereo frames */
    for (uint32_t i = 0; i < 1024u; ++i) pcm[i] = 20000; /* lethal DC rail! */
    uint32_t clamped = 0u;
    CHECK(o1aud_sanitize_stereo_pcm16(&san, pcm, 512u, &clamped) == O1AUD_ERR_DC_REJECTED,
          "Constant-DC rail rejected with O1AUD_ERR_DC_REJECTED");
    CHECK(san.dc_blocked_blocks == 1u && pcm[0] == 0 && pcm[1023] == 0,
          "Rejected DC buffer completely zeroed");

    /* Peak limiter clamping on loud alternating waveform */
    for (uint32_t i = 0; i < 512u; ++i) {
        int16_t v = (i & 1u) ? 30000 : -30000;
        pcm[i * 2u] = v;
        pcm[i * 2u + 1u] = v;
    }
    CHECK(o1aud_sanitize_stereo_pcm16(&san, pcm, 512u, &clamped) == O1AUD_OK, "AC sanitize ok");
    CHECK(clamped > 0u, "Loud AC samples clamped");
    for (uint32_t i = 0; i < 1024u; ++i) {
        int32_t a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (a > O1AUDIO_SAFE_PCM_PEAK_PLAYBACK) { CHECK(0, "Peak exceeded O1AUDIO_SAFE_PCM_PEAK_PLAYBACK"); break; }
    }

    /* Integer Q15 safe sine generator (440 Hz, 100ms @ 48kHz = 4800 frames, peak request 30000 clamped to 4096) */
    static int16_t sine_buf[4800 * 2];
    int32_t max_abs = 0, dc_mean = 0;
    o1aud_gen_safe_sine_stereo(sine_buf, 4800u, 48000u, 440u, 30000u, &max_abs, &dc_mean);
    CHECK(max_abs > 3800 && max_abs <= O1AUDIO_SAFE_PCM_PEAK_SELFTEST,
          "Safe sine amplitude hard-clamped <= 4096 (-18 dBFS)");
    CHECK(dc_mean >= -2 && dc_mean <= 2, "Safe sine DC mean near zero (|mean| <= 2)");
    CHECK(sine_buf[0] == 0 && sine_buf[4799 * 2] == 0, "Soft fade-in & fade-out start/end at exact 0");

    printf("[PASS] PCM ring wrap-around, DC rail rejection, peak limiter & zero-DC integer sine verified (max=%d dc=%d)\n",
           max_abs, dc_mean);
}

void mainCRTStartup(void) {
    test_prj060_and_i2c_allowlist();
    test_smartpa_antiburn_guardrails();
    test_codec_and_hl5281_switch();
    test_pcm_ring_sanitizer_and_sine();
    if (g_failures != 0) {
        printf("[FAIL] Total failures: %d\n", g_failures);
        ExitProcess(1);
    }
    printf("[ALL PASS] o1audio host unit tests 100%% passed!\n");
    ExitProcess(0);
}
"""


def run(cmd, **kw):
    res = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if res.returncode != 0:
        print("FAILED:", " ".join(map(str, cmd)))
        if res.stdout:
            print(res.stdout)
        if res.stderr:
            print(res.stderr)
        sys.exit(res.returncode)
    return res


def load_ntos_exports() -> set[str]:
    if REF_NTOS_EXE.exists():
        try:
            out = subprocess.check_output(
                [str(LLVM_READOBJ), "--coff-exports", str(REF_NTOS_EXE)],
                stderr=subprocess.DEVNULL, text=True,
            )
            exps = set()
            for line in out.splitlines():
                s = line.strip()
                if s.startswith("Name:"):
                    exps.add(s.split(":", 1)[1].strip())
            if exps:
                return exps
        except Exception:
            pass
    if CACHED_NTOS_EXPORTS.exists():
        return {l.strip() for l in CACHED_NTOS_EXPORTS.read_text(encoding="utf-8").splitlines() if l.strip()}
    raise RuntimeError("Missing both Build 26200 ntoskrnl.exe and cached export list!")


def read_imports(pe_path: Path) -> dict[str, set[str]]:
    out = run([str(LLVM_READOBJ), "--coff-imports", str(pe_path)]).stdout
    imps: dict[str, set[str]] = {}
    cur = None
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("Name:"):
            cur = s.split(":", 1)[1].strip().lower()
            imps.setdefault(cur, set())
        elif s.startswith("Symbol:") and cur is not None:
            sym = s.split(":", 1)[1].strip().split()[0]
            imps[cur].add(sym)
    return imps


def verify_pe_and_zero_simd(sys_path: Path, ntos_exps: set[str]) -> None:
    hdr = run([str(LLVM_READOBJ), "--file-headers", str(sys_path)]).stdout
    if "IMAGE_FILE_MACHINE_ARM64" not in hdr:
        raise RuntimeError(f"{sys_path.name}: not ARM64 PE")
    m = re.search(r"BaseRelocationTableSize:\s*(0x[0-9A-Fa-f]+|\d+)", hdr)
    reloc_sz = int(m.group(1), 0) if m else 0
    if reloc_sz <= 0:
        raise RuntimeError(f"{sys_path.name}: BaseRelocationTableSize == 0 (missing /dll .reloc!)")

    imps = read_imports(sys_path)
    allowed_dlls = {"ntoskrnl.exe"}
    if not set(imps.keys()).issubset(allowed_dlls):
        raise RuntimeError(f"{sys_path.name}: unexpected import DLLs {imps.keys()}")
    missing = imps.get("ntoskrnl.exe", set()) - ntos_exps
    if missing:
        raise RuntimeError(f"{sys_path.name}: unresolved ntoskrnl.exe exports: {sorted(missing)}")

    dis = run([str(LLVM_OBJDUMP), "-d", str(sys_path)]).stdout
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fsub|fmul|fdiv|movi|ld1|st1|cnt|uzp|zip|dup|tbl)\b")
    bad = []
    for line in dis.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t", 2)
        if len(parts) < 3:
            continue
        insn = parts[1].strip() + " " + parts[2].strip()
        if simd_re.search(insn):
            bad.append(line.strip())
    if bad:
        raise RuntimeError(f"{sys_path.name}: found {len(bad)} SIMD/FP instructions: {bad[:5]}")

    print(f"[PASS] {sys_path.name}: ARM64 PE, .reloc={reloc_sz}B, 0 SIMD/FP, "
          f"{len(imps['ntoskrnl.exe'])} ntoskrnl imports verified")


def run_host_tests() -> None:
    ht_dir = BUILD_DIR / "host_test"
    ht_dir.mkdir(parents=True, exist_ok=True)
    test_c = ht_dir / "test_o1audio.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")

    (ht_dir / "msvcrt.def").write_text("LIBRARY msvcrt.dll\nEXPORTS\nprintf\n", encoding="ascii")
    (ht_dir / "k32.def").write_text("LIBRARY kernel32.dll\nEXPORTS\nExitProcess\n", encoding="ascii")
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:x64", f"/def:{ht_dir/'msvcrt.def'}",
         f"/out:{ht_dir/'m.dll'}", f"/implib:{ht_dir/'msvcrt.lib'}"])
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:x64", f"/def:{ht_dir/'k32.def'}",
         f"/out:{ht_dir/'k.dll'}", f"/implib:{ht_dir/'k32.lib'}"])
    run([str(CLANG), "--target=x86_64-pc-windows-msvc", "-O2", "-ffreestanding",
         "-fno-stack-protector", "-fno-stack-check", "-mno-stack-arg-probe",
         "-Wall", "-Wextra", "-Werror",
         f"-I{SRC_DIR}", "-c", str(test_c), "-o", str(ht_dir / "test_o1audio.obj")])
    test_exe = ht_dir / "test_o1audio.exe"
    run([str(LLD_LINK), "/nodefaultlib", "/subsystem:console", "/entry:mainCRTStartup", "/machine:x64",
         str(ht_dir / "test_o1audio.obj"), str(ht_dir / "msvcrt.lib"), str(ht_dir / "k32.lib"),
         f"/out:{test_exe}"])
    out = run([str(test_exe)]).stdout.strip()
    print(out)


def build_target(target: str, ntos_lib: Path, ntos_exps: set[str], skip_sign: bool) -> None:
    macro = "-DO1AUDIO_TARGET_JINGHU=1" if target == "jinghu" else "-DO1AUDIO_TARGET_DIJUN=1"
    obj = BUILD_DIR / f"o1audio_{target}.obj"
    raw_sys = BUILD_DIR / f"o1audio_{target}_unsigned.sys"
    pkg_dir = OUT_DIR / target / "o1audio"
    pkg_dir.mkdir(parents=True, exist_ok=True)

    run([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-mgeneral-regs-only", "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror", macro, f"-I{SRC_DIR}",
        "-c", str(SRC_C), "-o", str(obj),
    ])
    run([
        str(LLD_LINK), "/dll", "/driver", "/nodefaultlib",
        "/subsystem:native", "/entry:DriverEntry", "/machine:arm64", "/base:0x140000000",
        str(obj), str(ntos_lib), f"/out:{raw_sys}",
    ])
    verify_pe_and_zero_simd(raw_sys, ntos_exps)

    out_sys = pkg_dir / "o1audio.sys"
    out_inf = pkg_dir / "o1audio.inf"
    out_cat = pkg_dir / "o1audio.cat"
    out_sys.write_bytes(raw_sys.read_bytes())

    inf_txt = SRC_INF.read_text(encoding="utf-8")
    if target == "jinghu":
        inf_txt = inf_txt.replace(
            "XRING O1 Audio Subsystem (SmartPA + CS47L92 + HL5281)",
            "Xiaomi Pad 7 Ultra Audio Subsystem (8x SmartPA + CS47L92 + HL5281)",
        )
    else:
        inf_txt = inf_txt.replace(
            "XRING O1 Audio Subsystem (SmartPA + CS47L92 + HL5281)",
            "Xiaomi 15S Pro Audio Subsystem (2x CS35L43 + CS47L92 + HL5281)",
        )
    out_inf.write_bytes(inf_txt.replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8"))

    if not skip_sign:
        signer.sign_authenticode_sha256(out_sys)
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
        print(f"[OK] {target}/o1audio.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
        print(f"[OK] {target}/o1audio.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")
    else:
        print(f"[OK-UNSIGNED] {target}/o1audio.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")


def build_ctl() -> None:
    k32_def = BUILD_DIR / "kernel32.def"
    k32_lib = BUILD_DIR / "kernel32.lib"
    k32_def.write_text(KERNEL32_DEF, encoding="ascii")
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
         f"/def:{k32_def}", f"/out:{BUILD_DIR/'k32_dummy.dll'}", f"/implib:{k32_lib}"])
    obj = BUILD_DIR / "o1audioctl.obj"
    out_exe = OUT_DIR / "o1audioctl.exe"
    run([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror", f"-I{SRC_DIR}",
        "-c", str(SRC_CTL_C), "-o", str(obj),
    ])
    run([
        str(LLD_LINK), "/nodefaultlib", "/subsystem:console",
        "/entry:o1audioctl_entry", "/machine:arm64",
        str(obj), str(k32_lib), f"/out:{out_exe}",
    ])
    hdr = run([str(LLVM_READOBJ), "--file-headers", str(out_exe)]).stdout
    if "IMAGE_FILE_MACHINE_ARM64" not in hdr:
        raise RuntimeError("o1audioctl.exe is not ARM64 PE")
    imps = read_imports(out_exe)
    if set(imps.keys()) != {"kernel32.dll"}:
        raise RuntimeError(f"Unexpected o1audioctl.exe imports: {imps}")
    print(f"[OK] o1audioctl.exe ({out_exe.stat().st_size} B) imports={sorted(imps['kernel32.dll'])} sha256={hashlib.sha256(out_exe.read_bytes()).hexdigest()}")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--skip-sign", action="store_true", help="Skip Authenticode & .cat signing")
    args = ap.parse_args()

    run_host_tests()
    ntos_exps = load_ntos_exports()

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
         f"/def:{ntos_def}", f"/out:{BUILD_DIR/'ntos_dummy.dll'}", f"/implib:{ntos_lib}"])

    build_target("jinghu", ntos_lib, ntos_exps, args.skip_sign)
    build_target("dijun", ntos_lib, ntos_exps, args.skip_sign)
    build_ctl()


if __name__ == "__main__":
    main()
