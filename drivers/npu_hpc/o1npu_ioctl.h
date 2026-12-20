/*
 * o1npu_ioctl.h - Shared User/Kernel ABI v1 for o1npu.sys (XRING O1 NPU / HPC / VDSP)
 *                 Dual-device: Xiaomi Pad 7 Ultra (jinghu) & Xiaomi 15S Pro (dijun)
 */

#ifndef O1NPU_IOCTL_H
#define O1NPU_IOCTL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O1NPU_ABI_VERSION               1U

#define O1NPU_BOARD_JINGHU              1U /* Xiaomi Pad 7 Ultra */
#define O1NPU_BOARD_DIJUN               2U /* Xiaomi 15S Pro */

/* METHOD_BUFFERED | FILE_ANY_ACCESS | FILE_DEVICE_UNKNOWN (0x22) -> custom range 0x80003000+ */
#define IOCTL_O1NPU_GET_INFO            0x80003000U /* out: O1NPU_INFO (128 B) */
#define IOCTL_O1NPU_GET_TELEMETRY       0x80003004U /* out: O1NPU_TELEMETRY (88 B) */
#define IOCTL_O1NPU_POWER_CTRL          0x80003008U /* in:  O1NPU_POWER_REQ (16 B), out: O1NPU_POWER_REPLY (16 B) */
#define IOCTL_O1NPU_SET_FREQ            0x8000300CU /* in:  O1NPU_FREQ_REQ (16 B), out: O1NPU_FREQ_REPLY (16 B) */
#define IOCTL_O1NPU_MBOX_XFER           0x80003010U /* in:  O1NPU_MBOX_REQ (72 B), out: O1NPU_MBOX_REPLY (72 B) */
#define IOCTL_O1NPU_VDSP_CTRL           0x80003014U /* in:  O1NPU_VDSP_REQ (16 B), out: O1NPU_VDSP_REPLY (24 B) */
#define IOCTL_O1NPU_SUBMIT_TASK         0x80003018U /* in:  O1NPU_TASK_SUBMIT (80 B), out: O1NPU_TASK_REPLY (32 B) */
#define IOCTL_O1NPU_SELFTEST            0x8000301CU /* out: O1NPU_SELFTEST_REPLY (48 B) */
#define IOCTL_O1NPU_POWER_PROBE         0x80003020U /* out: O1NPU_POWER_PROBE_REPLY (64 B): explicit gated power-on & SMMU/MBOX probe */

/* Capability & status bitmasks */
#define O1NPU_CAP_VOTEMNG_READY         (1U << 0)
#define O1NPU_CAP_LPIS_HWLOCK_READY     (1U << 1)
#define O1NPU_CAP_BL31_SMC_PROFILE      (1U << 2)
#define O1NPU_CAP_SMMU_IDR_VERIFIED     (1U << 3)
#define O1NPU_CAP_MBOX_MAPPED           (1U << 4)
#define O1NPU_CAP_VDSP_SMC_READY        (1U << 5)
#define O1NPU_CAP_VRING_QUEUE_READY     (1U << 6)
#define O1NPU_CAP_MITEE_FW_PENDING      (1U << 7) /* MCU FW requires MiTEE TA auth (not yet loaded) */
#define O1NPU_CAP_XCTRL_SMC_READY       (1U << 8) /* CPU0 SMC 0xC3002300 responded cleanly */
#define O1NPU_CAP_BOOT_TELEMETRY_ONLY   (1U << 9) /* Boot stayed in 0-SEA Stage 1..3 telemetry-only mode */
#define O1NPU_CAP_SMC_POWER_CONFIRMED   (1U << 10)/* SMC confirmed NPU power & clock ready before MMIO */

/* Power-gate result codes (shared by o1npu_core, kernel driver & o1npuctl --power-probe) */
#define O1NPU_GATE_ALLOW                 0
#define O1NPU_GATE_ERR_NO_VOTE_IDLE     -10 /* Pre-vote Mode 3 ack_reg != 1 (arbiter busy) */
#define O1NPU_GATE_ERR_ACK_STALE_IDLE   -11 /* Post-vote ack_reg stayed 1 at spin=0 (no 1->0->1 edge) */
#define O1NPU_GATE_ERR_ACK_TIMEOUT      -12 /* Post-vote ack_reg stayed 0 until timeout */
#define O1NPU_GATE_ERR_XCTRL_SMC_FAIL   -13 /* 0xC3002300 SMC returned non-zero error */
#define O1NPU_GATE_ERR_XCTRL_NOT_POWERED -14 /* 0xC3002300 reported powered == 0 */
#define O1NPU_GATE_ERR_PROFILE_SMC_FAIL -15 /* 0xC3002501 SMC returned non-zero error */
#define O1NPU_GATE_ERR_NPU_CLK_VOLT_OFF -16 /* 0xC3002501 reported freq0==0, volt==0, or active!=0x2EE */
#define O1NPU_GATE_ERR_USAGE_CONFLICT   -17 /* LPIS_ACTRL +0x7B8 owned by another master */
#define O1NPU_GATE_ERR_BOOT_POLICY_BLOCK -18 /* Boot policy blocks unverified subsys MMIO */

/* Power domain flags */
#define O1NPU_PWR_DOMAIN_SUBSYS         (1U << 0) /* VoteMng M3 arb 1 */
#define O1NPU_PWR_DOMAIN_VDSP           (1U << 1) /* VoteMng M3 arb 2 */
#define O1NPU_PWR_DOMAIN_OCM            (1U << 2) /* VoteMng M3 arb 6 */
#define O1NPU_PWR_DOMAIN_MASK           (O1NPU_PWR_DOMAIN_SUBSYS | O1NPU_PWR_DOMAIN_VDSP | O1NPU_PWR_DOMAIN_OCM)

/* Mailbox operation modes */
#define O1NPU_MBOX_OP_STATUS            0U /* Read channel SR/SEND/DSTATUS/MSTATUS without transmitting */
#define O1NPU_MBOX_OP_SEND              1U /* Send message on allowed TX channel (0x0A, 0x0B, 0x11) */
#define O1NPU_MBOX_OP_POLL_RX           2U /* Poll RX channel (0x00, 0x01, 0x07) & read message */

/* VDSP SMC actions */
#define O1NPU_VDSP_OP_READ_STAT         0U /* FID_BL31_HPC_XRP_READREG (0xC3000406, arg1=0) */
#define O1NPU_VDSP_OP_DISRESET          1U /* FID_BL31_HPC_XRP_DISRESET (0xC3000402) */
#define O1NPU_VDSP_OP_HALT              2U /* FID_BL31_HPC_XRP_HALT (0xC3000404) */
#define O1NPU_VDSP_OP_RELEASE           3U /* FID_BL31_HPC_XRP_RELEASE (0xC3000405) */
#define O1NPU_VDSP_OP_RESET             4U /* FID_BL31_HPC_XRP_RESET (0xC3000403) */
#define O1NPU_VDSP_OP_NPU_SHUTDOWN      5U /* FID_BL31_HPC_SHUTDOWN (0xC3000409) */

/* Task submission opcodes & completion status */
#define O1NPU_TASK_OP_PING_TELEMETRY    1U /* Non-destructive vring enqueue + telemetry echo */
#define O1NPU_TASK_OP_VRING_LOOPBACK    2U /* Enqueue descriptor into VirtIO vring0 & verify ring roundtrip */
#define O1NPU_TASK_OP_MBOX_KICK         3U /* Enqueue vring0 + trigger hpc_mbox TX kick (requires MCU FW) */

#define O1NPU_TASK_STATUS_OK            0U
#define O1NPU_TASK_STATUS_NO_FIRMWARE   1U /* Hardware transport ready; MiTEE MCU FW not loaded */
#define O1NPU_TASK_STATUS_POWER_OFF     2U
#define O1NPU_TASK_STATUS_QUEUE_FULL    3U
#define O1NPU_TASK_STATUS_INVAL         4U

/* Self-test bitmask */
#define O1NPU_ST_PRJ060_GUARD           (1U << 0)
#define O1NPU_ST_BL31_PROFILE_SMC       (1U << 1)
#define O1NPU_ST_LPIS_ACTRL_READ        (1U << 2)
#define O1NPU_ST_VOTEMNG_FREQ_READ      (1U << 3)
#define O1NPU_ST_SUBSYS_POWER           (1U << 4)
#define O1NPU_ST_SMMU_IDR_MATCH         (1U << 5)
#define O1NPU_ST_MBOX_PROBE             (1U << 6)
#define O1NPU_ST_VRING_LOOPBACK         (1U << 7)

typedef struct _O1NPU_INFO {
    uint32_t abi_version;        /* 1 */
    uint32_t board_id;           /* O1NPU_BOARD_JINGHU or O1NPU_BOARD_DIJUN */
    uint32_t stage;              /* 0..6 (6 = hw probed & ready) */
    uint32_t hw_ready;           /* 1 if safe bringup succeeded */
    uint32_t capabilities;       /* O1NPU_CAP_* */
    uint32_t power_mask;         /* Active O1NPU_PWR_DOMAIN_* */
    uint32_t npu_usage_status;   /* LPIS_ACTRL+0x7B8 [3:2]: 0=IDLE, 1=ACPU, 2/3=OTHER */
    uint32_t opp_count;          /* 5 */
    uint32_t opp_mhz[5];         /* 177, 355, 538, 855, 1200 */
    uint32_t smmu_idr0;          /* Expected 0x080F7E0F */
    uint32_t smmu_idr1;          /* Expected 0x0E739D08 */
    uint32_t smmu_idr3;          /* Expected 0x0000003C */
    uint32_t smmu_idr5;          /* Expected 0x00200072 */
    uint32_t smmu_idr_match;     /* 1 if all 4 IDRs match silicon spec */
    uint32_t mbox_ris_rpmsg;     /* IPCM_RIS(2) */
    uint32_t mbox_ris_resv0;     /* IPCM_RIS(3) */
    uint32_t mbox_ris_resv1;     /* IPCM_RIS(4) */
    uint32_t boot_rc;            /* 0 on clean bringup */
    uint64_t bringup_us;
    uint64_t mbox_phys_base;     /* 0xE9626000 */
    uint64_t smmu_phys_base;     /* 0xE9400000 */
    uint64_t ocm_phys_base;      /* 0x8_40000000 */
    uint32_t ocm_size_bytes;     /* 0x440000 */
    uint32_t reserved;
} O1NPU_INFO;

typedef struct _O1NPU_TELEMETRY {
    uint32_t bl31_profile_rc;
    uint32_t bl31_freq0_khz;     /* x1 from 0xC3002501 */
    uint32_t bl31_freq1_khz;     /* x2 from 0xC3002501 */
    uint32_t bl31_volt_raw;      /* x3 from 0xC3002501 */
    uint32_t bl31_active_flag;   /* x4 from 0xC3002501 (0x2EE if active) */
    uint32_t lpis_usage_raw;     /* raw LPIS_ACTRL + 0x7B8 */
    uint32_t vm_min_mhz;         /* VoteMng M2 arb5 min result */
    uint32_t vm_max_mhz;         /* VoteMng M2 arb5 max result */
    uint32_t vm_dmd_mhz;         /* VoteMng M2 arb5 dmd result */
    uint32_t power_mask;         /* Active O1NPU_PWR_DOMAIN_* */
    uint32_t smmu_cr0;
    uint32_t smmu_gerror;
    uint32_t mbox_ris[3];        /* RIS(2..4) */
    uint32_t reserved;
    uint64_t tasks_submitted;
    uint64_t tasks_completed;
    uint64_t mbox_tx_count;
} O1NPU_TELEMETRY;

typedef struct _O1NPU_POWER_REQ {
    uint32_t domain_mask;        /* O1NPU_PWR_DOMAIN_* */
    uint32_t enable;             /* 1 = power ON, 0 = power OFF */
    uint32_t flags;
    uint32_t reserved;
} O1NPU_POWER_REQ;

typedef struct _O1NPU_POWER_REPLY {
    uint32_t power_mask;         /* Resulting active domain mask */
    uint32_t npu_usage_status;   /* LPIS_ACTRL + 0x7B8 [3:2] */
    int32_t  hw_rc;
    uint32_t reserved;
} O1NPU_POWER_REPLY;

typedef struct _O1NPU_FREQ_REQ {
    uint32_t min_mhz;            /* Must match one of {177, 355, 538, 855, 1200} */
    uint32_t max_mhz;            /* Must match one of {177, 355, 538, 855, 1200}, >= min_mhz */
    uint32_t flags;
    uint32_t reserved;
} O1NPU_FREQ_REQ;

typedef struct _O1NPU_FREQ_REPLY {
    uint32_t applied_min_mhz;
    uint32_t applied_max_mhz;
    uint32_t readback_min_mhz;
    uint32_t readback_max_mhz;
} O1NPU_FREQ_REPLY;

typedef struct _O1NPU_MBOX_REQ {
    uint32_t op;                 /* O1NPU_MBOX_OP_* */
    uint32_t channel;            /* 0..31 */
    uint32_t dst_irq;            /* 0..31 (for SEND) */
    uint32_t ack_irq;            /* 0..31 (for SEND) */
    uint32_t word_count;         /* 0..14 */
    uint32_t words[14];
} O1NPU_MBOX_REQ;

typedef struct _O1NPU_MBOX_REPLY {
    uint32_t sr;
    uint32_t send_reg;
    uint32_t dstatus;
    uint32_t mstatus;
    uint32_t word_count;
    uint32_t words[14];
} O1NPU_MBOX_REPLY;

typedef struct _O1NPU_VDSP_REQ {
    uint32_t op;                 /* O1NPU_VDSP_OP_* */
    uint32_t arg1;
    uint32_t flags;
    uint32_t reserved;
} O1NPU_VDSP_REQ;

typedef struct _O1NPU_VDSP_REPLY {
    uint64_t smc_a0;
    uint64_t smc_a1;
    uint32_t power_mask;
    uint32_t reserved;
} O1NPU_VDSP_REPLY;

typedef struct _O1NPU_TASK_SUBMIT {
    uint32_t op;                 /* O1NPU_TASK_OP_* */
    uint32_t priority;           /* 0..3 (xrp_queue has 4 priorities) */
    uint32_t flags;
    uint32_t payload_bytes;      /* <= 48 */
    uint64_t client_tag;
    uint8_t  payload[48];
    uint64_t reserved;
} O1NPU_TASK_SUBMIT;

typedef struct _O1NPU_TASK_REPLY {
    uint64_t task_id;
    uint64_t client_tag;
    uint32_t status;             /* O1NPU_TASK_STATUS_* */
    uint32_t vring_idx;
    uint32_t checksum;
    uint32_t reserved;
} O1NPU_TASK_REPLY;

typedef struct _O1NPU_SELFTEST_REPLY {
    uint32_t pass_mask;          /* O1NPU_ST_* passed */
    uint32_t run_mask;           /* O1NPU_ST_* attempted */
    uint32_t smmu_idr0;
    uint32_t smmu_idr1;
    uint32_t smmu_idr3;
    uint32_t smmu_idr5;
    uint32_t bl31_freq0_khz;
    uint32_t vm_min_mhz;
    uint32_t vm_max_mhz;
    uint32_t npu_usage_status;
    uint32_t vring_checksum;
    uint32_t overall_pass;       /* 1 if all mandatory checks passed */
} O1NPU_SELFTEST_REPLY;

typedef struct _O1NPU_POWER_PROBE_REPLY {
    int32_t  gate_rc;            /* O1NPU_GATE_ALLOW (0) or negative O1NPU_GATE_ERR_* */
    uint32_t probe_allowed;      /* 1 ONLY if SMC + VoteMng M3 confirmed power & clock */
    uint32_t ack_before;         /* VoteMng M3 pre-vote ack bit (1=IDLE) */
    uint32_t ack_saw_busy;       /* 1 if ack bit observed dropping 1->0 after vote write */
    uint32_t ack_after;          /* VoteMng M3 post-vote ack bit (1=ACK) */
    uint32_t ack_spin_count;     /* Poll count after busy drop */
    uint32_t xctrl_smc_rc;       /* x0 from CPU0 SMC 0xC3002300 */
    uint32_t xctrl_powered;      /* 1 if 0xC3002300 reported powered != 0 */
    uint32_t profile_smc_rc;     /* x0 from CPU0 SMC 0xC3002501 */
    uint32_t profile_freq0_khz;  /* x1 from CPU0 SMC 0xC3002501 */
    uint32_t profile_volt_raw;   /* x3 from CPU0 SMC 0xC3002501 */
    uint32_t profile_active;     /* x4 from CPU0 SMC 0xC3002501 (0x2EE when active) */
    uint32_t smmu_probed;        /* 1 if 0xE9400000 safely probed after gate allow */
    uint32_t smmu_idr_match;     /* 1 if SMMUv3 IDR0/1/3/5 match silicon spec */
    uint32_t mbox_probed;        /* 1 if 0xE9626000 safely probed after gate allow */
    uint32_t power_mask;         /* Resulting active O1NPU_PWR_DOMAIN_* */
} O1NPU_POWER_PROBE_REPLY;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define O1NPU_STATIC_ASSERT(c, m) _Static_assert(c, m)
#else
#define O1NPU_STATIC_ASSERT(c, m)
#endif

O1NPU_STATIC_ASSERT(sizeof(O1NPU_INFO) == 128, "O1NPU_INFO size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_TELEMETRY) == 88, "O1NPU_TELEMETRY size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_POWER_REQ) == 16, "O1NPU_POWER_REQ size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_POWER_REPLY) == 16, "O1NPU_POWER_REPLY size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_FREQ_REQ) == 16, "O1NPU_FREQ_REQ size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_FREQ_REPLY) == 16, "O1NPU_FREQ_REPLY size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_MBOX_REQ) == 76, "O1NPU_MBOX_REQ size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_MBOX_REPLY) == 76, "O1NPU_MBOX_REPLY size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_VDSP_REQ) == 16, "O1NPU_VDSP_REQ size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_VDSP_REPLY) == 24, "O1NPU_VDSP_REPLY size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_TASK_SUBMIT) == 80, "O1NPU_TASK_SUBMIT size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_TASK_REPLY) == 32, "O1NPU_TASK_REPLY size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_SELFTEST_REPLY) == 48, "O1NPU_SELFTEST_REPLY size");
O1NPU_STATIC_ASSERT(sizeof(O1NPU_POWER_PROBE_REPLY) == 64, "O1NPU_POWER_PROBE_REPLY size");

#ifdef __cplusplus
}
#endif

#endif /* O1NPU_IOCTL_H */
