/*
 * o1gpu_ioctl.h - Shared User/Kernel ABI v2 for o1gpu.sys (Immortalis-G925 MC16 / Mali CSF v13)
 *
 * Reuses XringMaliCsfABI.h fixed-size wire structs verbatim so Windows userspace tools
 * and future Mesa PanVK / Vulkan ICD clients share the exact PanVK-compatible ABI v2.
 */

#ifndef O1GPU_IOCTL_H
#define O1GPU_IOCTL_H

#include <stdint.h>
#include "XringMaliCsfABI.h"

#ifdef __cplusplus
extern "C" {
#endif

/* METHOD_BUFFERED | FILE_ANY_ACCESS | FILE_DEVICE_UNKNOWN (0x22) -> custom range 0x80002000+ */
#define IOCTL_O1GPU_GET_INFO            0x80002000U /* out: O1GPU_INFO */
#define IOCTL_O1GPU_QUERY_DEV_INFO      0x80002004U /* out: XringMaliAbiDeviceInfo (184 B) */
#define IOCTL_O1GPU_GET_STATUS          0x80002008U /* out: XringMaliAbiStatus (32 B) */
#define IOCTL_O1GPU_GET_TIMESTAMP       0x8000200CU /* out: XringMaliAbiTimestampReply (16 B) */
#define IOCTL_O1GPU_BO_ALLOC            0x80002010U /* in:  XringMaliAbiBoAlloc, out: XringMaliAbiBoAllocReply */
#define IOCTL_O1GPU_BO_FREE             0x80002014U /* in:  XringMaliAbiBoFree */
#define IOCTL_O1GPU_BO_CPU_MAP          0x80002018U /* in:  XringMaliAbiBoCpuMap, out: O1GPU_BO_CPU_MAP_REPLY */
#define IOCTL_O1GPU_BO_CPU_UNMAP        0x8000201CU /* in:  O1GPU_BO_CPU_UNMAP */
#define IOCTL_O1GPU_VM_MAP              0x80002020U /* in:  XringMaliAbiVmMap, out: XringMaliAbiVmMapReply */
#define IOCTL_O1GPU_VM_UNMAP            0x80002024U /* in:  XringMaliAbiVmUnmap */
#define IOCTL_O1GPU_GROUP_CREATE        0x80002028U /* in:  XringMaliAbiGroupCreate, out: O1GPU_GROUP_CREATE_REPLY */
#define IOCTL_O1GPU_GROUP_DESTROY       0x8000202CU /* in:  XringMaliAbiGroupDestroy */
#define IOCTL_O1GPU_GROUP_SUBMIT        0x80002030U /* in:  XringMaliAbiGroupSubmit, out: XringMaliAbiGroupSubmitReply */
#define IOCTL_O1GPU_GROUP_WAIT          0x80002034U /* in:  XringMaliAbiGroupWait, out: XringMaliAbiGroupWaitReply */
#define IOCTL_O1GPU_GROUP_GET_STATE     0x80002038U /* in:  XringMaliAbiGroupGetState, out: XringMaliAbiGroupGetStateReply */
#define IOCTL_O1GPU_TILER_HEAP_CREATE   0x8000203CU /* in:  XringMaliAbiTilerHeapCreate, out: XringMaliAbiTilerHeapCreateReply */
#define IOCTL_O1GPU_TILER_HEAP_DESTROY  0x80002040U /* in:  XringMaliAbiTilerHeapDestroy */
#define IOCTL_O1GPU_GET_DIAG            0x80002044U /* out: O1GPU_DIAG (Stage G3 shader/fault telemetry) */

/* Legacy Stage G1 info struct (preserved backward-compatible, abi_version=2) */
typedef struct _O1GPU_INFO {
    uint32_t abi_version;        /* 2 */
    uint32_t stage;              /* 0..7 (7 = HW CSG0 self-test PASS & Stage G2 KMD live) */
    uint32_t gpu_id;             /* 0xD8300015 (G925 MC16) */
    uint32_t csf_id;             /* 0x04200412 */
    uint64_t shader_present;     /* 0x05770677 (16 shader cores) */
    uint64_t l2_present;
    uint64_t tiler_present;
    uint64_t gpu_features;
    uint32_t glb_version;        /* 0x030A0000 */
    uint32_t group_num;          /* 8 */
    uint32_t stream_num;         /* 8 */
    uint32_t cs_reg_count;       /* 128 */
    uint32_t scoreboard_slots;   /* 16 */
    uint32_t memrepair_ok;
    uint32_t selftest_ok;
    uint32_t fault_mask;
    uint64_t pwr_us;
    uint64_t mcu_us;
    uint64_t ping_us;
    uint64_t csg_us;
    uint64_t exec_us;
    uint32_t st_call_word;       /* 0xCA119B03 */
    uint32_t st_sync32;          /* 0xCAFEBABF */
    uint64_t st_fence64;         /* 0x0000000100000001 */
} O1GPU_INFO;

/* Windows zero-copy UserMode WC CPU mapping replies */
typedef struct _O1GPU_BO_CPU_MAP_REPLY {
    uint64_t cpu_va;             /* Userspace Write-Combined virtual address in caller process */
    uint64_t bytes;
    uint32_t token;
    uint32_t reserved;
} O1GPU_BO_CPU_MAP_REPLY;

typedef struct _O1GPU_BO_CPU_UNMAP {
    uint64_t handle;
    uint64_t cpu_va;
    uint32_t token;
    uint32_t reserved;
} O1GPU_BO_CPU_UNMAP;

typedef struct _O1GPU_GROUP_CREATE_REPLY {
    XringMaliAbiGroupCreateReply base; /* 32 B */
    uint64_t fence_cpu_va;             /* Zero-copy userspace WC pointer to 64-bit hardware fence slots */
} O1GPU_GROUP_CREATE_REPLY;

/* Stage G3 live silicon power & fault diagnostic snapshot (80 B) */
typedef struct _O1GPU_DIAG {
    uint64_t shader_ready;
    uint64_t l2_ready;
    uint64_t tiler_ready;
    uint32_t mcu_status;
    uint32_t gpu_faultstatus;
    uint64_t gpu_faultaddress;
    uint32_t last_as_nr;
    uint32_t last_as_faultstatus;
    uint64_t last_as_faultaddress;
    uint32_t last_cs_fault;
    uint32_t last_cs_fatal;
    uint64_t last_cs_fault_info;
    uint64_t last_cs_fatal_info;
    uint64_t last_cs_cmd_ptr;
} O1GPU_DIAG;

XRING_MALI_STATIC_ASSERT(sizeof(O1GPU_BO_CPU_MAP_REPLY) == 24, "O1GPU_BO_CPU_MAP_REPLY size");
XRING_MALI_STATIC_ASSERT(sizeof(O1GPU_BO_CPU_UNMAP) == 24, "O1GPU_BO_CPU_UNMAP size");
XRING_MALI_STATIC_ASSERT(sizeof(O1GPU_GROUP_CREATE_REPLY) == 40, "O1GPU_GROUP_CREATE_REPLY size");
XRING_MALI_STATIC_ASSERT(sizeof(O1GPU_DIAG) == 88, "O1GPU_DIAG size");

#ifdef __cplusplus
}
#endif

#endif /* O1GPU_IOCTL_H */
