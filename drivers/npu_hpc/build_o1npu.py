#!/usr/bin/env python3
r"""
Build, native Windows x64 host-test (PRJ-060 firewall, LPIS hwspinlock #83, LPIS_ACTRL +0x7B8,
VoteMng M3 power & M2 5-OPP math, ARM SMMUv3 IDR verification, hpc_mbox IPCM channel validation,
VirtIO split vring 8-descriptor ring lifecycle, and ABI v1 struct layout assertions),
verify PE ARM64 + .reloc (BaseRelocationTableSize > 0) + PE CheckSum, verify 0 SIMD/FP instructions,
verify 100% Build 26200 ntoskrnl.exe exports, sign with O1TestSign, and build CAT for P1-B dual-device
XRING O1 NPU driver (o1npu.sys v1.0.1.1 + o1npuctl.exe):
  staging\p1_npu\out\jinghu\o1npu\{o1npu.sys, o1npu.inf, o1npu.cat}
  staging\p1_npu\out\dijun\o1npu\{o1npu.sys, o1npu.inf, o1npu.cat}
  staging\p1_npu\out\o1npuctl.exe
"""
import argparse
import hashlib
import re
import struct
import subprocess
import sys
from pathlib import Path

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import o1_cat_signer as signer

ROOT = SCRIPT_DIR.parent
SRC_DIR = ROOT / "src"
OUT_DIR = ROOT / "out"
BUILD_DIR = ROOT / "build"
OUT_DIR.mkdir(parents=True, exist_ok=True)
BUILD_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

REF_NTOS_EXE = Path(r"F:\WOA\jinghu_woa\v2_reboot\out\build\stock_p1\ntoskrnl.exe")
FALLBACK_NTOS_EXPORTS = SCRIPT_DIR / "ntoskrnl_26200_exports.txt"

DEVICES = [
    ("jinghu", 1, SRC_DIR / "o1npu_jinghu.inf"),
    ("dijun",  2, SRC_DIR / "o1npu_dijun.inf"),
]

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
IoAttachDeviceToDeviceStack
IoCreateDevice
IoCreateSymbolicLink
IoDeleteDevice
IoDeleteSymbolicLink
IoDetachDevice
IofCallDriver
IofCompleteRequest
KeDelayExecutionThread
KeInitializeEvent
KeInitializeMutex
KeReleaseMutex
KeRevertToUserGroupAffinityThread
KeSetEvent
KeSetSystemGroupAffinityThread
KeStallExecutionProcessor
KeWaitForSingleObject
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
Sleep
WriteFile
"""

HOST_TEST_C = r"""
#define O1NPU_HOST_TEST 1
#include "o1npu.c"

/* Minimal freestanding Win64 console test harness (zero libc / zero WSL dependency) */
typedef int32_t  BOOL;
typedef uint32_t DWORD;
typedef void    *HANDLE;

#define STD_OUTPUT_HANDLE ((DWORD)-11)

__declspec(dllimport) HANDLE GetStdHandle(DWORD);
__declspec(dllimport) BOOL   WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) void   ExitProcess(uint32_t);

static HANDLE g_out;

static void t_puts(const char *s) {
    DWORD n = 0, w = 0;
    while (s[n]) ++n;
    WriteFile(g_out, s, n, &w, NULL);
}

static void t_fail(const char *expr, int line) {
    t_puts("[FAIL] Assertion failed: ");
    t_puts(expr);
    t_puts(" @ line ");
    char buf[16], tmp[16];
    int p = 0, k = 0, v = line;
    if (v == 0) buf[p++] = '0';
    else {
        while (v > 0) { tmp[k++] = (char)('0' + (v % 10)); v /= 10; }
        while (k > 0) buf[p++] = tmp[--k];
    }
    buf[p] = '\0';
    t_puts(buf);
    t_puts("\r\n");
    ExitProcess(1U);
}

#define CHECK(cond) do { if (!(cond)) t_fail(#cond, __LINE__); } while (0)

static void test_abi_layouts(void) {
    CHECK(sizeof(O1NPU_INFO) == 128U);
    CHECK(sizeof(O1NPU_TELEMETRY) == 88U);
    CHECK(sizeof(O1NPU_POWER_REQ) == 16U);
    CHECK(sizeof(O1NPU_POWER_REPLY) == 16U);
    CHECK(sizeof(O1NPU_FREQ_REQ) == 16U);
    CHECK(sizeof(O1NPU_FREQ_REPLY) == 16U);
    CHECK(sizeof(O1NPU_MBOX_REQ) == 76U);
    CHECK(sizeof(O1NPU_MBOX_REPLY) == 76U);
    CHECK(sizeof(O1NPU_VDSP_REQ) == 16U);
    CHECK(sizeof(O1NPU_VDSP_REPLY) == 24U);
    CHECK(sizeof(O1NPU_TASK_SUBMIT) == 80U);
    CHECK(sizeof(O1NPU_TASK_REPLY) == 32U);
    CHECK(sizeof(O1NPU_SELFTEST_REPLY) == 48U);
    CHECK(sizeof(O1NPU_POWER_PROBE_REPLY) == 64U);
    t_puts("[PASS] O1NPU ABI v1 struct sizes & layouts (14 structs) verified\r\n");
}

static void test_prj060_firewall(void) {
    /* Verified NS-EL1 whitelisted NPU/HPC control blocks */
    CHECK(o1npu_is_phys_addr_allowed(XRING_NPU_VOTE_MNG_BASE, XRING_VM_M3_VOTE_REG(1U), 4U) == 1);
    CHECK(o1npu_is_phys_addr_allowed(XRING_NPU_VOTE_MNG_BASE, XRING_VM_M2_MAX_VOTE_REG(5U, 2U), 4U) == 1);
    CHECK(o1npu_is_phys_addr_allowed(XRING_LPIS_HWSPINLOCK_BASE, 0x00CU, 4U) == 1);
    CHECK(o1npu_is_phys_addr_allowed(XRING_LPIS_ACTRL_BASE, XRING_LPIS_ACTRL_NPU_USAGE, 4U) == 1);
    CHECK(o1npu_is_phys_addr_allowed(XRING_NPU_SMMU_BASE, ARM_SMMU_REG_IDR0, 4U) == 1);
    CHECK(o1npu_is_phys_addr_allowed(XRING_NPU_SMMU_BASE, ARM_SMMU_REG_GERROR, 4U) == 1);
    CHECK(o1npu_is_phys_addr_allowed(XRING_HPC_MBOX_BASE, HPC_IPCM_SEND(HPC_MBOX_CH_MCU_TX), 4U) == 1);
    CHECK(o1npu_is_phys_addr_allowed(XRING_HPC_MBOX_BASE, HPC_IPCM_NDAT(HPC_MBOX_CH_VDSP_TX, 7U), 4U) == 1);

    /* PRJ-060 Hard Redlines: MUST BLOCK all Secure CRG / >= +0x800 / unaligned / unknown */
    CHECK(o1npu_is_phys_addr_allowed(0xE9C64000ULL, 0x000U, 4U) == 0); /* NPU Secure CRG */
    CHECK(o1npu_is_phys_addr_allowed(0xE9C64000ULL, 0x800U, 4U) == 0); /* NPU CRG >= +0x800 ESR=0x96000010 */
    CHECK(o1npu_is_phys_addr_allowed(0xE9C64000ULL, 0xC00U, 4U) == 0);
    CHECK(o1npu_is_phys_addr_allowed(0xE9E01000ULL, 0x000U, 4U) == 0); /* GPU CRG */
    CHECK(o1npu_is_phys_addr_allowed(0xE9E01000ULL, 0x800U, 4U) == 0);
    CHECK(o1npu_is_phys_addr_allowed(0xEC001000ULL, 0x800U, 4U) == 0); /* PERI_CRG >= +0x800 */
    CHECK(o1npu_is_phys_addr_allowed(0xE9E03000ULL, 0x800U, 4U) == 0); /* LPCTRL_GPU >= +0x800 */
    CHECK(o1npu_is_phys_addr_allowed(XRING_HPC_MBOX_BASE, 0x002U, 4U) == 0); /* unaligned */
    CHECK(o1npu_is_phys_addr_allowed(XRING_HPC_MBOX_BASE, 0xFFEU, 4U) == 0); /* page overrun */
    CHECK(o1npu_is_phys_addr_allowed(0xDEADBEE0ULL, 0x000U, 4U) == 0);       /* unknown PA */
    t_puts("[PASS] PRJ-060 TrustZone firewall guard verified (NPU/GPU/PERI/LPCTRL forbidden zones blocked)\r\n");
}

static void test_hwspinlock_and_lpis_actrl(void) {
    O1NPU_HWLOCK_SPEC sp;
    /* Global lock 0x53 (83) -> LPIS local 11 -> grp 1, bit 3, ACPU MID=3 */
    CHECK(o1npu_hwlock_compute(XRING_HPC_HWLOCK_GLOBAL_ID, XRING_HWLOCK_ACPU_MID, &sp) == 0);
    CHECK(sp.req_off   == 0x00CU);
    CHECK(sp.mid_h_off == 0x010U);
    CHECK(sp.mid_l_off == 0x014U);
    CHECK(sp.req_val   == 0x00000803U);
    CHECK(sp.clr_val   == 0x00080003U);
    CHECK(sp.use_mid_h == 0U);
    CHECK(sp.mid_shift == 24U);

    /* Lock with bit >= 4 uses MID_H */
    CHECK(o1npu_hwlock_compute(72U + 4U, 3U, &sp) == 0);
    CHECK(sp.req_off == 0x000U && sp.use_mid_h == 1U && sp.mid_shift == 0U);

    /* Out-of-bank IDs rejected */
    CHECK(o1npu_hwlock_compute(71U, 3U, &sp) != 0);
    CHECK(o1npu_hwlock_compute(112U, 3U, &sp) != 0);
    CHECK(o1npu_hwlock_compute(83U, 0x100U, &sp) != 0);

    /* LPIS_ACTRL +0x7B8 usage status codec */
    CHECK(o1npu_decode_usage_status(0x00000000U) == XRING_NPU_USAGE_IDLE);
    CHECK(o1npu_decode_usage_status(0x00000004U) == XRING_NPU_USAGE_ACPU);
    CHECK(o1npu_decode_usage_status(0x0000000CU) == 3U);
    CHECK(o1npu_encode_usage_write(XRING_NPU_USAGE_IDLE) == 0x000C0000U);
    CHECK(o1npu_encode_usage_write(XRING_NPU_USAGE_ACPU) == 0x000C0004U);
    CHECK(o1npu_decode_usage_status(o1npu_encode_usage_write(XRING_NPU_USAGE_ACPU)) == XRING_NPU_USAGE_ACPU);
    t_puts("[PASS] LPIS hwspinlock #83 math & LPIS_ACTRL +0x7B8 usage codec verified\r\n");
}

static void test_votemng_m3_m2_and_smmu(void) {
    /* Mode 3 power domains */
    uint32_t arb = 0U;
    CHECK(o1npu_m3_domain_to_arb(O1NPU_PWR_DOMAIN_SUBSYS, &arb) == 0 && arb == 1U);
    CHECK(XRING_VM_M3_VOTE_REG(arb) == 0x7A0U && XRING_VM_M3_ACK_REG(arb) == 0x7A4U);
    CHECK(o1npu_m3_domain_to_arb(O1NPU_PWR_DOMAIN_VDSP, &arb) == 0 && arb == 2U);
    CHECK(XRING_VM_M3_VOTE_REG(arb) == 0x7B0U && XRING_VM_M3_ACK_REG(arb) == 0x7B4U);
    CHECK(o1npu_m3_domain_to_arb(O1NPU_PWR_DOMAIN_OCM, &arb) == 0 && arb == 6U);
    CHECK(XRING_VM_M3_VOTE_REG(arb) == 0x7F0U && XRING_VM_M3_ACK_REG(arb) == 0x7F4U);
    CHECK(o1npu_m3_domain_to_arb(O1NPU_PWR_DOMAIN_SUBSYS | O1NPU_PWR_DOMAIN_VDSP, &arb) != 0);
    CHECK(o1npu_m3_vote_word(0U, 1) == 0x00010001U);
    CHECK(o1npu_m3_vote_word(0U, 0) == 0x00010000U);
    CHECK(o1npu_m3_vote_word(8U, 1) == 0U);

    /* Mode 2 npu_freq (arb=5, ch_num=9) register offsets & 5 OPPs */
    CHECK(XRING_VM_M2_MAX_RES_REG(XRING_NPU_M2_ARB_FREQ) == 0x4D8U);
    CHECK(XRING_VM_M2_MIN_RES_REG(XRING_NPU_M2_ARB_FREQ) == 0x4DCU);
    CHECK(XRING_VM_M2_DMD_RES_REG(XRING_NPU_M2_ARB_FREQ) == 0x4E0U);
    CHECK(XRING_VM_M2_MIN_VOTE_REG(XRING_NPU_M2_ARB_FREQ, XRING_NPU_M2_MIN_CH) == 0x4E8U);
    CHECK(XRING_VM_M2_MAX_VOTE_REG(XRING_NPU_M2_ARB_FREQ, XRING_NPU_M2_MAX_CH) == 0x4FCU);

    CHECK(o1npu_freq_is_valid_opp(177U) == 1);
    CHECK(o1npu_freq_is_valid_opp(355U) == 1);
    CHECK(o1npu_freq_is_valid_opp(538U) == 1);
    CHECK(o1npu_freq_is_valid_opp(855U) == 1);
    CHECK(o1npu_freq_is_valid_opp(1200U) == 1);
    CHECK(o1npu_freq_is_valid_opp(0U) == 0);
    CHECK(o1npu_freq_is_valid_opp(999U) == 0);
    CHECK(o1npu_freq_is_valid_opp(1392U) == 0);
    CHECK(o1npu_m2_decode_mhz(1200U << 9U) == 1200U);
    CHECK(o1npu_m2_encode_vote(855U) == (0x00010000U | 855U));

    /* ARM SMMUv3 IDR0/1/3/5 signature checker */
    CHECK(o1npu_smmu_verify_idrs(0x080F7E0FU, 0x0E739D08U, 0x0000003CU, 0x00200072U) == 1);
    CHECK(o1npu_smmu_verify_idrs(0x080F7E0EU, 0x0E739D08U, 0x0000003CU, 0x00200072U) == 0);
    CHECK(o1npu_smmu_verify_idrs(0x080F7E0FU, 0x0E739D09U, 0x0000003CU, 0x00200072U) == 0);
    CHECK(o1npu_smmu_verify_idrs(0x080F7E0FU, 0x0E739D08U, 0x0000003DU, 0x00200072U) == 0);
    CHECK(o1npu_smmu_verify_idrs(0x080F7E0FU, 0x0E739D08U, 0x0000003CU, 0x00200073U) == 0);
    t_puts("[PASS] VoteMng M3 power / M2 5-OPP (177..1200 MHz) & SMMUv3 IDR signature verified\r\n");
}

static void test_mbox_and_vring(void) {
    /* hpc_mbox IPCM register offsets & channel allowlists */
    CHECK(HPC_IPCM_SR(0x0AU) == 0x280U && HPC_IPCM_SEND(0x0AU) == 0x2A0U);
    CHECK(HPC_IPCM_DAT(0x0AU, 0U) == 0x2A4U && HPC_IPCM_DAT(0x0AU, 5U) == 0x2B8U);
    CHECK(HPC_IPCM_RIS(2U) == 0x814U && HPC_IPCM_RIS(4U) == 0x824U);
    CHECK(HPC_IPCM_NDAT(0x11U, 7U) == 0xC3CU);

    CHECK(o1npu_mbox_validate_tx(HPC_MBOX_CH_MCU_TX,  HPC_MBOX_CH_MCU_TX_DST,  HPC_MBOX_CH_MCU_TX_ACK,  6U)  == 0);
    CHECK(o1npu_mbox_validate_tx(HPC_MBOX_CH_MDR_TX,  HPC_MBOX_CH_MDR_TX_DST,  HPC_MBOX_CH_MDR_TX_ACK,  14U) == 0);
    CHECK(o1npu_mbox_validate_tx(HPC_MBOX_CH_VDSP_TX, HPC_MBOX_CH_VDSP_TX_DST, HPC_MBOX_CH_VDSP_TX_ACK, 14U) == 0);
    CHECK(o1npu_mbox_validate_tx(0x00U, 0U, 2U, 4U) != 0);   /* RX channel forbidden for TX */
    CHECK(o1npu_mbox_validate_tx(0x0AU, 0U, 2U, 0U) != 0);   /* 0 words invalid */
    CHECK(o1npu_mbox_validate_tx(0x0AU, 0U, 2U, 15U) != 0);  /* >14 words invalid */
    CHECK(o1npu_mbox_validate_rx(HPC_MBOX_CH_MCU_RX)  == 0);
    CHECK(o1npu_mbox_validate_rx(HPC_MBOX_CH_MDR_RX)  == 0);
    CHECK(o1npu_mbox_validate_rx(HPC_MBOX_CH_VDSP_RX) == 0);
    CHECK(o1npu_mbox_validate_rx(HPC_MBOX_CH_MCU_TX)  != 0);

    /* VirtIO split vring 8-descriptor queue full/complete/wraparound test */
    static O1NPU_VRING_QUEUE q;
    o1npu_vring_init(&q);
    uint8_t msg[16];
    for (uint32_t i = 0U; i < 16U; ++i) msg[i] = (uint8_t)(0x40U + i);

    uint32_t idxs[HPC_VRING_DESC_NUM];
    uint32_t csum0 = o1npu_crc32_simple(msg, 16U);
    for (uint32_t i = 0U; i < HPC_VRING_DESC_NUM; ++i) {
        uint64_t tid = 0ULL;
        uint32_t cs  = 0U;
        CHECK(o1npu_vring_enqueue(&q, msg, 16U, &idxs[i], &tid, &cs) == 0);
        CHECK(idxs[i] == i && tid == (uint64_t)(i + 1U) && cs == csum0);
        CHECK(q.desc[i].addr == (uint64_t)HPC_IOVA_RVQUEUEMEM + (uint64_t)i * 64ULL);
    }
    /* 9th enqueue MUST fail (queue full) */
    {
        uint32_t d = 0U, cs = 0U; uint64_t tid = 0ULL;
        CHECK(o1npu_vring_enqueue(&q, msg, 16U, &d, &tid, &cs) != 0);
        /* Oversized >48B payload MUST fail */
        CHECK(o1npu_vring_enqueue(&q, msg, 49U, &d, &tid, &cs) != 0);
    }
    /* Complete all 8 slots */
    for (uint32_t i = 0U; i < HPC_VRING_DESC_NUM; ++i) {
        CHECK(o1npu_vring_complete_one(&q, idxs[i], 16U) == 0);
    }
    CHECK(q.inflight == 0U && q.avail.idx == 8U && q.used.idx == 8U);
    /* Double-complete MUST fail */
    CHECK(o1npu_vring_complete_one(&q, 0U, 16U) != 0);

    /* Wraparound across 20 sequential tasks */
    for (uint32_t n = 0U; n < 20U; ++n) {
        uint32_t d = 0U, cs = 0U; uint64_t tid = 0ULL;
        msg[0] = (uint8_t)n;
        CHECK(o1npu_vring_enqueue(&q, msg, 16U, &d, &tid, &cs) == 0);
        CHECK(o1npu_crc32_simple(q.payload_pool[d], 16U) == cs);
        CHECK(o1npu_vring_complete_one(&q, d, 16U) == 0);
    }
    CHECK(q.avail.idx == 28U && q.used.idx == 28U && q.inflight == 0U);
    t_puts("[PASS] hpc_mbox IPCM channel bounds & VirtIO split vring 8-slot wraparound verified\r\n");
}

/* =========================================================================
 * SEA-Safety Negative & Positive Mock Hardware Verification (v1.0.1.0)
 * ========================================================================= */

typedef struct _MOCK_NPU_HW {
    /* Mode 3 ACK behavior model */
    uint32_t ack_pre;          /* Pre-vote ack value (1=IDLE, 0=BUSY) */
    uint32_t ack_drop_cycles;  /* How many post-vote reads return 0 (0 => stale idle ack=1 false positive!; 0xFFFF => timeout) */
    uint32_t voted;
    uint32_t post_vote_reads;
    uint32_t last_vote_val;

    /* Pre-vote vs post-vote SMC responses */
    uint64_t xctrl_rc;
    uint64_t xctrl_x1;
    uint64_t xctrl_x2;
    uint64_t xctrl_x3;
    uint64_t prof_pre_rc;
    uint64_t prof_pre_freq0;
    uint64_t prof_pre_volt;
    uint64_t prof_pre_active;
    uint64_t prof_post_rc;
    uint64_t prof_post_freq0;
    uint64_t prof_post_volt;
    uint64_t prof_post_active;

    /* Counters to prove ZERO unauthorized MMIO/SMC accesses */
    uint32_t mmio_write_count;
    uint32_t smmu_access_count;
    uint32_t mbox_access_count;
    uint32_t smc_2300_count;
    uint32_t smc_2501_count;
    uint32_t smc_other_count;
} MOCK_NPU_HW;

static uint32_t mock_rd32(void *ctx, uint64_t phys_base, uint32_t off) {
    MOCK_NPU_HW *m = (MOCK_NPU_HW *)ctx;
    if (phys_base == XRING_NPU_SMMU_BASE) {
        m->smmu_access_count++;
        if (off == ARM_SMMU_REG_IDR0) return XRING_NPU_SMMU_EXP_IDR0;
        if (off == ARM_SMMU_REG_IDR1) return XRING_NPU_SMMU_EXP_IDR1;
        if (off == ARM_SMMU_REG_IDR3) return XRING_NPU_SMMU_EXP_IDR3;
        if (off == ARM_SMMU_REG_IDR5) return XRING_NPU_SMMU_EXP_IDR5;
        return 0U;
    }
    if (phys_base == XRING_HPC_MBOX_BASE) {
        m->mbox_access_count++;
        if (off == HPC_IPCM_RIS(2U)) return 0x00000001U;
        if (off == HPC_IPCM_RIS(3U)) return 0x00000002U;
        if (off == HPC_IPCM_RIS(4U)) return 0x00000004U;
        return 0U;
    }
    if (phys_base == XRING_NPU_VOTE_MNG_BASE) {
        if (off == XRING_VM_M3_ACK_REG(XRING_NPU_M3_ARB_SUBSYS)) {
            if (!m->voted) return m->ack_pre;
            m->post_vote_reads++;
            if (m->ack_drop_cycles == 0U) return 1U; /* Stale idle ack=1 false positive */
            if (m->post_vote_reads <= m->ack_drop_cycles) return 0U;
            return 1U;
        }
        if (off == XRING_VM_M3_ACK_REG(XRING_NPU_M3_ARB_VDSP)) return 1U;
        if (off == XRING_VM_M3_ACK_REG(XRING_NPU_M3_ARB_OCM))  return 1U;
        if (off == XRING_VM_M2_MIN_RES_REG(XRING_NPU_M2_ARB_FREQ)) return 177U << XRING_VM_M2_CH_NUM;
        if (off == XRING_VM_M2_MAX_RES_REG(XRING_NPU_M2_ARB_FREQ)) return 1200U << XRING_VM_M2_CH_NUM;
        if (off == XRING_VM_M2_DMD_RES_REG(XRING_NPU_M2_ARB_FREQ)) return 355U << XRING_VM_M2_CH_NUM;
        return 0U;
    }
    if (phys_base == XRING_LPIS_ACTRL_BASE) {
        if (off == XRING_LPIS_ACTRL_NPU_USAGE) return 0x00000000U; /* IDLE */
        return 0U;
    }
    if (phys_base == XRING_LPIS_HWSPINLOCK_BASE) {
        return 0U;
    }
    return 0U;
}

static void mock_wr32(void *ctx, uint64_t phys_base, uint32_t off, uint32_t val) {
    MOCK_NPU_HW *m = (MOCK_NPU_HW *)ctx;
    m->mmio_write_count++;
    if (phys_base == XRING_NPU_SMMU_BASE) m->smmu_access_count++;
    if (phys_base == XRING_HPC_MBOX_BASE) m->mbox_access_count++;
    if (phys_base == XRING_NPU_VOTE_MNG_BASE &&
        off == XRING_VM_M3_VOTE_REG(XRING_NPU_M3_ARB_SUBSYS)) {
        m->voted = 1U;
        m->post_vote_reads = 0U;
        m->last_vote_val = val;
    }
}

static void mock_stall(void *ctx, uint32_t us) {
    (void)ctx; (void)us;
}

static void mock_smc5(void *ctx, uint64_t fid, uint64_t a1, uint64_t a2,
                      uint64_t a3, uint64_t a4, uint64_t out[5]) {
    MOCK_NPU_HW *m = (MOCK_NPU_HW *)ctx;
    (void)a1; (void)a2; (void)a3; (void)a4;
    out[0] = 0ULL; out[1] = 0ULL; out[2] = 0ULL; out[3] = 0ULL; out[4] = 0ULL;
    if (fid == XRING_FID_BL31_XCTRL_POWER_GET) {
        m->smc_2300_count++;
        out[0] = m->xctrl_rc;
        out[1] = m->xctrl_x1;
        out[2] = m->xctrl_x2;
        out[3] = m->xctrl_x3;
    } else if (fid == XRING_FID_BL31_NPU_PROFILE_GET) {
        m->smc_2501_count++;
        if (!m->voted) {
            out[0] = m->prof_pre_rc;
            out[1] = m->prof_pre_freq0;
            out[3] = m->prof_pre_volt;
            out[4] = m->prof_pre_active;
        } else {
            out[0] = m->prof_post_rc;
            out[1] = m->prof_post_freq0;
            out[3] = m->prof_post_volt;
            out[4] = m->prof_post_active;
        }
    } else {
        m->smc_other_count++;
        out[0] = (uint64_t)-1;
    }
}

static void mock_init(MOCK_NPU_HW *m, O1NPU_HW_OPS *ops) {
    volatile uint8_t *p = (volatile uint8_t *)m;
    for (size_t i = 0; i < sizeof(*m); ++i) p[i] = 0U;
    ops->ctx      = m;
    ops->rd32     = mock_rd32;
    ops->wr32     = mock_wr32;
    ops->stall_us = mock_stall;
    ops->smc5     = mock_smc5;
}

static void test_sea_safety_boot_telemetry_readonly(void) {
    MOCK_NPU_HW m;
    O1NPU_HW_OPS ops;
    O1NPU_BOOT_TELEM tel;
    mock_init(&m, &ops);
    m.ack_pre  = 1U;
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 1ULL;
    m.prof_pre_rc = 0ULL; m.prof_pre_freq0 = 0ULL; m.prof_pre_volt = 0ULL; m.prof_pre_active = 0ULL;

    CHECK(o1npu_boot_telemetry_readonly(&ops, &tel) == 0);
    /* Boot Stage 1..3 MUST perform ZERO writes and ZERO accesses to 0xE9400000 / 0xE9626000 */
    CHECK(m.mmio_write_count == 0U);
    CHECK(m.smmu_access_count == 0U);
    CHECK(m.mbox_access_count == 0U);
    CHECK(m.smc_2501_count == 1U);
    CHECK(m.smc_2300_count == 1U);
    CHECK(m.smc_other_count == 0U);
    CHECK(tel.vm_m2_min_mhz == 177U && tel.vm_m2_max_mhz == 1200U && tel.vm_m2_dmd_mhz == 355U);
    CHECK(tel.vm_m3_ack_subsys == 1U && tel.vm_m3_ack_vdsp == 1U && tel.vm_m3_ack_ocm == 1U);
    t_puts("[PASS] Boot Stage 1..3 RO telemetry: 0 writes, 0 SMMU/MBOX MMIO, only 0xC3002501+0xC3002300\r\n");
}

static void test_sea_safety_ack_idle_false_positive(void) {
    MOCK_NPU_HW m;
    O1NPU_HW_OPS ops;
    O1NPU_PROBE_RESULT res;

    /* Negative A: Mode 3 idle ack=1 false positive (ack stays 1 at spin=0, no 1->0->1 edge) */
    mock_init(&m, &ops);
    m.ack_pre = 1U;
    m.ack_drop_cycles = 0U; /* Stays idle 1 forever! */
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 1ULL;
    m.prof_post_rc = 0ULL; m.prof_post_freq0 = 355000ULL; m.prof_post_volt = 700ULL; m.prof_post_active = XRING_NPU_PROFILE_ACTIVE_MAGIC;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_ACK_STALE_IDLE);
    CHECK(res.hs.ack_before == 1U && res.hs.saw_busy_low == 0U && res.hs.ack_after == 1U && res.hs.spin_count == 0U);
    CHECK(res.smmu_accessed == 0U && res.mbox_accessed == 0U);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    /* Negative B: Exact dijun MEMORY.DMP crash replay (idle ack=1 + 0xC3002501 freq=0/active=0) */
    mock_init(&m, &ops);
    m.ack_pre = 1U;
    m.ack_drop_cycles = 0U;
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 0ULL;
    m.prof_post_rc = 0ULL; m.prof_post_freq0 = 0ULL; m.prof_post_volt = 0ULL; m.prof_post_active = 0ULL;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_ACK_STALE_IDLE);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    /* Negative C: Pre-vote arbiter stuck busy (ack_pre == 0) -> MUST NOT write vote_reg or touch SMMU/MBOX */
    mock_init(&m, &ops);
    m.ack_pre = 0U;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_NO_VOTE_IDLE);
    CHECK(m.mmio_write_count == 0U && m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    /* Negative D: Post-vote ACK timeout (ack drops to 0 and never returns to 1) */
    mock_init(&m, &ops);
    m.ack_pre = 1U;
    m.ack_drop_cycles = 0xFFFFU;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_ACK_TIMEOUT);
    CHECK(res.hs.saw_busy_low == 1U && res.hs.ack_after == 0U);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    t_puts("[PASS] Negative SEA tests: idle ack=1 false positive, busy & timeout HARD-BLOCK 0xE9400000/0xE9626000\r\n");
}

static void test_sea_safety_smc_failure_hard_intercept(void) {
    MOCK_NPU_HW m;
    O1NPU_HW_OPS ops;
    O1NPU_PROBE_RESULT res;

    /* Negative 1: 0xC3002300 SMC returns error (x0 != 0) even with valid 1->0->1 ACK */
    mock_init(&m, &ops);
    m.ack_pre = 1U; m.ack_drop_cycles = 3U;
    m.xctrl_rc = (uint64_t)-1; m.xctrl_x1 = 1ULL;
    m.prof_post_rc = 0ULL; m.prof_post_freq0 = 355000ULL; m.prof_post_volt = 700ULL; m.prof_post_active = XRING_NPU_PROFILE_ACTIVE_MAGIC;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_XCTRL_SMC_FAIL);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U && m.smc_other_count == 0U);

    /* Negative 2: 0xC3002300 returns x0 == 0 but powered == 0 (x1=x2=x3=0) */
    mock_init(&m, &ops);
    m.ack_pre = 1U; m.ack_drop_cycles = 3U;
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 0ULL; m.xctrl_x2 = 0ULL; m.xctrl_x3 = 0ULL;
    m.prof_post_rc = 0ULL; m.prof_post_freq0 = 355000ULL; m.prof_post_volt = 700ULL; m.prof_post_active = XRING_NPU_PROFILE_ACTIVE_MAGIC;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_XCTRL_NOT_POWERED);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    /* Negative 3: 0xC3002300 OK, but 0xC3002501 returns error (x0 != 0) */
    mock_init(&m, &ops);
    m.ack_pre = 1U; m.ack_drop_cycles = 3U;
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 1ULL;
    m.prof_post_rc = (uint64_t)-1;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_PROFILE_SMC_FAIL);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    /* Negative 4: 0xC3002300 OK, but 0xC3002501 reports clock OFF (freq0 == 0) */
    mock_init(&m, &ops);
    m.ack_pre = 1U; m.ack_drop_cycles = 3U;
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 1ULL;
    m.prof_post_rc = 0ULL; m.prof_post_freq0 = 0ULL; m.prof_post_volt = 700ULL; m.prof_post_active = XRING_NPU_PROFILE_ACTIVE_MAGIC;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_NPU_CLK_VOLT_OFF);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    /* Negative 5: 0xC3002300 OK, but 0xC3002501 reports active != 0x2EE / volt == 0 */
    mock_init(&m, &ops);
    m.ack_pre = 1U; m.ack_drop_cycles = 3U;
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 1ULL;
    m.prof_post_rc = 0ULL; m.prof_post_freq0 = 355000ULL; m.prof_post_volt = 0ULL; m.prof_post_active = 0ULL;
    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ERR_NPU_CLK_VOLT_OFF);
    CHECK(m.smmu_access_count == 0U && m.mbox_access_count == 0U);

    t_puts("[PASS] Negative SEA tests: 0xC3002300/0xC3002501 failure or clk/volt OFF -> 0 MMIO access to SMMU/MBOX\r\n");
}

static void test_sea_safety_positive_power_probe_and_off(void) {
    MOCK_NPU_HW m;
    O1NPU_HW_OPS ops;
    O1NPU_PROBE_RESULT res;

    /* Positive: clean 1->0->1 Mode 3 handshake + 0xC3002300 powered=1 + 0xC3002501 freq/volt/0x2EE active */
    mock_init(&m, &ops);
    m.ack_pre = 1U; m.ack_drop_cycles = 4U;
    m.xctrl_rc = 0ULL; m.xctrl_x1 = 1ULL; m.xctrl_x2 = 1ULL; m.xctrl_x3 = 1ULL;
    m.prof_pre_rc = 0ULL; m.prof_pre_freq0 = 0ULL; m.prof_pre_volt = 0ULL; m.prof_pre_active = 0ULL;
    m.prof_post_rc = 0ULL; m.prof_post_freq0 = 355000ULL; m.prof_post_volt = 700ULL; m.prof_post_active = XRING_NPU_PROFILE_ACTIVE_MAGIC;

    CHECK(o1npu_subsys_probe_guarded(&ops, &res) == O1NPU_GATE_ALLOW);
    CHECK(m.last_vote_val == XRING_VM_M3_VOTE_ON_BM);
    CHECK(res.hs.ack_before == 1U && res.hs.saw_busy_low == 1U && res.hs.ack_after == 1U && res.hs.spin_count > 0U);
    CHECK(res.smmu_accessed == 1U && res.smmu_idr_match == 1U && res.mbox_accessed == 1U);
    CHECK(res.mbox_ris[0] == 1U && res.mbox_ris[1] == 2U && res.mbox_ris[2] == 4U);
    CHECK(m.smmu_access_count == 4U && m.mbox_access_count == 3U && m.smc_other_count == 0U);

    /* Mode 3 OFF_SYNC: writes 0x00010000 and expects ack == 1 (NOT 0!) per xr_vote_mng.ko */
    m.voted = 0U; m.ack_pre = 1U; m.ack_drop_cycles = 2U;
    O1NPU_M3_HANDSHAKE off_hs;
    CHECK(o1npu_m3_vote_guarded(&ops, XRING_NPU_M3_ARB_SUBSYS, XRING_NPU_M3_DEFAULT_CH, 0, &off_hs, NULL) == O1NPU_GATE_ALLOW);
    CHECK(m.last_vote_val == XRING_VM_M3_VOTE_OFF_BM && off_hs.saw_busy_low == 1U && off_hs.ack_after == 1U);
    t_puts("[PASS] Positive gated power-probe & Mode 3 OFF_SYNC (ack==1) verified\r\n");
}

void host_test_entry(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    t_puts("=== o1npu (jinghu & dijun v1.0.1.1) Native Host Unit Tests ===\r\n");
    test_abi_layouts();
    test_prj060_firewall();
    test_hwspinlock_and_lpis_actrl();
    test_votemng_m3_m2_and_smmu();
    test_mbox_and_vring();
    test_sea_safety_boot_telemetry_readonly();
    test_sea_safety_ack_idle_false_positive();
    test_sea_safety_smc_failure_hard_intercept();
    test_sea_safety_positive_power_probe_and_off();
    t_puts("ALL_O1NPU_HOST_TESTS_PASSED=1\r\n");
    ExitProcess(0U);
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
        res = subprocess.run([str(LLVM_READOBJ), "--coff-exports", str(REF_NTOS_EXE)], capture_output=True, text=True)
        if res.returncode == 0:
            exps = {ln.split(":", 1)[1].strip() for ln in res.stdout.splitlines() if ln.strip().startswith("Name:")}
            if exps:
                return exps
    assert FALLBACK_NTOS_EXPORTS.is_file(), f"Missing {FALLBACK_NTOS_EXPORTS}"
    return {ln.strip() for ln in FALLBACK_NTOS_EXPORTS.read_text(encoding="utf-8").splitlines() if ln.strip()}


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


def patch_pe_checksum(pe_path: Path) -> int:
    data = bytearray(pe_path.read_bytes())
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    csum_off = e_lfanew + 24 + 64
    struct.pack_into("<I", data, csum_off, 0)
    padded = bytes(data) if (len(data) % 2 == 0) else (bytes(data) + b"\x00")
    total = 0
    for i in range(0, len(padded), 2):
        total += padded[i] | (padded[i + 1] << 8)
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    csum = (total + len(data)) & 0xFFFFFFFF
    struct.pack_into("<I", data, csum_off, csum)
    pe_path.write_bytes(data)
    return csum


def check_pe_reloc_and_arm64(sys_path: Path) -> int:
    out = run([str(LLVM_READOBJ), "--file-headers", str(sys_path)]).stdout
    assert "IMAGE_FILE_MACHINE_ARM64" in out, f"{sys_path.name} is NOT ARM64 PE!"
    m = re.search(r"BaseRelocationTableSize:\s*(0x[0-9a-fA-F]+|\d+)", out)
    reloc_sz = int(m.group(1), 0) if m else 0
    if reloc_sz <= 0:
        print(f"ERROR: {sys_path.name} has BaseRelocationTableSize={reloc_sz} (missing /dll .reloc -> Error 487)!")
        sys.exit(1)
    print(f"[PASS] PE ARM64 + valid .reloc verified in {sys_path} (BaseRelocationTableSize={reloc_sz})")
    return reloc_sz


def check_zero_simd(sys_path: Path):
    out = run([str(LLVM_OBJDUMP), "-d", str(sys_path)]).stdout
    bad = []
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fmul|fsub|fdiv|movi|ld1|st1)\b")
    for line in out.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t", 2)
        if len(parts) < 3:
            continue
        insn = parts[1].strip() + " " + parts[2].strip()
        if simd_re.search(insn):
            bad.append(line.strip())
    if bad:
        print(f"ERROR: Found {len(bad)} SIMD/FP instructions in {sys_path}!")
        for b in bad[:10]:
            print(" ", b)
        sys.exit(1)
    print(f"[PASS] Zero SIMD/FP instructions verified in {sys_path}")


def run_host_tests():
    k32_def = BUILD_DIR / "k32_x64.def"
    k32_lib = BUILD_DIR / "k32_x64.lib"
    k32_def.write_text(KERNEL32_DEF, encoding="ascii")
    run([
        str(LLD_LINK), "/dll", "/noentry", "/machine:x64",
        f"/def:{k32_def}", f"/out:{BUILD_DIR / 'k32_x64_dummy.dll'}", f"/implib:{k32_lib}",
    ])
    test_c = BUILD_DIR / "test_o1npu.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    x64_flags = [
        str(CLANG), "--target=x86_64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", f"-I{SRC_DIR}", "-c",
    ]
    obj_t = BUILD_DIR / "test_o1npu.obj"
    obj_c = BUILD_DIR / "o1npu_core_x64.obj"
    run(x64_flags + [str(test_c), "-o", str(obj_t)])
    run(x64_flags + [str(SRC_DIR / "o1npu_core.c"), "-o", str(obj_c)])
    test_exe = BUILD_DIR / "test_o1npu.exe"
    run([
        str(LLD_LINK), "/nodefaultlib", "/subsystem:console", "/entry:host_test_entry",
        "/machine:x64", str(obj_t), str(obj_c), str(k32_lib), f"/out:{test_exe}",
    ])
    res = run([str(test_exe)])
    print(res.stdout.strip())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-sign", action="store_true", help="Skip Authenticode/CAT signing (sandbox compile & test only)")
    ap.add_argument("--sign-only", action="store_true", help="Sign already-built unsigned jinghu/dijun o1npu.sys & build CATs")
    args = ap.parse_args()

    if not args.sign_only:
        # 1. Native Windows x64 Host Unit Tests
        run_host_tests()

        # 2. Import lib for ntoskrnl.exe (ARM64)
        ntos_def = BUILD_DIR / "ntoskrnl.def"
        ntos_lib = BUILD_DIR / "ntoskrnl.lib"
        ntos_def.write_text(NTOS_DEF, encoding="ascii")
        run([
            str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
            f"/def:{ntos_def}", f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}",
        ])
        ntos_exps = load_ntos_exports()

        # 3. Compile shared freestanding ARM64 core (-mgeneral-regs-only => 0 SIMD)
        base_cflags = [
            str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
            "-mgeneral-regs-only", "-fno-stack-protector", "-fno-stack-check",
            "-fno-builtin", "-Wall", "-Wextra", f"-I{SRC_DIR}", "-c",
        ]
        obj_core = BUILD_DIR / "o1npu_core_arm64.obj"
        run(base_cflags + [str(SRC_DIR / "o1npu_core.c"), "-o", str(obj_core)])

        # 4. Build both jinghu (BOARD_ID=1) and dijun (BOARD_ID=2) o1npu.sys
        for dev_name, board_id, src_inf in DEVICES:
            obj_drv = BUILD_DIR / f"o1npu_{dev_name}.obj"
            sys_raw = BUILD_DIR / f"o1npu_{dev_name}_unsigned.sys"
            run(base_cflags + [f"-DO1NPU_BOARD_ID={board_id}", str(SRC_DIR / "o1npu.c"), "-o", str(obj_drv)])

            # Link with /dll (mandatory for valid .reloc -> prevents Error 487!)
            run([
                str(LLD_LINK), "/dll", "/driver", "/nodefaultlib", "/subsystem:native",
                "/entry:DriverEntry", "/machine:arm64", "/base:0x140000000",
                str(obj_drv), str(obj_core), str(ntos_lib), f"/out:{sys_raw}",
            ])
            patch_pe_checksum(sys_raw)

            check_pe_reloc_and_arm64(sys_raw)
            check_zero_simd(sys_raw)
            imps = read_imports(sys_raw)
            assert set(imps.keys()) == {"ntoskrnl.exe"}, f"Unexpected import DLLs for {dev_name}: {imps.keys()}"
            missing = imps["ntoskrnl.exe"] - ntos_exps
            if missing:
                print(f"ERROR ({dev_name}): Missing ntoskrnl.exe exports:", sorted(missing))
                sys.exit(1)
            print(f"[PASS] ({dev_name}) All {len(imps['ntoskrnl.exe'])} ntoskrnl.exe imports verified against Build 26200 export table")

        # 5. Build freestanding ARM64 userspace CLI: out/o1npuctl.exe
        k32_arm_def = BUILD_DIR / "kernel32_arm64.def"
        k32_arm_lib = BUILD_DIR / "kernel32_arm64.lib"
        k32_arm_def.write_text(KERNEL32_DEF, encoding="ascii")
        run([
            str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
            f"/def:{k32_arm_def}", f"/out:{BUILD_DIR / 'k32_arm64_dummy.dll'}", f"/implib:{k32_arm_lib}",
        ])
        uflags = [
            str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
            "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
            "-Wall", "-Wextra", f"-I{SRC_DIR}", "-c",
        ]
        obj_ctl = BUILD_DIR / "o1npuctl.obj"
        run(uflags + [str(SRC_DIR / "o1npuctl.c"), "-o", str(obj_ctl)])
        out_ctl = OUT_DIR / "o1npuctl.exe"
        run([
            str(LLD_LINK), "/nodefaultlib", "/subsystem:console", "/entry:mainCRTStartup",
            "/machine:arm64", str(obj_ctl), str(k32_arm_lib), f"/out:{out_ctl}",
        ])
        ctl_hdr = run([str(LLVM_READOBJ), "--file-headers", str(out_ctl)]).stdout
        assert "IMAGE_FILE_MACHINE_ARM64" in ctl_hdr, f"Not ARM64 PE: {out_ctl}"
        ctl_imps = read_imports(out_ctl)
        assert set(ctl_imps.keys()) == {"kernel32.dll"}, f"Unexpected o1npuctl.exe imports: {ctl_imps}"
        print(f"[OK] o1npuctl.exe ({out_ctl.stat().st_size} B) imports={sorted(ctl_imps['kernel32.dll'])} sha256={hashlib.sha256(out_ctl.read_bytes()).hexdigest()}")

    # 6. Copy & optionally sign both jinghu & dijun packages
    for dev_name, _board_id, src_inf in DEVICES:
        sys_raw = BUILD_DIR / f"o1npu_{dev_name}_unsigned.sys"
        pkg_dir = OUT_DIR / dev_name / "o1npu"
        pkg_dir.mkdir(parents=True, exist_ok=True)
        out_sys = pkg_dir / "o1npu.sys"
        out_inf = pkg_dir / "o1npu.inf"
        out_cat = pkg_dir / "o1npu.cat"

        assert sys_raw.is_file(), f"Missing {sys_raw}"
        out_sys.write_bytes(sys_raw.read_bytes())
        out_inf.write_bytes(src_inf.read_bytes())

        if args.no_sign:
            print(f"[OK] Unsigned staging build ready (--no-sign, {dev_name}): {out_sys} ({out_sys.stat().st_size} B)")
            continue

        signer.sign_authenticode_sha256(out_sys)
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
        check_pe_reloc_and_arm64(out_sys)
        print(f"[OK] SIGNED ({dev_name}) o1npu.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
        print(f"[OK] SIGNED ({dev_name}) o1npu.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")


if __name__ == "__main__":
    main()
