/*
 * o1npu_regs.h - XRING O1 NPU / HPC / VDSP / SMMUv3 / VoteMng Hardware Register Map
 *                Shared across Xiaomi Pad 7 Ultra (jinghu) & Xiaomi 15S Pro (dijun)
 *
 * 100% silicon-verified against:
 *   - dijun & jinghu live_fdt.dts & iomem.txt (100% identical NPU hardware topology)
 *   - Xiaomi dijun-v-oss official kernel drivers:
 *       hpc_mbox.c, hpc_boot.c, hpc_atf.c, xrp_atf.c, npu_freq_drv.c,
 *       vote_mng_hal.c, vote_mng_internal.h, xring_hwspinlock.c, bl31_smc_id.h
 *   - stock_p1/xring-hpc.ko disassembly & BL31 EL3 decompilation (01_npu_gpu_diff.md)
 *
 * PRJ-060 TrustZone Firewall Hard Redlines (NEVER accessed from NS-EL1):
 *   - NPU Secure CRG: 0xE9C64000..0xE9C6FFFF (0xE9C64800+ raises ESR=0x96000010)
 *   - GPU CRG       : 0xE9E01000..0xE9E01FFF
 *   - PERI CRG >=+0x800 (0xEC001800..0xEC001FFF)
 *   - LPCTRL_GPU >=+0x800 (0xE9E03800..0xE9E03FFF)
 */

#ifndef O1NPU_REGS_H
#define O1NPU_REGS_H

#include <stdint.h>

/* =========================================================================
 * Physical MMIO Base Addresses (dijun & jinghu 100% identical)
 * ========================================================================= */

#define XRING_NPU_VOTE_MNG_BASE         0xEB010000ULL /* vote_mng@eb010000 (xctrlcpu), 4 KiB */
#define XRING_NPU_VOTE_MNG_SIZE         0x00001000U

#define XRING_LPIS_HWSPINLOCK_BASE      0xE1500000ULL /* hwspinlock bank 1 (locks 72..111), 4 KiB */
#define XRING_LPIS_HWSPINLOCK_SIZE      0x00001000U

#define XRING_LPIS_ACTRL_BASE           0xE1508000ULL /* LPIS ACTRL (NPU profile + usage status), 4 KiB */
#define XRING_LPIS_ACTRL_SIZE           0x00001000U

#define XRING_NPU_SMMU_BASE             0xE9400000ULL /* npu_smmu@E9400000 (ARM SMMUv3), 2 MiB; KMD maps 4 KiB RO */
#define XRING_NPU_SMMU_MAP_SIZE         0x00001000U

#define XRING_NPU_SMMU_TCU_BASE         0xE9615000ULL /* npu_smmu_tcu@E9615000, 0x100 */
#define XRING_NPU_SMMU_TBU_BASE         0xE9616000ULL /* npu_smmu_tbu0..9 (+ n*0x24) */

#define XRING_HPC_MBOX_BASE             0xE9626000ULL /* hpc_mbox@E9626000 (IPCM), 4 KiB */
#define XRING_HPC_MBOX_SIZE             0x00001000U

#define XRING_NPU_OCM_PHYS_BASE         0x0840000000ULL /* ocm@E9820000 64-bit PA, 4.25 MiB */
#define XRING_NPU_OCM_SIZE              0x00440000U

/* GIC GSIs (SPI + 32, Level ActiveHigh) */
#define XRING_NPU_GSI_MBOX_RPMSG        205U /* SPI 0xAD */
#define XRING_NPU_GSI_MBOX_RESV0        206U /* SPI 0xAE */
#define XRING_NPU_GSI_MBOX_RESV1        207U /* SPI 0xAF */
#define XRING_NPU_GSI_HPC_WDT0          208U /* SPI 0xB0 */
#define XRING_NPU_GSI_XRP_Q0            209U /* SPI 0xB1 */
#define XRING_NPU_GSI_XRP_Q1            211U /* SPI 0xB3 */
#define XRING_NPU_GSI_SMMU_EVENTQ       237U /* SPI 0xCD */
#define XRING_NPU_GSI_SMMU_CMDQ         238U /* SPI 0xCE */
#define XRING_NPU_GSI_SMMU_GERROR       239U /* SPI 0xCF */
#define XRING_NPU_GSI_HPC_LOCKUP        240U /* SPI 0xD0 */
#define XRING_NPU_GSI_HPC_SYSRST        241U /* SPI 0xD1 */

/* =========================================================================
 * VoteMng XCTRL_CPU (0xEB010000) Mode 2 (npu_freq) & Mode 3 (power domains)
 * Verified against vote_mng_hal.c & vote_mng_internal.h
 * ========================================================================= */

#define XRING_VM_XCTRLCPU_CORE          1U
#define XRING_VM_SMC_CALLER_MODE3       3U

/* Mode 3: regs = <0x790 0x794 0x00>, arb_stride = 0x10, arb_num = 7, ch_num = 8
 * Verified against stock xr_vote_mng.ko (vote_mng_mode3_vote @ 0x24d4):
 *   - ack_reg bit [ch] == 1 means IDLE / ACK-READY; bit [ch] == 0 means BUSY (in-flight).
 *   - Pre-vote MUST wait for ack_reg bit [ch] == 1 (IDLE).
 *   - Post-vote MUST observe 1 -> 0 -> 1 transition (or verified SMC active) to avoid
 *     spin=0 false positive when ack_reg stays at idle 1.
 *   - BOTH ON and OFF_SYNC wait for ack_reg bit [ch] == 1. */
#define XRING_VM_M3_VOTE_BASE           0x790U
#define XRING_VM_M3_ACK_BASE            0x794U
#define XRING_VM_M3_ARB_STRIDE          0x010U
#define XRING_VM_M3_ARB_NUM             7U
#define XRING_VM_M3_CH_NUM              8U
#define XRING_VM_M3_VOTE_REG(arb)       (XRING_VM_M3_VOTE_BASE + ((uint32_t)(arb) * XRING_VM_M3_ARB_STRIDE))
#define XRING_VM_M3_ACK_REG(arb)        (XRING_VM_M3_ACK_BASE  + ((uint32_t)(arb) * XRING_VM_M3_ARB_STRIDE))
#define XRING_VM_M3_VOTE_ON_BM          0x00010001U
#define XRING_VM_M3_VOTE_OFF_BM         0x00010000U
#define XRING_VM_M3_ACK_IDLE            1U
#define XRING_VM_M3_ACK_BUSY            0U
#define XRING_VM_M3_FLAG_OFF_ASYNC      0U
#define XRING_VM_M3_FLAG_ON             1U
#define XRING_VM_M3_FLAG_OFF_SYNC       2U

#define XRING_NPU_M3_ARB_SUBSYS         1U /* npu_subsys: regulator-id 5, ch 0 */
#define XRING_NPU_M3_ARB_VDSP           2U /* npu_vdsp:   regulator-id 6, ch 0 */
#define XRING_NPU_M3_ARB_OCM            6U /* npu_ocm:    regulator-id 3, ch 0 */
#define XRING_NPU_M3_DEFAULT_CH         0U

/* Mode 2: regs = <0x124 0x128 0x12C> (max/min/dmd), arb_stride = 0xC0, ch_stride = 0x0C, ch_num = 9 */
#define XRING_VM_M2_MAX_BASE            0x124U
#define XRING_VM_M2_MIN_BASE            0x128U
#define XRING_VM_M2_DMD_BASE            0x12CU
#define XRING_VM_M2_ARB_STRIDE          0x0C0U
#define XRING_VM_M2_CH_STRIDE           0x00CU
#define XRING_VM_M2_ARB_NUM             9U
#define XRING_VM_M2_CH_NUM              9U
#define XRING_NPU_M2_ARB_FREQ           5U /* npu_freq: vote-mngs = <0x33 0x05> */
#define XRING_NPU_M2_MIN_CH             0U /* npu_freq_drv.c: vote_mng_vote_min(..., 0, mhz) */
#define XRING_NPU_M2_MAX_CH             2U /* npu_freq_drv.c: NPU_DEVFREQ_MAX_VOTE_CH = 2 */

#define XRING_VM_M2_MAX_VOTE_REG(arb, ch) (XRING_VM_M2_MAX_BASE + (uint32_t)(arb) * XRING_VM_M2_ARB_STRIDE + (uint32_t)(ch) * XRING_VM_M2_CH_STRIDE)
#define XRING_VM_M2_MIN_VOTE_REG(arb, ch) (XRING_VM_M2_MIN_BASE + (uint32_t)(arb) * XRING_VM_M2_ARB_STRIDE + (uint32_t)(ch) * XRING_VM_M2_CH_STRIDE)
#define XRING_VM_M2_DMD_VOTE_REG(arb, ch) (XRING_VM_M2_DMD_BASE + (uint32_t)(arb) * XRING_VM_M2_ARB_STRIDE + (uint32_t)(ch) * XRING_VM_M2_CH_STRIDE)
#define XRING_VM_M2_MAX_RES_REG(arb)      (XRING_VM_M2_MAX_BASE + (uint32_t)(arb) * XRING_VM_M2_ARB_STRIDE - 0x0CU)
#define XRING_VM_M2_MIN_RES_REG(arb)      (XRING_VM_M2_MIN_BASE + (uint32_t)(arb) * XRING_VM_M2_ARB_STRIDE - 0x0CU)
#define XRING_VM_M2_DMD_RES_REG(arb)      (XRING_VM_M2_DMD_BASE + (uint32_t)(arb) * XRING_VM_M2_ARB_STRIDE - 0x0CU)
#define XRING_VM_M2_VOTE_DATA(mhz)        ((1U << 16U) | ((uint32_t)(mhz) & 0xFFFFU))

/* =========================================================================
 * LPIS HWSpinlock (0xE1500000) & LPIS_ACTRL (0xE1508000)
 * Verified against xring_hwspinlock.c & xring-hpc.ko disassembly
 * ========================================================================= */

#define XRING_HWLOCK_PERI_COUNT         72U /* 0x48 locks on 0xEC006000 */
#define XRING_HWLOCK_LPIS_COUNT         40U /* 0x28 locks on 0xE1500000 */
#define XRING_HPC_HWLOCK_GLOBAL_ID      83U /* hw-spinlock = <0x53> */
#define XRING_HPC_HWLOCK_LOCAL_ID       (XRING_HPC_HWLOCK_GLOBAL_ID - XRING_HWLOCK_PERI_COUNT) /* 11 */
#define XRING_HWLOCK_ACPU_MID           3U

#define XRING_LPIS_ACTRL_NPU_FREQ0      0x7A8U /* bits [11:0] * 1000 */
#define XRING_LPIS_ACTRL_NPU_FREQ1      0x7ACU /* bits [11:0] * 1000 */
#define XRING_LPIS_ACTRL_NPU_VOLT       0x7B0U /* bits [11:0] */
#define XRING_LPIS_ACTRL_NPU_USAGE      0x7B8U /* bits [3:2]: 0=IDLE, 1=ACPU, 2/3=OTHER; write mask 0xC0000 */
#define XRING_NPU_USAGE_IDLE            0U
#define XRING_NPU_USAGE_ACPU            1U
#define XRING_NPU_USAGE_WR_MASK         0x000C0000U

/* =========================================================================
 * ARM SMMUv3 NPU Instance (0xE9400000) - Read-Only Identity & Status Registers
 * Verified against dijun & jinghu live_fdt.dts (ARM_SMMU_IDR0..5)
 * ========================================================================= */

#define ARM_SMMU_REG_IDR0               0x0000U
#define ARM_SMMU_REG_IDR1               0x0004U
#define ARM_SMMU_REG_IDR2               0x0008U
#define ARM_SMMU_REG_IDR3               0x000CU
#define ARM_SMMU_REG_IDR4               0x0010U
#define ARM_SMMU_REG_IDR5               0x0014U
#define ARM_SMMU_REG_CR0                0x0020U
#define ARM_SMMU_REG_CR0ACK             0x0024U
#define ARM_SMMU_REG_GERROR             0x0060U
#define ARM_SMMU_REG_GERRORN            0x0064U

#define XRING_NPU_SMMU_EXP_IDR0         0x080F7E0FU
#define XRING_NPU_SMMU_EXP_IDR1         0x0E739D08U
#define XRING_NPU_SMMU_EXP_IDR3         0x0000003CU
#define XRING_NPU_SMMU_EXP_IDR5         0x00200072U

/* =========================================================================
 * HPC Mailbox Controller (hpc_mbox@E9626000) - Exact IPCM Register Map
 * Verified against Xiaomi xring-modules/drivers/hpc/hpc_mbox.c
 * ========================================================================= */

#define HPC_MBOX_CHAN_MAX               32U
#define HPC_MBOX_NDAT_CHAN_MAX          24U /* 0xA00 + 23*0x20 + 0x1C = 0xCFC < 0x1000 */
#define HPC_MBOX_MSG_MAX_WORDS          14U
#define HPC_MBOX_DATA_REG_WORDS         6U
#define HPC_MBOX_NDATA_REG_WORDS        8U
#define HPC_MBOX_IRQ_CHECK_START        2U

#define HPC_MBOX_MODE_AUTO_ACK          1U
#define HPC_MBOX_SEND_INACTIVE          0U
#define HPC_MBOX_SEND_TRIGGER           1U
#define HPC_MBOX_SEND_ACK               2U

#define HPC_IPCM_SR(n)                  (0x000U + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_DEST(n)                (0x004U + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_DCLR(n)                (0x008U + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_DSTATUS(n)             (0x00CU + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_MODE(n)                (0x010U + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_MSET(n)                (0x014U + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_MCLR(n)                (0x018U + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_MSTATUS(n)             (0x01CU + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_SEND(n)                (0x020U + ((uint32_t)(n) * 0x40U))
#define HPC_IPCM_DAT(n, i)              (0x024U + ((uint32_t)(n) * 0x40U) + ((uint32_t)(i) * 4U))
#define HPC_IPCM_MIS(k)                 (0x800U + ((uint32_t)(k) * 8U))
#define HPC_IPCM_RIS(k)                 (0x804U + ((uint32_t)(k) * 8U))
#define HPC_IPCM_NDAT(n, i)             (0xA00U + ((uint32_t)(n) * 0x20U) + ((uint32_t)(i) * 4U))

/* FDT Channel Assignments (hpc@E9000000 & xrp_queue) */
#define HPC_MBOX_CH_MCU_TX              0x0AU /* dst=0, ack=2 */
#define HPC_MBOX_CH_MCU_TX_DST          0x00U
#define HPC_MBOX_CH_MCU_TX_ACK          0x02U
#define HPC_MBOX_CH_MCU_RX              0x00U /* dst=2, ack=0 (SPI 0xAD) */

#define HPC_MBOX_CH_MDR_TX              0x0BU /* dst=0, ack=3 */
#define HPC_MBOX_CH_MDR_TX_DST          0x00U
#define HPC_MBOX_CH_MDR_TX_ACK          0x03U
#define HPC_MBOX_CH_MDR_RX              0x01U /* dst=3, ack=0 (SPI 0xAE) */

#define HPC_MBOX_CH_VDSP_TX             0x11U /* dst=1, ack=4 */
#define HPC_MBOX_CH_VDSP_TX_DST         0x01U
#define HPC_MBOX_CH_VDSP_TX_ACK         0x04U
#define HPC_MBOX_CH_VDSP_RX             0x07U /* dst=4, ack=1 (SPI 0xAF) */

/* =========================================================================
 * HPC MCU VirtIO RPMsg Fixed IOVA Layout (hpc@E9000000)
 * ========================================================================= */

#define HPC_IOVA_IMGMEM                 0x60000000U /* 10 MiB */
#define HPC_SIZE_IMGMEM                 0x00A00000U
#define HPC_IOVA_RSMEM                  0x60A02000U /* 4 KiB */
#define HPC_SIZE_RSMEM                  0x00001000U
#define HPC_IOVA_NCALMEM                0x60A08000U /* 12 KiB */
#define HPC_SIZE_NCALMEM                0x00003000U
#define HPC_IOVA_RVQUEUEMEM             0x60A40000U /* 256 KiB */
#define HPC_SIZE_RVQUEUEMEM             0x00040000U
#define HPC_IOVA_VRING0                 0x60AC0000U /* 8 KiB, 8 desc, align 0x100 */
#define HPC_IOVA_VRING1                 0x60AC2000U /* 8 KiB, 8 desc, align 0x100 */
#define HPC_VRING_DESC_NUM              8U
#define HPC_VRING_ALIGN                 0x100U
#define HPC_IOVA_HMDRMEM                0x60AD0000U /* 128 KiB */
#define HPC_SIZE_HMDRMEM                0x00020000U

/* =========================================================================
 * BL31 EL3 SMC Function IDs (ALL MUST BE PINNED TO CPU0!)
 * Silicon-verified against stock binary disassembly & BL31 EL3 decompilation:
 *   - xr_regulator.ko:get_status_from_xctrl_cpu (0x678c) -> 0xC3002300 (a1..a4=0; x0=rc, x1..x3=status)
 *   - flowctrl_vote.ko:xring_flowctrl_vote_process (0x3dc) -> 0xC3001B00 (a1=vote_id 0|1)
 *   - flowctrl.ko:xring_flowctrl_regulator_cfg (0x610) -> 0xC3000C00 (a1=5 npu_subsys | 6 npu_vdsp)
 *   - BL31 FID_C3002501 (0x42882fc4) -> 0xC3002501 (x0=rc, x1=freq0_khz, x2=freq1_khz, x3=volt, x4=0x2EE|0)
 *   - xr_vote_mng.ko:vote_mng_mode3_vote (0x24d4) -> pure MMIO idle/vote/ack; zero legacy vote-get SMC
 * ========================================================================= */

#define XRING_FID_BL31_XCTRL_POWER_GET     0xC3002300ULL
#define XRING_FID_BL31_PERF_FLOWCTRL_CFG   0xC3000C00ULL
#define XRING_FID_BL31_PERF_FLOWCTRL_VOTE  0xC3001B00ULL
#define XRING_FID_BL31_NPU_PROFILE_GET     0xC3002501ULL
#define XRING_FID_BL31_HPC_XRP_PWON        0xC3000400ULL
#define XRING_FID_BL31_HPC_XRP_PWOFF       0xC3000401ULL
#define XRING_FID_BL31_HPC_XRP_DISRESET    0xC3000402ULL
#define XRING_FID_BL31_HPC_XRP_RESET       0xC3000403ULL
#define XRING_FID_BL31_HPC_XRP_HALT        0xC3000404ULL
#define XRING_FID_BL31_HPC_XRP_RELEASE     0xC3000405ULL
#define XRING_FID_BL31_HPC_XRP_READREG     0xC3000406ULL
#define XRING_FID_BL31_HPC_BOOT_INFO       0xC3000407ULL
#define XRING_FID_BL31_HPC_BOOT            0xC3000408ULL
#define XRING_FID_BL31_HPC_SHUTDOWN        0xC3000409ULL

#define XRING_NPU_PROFILE_ACTIVE_MAGIC     0x2EEU
#define XRING_NPU_FLOWCTRL_SUBSYS_ID       5U
#define XRING_NPU_FLOWCTRL_VDSP_ID         6U

/* AICore 5-OPP table (aicore-opp-table, identical on jinghu & dijun) */
#define XRING_NPU_OPP_COUNT             5U

#endif /* O1NPU_REGS_H */
