#ifndef O1SENSOR_IOCTL_H
#define O1SENSOR_IOCTL_H

#include <stdint.h>

/* Sideband device & symlink */
#define O1SENSOR_CDO_NAME_W       L"\\Device\\O1Sensor"
#define O1SENSOR_SYMLINK_NAME_W   L"\\DosDevices\\O1Sensor"
#define O1SENSOR_USER_PATH_W      L"\\\\.\\O1Sensor"

/* CTL_CODE(0x8000, func, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define O1SENSOR_CTL_CODE(fn)     ((uint32_t)((0x8000U << 16) | ((fn) << 2)))

#define IOCTL_O1SENSOR_GET_STATUS    O1SENSOR_CTL_CODE(0x800U)
#define IOCTL_O1SENSOR_PROBE_REINIT  O1SENSOR_CTL_CODE(0x801U)
#define IOCTL_O1SENSOR_INJECT        O1SENSOR_CTL_CODE(0x802U)
#define IOCTL_O1SENSOR_CLEAR_INJECT  O1SENSOR_CTL_CODE(0x803U)
#define IOCTL_O1SENSOR_READ_LOG      O1SENSOR_CTL_CODE(0x804U)
#define IOCTL_O1SENSOR_READ_DDR_LOG  O1SENSOR_CTL_CODE(0x805U)
#define IOCTL_O1SENSOR_IPC_TX        O1SENSOR_CTL_CODE(0x806U)

#define O1SENSOR_ABI_VERSION      1U
#define O1SENSOR_RAW_RING_COUNT   4U
#define O1SENSOR_RAW_PKT_MAX      64U
#define O1SENSOR_LOG_OUT_MAX      8192U

/* Boot / operational states */
#define O1SENSOR_STATE_INIT           0U
#define O1SENSOR_STATE_ALREADY_BOOTED 1U
#define O1SENSOR_STATE_BOOTED_BY_DRV  2U
#define O1SENSOR_STATE_ACTIVE         3U
#define O1SENSOR_STATE_STANDBY_DIAG   4U

typedef struct _O1SENSOR_RAW_PKT {
    uint16_t length;
    uint16_t tag;
    uint8_t  data[O1SENSOR_RAW_PKT_MAX];
} O1SENSOR_RAW_PKT;

typedef struct _O1SENSOR_STATUS {
    uint32_t abi_version;
    uint32_t driver_version;        /* 0x01000001 = 1.0.0.1 */
    uint32_t boot_state;
    uint32_t sh_status_raw;         /* 0xE1508088 */
    uint32_t spmi_rail_mask;        /* bit0=lldo3, bit1=mldo4, bit2=hldo6 */
    uint32_t last_error;
    uint32_t ipc_tx_count;
    uint32_t ipc_rx_count;
    uint32_t ipc_err_count;
    uint32_t hid_reports_sent;
    uint32_t accel_found;
    uint32_t gyro_found;
    uint8_t  accel_id[16];
    uint8_t  gyro_id[16];
    int32_t  accel_mg[3];           /* milli-G (1000 = 1.0 G) */
    int32_t  gyro_mdps[3];          /* milli-deg/sec (1000 = 1.0 deg/s) */
    uint64_t accel_ts_ns;
    uint64_t gyro_ts_ns;
    uint32_t accel_samples;
    uint32_t gyro_samples;
    uint32_t inject_active;
    uint32_t hid_accel_reporting;
    uint32_t hid_gyro_reporting;
    uint32_t hid_accel_interval_ms;
    uint32_t hid_gyro_interval_ms;
    uint32_t raw_rx_total;
    O1SENSOR_RAW_PKT raw_rx[O1SENSOR_RAW_RING_COUNT];
} O1SENSOR_STATUS;

typedef struct _O1SENSOR_INJECT_REQ {
    int32_t  accel_mg[3];
    int32_t  gyro_mdps[3];
    uint32_t flags;                 /* bit0=set accel, bit1=set gyro */
} O1SENSOR_INJECT_REQ;

#define O1SENSOR_INJECT_ACCEL  0x01U
#define O1SENSOR_INJECT_GYRO   0x02U

typedef struct _O1SENSOR_IPC_TX_REQ {
    uint32_t mbox;
    uint32_t src_chn;
    uint32_t dst_chn;
    uint16_t tag;
    uint8_t  cmd;
    uint8_t  flags;         /* 0x10=short, 0x90=TX_SHM */
    uint16_t payload_len;   /* <= 52 */
    uint16_t shm_pad_len;   /* if flags & 0x80, pad TX_SHM payload to this len (<= 1024) */
    uint8_t  pad_byte;      /* e.g. 0xA5 (ADT_WRAP) or 0x00 */
    uint8_t  _rsv[3];
    uint8_t  payload[52];
} O1SENSOR_IPC_TX_REQ;

typedef struct _O1SENSOR_IPC_TX_RSP {
    int32_t  tx_rc;
    uint32_t txshm0_after;
    uint32_t rx_count;
    uint32_t rx_mbox;
    uint8_t  rx_frame[60];
} O1SENSOR_IPC_TX_RSP;

#endif /* O1SENSOR_IOCTL_H */
