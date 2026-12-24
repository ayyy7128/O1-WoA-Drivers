/*
 * o1dp_ioctl.h - Shared User/Kernel ABI for o1dp.sys (Xiaomi Pad 7 Ultra / XRING O1 DisplayPort Alt-Mode)
 */

#ifndef O1DP_IOCTL_H
#define O1DP_IOCTL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IOCTL_O1DP_GET_STATUS       0x80003000u /* out: O1DP_STATUS_INFO */
#define IOCTL_O1DP_PROBE_HW         0x80003004u /* out: O1DP_STATUS_INFO (read-only HW probe) */
#define IOCTL_O1DP_AUTO_START       0x80003008u /* in: O1DP_START_REQ, out: O1DP_STATUS_INFO */
#define IOCTL_O1DP_FORCE_START      0x8000300Cu /* in: O1DP_START_REQ, out: O1DP_STATUS_INFO */
#define IOCTL_O1DP_SET_PATTERN      0x80003010u /* in: O1DP_PATTERN_REQ */
#define IOCTL_O1DP_STOP             0x80003014u /* no payload */

typedef struct _O1DP_START_REQ {
    uint32_t mode_id;       /* 0 = 1080p60 (148.5 MHz), 1 = 4K60 (594 MHz) */
    uint32_t pattern;       /* 0 = Colorbar, 1 = Red, 2 = Green, 3 = Blue */
    uint32_t force_orient;  /* 0 = CC1 normal, 1 = CC2 flipped (used by FORCE_START) */
    uint32_t force_lanes;   /* 4 = 4-lane DP, 2 = 2-lane USB+DP (used by FORCE_START) */
    uint32_t prefer_4lane;  /* 1 = prefer Pin C/E 4-lane DP during PD negotiation */
    uint32_t reserved;
} O1DP_START_REQ;

typedef struct _O1DP_PATTERN_REQ {
    uint32_t pattern;       /* 0 = Colorbar, 1 = Red, 2 = Green, 3 = Blue */
    uint32_t bpc;           /* 8 or 10 */
} O1DP_PATTERN_REQ;

typedef struct _O1DP_STATUS_INFO {
    uint32_t abi_version;       /* 1 */
    int32_t  last_rc;           /* 0 = OK, negative = O1DpStatus/O1PdStatus */
    uint32_t stage_mask;        /* bit0=I2C, bit1=SC6601A, bit2=PD_DP, bit3=HL5281, bit4=PS5169, bit5=COMBO, bit6=HSS1/PLL, bit7=AUX/EDID, bit8=LT, bit9=VG_ON */
    uint32_t active;            /* 1 = live DP output active */

    /* Hardware IDs & Live Probe */
    uint16_t sc6601a_vid;
    uint16_t sc6601a_pid;
    uint16_t ps5169_chip_id;
    uint8_t  ps5169_rev;
    uint8_t  hl5281_dev_id;
    uint8_t  hl5281_sw_status;  /* Expect 0x1C (CC1) or 0x23 (CC2) when active */
    uint8_t  cc_status;
    uint8_t  pwr_status;
    uint8_t  orientation;       /* 0=CC1, 1=CC2 */

    /* USB-PD Negotiation */
    uint8_t  pd_power_role;     /* 0=Sink, 1=Source */
    uint8_t  pd_data_role;      /* 0=UFP, 1=DFP */
    uint8_t  pd_dp_pin;         /* 0x04(C), 0x08(D), 0x10(E) */
    uint8_t  pd_hpd_high;
    uint32_t pd_dp_mode_vdo;
    uint32_t pd_dp_status_vdo;

    /* ComboPHY / Clocks / Link */
    uint32_t usb_sctrl_bypass;
    uint32_t dp_pll_rate_hz;
    uint32_t dp_pll_locked;
    uint8_t  dpcd_rev;
    uint8_t  dpcd_max_bw;
    uint8_t  dpcd_max_lanes;
    uint8_t  trained_lanes;
    uint32_t trained_rate;      /* 0=RBR, 1=HBR, 2=HBR2 */
    uint32_t pattern;           /* 0..3 */

    /* Monitor EDID Summary */
    uint32_t edid_valid;
    char     edid_mfr[4];       /* 3-char PNP ID + NUL */
    char     edid_name[16];     /* ASCII monitor name from 0xFC descriptor */
    uint32_t edid_pref_w;
    uint32_t edid_pref_h;
    uint32_t edid_pref_pclk_khz;
    uint8_t  edid_raw[256];
} O1DP_STATUS_INFO;

#ifdef __cplusplus
}
#endif

#endif /* O1DP_IOCTL_H */
