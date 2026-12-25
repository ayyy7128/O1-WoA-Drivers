/*
 * o1audio_ioctl.h — Shared IOCTL & Telemetry ABI for XRING O1 Audio Pipeline Driver (o1audio.sys)
 *
 * Targets:
 *   - Xiaomi Pad 7 Ultra (jinghu / XRING O1): 8x SmartPA (4x CS35L43 Woofers + 4x CS35L45 Tweeters)
 *   - Xiaomi 15S Pro     (dijun  / XRING O1): 2x SmartPA (2x CS35L43 Stereo Bottom/Top)
 *   - Shared on both: CS47L92 Madera Audio Codec (I2C2 @ 0x1A), HL5281/FSA4480 USB-C Audio Switch
 *     (I2C13 @ 0x42 + PAD_GPIO_111), XRING ADSP (vote_mng@0xE0106000 + LPIS_ACTRL@0xE1508000),
 *     PERI_IPC1_NS (0xEC011000, vc_id=0x05), ADSP Shared Mem (0x49180000 / MBX @ 0x49280000).
 *
 * Device path : \\.\O1Audio (\Device\O1Audio <-> \DosDevices\O1Audio)
 */

#ifndef O1AUDIO_IOCTL_H
#define O1AUDIO_IOCTL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define O1AUDIO_ABI_VERSION             0x00010010u

/* CTL_CODE(FILE_DEVICE_UNKNOWN=0x22, Func, METHOD_BUFFERED=0, FILE_ANY_ACCESS=0) */
#define O1AUDIO_CTL_CODE(func)          ((0x00000022u << 16) | ((uint32_t)(func) << 2))

#define IOCTL_O1AUDIO_GET_STATUS        O1AUDIO_CTL_CODE(0x810u) /* OUT: O1AUDIO_STATUS_INFO */
#define IOCTL_O1AUDIO_PROBE_HW          O1AUDIO_CTL_CODE(0x811u) /* OUT: O1AUDIO_STATUS_INFO */
#define IOCTL_O1AUDIO_SET_ROUTE         O1AUDIO_CTL_CODE(0x812u) /* IN:  O1AUDIO_ROUTE_REQ   */
#define IOCTL_O1AUDIO_SET_VOLUME        O1AUDIO_CTL_CODE(0x813u) /* IN:  O1AUDIO_VOLUME_REQ  */
#define IOCTL_O1AUDIO_EMERGENCY_MUTE    O1AUDIO_CTL_CODE(0x814u) /* none -> immediate safe mute+pd */
#define IOCTL_O1AUDIO_WRITE_PCM         O1AUDIO_CTL_CODE(0x815u) /* IN:  int16_t[] -> OUT: O1AUDIO_PCM_XFER_REPLY */
#define IOCTL_O1AUDIO_READ_PCM          O1AUDIO_CTL_CODE(0x816u) /* OUT: int16_t[]           */
#define IOCTL_O1AUDIO_SELFTEST_TONE     O1AUDIO_CTL_CODE(0x817u) /* IN:  O1AUDIO_TONE_REQ -> OUT: O1AUDIO_TONE_REPLY */
#define IOCTL_O1AUDIO_GET_WAVERT_INFO   O1AUDIO_CTL_CODE(0x818u) /* OUT: O1AUDIO_WAVERT_INFO */
#define IOCTL_O1AUDIO_ADSP_BOOT         O1AUDIO_CTL_CODE(0x819u) /* OUT: O1AUDIO_STATUS_INFO (boot ADSP + IPC check) */

#define O1AUDIO_TARGET_ID_JINGHU        1u
#define O1AUDIO_TARGET_ID_DIJUN         2u

#define O1AUDIO_MAX_SMARTPA             8u

/* SmartPA chip classes */
#define O1AUDIO_PA_NONE                 0u
#define O1AUDIO_PA_CS35L43_WOOFER       1u /* DEVID 0x0035A430 */
#define O1AUDIO_PA_CS35L45_TWEETER      2u /* DEVID 0x0035A450 */

/* Output routes */
#define O1AUDIO_ROUTE_MUTED             0u /* All SmartPAs muted & powered down */
#define O1AUDIO_ROUTE_SPEAKER           1u /* SmartPA array (TDM7 / TDM7+8) */
#define O1AUDIO_ROUTE_EARPIECE          2u /* dijun Top speaker low-gain receiver */
#define O1AUDIO_ROUTE_HEADSET_CC1       3u /* CS47L92 HPOUT1 + HL5281 USB-C Analog CC1 */
#define O1AUDIO_ROUTE_HEADSET_CC2       4u /* CS47L92 HPOUT1 + HL5281 USB-C Analog CC2 */
#define O1AUDIO_ROUTE_USB_DEFAULT       5u /* HL5281 restored to USB D+/D- passthrough */

/* Microphone capture profiles (CS47L92 -> AIF1TX -> XR_TDM9_TX) */
#define O1AUDIO_MIC_OFF                 0u
#define O1AUDIO_MIC_MAIN_IN1L           1u /* Main handset mic (IN1L Analog Mux A) */
#define O1AUDIO_MIC_TOP_IN2L            2u /* Top mic (IN2L) */
#define O1AUDIO_MIC_BACK_IN2R           3u /* Back mic (IN2R) */
#define O1AUDIO_MIC_FRONT_IN1R          4u /* Front mic (IN1R) */
#define O1AUDIO_MIC_ARRAY_QUAD          5u /* 4-ch array (IN1L/1R/2L/2R -> AIF1TX1..4) */
#define O1AUDIO_MIC_WIRED_HEADSET       6u /* USB-C analog headset mic (IN1L Analog Mux B) */

/* HL5281 / FSA4480 USB-C switch states */
#define O1AUDIO_USBC_MODE_UNKNOWN       0u
#define O1AUDIO_USBC_MODE_USB_DEFAULT   1u
#define O1AUDIO_USBC_MODE_ANALOG_CC1    2u
#define O1AUDIO_USBC_MODE_ANALOG_CC2    3u
#define O1AUDIO_USBC_MODE_DP_PRESERVED  4u /* o1dp.sys owns SBU/AUX -> do not clobber */

/* Hard Speaker Anti-Burn Safety Ceilings (in 1/8 dB steps & mA)
 * Verified against 04_audio_buttons.md §3:
 *   - Without Cirrus Halo DSP thermal/excursion protection firmware:
 *     * CS35L43 hard ceiling <= -15.0 dB (-120 eighth-dB), default -18.0 dB (-144),
 *       analog gain <= 6, boost peak current <= 2500 mA (default 2000 mA).
 *     * CS35L45 tweeters (jinghu 0x30..0x33) LOCKED IN HARDWARE MUTE until active
 *       >=2.5 kHz HPF crossover & Halo protection firmware are loaded! */
#define O1AUDIO_CS35L43_MAX_DIG_EIGHTH_DB   (-120) /* -15.0 dB HARD CEILING (never > -15 dB!) */
#define O1AUDIO_CS35L45_MAX_DIG_EIGHTH_DB   (-1024)/* Tweeter LOCKED MUTED (-128 dB) in Phase-1! */
#define O1AUDIO_CS35L43_DEF_DIG_EIGHTH_DB   (-144) /* -18.0 dB safe unmute default */
#define O1AUDIO_CS35L45_DEF_DIG_EIGHTH_DB   (-1024)/* Tweeter stays hardware muted */
#define O1AUDIO_CS35L43_MAX_ANALOG_GAIN     6u     /* Safe Phase-1 analog gain cap (DTS max 10) */
#define O1AUDIO_CS35L45_MAX_ANALOG_GAIN     0u     /* Tweeter locked muted */
#define O1AUDIO_CS35L43_DEF_BST_IPK_MA      2000u  /* Conservative Phase-1 derated boost limit */
#define O1AUDIO_CS35L43_MAX_BST_IPK_MA      2500u  /* Hard Phase-1 cap (DTS 4000 mA) */
#define O1AUDIO_CS35L45_MAX_BST_IPK_MA      1600u  /* Tweeter minimum boost limit while muted */
#define O1AUDIO_SAFE_PCM_PEAK_PLAYBACK      8192   /* -12 dBFS max sample amplitude */
#define O1AUDIO_SAFE_PCM_PEAK_SELFTEST      4096   /* -18 dBFS max selftest sine peak */

typedef struct _O1AUDIO_PA_STATUS {
    uint8_t  bus_id;                /* 0=I2C0, 1=I2C1 */
    uint8_t  addr7;                 /* 0x40..0x43 (CS35L43), 0x30..0x33 (CS35L45) */
    uint8_t  chip_type;             /* O1AUDIO_PA_* */
    uint8_t  tdm_slot;              /* 0..3 */
    char     label[8];              /* "B","T" (dijun) or "WUL","WUR","TUL","TUR","WDL","WDR","TDL","TDR" */
    uint32_t devid;                 /* Readback 0x0035A430 / 0x0035A450 */
    uint32_t revid;
    uint32_t boot_amp_ctrl;         /* Initial AMP_CTRL readback for verification */
    uint8_t  present;               /* 1 if DEVID verified */
    uint8_t  muted;                 /* 1 = muted (ALWAYS 1 at boot & on exit!) */
    uint8_t  amp_enabled;           /* 1 = AMP_EN active */
    uint8_t  analog_gain;           /* Clamped <= MAX_ANALOG_GAIN */
    int32_t  dig_vol_eighth_db;     /* Clamped <= MAX_DIG_EIGHTH_DB, -1024 = mute */
    uint32_t bst_ipk_ma;            /* Clamped <= MAX_BST_IPK_MA */
    uint32_t fault_flags;           /* IRQ1_STATUS OTP/OCP/Short bits */
} O1AUDIO_PA_STATUS;

typedef struct _O1AUDIO_STATUS_INFO {
    uint32_t abi_version;
    uint32_t target_id;             /* 1=jinghu, 2=dijun */
    uint32_t hw_mapped;             /* MMIO windows mapped */
    uint32_t i2c_clk_mask;          /* bit0=I2C0, bit1=I2C1, bit2=I2C2, bit13=I2C13 */

    uint32_t active_route;          /* O1AUDIO_ROUTE_* */
    uint32_t active_mic;            /* O1AUDIO_MIC_* */
    uint32_t master_muted;          /* 1 = muted (default 1 at startup!) */
    int32_t  master_vol_eighth_db;  /* Requested master vol (clamped per PA) */
    uint32_t sample_rate_hz;        /* 48000 */
    uint32_t channels;              /* 2 or 4 */
    uint32_t bits_per_sample;       /* 16 */

    /* PMIC VA rail (mldo7 on jinghu) */
    uint8_t  va_pwr_reg;            /* SPMI 0x0A18 readback (bit7=enabled) */
    uint8_t  va_vset_reg;           /* SPMI 0x0A1A readback (0x0F=1800mV) */
    uint8_t  va_en_ok;              /* 1 if SPMI mldo7 bringup succeeded */
    uint8_t  _va_pad;

    /* SmartPA array */
    uint32_t pa_count;              /* 2 (dijun) or 8 (jinghu) */
    uint32_t pa_present_mask;
    uint32_t safety_clamp_hits;     /* Count of volume/gain/peak requests clamped by safety guards */
    uint32_t fault_auto_mute_cnt;   /* Count of automatic fault/watchdog shutdown mutes */
    O1AUDIO_PA_STATUS pa[O1AUDIO_MAX_SMARTPA];

    /* CS47L92 Madera Audio Codec (I2C2 @ 0x1A) */
    uint32_t codec_present;
    uint32_t codec_devid;           /* Expected 0x6370 */
    uint32_t codec_revid;
    uint32_t micbias1_mv;           /* 2800 */
    uint32_t micbias2_mv;           /* 1800 (dijun) / 2800 (jinghu) */

    /* HL5281 / FSA4480 USB-C Analog Audio Switch (I2C13 @ 0x42) */
    uint32_t usbc_sw_present;
    uint8_t  usbc_dev_id;
    uint8_t  usbc_sw_enable;        /* reg 0x04 */
    uint8_t  usbc_sw_select;        /* reg 0x05 */
    uint8_t  usbc_sw_status1;       /* reg 0x07 */
    uint32_t usbc_mode;             /* O1AUDIO_USBC_MODE_* */

    /* SoC Audio Subsystem (ADSP / IPC / Mailbox / AUDIF) */
    uint32_t audif_probe_word;
    uint32_t adsp_shmem_magic;      /* First dword of 0x41680000 ADSP image */
    uint32_t dmac_id_word;
    uint32_t ipc_status_word;       /* PERI_IPC1_NS CFG/ID snapshot */
    uint32_t adsp_power_state;      /* LPIS_ACTRL +0xA0 AUDSYS_POWER_STATE */
    uint32_t adsp_booted;           /* 1 if ADSP booted & ready */
    uint32_t adsp_vote_rc;          /* vote_mng mode1 reply word[2] */
    uint32_t adsp_ipc_tx_cnt;
    uint32_t adsp_ipc_rx_cnt;
    uint32_t adsp_last_rsp_cmd;
    uint32_t adsp_last_rsp_res;
    uint32_t adsp_smem_r_off;
    uint32_t adsp_smem_w_off;

    /* PCM Render / Capture Ring & DC/Peak Limiter Telemetry */
    uint32_t render_ring_bytes;
    uint32_t render_avail_bytes;
    uint32_t render_written_frames;
    uint32_t render_xruns;
    uint32_t capture_ring_bytes;
    uint32_t capture_avail_bytes;
    uint32_t dc_blocked_blocks;
    uint32_t peak_clamped_samples;
} O1AUDIO_STATUS_INFO;

typedef struct _O1AUDIO_ROUTE_REQ {
    uint32_t output_route;          /* O1AUDIO_ROUTE_* */
    uint32_t mic_profile;           /* O1AUDIO_MIC_* */
    uint32_t force_usbc_override;   /* 0 = preserve o1dp.sys DP Alt-Mode (safe default!) */
} O1AUDIO_ROUTE_REQ;

typedef struct _O1AUDIO_VOLUME_REQ {
    int32_t  dig_vol_eighth_db;     /* e.g. -144 = -18.0 dB; clamped <= -120 (-15dB) / -1024 (tweeter locked muted) */
    uint32_t analog_gain;           /* clamped <= 6 (woofer) / 0 (tweeter locked); 0xFFFFFFFF = keep */
    uint32_t mute;                  /* 1 = mute & power-down, 0 = safe unmute */
} O1AUDIO_VOLUME_REQ;

typedef struct _O1AUDIO_TONE_REQ {
    uint32_t freq_hz;               /* clamped 200..4000 Hz (default 440) */
    uint32_t duration_ms;           /* clamped 50..2000 ms (default 800) */
    uint32_t peak_amplitude;        /* clamped <= 4096 (-18 dBFS) */
    uint32_t route;                 /* O1AUDIO_ROUTE_SPEAKER / HEADSET_CC1 / HEADSET_CC2 */
} O1AUDIO_TONE_REQ;

typedef struct _O1AUDIO_TONE_REPLY {
    uint32_t frames_generated;
    int32_t  max_sample_abs;
    int32_t  dc_mean_sample;        /* verified near 0 (|dc_mean| <= 2) */
    uint32_t auto_muted_after;      /* MUST be 1 */
    int32_t  hw_rc;
    uint32_t adsp_r_off_delta;      /* Periods actually consumed by ADSP during tone */
    uint32_t adsp_startup_rsp;      /* 0 = OK, 0xFF = timeout/fail */
} O1AUDIO_TONE_REPLY;

typedef struct _O1AUDIO_PCM_XFER_REPLY {
    uint32_t bytes_accepted;
    uint32_t samples_clamped;
    uint32_t dc_block_triggered;
} O1AUDIO_PCM_XFER_REPLY;

typedef struct _O1AUDIO_WAVERT_INFO {
    uint32_t portcls_bound;         /* 0 in Stage-2A WDM; 1 in Stage-2B WaveRT */
    uint32_t render_dma_bytes;
    uint32_t capture_dma_bytes;
    uint64_t render_dma_pa;
    uint64_t capture_dma_pa;
    uint32_t sample_rate_hz;
    uint32_t channels;
    uint32_t bits_per_sample;
} O1AUDIO_WAVERT_INFO;

#ifdef __cplusplus
}
#endif

#endif /* O1AUDIO_IOCTL_H */
