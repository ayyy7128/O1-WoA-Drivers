/*
 * o1tee_ioctl.h - Shared IOCTL contract between o1tee.sys and o1teectl.exe
 *
 * Stage-1 PoC for Xiaomi Pad 7S Pro (violin / XRING O1) MiTEE FF-A (SP 0x8003)
 * and Goodix side-mounted capacitive fingerprint sensor bring-up.
 */
#ifndef O1TEE_IOCTL_H
#define O1TEE_IOCTL_H

#include <stdint.h>

#define O1TEE_DEVICE_NT      L"\\Device\\O1Tee"
#define O1TEE_DOS_NT         L"\\??\\O1Tee"
#define O1TEE_WIN32_PATH     "\\\\.\\O1Tee"

/* CTL_CODE(FILE_DEVICE_UNKNOWN=0x22, func, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define O1TEE_CTL(fn) ((uint32_t)((0x22u << 16) | ((fn) << 2)))

#define IOCTL_O1TEE_PROBE        O1TEE_CTL(0x800) /* FF-A init + SP 0x8003 + 0x0A SHM + 0x0C MQ */
#define IOCTL_O1TEE_FP_HW        O1TEE_CTL(0x801) /* hldo7 power + xsp1 pinctrl + GPIO_162 reset + IRQ read */
#define IOCTL_O1TEE_SHM_ALLOC    O1TEE_CTL(0x802) /* alloc from static 4MiB pool or FFA_MEM_SHARE */
#define IOCTL_O1TEE_SHM_FREE     O1TEE_CTL(0x803) /* free static or FFA_MEM_SHARE */
#define IOCTL_O1TEE_SHM_WRITE    O1TEE_CTL(0x804) /* write bytes into a SHM handle */
#define IOCTL_O1TEE_SHM_READ     O1TEE_CTL(0x805) /* read bytes from a SHM handle */
#define IOCTL_O1TEE_CALL_START   O1TEE_CTL(0x806) /* submit OP-TEE msg_arg; returns DONE or RPC_PENDING */
#define IOCTL_O1TEE_CALL_RESUME  O1TEE_CTL(0x807) /* reply to userspace-handled RPC; returns DONE or RPC_PENDING */
#define IOCTL_O1TEE_RAW_FFA      O1TEE_CTL(0x808) /* diagnostic raw mitee_ffa_call(d0..d4) */
#define IOCTL_O1TEE_GET_LOG      O1TEE_CTL(0x809) /* read kernel ring log */
#define IOCTL_O1TEE_SHM_FIND     O1TEE_CTL(0x80A) /* resolve cookie/ffa_handle -> shm_id */
#define IOCTL_O1TEE_MEMLOG       O1TEE_CTL(0x80B) /* read MiTEE S-EL1 memlog via fast SMC 0x0B */
#define IOCTL_O1TEE_FFA_FEATURES O1TEE_CTL(0x80C) /* query EL3 FFA_FEATURES (NPI/SRI/MEI/FIDs) */

/* OP-TEE message commands */
#define OPTEE_MSG_CMD_OPEN_SESSION     0u
#define OPTEE_MSG_CMD_INVOKE_COMMAND   1u
#define OPTEE_MSG_CMD_CLOSE_SESSION    2u
#define OPTEE_MSG_CMD_CANCEL           3u
#define OPTEE_MSG_CMD_REGISTER_SHM     4u
#define OPTEE_MSG_CMD_UNREGISTER_SHM   5u

/* OP-TEE param attr types */
#define OPTEE_MSG_ATTR_TYPE_NONE          0x0u
#define OPTEE_MSG_ATTR_TYPE_VALUE_INPUT   0x1u
#define OPTEE_MSG_ATTR_TYPE_VALUE_OUTPUT  0x2u
#define OPTEE_MSG_ATTR_TYPE_VALUE_INOUT   0x3u
#define OPTEE_MSG_ATTR_TYPE_FMEM_INPUT    0x5u
#define OPTEE_MSG_ATTR_TYPE_FMEM_OUTPUT   0x6u
#define OPTEE_MSG_ATTR_TYPE_FMEM_INOUT    0x7u
#define OPTEE_MSG_ATTR_TYPE_TMEM_INPUT    0x9u
#define OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT   0xAu
#define OPTEE_MSG_ATTR_TYPE_TMEM_INOUT    0xBu
#define OPTEE_MSG_ATTR_META               0x100u

/* OP-TEE RPC commands */
#define OPTEE_MSG_RPC_CMD_LOAD_TA      0u
#define OPTEE_MSG_RPC_CMD_RPMB         1u
#define OPTEE_MSG_RPC_CMD_FS           2u
#define OPTEE_MSG_RPC_CMD_GET_TIME     3u
#define OPTEE_MSG_RPC_CMD_WAIT_QUEUE   4u
#define OPTEE_MSG_RPC_CMD_SUSPEND      5u
#define OPTEE_MSG_RPC_CMD_SHM_ALLOC    6u
#define OPTEE_MSG_RPC_CMD_SHM_FREE     7u
#define OPTEE_MSG_RPC_CMD_CALLBACK     0x5Au

/* SHM pool types for IOCTL_O1TEE_SHM_ALLOC */
#define O1TEE_SHM_STATIC   0u  /* inside MiTEE 4MiB static pool (0xA0A00000) -> TMEM */
#define O1TEE_SHM_FFA      1u  /* paged kernel buffer shared via FFA_MEM_SHARE -> FMEM */

/* Call states */
#define O1TEE_CALL_DONE         0u
#define O1TEE_CALL_RPC_PENDING  1u
#define O1TEE_CALL_ERROR        2u

/* FP hardware sub-commands */
#define O1TEE_FP_POWER_ON       1u
#define O1TEE_FP_POWER_OFF      2u
#define O1TEE_FP_RESET          3u
#define O1TEE_FP_PINCTRL_INIT   4u
#define O1TEE_FP_READ_IRQ       5u

typedef struct {
    uint32_t cpu_index;        /* input: preferred CPU for MiTEE calls (2 default, 0 fallback) */
    uint32_t flags;            /* input: bit0 = force re-probe */
    uint32_t ffa_version;      /* output */
    uint16_t host_id;          /* output */
    uint16_t mitee_sp_id;      /* output: expected 0x8003 */
    uint32_t probe_stage;      /* output: last reached stage */
    int32_t  probe_err;        /* output: 0 on success */
    uint64_t shm_pa;           /* output: expected 0xA0A00000 */
    uint64_t shm_size;         /* output: expected 0x400000 */
    uint64_t shm_cache_attr;   /* output */
    uint64_t mq_pa;            /* output */
    uint64_t tx_pa;            /* output */
    uint64_t rx_pa;            /* output */
} O1TEE_PROBE_DATA;

typedef struct {
    uint32_t op;               /* O1TEE_FP_* */
    uint32_t arg0;             /* delay_ms for RESET, etc. */
    int32_t  status;           /* output: 0 ok */
    uint32_t irq_level;        /* output: GPIO_005 level */
    uint32_t rst_level;        /* output: GPIO_162 level */
    uint32_t hldo7_en;         /* output: hldo7 enabled state */
    uint64_t extra0;
    uint64_t extra1;
} O1TEE_FP_HW_DATA;

typedef struct {
    uint32_t kind;             /* O1TEE_SHM_STATIC or O1TEE_SHM_FFA */
    uint32_t size;             /* bytes */
    uint32_t shm_id;           /* output: local handle ID (1..N) */
    int32_t  status;           /* output: 0 ok */
    uint64_t pa_or_handle;     /* output: PA for STATIC, FFA handle for FFA */
    uint64_t cookie;           /* output: shm_ref cookie */
} O1TEE_SHM_ALLOC_DATA;

typedef struct {
    uint32_t shm_id;
    uint32_t reserved;
} O1TEE_SHM_FREE_DATA;

typedef struct {
    uint32_t shm_id;
    uint32_t offset;
    uint32_t length;
    int32_t  status;
    /* Followed immediately by payload bytes in the same IOCTL buffer */
} O1TEE_SHM_RW_HDR;

typedef struct {
    uint64_t attr;
    uint64_t a;
    uint64_t b;
    uint64_t c;
} O1TEE_MSG_PARAM;

#define O1TEE_MAX_PARAMS 6u

typedef struct {
    uint32_t cmd;
    uint32_t func;
    uint32_t session;
    uint32_t cancel_id;
    uint32_t pad;
    uint32_t ret;
    uint32_t ret_origin;
    uint32_t num_params;
    O1TEE_MSG_PARAM params[O1TEE_MAX_PARAMS];
} O1TEE_MSG_ARG;

typedef struct {
    uint32_t state;            /* output: O1TEE_CALL_DONE / RPC_PENDING / ERROR */
    uint32_t task_id;          /* in/out */
    uint32_t rpc_count;        /* output: total RPCs processed so far */
    int32_t  err;              /* output: transport error if state == ERROR */
    O1TEE_MSG_ARG arg;         /* in/out: request/response or pending RPC */
} O1TEE_CALL_DATA;

typedef struct {
    uint32_t cpu_index;
    uint32_t sp_id;            /* 0x8003 default */
    uint64_t d[5];             /* in/out */
    uint64_t raw_x0;           /* output */
    int32_t  err;              /* output */
} O1TEE_RAW_FFA_DATA;

typedef struct {
    uint32_t cpu_index;        /* input */
    int32_t  err;              /* output: 0 ok */
    uint64_t pa;               /* output: raw memlog PA from SMC 0x0B */
    uint64_t size;             /* output: raw memlog size from SMC 0x0B */
    uint32_t hdr[16];          /* output: first 64 bytes of mapped memlog */
    uint32_t text_len;         /* output: bytes copied into text[] */
    char     text[4096];       /* output: printable tail of MiTEE S-EL1 log */
} O1TEE_MEMLOG_DATA;

typedef struct {
    uint32_t feature_id;       /* input: 1=NPI, 2=SRI, 3=MEI, or FFA FID */
    uint32_t input_props;      /* input: 0 */
    uint64_t out_x0;           /* output */
    uint64_t out_x2;           /* output: INTID or feature properties */
    uint64_t out_x3;           /* output */
} O1TEE_FFA_FEAT_DATA;

#endif /* O1TEE_IOCTL_H */
