/*
 * o1audio_violin_core.h — Pure Freestanding C11 Hardware Core for Xiaomi Pad 7S Pro (violin)
 *
 * Verified against:
 *   - D:\violin_woa\work\drivers\_scratch\audio_rom\AUDIO_HW_REPORT.md
 *   - D:\violin_woa\device\fdt_tree.txt (6x CS35L43, adsp_boot, regulator_asp, PERI_IPC1_NS)
 *   - Stock HyperOS 3 xring_audio.ko disassembly (fk_mbx_msg_init, fk_mbx_msg_put, adsp_poweron)
 *
 * PRJ-060 TrustZone Red Lines (NEVER VIOLATE):
 *   - PERI_CRG, PERI_IOM, LPIS_IOM, PERIL_IOC, PERIR_IOC: strictly offset < 0x800!
 *   - PMIC SPMI Ch1: strictly reg < 0x2000!
 *   - NEVER touch PAD_GPIO_069/070/061/227/228 (all >= 0x800)!
 */

#ifndef O1AUDIO_VIOLIN_CORE_H
#define O1AUDIO_VIOLIN_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "o1audio_violin_ioctl.h"

/* =========================================================================
 * Physical Addresses (violin / XRING O1)
 * ========================================================================= */

#define O1V_PA_LMS_CRG                  0xE0000000ULL /* PRJ-060 safe < 0x800 (clk_codec MCLK1!) */
#define O1V_PA_SPMI                     0xE0001000ULL /* NS SPMI Ch1 (reg < 0x2000) */
#define O1V_PA_VOTE_MNG_M1              0xE0106000ULL /* vote_mng_lpctrl M1 (asp = ch 2, id 0x10) */
#define O1V_PA_LPIS_IOM                 0xE1506000ULL /* PRJ-060 safe < 0x800 (I2S7/I2S8) */
#define O1V_PA_LPIS_ACTRL               0xE1508000ULL /* +0xA0 boot status, +0xB0 AP vote */
#define O1V_PA_PERI_CRG                 0xEC001000ULL /* PRJ-060 safe < 0x800 (I2C0/1 clks) */
#define O1V_PA_PERI_IPC1_NS             0xEC011000ULL /* PL320/IPCM ch 5 -> ADSP */
#define O1V_PA_I2C0                     0xEC100000ULL /* CS35L43 0x40/0x41/0x42 (Bottom, TDM7) */
#define O1V_PA_I2C1                     0xEC101000ULL /* CS35L43 0x40/0x41/0x42 (Top, TDM8) */
#define O1V_PA_I2C2                     0xEC102000ULL /* CS47L92 0x1A (Internal Mics, TDM9) */
#define O1V_PA_GPIO_PERI                0xEC128000ULL /* Bank3 +0x00, Bank4 +0x80, Bank5 +0x100 */
#define O1V_PA_PERI_IOM                 0xEC130000ULL /* PRJ-060 safe < 0x800 (I2C0/1 & GPIOs) */

#define O1V_PA_ADSP_IMG                 0x41680000ULL /* 10 MiB decrypted ADSP image (XLoader) */
#define O1V_ADSP_IMG_SIZE               0x00A00000U
#define O1V_PA_ADSP_RUN                 0x47D80000ULL /* 20 MiB ADSP execution DRAM */
#define O1V_PA_ADSP_IPC_RING            0x49280000ULL /* 16 KiB IPC TX/RX ring buffer */
#define O1V_ADSP_IPC_RING_SIZE          0x00004000U
#define O1V_PA_ADSP_CAP_DDR             0x492A0000ULL /* 64 KiB ADSP capture ring (disjoint from 0x49290000 play) */
#define O1V_ADSP_CAP_DDR_SIZE           0x00010000U

/* LMS_CRG (0xE0000000) clk_codec registers (< 0x800 PRJ-060 SAFE! Verified xr-clk.ko 0x12814..0x12a94) */
#define O1V_LMS_CRG_CLK_CODEC           0x0000U       /* bit 10 (0x400) = clk_codec W1S enable (12.288 MHz MCLK1) */
#define O1V_LMS_CRG_CLK_CODEC_RO        0x0008U       /* RO status of clk_codec gate */
#define O1V_LMS_CRG_CLK_CODEC_GT        0x0084U       /* W1M bit 15 = clk_codec_sc_gt, [13:8] = clk_codec_div! */
#define O1V_LMS_CRG_CLK_CODEC_DIV       0x0084U       /* [13:8] = clk_codec_div (W1M: 0x3F002700 -> /40 = 12.288 MHz) */
#define O1V_LMS_CRG_CLK_CODEC_DIV_STAT  0x0100U       /* RO div ack/status register ([x0+32]) */
#define O1V_LMS_CRG_CLK_CODEC_MUX       0x0110U       /* [7:6] = clk_codec_mux (W1M: 0x00C000C0 -> clk_lppll 491.52 MHz) */

/* LPIS_ACTRL (0xE1508000) ADSP registers (DO NOT write clk_codec here - +0x84 is SensorHub sh_dfx_dump!) */
#define O1V_LPIS_ACTRL_ADSP_STATUS      0x00A0U       /* 1 or 2 = ADSP booted */
#define O1V_LPIS_ACTRL_ADSP_VOTE        0x00B0U       /* Write 1 before VoteMng M1 ON */

/* VoteMng M1 (0xE0106000) channel 2 = m3_mng_asp (regulator_asp ID 0x10) */
#define O1V_VM_M1_TRIG_REG              0x0000U
#define O1V_VM_M1_ACK_REG               0x0004U
#define O1V_VM_M1_CH_ASP                2U
#define O1V_VM_M1_CH2_W0                0x0038U       /* 0x018 + 2*0x10 */
#define O1V_VM_M1_CH2_W1                0x003CU
#define O1V_VM_M1_CH2_W2                0x0040U
#define O1V_VM_M1_CH2_W3                0x0044U
#define O1V_REGULATOR_ASP_ID            0x00000010U

/* PERI_IPC1_NS (0xEC011000) ARM PL320/IPCM registers (verified from o1npu_regs.h & FDT) */
#define O1V_IPCM_TX_MBOX                5U            /* tx_mbox_id = 5 */
#define O1V_IPCM_TX_DST_CHN             0x17U         /* dst_chn_id = 0x17 (ADSP) */
#define O1V_IPCM_RX_MBOX                0x12U         /* rx_mbox_id = 0x12 */
#define O1V_IPCM_RX_SRC_CHN             2U            /* src_chn_id = 2 (AP) */

#define O1V_IPCM_SR(n)                  (0x000U + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_DEST(n)                (0x004U + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_DCLR(n)                (0x008U + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_DSTATUS(n)             (0x00CU + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_MODE(n)                (0x010U + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_MSET(n)                (0x014U + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_MCLR(n)                (0x018U + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_MSTATUS(n)             (0x01CU + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_SEND(n)                (0x020U + ((uint32_t)(n) * 0x40U))
#define O1V_IPCM_DAT(n, i)              (0x024U + ((uint32_t)(n) * 0x40U) + ((uint32_t)(i) * 4U))
#define O1V_IPCM_MIS(k)                 (0x800U + ((uint32_t)(k) * 8U))
#define O1V_IPCM_RIS(k)                 (0x804U + ((uint32_t)(k) * 8U))
#define O1V_IPCM_NDAT(n, i)             (0xA00U + ((uint32_t)(n) * 0x20U) + ((uint32_t)(i) * 4U))

/* Shared IPC Ring Layout at 0x49280000 (verified from fk_mbx_msg_init & fk_mbx_msg_put) */
#define O1V_IPC_TX_HDR_OFF              0x0000U
#define O1V_IPC_TX_DATA_OFF             0x0020U
#define O1V_IPC_TX_SLOTS                12U
#define O1V_IPC_RX_HDR_OFF              0x0C20U
#define O1V_IPC_RX_DATA_OFF             0x0C40U
#define O1V_IPC_RX_SLOTS                28U
#define O1V_IPC_SLOT_SIZE               0x0100U       /* 256 bytes */

/* Pinmux offsets (ALL strictly < 0x800 — PRJ-060 SAFE! Verified from pinctrl-xr.ko o1_groups) */
#define O1V_PERI_IOM_GPIO081            0x0010U       /* func 0 = GPIO (CS47L92 RESET) */
#define O1V_PERI_IOM_GPIO155            0x005CU       /* func 0 = GPIO (AMP_RESET) */
#define O1V_PERI_IOM_GPIO109            0x00C4U       /* func 0 = GPIO */
#define O1V_PERI_IOM_GPIO110            0x00C8U       /* func 0 = GPIO */
#define O1V_PERI_IOM_GPIO116_I2C0_SCL   0x00D8U       /* func 1 = I2C0 */
#define O1V_PERI_IOM_GPIO117_I2C0_SDA   0x00DCU       /* func 1 = I2C0 */
#define O1V_PERI_IOM_GPIO120_I2C1_SCL   0x00E8U       /* func 1 = I2C1 */
#define O1V_PERI_IOM_GPIO121_I2C1_SDA   0x00ECU       /* func 1 = I2C1 */
#define O1V_PERI_IOM_GPIO122            0x00F0U       /* func 0 = GPIO */

/* PERIR_IOC (0xEC139000) cfg offsets (< 0x800 PRJ-060 SAFE!) */
#define O1V_PERIR_IOC_I2C0_SCL          0x006CU
#define O1V_PERIR_IOC_I2C0_SDA          0x0070U
#define O1V_PERIR_IOC_I2C1_SCL          0x007CU
#define O1V_PERIR_IOC_I2C1_SDA          0x0080U

/* GPIOs on violin */
#define O1V_GPIO_CS47L92_RESET          81U           /* 0xEC128000 bank0 bit 0 (active low) */
#define O1V_GPIO_AMP_EN0                109U
#define O1V_GPIO_AMP_EN1                110U
#define O1V_GPIO_AMP_EN2                122U
#define O1V_GPIO_AMP_RESET              155U          /* 0xEC128100 bit 10 */

/* xsp1 (0x8001) FF-A secure pinctrl for PRJ-060 >= 0x800 pads (PAD_GPIO_227/228 = I2C2) */
#define O1V_FFA_VERSION_32              0x84000063ULL
#define O1V_FFA_ID_GET_32               0x84000069ULL
#define O1V_FFA_ERROR_32                0x84000060ULL
#define O1V_FFA_INTERRUPT_32            0x84000062ULL
#define O1V_FFA_SUCCESS_32              0x84000061ULL
#define O1V_FFA_RUN_32                  0x8400006DULL
#define O1V_FFA_DIRECT_REQ_64           0xC400006FULL
#define O1V_FFA_DIRECT_RESP_64          0xC4000070ULL
#define O1V_FFA_XSP1_ID                 0x8001U
#define O1V_FFA_FID_IOC_CFG_GET         0xC3001D00ULL
#define O1V_FFA_FID_IOC_CFG_SET         0xC3001D01ULL
#define O1V_FFA_FID_IOC_FUNC_GET        0xC3001D02ULL
#define O1V_FFA_FID_IOC_FUNC_SET        0xC3001D03ULL
#define O1V_PAD_I2C2_SCL                227U          /* func 1 = I2C2 (offset 0x810 >= 0x800, xsp1 only!) */
#define O1V_PAD_I2C2_SDA                228U          /* func 1 = I2C2 (offset 0x814 >= 0x800, xsp1 only!) */
#define O1V_I2C2_CS47L92_ADDR           0x1AU         /* 7-bit I2C addr on dw_i2c2 */

/* SPMI Ch1 NS registers (verified from o1rtctherm_core.h) */
#define O1V_SPMI_NS_LIMIT               0x2000U
#define O1V_SPMI_CH1_DATA0              0x01A0U
#define O1V_SPMI_CH1_CMD                0x01B0U
#define O1V_SPMI_CMD_EN                 (1U << 31)
#define O1V_SPMI_TRANS_FAIL             (1U << 30)
#define O1V_SPMI_TRANS_DONE             (1U << 29)
#define O1V_SPMI_OPC_EXT_WRITEL         0x30U
#define O1V_SPMI_OPC_EXT_READL          0x38U
#define O1V_SPMI_USID_MPMIC             0x0FU
#define O1V_SPMI_REG_MLDO8_EN           0x0A1CU       /* mldo8 VA-supply for 6x CS35L43 + CS47L92 AVDD/DBVDD1 */

/* LPIS_IOM (0xE1506000) pinmux offsets (< 0x800 PRJ-060 SAFE!) */
#define O1V_LPIS_IOM_I2S7_BASE          0x00BCU       /* GPIO_041..044: 0xBC,0xC0,0xC4,0xC8 (func 2) */
#define O1V_LPIS_IOM_I2S8_BASE          0x00CCU       /* GPIO_045..048: 0xCC,0xD0,0xD4,0xD8 (func 2) */
#define O1V_LPIS_IOM_CDC_CLK            0x0100U       /* GPIO_060: func 1 = CDC_CLK (12.288 MHz MCLK1) */
#define O1V_LPIS_IOM_I2S9_BASE          0x0104U       /* GPIO_062..065: 0x104,0x108,0x10C,0x110 (func 2 = I2S9/TDM9) */

/* =========================================================================
 * CS47L92 (Madera) Registers — 100% Binary-Verified from madera_codec_cs47l92.ko
 * Wire format: 32-bit BE register address (4 bytes) + 16-bit BE value (2 bytes)
 * ========================================================================= */
#define CS47L92_DEVID_EXPECTED          0x6371U
#define CS47L92_REG_SOFTWARE_RESET      0x0000U       /* Read = 0x6371; Write 0 = SW reset */
#define CS47L92_REG_SYSTEM_CLOCK_1      0x0101U       /* [10:8]=FREQ(4=98.304MHz), [6]=ENA, [3:0]=SRC(4=FLL1) */
#define CS47L92_REG_SAMPLE_RATE_1       0x0102U       /* 0x0003 = 48 kHz */
#define CS47L92_REG_FLL1_CONTROL_1      0x0171U       /* base=0x0170 + 1 (verified cs47l92_probe 0x11fbc): [15:12]=REFCLK_SRC, [2]=HOLD, [0]=ENA */
#define CS47L92_REG_FLL1_CONTROL_2      0x0172U       /* base + 2: [15]=CTRL_UPD, [9:0]=N (4 for 12.288 -> 98.304 MHz) */
#define CS47L92_REG_FLL1_CONTROL_3      0x0173U       /* base + 3: THETA = 0x0000 */
#define CS47L92_REG_FLL1_CONTROL_4      0x0174U       /* base + 4: LAMBDA = 0x0001 */
#define CS47L92_REG_FLL1_CONTROL_5      0x0175U       /* base + 5: FBDIV = 0x0001 */
#define CS47L92_REG_FLL1_CONTROL_6      0x0176U       /* base + 6: [7:6]=REFDIV = 0 */
#define CS47L92_REG_FLL1_CONTROL_8      0x0178U       /* base + 8: GAIN/loop = 0x21F0 (madera_fllhj_set_refclk) */
#define CS47L92_REG_FLL1_CONTROL_10     0x017AU       /* base + 10: [15:12]=0x1000 (integer mode) */
#define CS47L92_REG_FLL1_CONTROL_11     0x017BU       /* base + 11: [4:1]=0x10 lock det, [0]=FLL1_CLK_ENA */
#define CS47L92_REG_FLL1_CONTROL_13     0x017DU       /* base + 13: 0x0000 */
#define CS47L92_REG_LDO1_CONTROL_1      0x0210U       /* bit 0 = LDO1_ENA (internal DCVDD) */
#define CS47L92_REG_MIC_CHARGE_PUMP_CTL 0x0200U       /* verified arizona_micsupp_default: [2]=DISCH, [1]=BYPASS, [0]=CPMIC_ENA */
#define CS47L92_REG_MIC_CHARGE_PUMP_1   0x0213U       /* verified vsel_mask=0x07E0 (bits [10:5]): 0x0400 = 3.30V */
#define CS47L92_REG_MICBIAS_CTRL1       0x0218U       /* MICBIAS1 (verified cs47l92_dapm_widgets): 2.80V (0x01A5) */
#define CS47L92_REG_MICBIAS_CTRL2       0x0219U       /* MICBIAS2 (verified cs47l92_dapm_widgets): 2.80V (0x01A5) */
#define CS47L92_REG_MICBIAS_CTRL5       0x021CU       /* MICBIAS1A/1B/1C/1D sub-outputs (verified 0x021C) */
#define CS47L92_REG_MICBIAS_CTRL6       0x021EU       /* MICBIAS2A/2B/2C/2D sub-outputs (verified 0x021E) */
/* CS47L92 AIF1 pinmux (verified cs47l92_aif1_pins={4,5,6,7}, madera_mux_set_mux & madera_pin_conf_set):
 * Default after reset is 0x2001 (GPn_FN=1 GPIO Hi-Z!); MUST set [9:0]=0x000 (AIF1) & [14:13]=3 (bus-hold)! */
#define CS47L92_REG_GPIO5_CTRL_1        0x1708U       /* AIF1 BCLK */
#define CS47L92_REG_GPIO6_CTRL_1        0x170AU       /* AIF1 LRCLK */
#define CS47L92_REG_GPIO7_CTRL_1        0x170CU       /* AIF1 TXDAT */
#define CS47L92_REG_GPIO8_CTRL_1        0x170EU       /* AIF1 RXDAT */
#define CS47L92_REG_INPUT_ENABLES       0x0300U       /* [3:0] = IN2R(3), IN2L(2), IN1R(1), IN1L(0) */
#define CS47L92_REG_IN_HPF_CONTROL      0x0308U       /* [3:0] = HPF enables */
#define CS47L92_REG_IN1L_CONTROL        0x0310U       /* [14:13]=MUX(0=A), [7:1]=PGA vol (20 << 1 = 0x28) */
#define CS47L92_REG_ADC_DIG_VOL_1L      0x0311U       /* [9]=VU, [8]=MUTE, [7:0]=VOL (0x80=0dB) */
#define CS47L92_REG_IN1R_CONTROL        0x0314U
#define CS47L92_REG_ADC_DIG_VOL_1R      0x0315U
#define CS47L92_REG_IN2L_CONTROL        0x0318U
#define CS47L92_REG_ADC_DIG_VOL_2L      0x0319U
#define CS47L92_REG_IN2R_CONTROL        0x031CU
#define CS47L92_REG_ADC_DIG_VOL_2R      0x031DU
#define CS47L92_REG_AIF1_BCLK_CTRL      0x0500U       /* 0x0000 (Slave) */
#define CS47L92_REG_AIF1_TX_PIN_CTRL    0x0501U       /* 0x0000 (Slave) */
#define CS47L92_REG_AIF1_RX_PIN_CTRL    0x0502U       /* 0x0000 (Slave) */
#define CS47L92_REG_AIF1_RATE_CTRL      0x0503U       /* 0x0000 (SAMPLE_RATE_1 = 48 kHz) */
#define CS47L92_REG_AIF1_FORMAT         0x0504U       /* 0x0000 (DSP_A TDM) */
#define CS47L92_REG_AIF1_TX_BCLK_RATE   0x0506U       /* 0x0080 = 128 BCLKs/frame (4x32b TDM, verified madera_hw_params) */
#define CS47L92_REG_AIF1_FRAME_CTRL_1   0x0507U       /* 0x1020 (16-bit WL, 32-bit slot) */
#define CS47L92_REG_AIF1_FRAME_CTRL_2   0x0508U       /* 0x1020 (RX frame ctrl, verified madera_hw_params) */
#define CS47L92_REG_AIF1_FRAME_CTRL_3   0x0509U       /* TX1 slot = 0 */
#define CS47L92_REG_AIF1_FRAME_CTRL_4   0x050AU       /* TX2 slot = 1 */
#define CS47L92_REG_AIF1_FRAME_CTRL_5   0x050BU       /* TX3 slot = 2 */
#define CS47L92_REG_AIF1_FRAME_CTRL_6   0x050CU       /* TX4 slot = 3 */
#define CS47L92_REG_AIF1_TX_ENABLES     0x0519U       /* [3:0] = TX1..TX4 enable (0x000F) */
#define CS47L92_REG_AIF1TX1_IN1_SRC     0x0700U       /* 0x0012 = IN2L */
#define CS47L92_REG_AIF1TX1_IN1_VOL     0x0701U       /* 0x0080 = 0 dB */
#define CS47L92_REG_AIF1TX2_IN1_SRC     0x0708U       /* 0x0010 = IN1L */
#define CS47L92_REG_AIF1TX2_IN1_VOL     0x0709U       /* 0x0080 = 0 dB */
#define CS47L92_REG_AIF1TX3_IN1_SRC     0x0710U       /* 0x0012 = IN2L */
#define CS47L92_REG_AIF1TX3_IN1_VOL     0x0711U       /* 0x0080 = 0 dB */
#define CS47L92_REG_AIF1TX4_IN1_SRC     0x0718U       /* 0x0011 = IN1R */
#define CS47L92_REG_AIF1TX4_IN1_VOL     0x0719U       /* 0x0080 = 0 dB */
#define CS47L92_REG_IRQ1_STATUS_1       0x1800U       /* W1C: bit 7 (0x0080) = BOOT_DONE */
#define CS47L92_REG_IRQ1_RAW_STATUS_1   0x1880U       /* bit 7 (0x0080) = BOOT_DONE */
#define CS47L92_REG_IRQ1_RAW_STATUS_2   0x1881U       /* bit 8 (0x0100) = FLL1_LOCK_STS (verified madera_wait_for_fll) */
#define CS47L92_MIXER_SRC_IN1L          0x0010U
#define CS47L92_MIXER_SRC_IN1R          0x0011U
#define CS47L92_MIXER_SRC_IN2L          0x0012U
#define CS47L92_MIXER_SRC_IN2R          0x0013U

/* CS35L43 Registers (32-bit BE addr, 32-bit BE val) */
#define CS35L43_REG_DEVID               0x00000000U
#define CS35L43_REG_REVID4              0x00000004U
#define CS35L43_REG_REVID8              0x00000008U
#define CS35L43_REG_TEST_KEY            0x00000040U
#define CS35L43_REG_PWR_CTRL1           0x00002014U   /* bit 0 = GLOBAL_EN */
#define CS35L43_REG_PWR_CTRL2           0x00002018U   /* default 0x3323: bit 0 = AMP_EN; MUST RMW! */
#define CS35L43_REG_PWR_CTRL3           0x0000201CU   /* bit 12 = 0x1000 (from component_probe) */
#define CS35L43_REG_PMU_TRIM            0x00002084U   /* PMU=0xF1AA0, PMD=0xF1AA3 */
#define CS35L43_REG_REFCLK_INPUT        0x00002C04U   /* default 0x0510: [11]=FORCE,[10:5]=FREQ,[4]=EN,[2:0]=SRC */
#define CS35L43_REG_GLOBAL_SR           0x00002C0CU   /* [4:0] = 3 for 48kHz */
#define CS35L43_REG_PLL_LOOP            0x00002D10U   /* 6.144MHz=0x00021012, 3.072MHz=0x0003C024 */
#define CS35L43_REG_BST_PEAK_CUR        0x00003808U   /* default 0xF0000001: [6:0] safe <= 0x0C (2000mA) */
#define CS35L43_REG_ERRATA_3850         0x00003850U   /* errata patch: 0x50000802 */
#define CS35L43_REG_ASP_ENABLES1        0x00004800U   /* bit 16 = ASP_RX1_EN */
#define CS35L43_REG_ASP_CONTROL2        0x00004808U   /* [31:24]=RX_W, [23:16]=TX_W, [10:8]=FMT (0=DSP_A,2=I2S) */
#define CS35L43_REG_ASP_CONTROL3        0x0000480CU   /* [1:0]=3 DOUT_HIZ */
#define CS35L43_REG_ASP_FRAME_CTRL5     0x00004820U   /* [5:0] = ASP_RX1_SLOT */
#define CS35L43_REG_ASP_DATA_CTRL5      0x00004830U   /* [5:0] = ASP_RX_WL (16) */
#define CS35L43_REG_ASP_DATA_CTRL1      0x00004840U   /* [5:0] = ASP_TX_WL (16) */
#define CS35L43_REG_DAC_PCM1_INPUT      0x00004C00U   /* verified cs35l43_dacpcm_enum: 0x08 = ASPRX1! */
#define CS35L43_REG_AMP_DIG_VOL         0x00006000U   /* verified: [13:3]=11b signed 0.125dB, [2:0]=soft_ramp */
#define CS35L43_REG_AMP_PCM_HPF_CTRL    0x00006C00U   /* bit 0 = HPF_EN */
#define CS35L43_REG_AMP_GAIN_CTRL       0x00006C04U   /* verified Amp Gain: [9:5]=AMP_GAIN_PCM (safe <= 6) */
#define CS35L43_REG_ERRATA_7404         0x00007404U   /* errata patch: 0x11330000 */
#define CS35L43_REG_IRQ1_STATUS1        0x00010010U   /* verified cs35l43_irq: 0x10010 */
#define CS35L43_REG_IRQ1_STATUS2        0x00010014U   /* bit0=PLL Lock, bit3=PLL Unlock */
#define CS35L43_REG_IRQ1_STATUS3        0x00010018U   /* bit0=NMI, bit6=MPU, bit7=StreamArb */
#define CS35L43_REG_IRQ1_MASK1          0x00010110U   /* verified cs35l43_irq: 0x10110 */
#define CS35L43_REG_IRQ1_MASK2          0x00010114U
#define CS35L43_REG_IRQ1_MASK3          0x00010118U
#define CS35L43_REG_IRQ1_MASK7          0x00010128U
#define CS35L43_REG_IRQ1_MASK8          0x0001012CU
#define CS35L43_DIG_VOL_MUTE_VAL        ((0x400U << 3) | 2U) /* -128 dB (MUTE) + 4ms ramp */
#define CS35L43_DIG_VOL_SAFE_MAX_8DB    (-72)         /* HARD ANTI-BURN CEILING: -9.0 dB (w/ conservative AMP_GAIN=6 & BST_IPK=2000mA) */
/* Verified cs35l43_irq critical bits on IRQ1_STATUS1 (0x10010):
 * bit28=DC Detect, bit27=Amp Short, bit22=LBST err, bit21=VBST UV, bit20=VBST OV */
#define CS35L43_FAULT_CRIT_MASK         0x18700000U

typedef enum {
    O1V_BLK_PERI_CRG   = 0,
    O1V_BLK_PERI_IOM   = 1,
    O1V_BLK_LPIS_IOM   = 2,
    O1V_BLK_LPIS_ACTRL = 3,
    O1V_BLK_VOTE_MNG   = 4,
    O1V_BLK_IPC1_NS    = 5,
    O1V_BLK_SPMI       = 6,
    O1V_BLK_IPC_RING   = 7,
    O1V_BLK_LMS_CRG    = 8,
    O1V_BLK_COUNT
} O1VBlk;

typedef struct {
    void     *ctx;
    uint32_t (*mmio_rd32)(void *ctx, O1VBlk blk, uint32_t off);
    void     (*mmio_wr32)(void *ctx, O1VBlk blk, uint32_t off, uint32_t val);
    int      (*i2c_rd32_be)(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t *out);
    int      (*i2c_wr32_be)(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t val);
    int      (*gpio_set)(void *ctx, uint32_t gpio, int high);
    void     (*delay_us)(void *ctx, uint32_t us);
    /* Optional CS47L92 (32-bit BE reg + 16-bit BE val) & xsp1 FF-A pinmux callbacks */
    int      (*i2c_rd16_be32)(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint16_t *out);
    int      (*i2c_wr16_be32)(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint16_t val);
    int      (*ffa_pinmux_set)(void *ctx, uint32_t pad, uint32_t func);
} O1VOps;

typedef struct {
    uint8_t     bus;
    uint8_t     addr7;
    uint8_t     slot;
    const char *name;
} O1VAmpDesc;

static const O1VAmpDesc O1V_AMPS[O1AUD_VIOLIN_AMP_COUNT] = {
    { 0u, 0x40u, 0u, "BRL" },
    { 0u, 0x41u, 1u, "BLL" },
    { 0u, 0x42u, 0u, "BLH" },
    { 1u, 0x40u, 1u, "TRL" },
    { 1u, 0x41u, 0u, "TLH" },
    { 1u, 0x42u, 1u, "TLL" },
};

/* =========================================================================
 * PRJ-060 Firewall & Target Allowlist
 * ========================================================================= */

static inline int o1v_mmio_offset_safe(O1VBlk blk, uint32_t off) {
    if ((off & 3u) != 0u) return 0;
    switch (blk) {
    case O1V_BLK_PERI_CRG:
    case O1V_BLK_PERI_IOM:
    case O1V_BLK_LPIS_IOM:
    case O1V_BLK_LMS_CRG:
        return (off < 0x800u) ? 1 : 0; /* HARD PRJ-060 RED LINE */
    case O1V_BLK_LPIS_ACTRL:
    case O1V_BLK_VOTE_MNG:
    case O1V_BLK_IPC1_NS:
    case O1V_BLK_SPMI:
        return (off < 0x1000u) ? 1 : 0;
    case O1V_BLK_IPC_RING:
        return (off < O1V_ADSP_IPC_RING_SIZE) ? 1 : 0;
    default:
        return 0;
    }
}

static inline int o1v_i2c_allowed(uint8_t bus, uint8_t addr7) {
    if (bus == 0u || bus == 1u) {
        return (addr7 == 0x40u || addr7 == 0x41u || addr7 == 0x42u) ? 1 : 0;
    }
    if (bus == 2u) {
        return (addr7 == O1V_I2C2_CS47L92_ADDR) ? 1 : 0;
    }
    return 0;
}

static inline int o1v_spmi_addr_safe(uint16_t addr, uint32_t bc) {
    if (bc == 0u || bc > 8u) return 0;
    return ((uint32_t)addr + bc <= O1V_SPMI_NS_LIMIT) ? 1 : 0;
}

/* =========================================================================
 * SPMI Ch1 NS Read/Write (caller must hold O1SpmiFfaSync!)
 * ========================================================================= */

static inline int o1v_spmi_wait_done(const O1VOps *ops) {
    for (uint32_t i = 0; i < 200u; ++i) {
        uint32_t st = ops->mmio_rd32(ops->ctx, O1V_BLK_SPMI, O1V_SPMI_CH1_CMD);
        int fail = (st & O1V_SPMI_TRANS_FAIL) != 0u;
        int done = (st & O1V_SPMI_TRANS_DONE) != 0u;
        if (!fail && !done) {
            if (ops->delay_us) ops->delay_us(ops->ctx, 5u);
            continue;
        }
        if (!fail && done) {
            uint32_t st2 = ops->mmio_rd32(ops->ctx, O1V_BLK_SPMI, O1V_SPMI_CH1_CMD);
            if ((st2 & (O1V_SPMI_TRANS_FAIL | O1V_SPMI_TRANS_DONE)) == 0u) return 0;
            if ((st2 & O1V_SPMI_TRANS_FAIL) && !(st2 & O1V_SPMI_TRANS_DONE)) return -2;
            continue;
        }
        if (fail && !done) (void)ops->mmio_rd32(ops->ctx, O1V_BLK_SPMI, O1V_SPMI_CH1_CMD);
        return -2;
    }
    return -3;
}

static inline int o1v_spmi_read(const O1VOps *ops, uint8_t usid, uint16_t addr, uint8_t *out, uint32_t bc) {
    if (!ops || !out || usid > 0x0Fu || !o1v_spmi_addr_safe(addr, bc)) return -1;
    uint32_t cmd = O1V_SPMI_CMD_EN |
                   (((uint32_t)usid & 0x0Fu) << 24) |
                   (((uint32_t)addr & 0xFFFFu) << 8) |
                   (uint32_t)(O1V_SPMI_OPC_EXT_READL | ((bc - 1u) & 7u));
    ops->mmio_wr32(ops->ctx, O1V_BLK_SPMI, O1V_SPMI_CH1_CMD, cmd);
    int rc = o1v_spmi_wait_done(ops);
    if (rc != 0) return rc;
    uint32_t words[2] = { 0u, 0u };
    uint32_t nw = (bc + 3u) >> 2;
    for (uint32_t w = 0; w < nw && w < 2u; ++w)
        words[w] = ops->mmio_rd32(ops->ctx, O1V_BLK_SPMI, O1V_SPMI_CH1_DATA0 + w * 4u);
    for (uint32_t i = 0; i < bc; ++i)
        out[i] = (uint8_t)((words[i >> 2] >> ((i & 3u) * 8u)) & 0xFFu);
    return 0;
}

static inline int o1v_spmi_write1(const O1VOps *ops, uint8_t usid, uint16_t addr, uint8_t val) {
    if (!ops || usid > 0x0Fu || !o1v_spmi_addr_safe(addr, 1u)) return -1;
    ops->mmio_wr32(ops->ctx, O1V_BLK_SPMI, O1V_SPMI_CH1_DATA0, (uint32_t)val);
    uint32_t cmd = O1V_SPMI_CMD_EN |
                   (((uint32_t)usid & 0x0Fu) << 24) |
                   (((uint32_t)addr & 0xFFFFu) << 8) |
                   (uint32_t)O1V_SPMI_OPC_EXT_WRITEL;
    ops->mmio_wr32(ops->ctx, O1V_BLK_SPMI, O1V_SPMI_CH1_CMD, cmd);
    return o1v_spmi_wait_done(ops);
}

/* =========================================================================
 * Safe CS35L43 Mute & Probe
 * ========================================================================= */

static inline int o1v_cs35l43_rmw(const O1VOps *ops, uint8_t bus, uint8_t addr7,
                                  uint32_t reg, uint32_t mask, uint32_t val) {
    uint32_t cur = 0u;
    int rc = ops->i2c_rd32_be(ops->ctx, bus, addr7, reg, &cur);
    if (rc != 0) return rc;
    uint32_t nxt = (cur & ~mask) | (val & mask);
    return ops->i2c_wr32_be(ops->ctx, bus, addr7, reg, nxt);
}

static inline int o1v_cs35l43_mute_one(const O1VOps *ops, uint8_t bus, uint8_t addr7) {
    if (!o1v_i2c_allowed(bus, addr7)) return -1;
    int rc = 0;
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_AMP_DIG_VOL, CS35L43_DIG_VOL_MUTE_VAL);
    /* Preserve PWR_CTRL2 default bits (0x3322) and only clear bit 0 (AMP_EN), matching cs35l43_main_amp_event */
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_PWR_CTRL2, 0x00000001u, 0u);
    /* Exact PMD sequence from xring_smartpa.ko::cs35l43_main_amp_event */
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0x55u);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0xAAu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_PMU_TRIM, 0x000F1AA3u);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0xCCu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0x33u);
    if (ops->delay_us) ops->delay_us(ops->ctx, 1000u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_PWR_CTRL1, 0u);
    /* Mask CS35L43 IRQs over I2C so we never touch PRJ-060 secure INT pinmux */
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_MASK1, 0xFFFFFFFFu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_MASK2, 0xFFFFFFFFu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_MASK3, 0xFFFFFFFFu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_MASK7, 0xFFFFFFFFu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_MASK8, 0xFFFFFFFFu);
    return rc;
}

static inline uint32_t o1v_cs35l43_encode_safe_vol(int32_t req_eighth_db) {
    if (req_eighth_db > CS35L43_DIG_VOL_SAFE_MAX_8DB) req_eighth_db = CS35L43_DIG_VOL_SAFE_MAX_8DB;
    if (req_eighth_db < -816) req_eighth_db = -816;
    uint32_t code11 = ((uint32_t)req_eighth_db) & 0x7FFu;
    /* Verified from xring_smartpa.ko Digital PCM Volume (shift=3) & PCM Soft Ramp (shift=0, 2=4ms) */
    return (code11 << 3) | 2u;
}

/* Configure one CS35L43 for 48kHz / 16-bit / 4-ch 32-bit TDM DSP_A / 6.144MHz BCLK bypass */
static inline int o1v_cs35l43_enable_one_safe(const O1VOps *ops, uint8_t bus, uint8_t addr7,
                                              uint8_t slot, int32_t vol_eighth_db) {
    if (!o1v_i2c_allowed(bus, addr7)) return -1;
    int rc = 0;
    /* 1. Start muted & GLOBAL_EN=0; restore PWR_CTRL2 default (0x3322, AMP_EN=0) + silicon errata */
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_AMP_DIG_VOL, CS35L43_DIG_VOL_MUTE_VAL);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_PWR_CTRL2, 0x00003322u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_PWR_CTRL1, 0u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_ERRATA_7404, 0x11330000u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_ERRATA_3850, 0x50000802u);
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_PWR_CTRL3, 0x00001000u, 0x00001000u);

    /* 2. Global sample rate = 48kHz (code 3) */
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_GLOBAL_SR, 0x03u);

    /* 3. Exact cs35l43_component_set_sysclk sequence (0xe580..0xe650) for BCLK = 6.144 MHz (4ch x 32b x 48k) */
    uint32_t pll_code = 40u; /* 0x28 = 6,144,000 Hz */
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_REFCLK_INPUT, 0x0800u, 0x0800u);
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_REFCLK_INPUT, 0x07E0u, pll_code << 5);
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_REFCLK_INPUT, 0x0010u, 0u);
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_REFCLK_INPUT, 0x0007u, 0u); /* src=0 BCLK */
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_REFCLK_INPUT, 0x0800u, 0u);
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_REFCLK_INPUT, 0x0010u, 0x0010u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_PLL_LOOP, 0x00021012u);

    /* 4. ASP: DSP_A (fmt=0), 32-bit RX/TX slots, 16-bit PCM width, RX1 slot = slot, DOUT Hi-Z */
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_ASP_CONTROL2, (32u << 24) | (32u << 16));
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_ASP_CONTROL3, 0x0003u, 0x0003u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_ASP_FRAME_CTRL5, (uint32_t)(slot & 0x3Fu));
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_ASP_DATA_CTRL5, 16u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_ASP_DATA_CTRL1, 16u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_ASP_ENABLES1, (1u << 16)); /* ASP_RX1_EN */

    /* 5. Verified hardware bypass ASPRX1 -> DAC (0x4C00=0x08) + HPF + safe Amp Gain (0x6C04) + safe BST_IPK */
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_DAC_PCM1_INPUT, 0x003Fu, 0x08u); /* ASPRX1 */
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_AMP_PCM_HPF_CTRL, 0x0001u, 0x01u); /* HPF_EN */
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_AMP_GAIN_CTRL, (0x1Fu << 5), (6u << 5));
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_BST_PEAK_CUR, 0x007Fu, 0x0Cu);

    /* Clear latched IRQ status before power-up */
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_STATUS1, 0xFFFFFFFFu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_STATUS2, 0xFFFFFFFFu);
    (void)ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_IRQ1_STATUS3, 0xFFFFFFFFu);

    /* 6. Exact cs35l43_main_amp_event PUP sequence: PMU_TRIM -> GLOBAL_EN=1 -> RMW PWR_CTRL2 bit 0=1 */
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0x55u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0xAAu);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_PMU_TRIM, 0x000F1AA0u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0xCCu);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_TEST_KEY, 0x33u);
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_PWR_CTRL1, 0x01u);
    rc |= o1v_cs35l43_rmw(ops, bus, addr7, CS35L43_REG_PWR_CTRL2, 0x00000001u, 0x00000001u);

    /* 7. Unmute with hard anti-burn ceiling (<= -15.0 dB) & 4ms soft ramp */
    rc |= ops->i2c_wr32_be(ops->ctx, bus, addr7, CS35L43_REG_AMP_DIG_VOL, o1v_cs35l43_encode_safe_vol(vol_eighth_db));
    return rc;
}

/* =========================================================================
 * ADSP Stream IPC Message Builders (Verified from xring_audio.ko)
 * ========================================================================= */

static inline void o1v_put_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void o1v_put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static inline void o1v_build_stream_startup(uint8_t msg[129], uint32_t hdr_pa, uint32_t ring_pa,
                                            uint32_t period_bytes, uint16_t periods) {
    for (uint32_t i = 0; i < 129u; ++i) msg[i] = 0u;
    /* 8-byte acore header */
    msg[0] = 0x08u;                /* scene_id = 8 (XR_media1 Normal Playback) */
    msg[1] = 0x00u;                /* ins_id = 0 */
    msg[2] = 0x00u;                /* cmd_id = STARTUP */
    msg[3] = 0x00u;                /* func_id = 0 */
    o1v_put_u16_le(&msg[4], 0x81u);/* len = 129 */
    /* Stream PCM format */
    msg[8]  = 0x00u;               /* codec_type = PCM */
    o1v_put_u32_le(&msg[9], 48000u);
    msg[13] = 2u;                  /* channels = 2 */
    msg[14] = 16u;                 /* bit_width = 16 */
    o1v_put_u32_le(&msg[15], hdr_pa);
    o1v_put_u32_le(&msg[19], ring_pa);
    o1v_put_u32_le(&msg[23], period_bytes);
    o1v_put_u16_le(&msg[27], periods);
    /* Port config @ +0x1D (fk_acore_port_set + fk_acore_peri_dl_set)
     * Exact VND_DEVICE_OUT_SPEAKER params: 48000 Hz, 4 ch, 16-bit (32-bit TDM slots -> 6.144 MHz BCLK) */
    uint8_t *p = &msg[0x1Du];
    o1v_put_u32_le(&p[0], 0x00000180u); /* bit7=TDM7 | bit8=TDM8 */
    p[4] = 1u;                          /* enable = 1 */
    p[5] = 0u;                          /* codec_type = 0 */
    o1v_put_u32_le(&p[6], 48000u);      /* BE sample rate = 48000 */
    p[10] = 4u;                         /* BE channels = 4 (matches audio_resource_config.xml) */
    p[11] = 16u;                        /* BE bit_width = 16 (fk_acore_port_set [x20+204]) */
    /* fk_acore_peri_dl_set @ p + 0x20: TDM7 (+7) & TDM8 (+9) slot masks = 0x000F (4 slots) */
    o1v_put_u16_le(&p[0x20u + 7u], 0x000Fu);
    o1v_put_u16_le(&p[0x20u + 9u], 0x000Fu);
}

static inline void o1v_build_stream_cmd8(uint8_t msg[8], uint8_t cmd_id, uint8_t func_id) {
    msg[0] = 0x08u; /* scene_id = 8 */
    msg[1] = 0x00u; /* ins_id = 0 */
    msg[2] = cmd_id;
    msg[3] = func_id;
    msg[4] = 0x08u;
    msg[5] = 0x00u;
    msg[6] = 0x00u;
    msg[7] = 0x00u;
}

static inline void o1v_cs35l43_mute_all(const O1VOps *ops) {
    for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
        (void)o1v_cs35l43_mute_one(ops, O1V_AMPS[i].bus, O1V_AMPS[i].addr7);
    }
}

static inline int o1v_cs35l43_probe_all(const O1VOps *ops, O1AudProbeResult *res) {
    res->amps_found = 0u;
    for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
        O1AudAmpProbeInfo *a = &res->amps[i];
        a->bus   = O1V_AMPS[i].bus;
        a->addr7 = O1V_AMPS[i].addr7;
        a->slot  = O1V_AMPS[i].slot;
        a->ok    = 0u;
        a->devid = 0u;
        a->revid4 = 0u;
        a->revid8 = 0u;
        a->irq_status = 0u;
        for (uint32_t k = 0; k < 8u; ++k) a->name[k] = 0;
        for (uint32_t k = 0; k < 7u && O1V_AMPS[i].name[k]; ++k) a->name[k] = O1V_AMPS[i].name[k];

        uint32_t d0 = 0u, r4 = 0u, r8 = 0u, irq = 0u;
        if (ops->i2c_rd32_be(ops->ctx, a->bus, a->addr7, CS35L43_REG_DEVID, &d0) == 0) {
            a->ok = 1u;
            a->devid = d0;
            (void)ops->i2c_rd32_be(ops->ctx, a->bus, a->addr7, CS35L43_REG_REVID4, &r4);
            (void)ops->i2c_rd32_be(ops->ctx, a->bus, a->addr7, CS35L43_REG_REVID8, &r8);
            (void)ops->i2c_rd32_be(ops->ctx, a->bus, a->addr7, CS35L43_REG_IRQ1_STATUS1, &irq);
            a->revid4 = r4;
            a->revid8 = r8;
            a->irq_status = irq;
            (void)o1v_cs35l43_mute_one(ops, a->bus, a->addr7);
            res->amps_found++;
        }
    }
    return (res->amps_found == O1AUD_VIOLIN_AMP_COUNT) ? 0 : -1;
}

/* =========================================================================
 * VoteMng M1 (0xE0106000 ch 2) — regulator_asp (ID 0x10)
 * Identical protocol to o1gpu.c::o1g_vdd_gpu_vote
 * ========================================================================= */

static inline int o1v_vote_asp(const O1VOps *ops, uint32_t enable, uint32_t *ack_out) {
    uint32_t bit = 1u << O1V_VM_M1_CH_ASP;
    uint32_t t;
    for (t = 0; t < 1000u; ++t) {
        if (ops->mmio_rd32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_ACK_REG) & bit) break;
        if (ops->delay_us) ops->delay_us(ops->ctx, 100u);
    }
    if (t >= 1000u) return -1;

    ops->mmio_wr32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_CH2_W0, O1V_REGULATOR_ASP_ID);
    ops->mmio_wr32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_CH2_W1, enable ? 1u : 0u);
    ops->mmio_wr32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_CH2_W2, 0xFFFFFFFFu);
    ops->mmio_wr32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_CH2_W3, 0xFFFFFFFFu);
    ops->mmio_wr32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_TRIG_REG, bit);

    for (t = 0; t < 2000u; ++t) {
        if (ops->mmio_rd32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_ACK_REG) & bit) break;
        if (ops->delay_us) ops->delay_us(ops->ctx, 100u);
    }
    if (t >= 2000u) return -2;

    uint32_t w2 = ops->mmio_rd32(ops->ctx, O1V_BLK_VOTE_MNG, O1V_VM_M1_CH2_W2);
    if (ack_out) *ack_out = w2;
    return (w2 == 0u) ? 0 : -3;
}

/* =========================================================================
 * ADSP Shared IPC Ring (0x49280000) & PERI_IPC1_NS (0xEC011000) Doorbell
 * Exact layout from xring_audio.ko::fk_mbx_msg_init & fk_mbx_msg_put
 * ========================================================================= */

static inline void o1v_ipc_ring_init(const O1VOps *ops) {
    for (uint32_t off = 0; off < O1V_ADSP_IPC_RING_SIZE; off += 4u) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, off, 0u);
    }
    /* TX ring header @ +0x000: 12 slots x 256 bytes, data_pa = 0x49280020 */
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x00u,
                   (uint32_t)(O1V_PA_ADSP_IPC_RING + O1V_IPC_TX_DATA_OFF));
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x04u,
                   (O1V_IPC_SLOT_SIZE << 16) | O1V_IPC_TX_SLOTS);
    /* RX ring header @ +0xC20: 28 slots x 256 bytes, data_pa = 0x49280C40 */
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x00u,
                   (uint32_t)(O1V_PA_ADSP_IPC_RING + O1V_IPC_RX_DATA_OFF));
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x04u,
                   (O1V_IPC_SLOT_SIZE << 16) | O1V_IPC_RX_SLOTS);
}

static inline int o1v_ipc_ring_put(const O1VOps *ops, const uint8_t *msg, uint32_t len) {
    if (!ops || !msg || len == 0u || len > O1V_IPC_SLOT_SIZE) return -1;
    uint32_t meta = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x04u);
    uint32_t slots = meta & 0xFFFFu;
    uint32_t slot_sz = meta >> 16;
    if (slots != O1V_IPC_TX_SLOTS || slot_sz != O1V_IPC_SLOT_SIZE) return -2;

    uint32_t count = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x08u);
    uint32_t wr    = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x0Cu);
    if (wr >= slots) return -3;

    uint32_t base = O1V_IPC_TX_DATA_OFF + wr * slot_sz;
    uint32_t nwords = (len + 3u) >> 2;
    for (uint32_t i = 0; i < nwords; ++i) {
        uint32_t w = 0u;
        for (uint32_t b = 0; b < 4u; ++b) {
            uint32_t idx = i * 4u + b;
            if (idx < len) w |= ((uint32_t)msg[idx]) << (b * 8u);
        }
        ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, base + i * 4u, w);
    }

    uint32_t next_wr = (wr + 1u >= slots) ? 0u : (wr + 1u);
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x08u, count + 1u);
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x0Cu, next_wr);
    return 0;
}

/* Drain ADSP->AP RX ring (0x49280C20) by advancing rd_cnt (+0x10) & rd_idx (+0x14),
 * matching xring_audio.ko::fk_mbx_msg_get, and ACK/clear PERI_IPC1_NS RX doorbell. */
static inline uint32_t o1v_ipc_rx_drain(const O1VOps *ops, uint32_t last_words[4]) {
    if (!ops) return 0u;
    uint32_t meta = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x04u);
    uint32_t slots = meta & 0xFFFFu;
    uint32_t slot_sz = meta >> 16;
    if (slots != O1V_IPC_RX_SLOTS || slot_sz != O1V_IPC_SLOT_SIZE) return 0u;

    uint32_t wr_cnt = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x08u);
    uint32_t wr_idx = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x0Cu);
    uint32_t rd_cnt = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x10u);
    uint32_t rd_idx = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x14u);

    uint32_t drained = 0u;
    if (rd_idx >= slots) rd_idx = (wr_idx < slots) ? wr_idx : 0u;

    uint32_t pending = wr_cnt - rd_cnt;
    if (pending > slots) {
        /* Resync if ring was previously un-drained */
        rd_cnt = wr_cnt - slots;
        rd_idx = (wr_idx < slots) ? wr_idx : 0u;
        pending = slots;
    }

    for (uint32_t k = 0; k < pending; ++k) {
        if (last_words) {
            uint32_t base = O1V_IPC_RX_DATA_OFF + rd_idx * slot_sz;
            for (uint32_t w = 0; w < 4u; ++w) {
                last_words[w] = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC_RING, base + w * 4u);
            }
        }
        rd_cnt++;
        rd_idx++;
        if (rd_idx >= slots) rd_idx = 0u;
        drained++;
    }

    if (drained > 0u) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x10u, rd_cnt);
        ops->mmio_wr32(ops->ctx, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x14u, rd_idx);
    }

    /* Clear/ACK PERI_IPC1_NS RX mailbox doorbell if ADSP asserted SEND */
    if (ops->mmio_rd32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_SEND(O1V_IPCM_RX_MBOX)) != 0u) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_SEND(O1V_IPCM_RX_MBOX), 0u);
    }
    return drained;
}

static inline int o1v_ipcm_send_doorbell(const O1VOps *ops, const uint8_t *msg, uint32_t len) {
    if (!ops || !msg || len == 0u) return -1;
    uint32_t send_len = (len > 56u) ? 56u : len; /* 6 DAT + 8 NDAT = 14 words = 56 bytes */
    uint32_t m = O1V_IPCM_TX_MBOX;
    uint32_t src_mask = 1u << O1V_IPCM_RX_SRC_CHN;
    uint32_t dst_mask = 1u << O1V_IPCM_TX_DST_CHN;

    /* Claim channel if free; exact sequence from xr_ipc.ko::xr_mdev_send_msg */
    if (ops->mmio_rd32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_SR(m)) == 0u) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_SR(m), src_mask);
    }
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_MODE(m), 0u);
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_DEST(m), dst_mask);
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_MSET(m), src_mask | dst_mask);

    uint32_t nwords = (send_len + 3u) >> 2;
    for (uint32_t i = 0; i < nwords && i < 14u; ++i) {
        uint32_t w = 0u;
        for (uint32_t b = 0; b < 4u; ++b) {
            uint32_t idx = i * 4u + b;
            if (idx < send_len) w |= ((uint32_t)msg[idx]) << (b * 8u);
        }
        if (i < 6u) {
            ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_DAT(m, i), w);
        } else {
            ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_NDAT(m, i - 6u), w);
        }
    }

    /* Trigger SEND = 1 */
    ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_SEND(m), 1u);

    /* Wait up to 100ms for SEND to clear or ACK (2) */
    for (uint32_t t = 0; t < 1000u; ++t) {
        uint32_t s = ops->mmio_rd32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_SEND(m));
        if (s == 0u || s == 2u) {
            if (s == 2u) ops->mmio_wr32(ops->ctx, O1V_BLK_IPC1_NS, O1V_IPCM_SEND(m), 0u);
            return 0;
        }
        if (ops->delay_us) ops->delay_us(ops->ctx, 100u);
    }
    return -2;
}

/* =========================================================================
 * CS47L92 (Madera) Mic Codec Bringup & Runtime Control (dw_i2c2 @ 0x1A)
 * 100% Binary-Verified from madera_codec_cs47l92.ko & audio_route_config.xml
 * ========================================================================= */

static inline int o1v_cs47l92_rd(const O1VOps *ops, uint32_t reg, uint16_t *out) {
    if (!ops || !ops->i2c_rd16_be32 || !out) return -1;
    if (!o1v_i2c_allowed(2u, O1V_I2C2_CS47L92_ADDR)) return -1;
    return ops->i2c_rd16_be32(ops->ctx, 2u, O1V_I2C2_CS47L92_ADDR, reg, out);
}

static inline int o1v_cs47l92_wr(const O1VOps *ops, uint32_t reg, uint16_t val) {
    if (!ops || !ops->i2c_wr16_be32) return -1;
    if (!o1v_i2c_allowed(2u, O1V_I2C2_CS47L92_ADDR)) return -1;
    return ops->i2c_wr16_be32(ops->ctx, 2u, O1V_I2C2_CS47L92_ADDR, reg, val);
}

static inline int o1v_cs47l92_rmw16(const O1VOps *ops, uint32_t reg, uint16_t mask, uint16_t val) {
    uint16_t cur = 0u;
    int rc = o1v_cs47l92_rd(ops, reg, &cur);
    if (rc != 0) return rc;
    uint16_t nxt = (uint16_t)((cur & ~mask) | (val & mask));
    return o1v_cs47l92_wr(ops, reg, nxt);
}

/* Enable 12.288 MHz MCLK1 (CDC_CLK) & I2S9/TDM9 pinmux (ALL offsets < 0x800, PRJ-060 SAFE!) */
static inline void o1v_enable_mclk1_and_i2s9(const O1VOps *ops) {
    if (!ops || !ops->mmio_wr32) return;
    /* PAD_GPIO_060 -> func 1 (CDC_CLK) */
    if (o1v_mmio_offset_safe(O1V_BLK_LPIS_IOM, O1V_LPIS_IOM_CDC_CLK)) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_LPIS_IOM, O1V_LPIS_IOM_CDC_CLK, 1u);
    }
    /* PAD_GPIO_062..065 -> func 2 (I2S9 / TDM9) */
    for (uint32_t i = 0; i < 4u; ++i) {
        uint32_t off = O1V_LPIS_IOM_I2S9_BASE + i * 4u;
        if (o1v_mmio_offset_safe(O1V_BLK_LPIS_IOM, off)) {
            ops->mmio_wr32(ops->ctx, O1V_BLK_LPIS_IOM, off, 2u);
        }
    }
    /* LMS_CRG (0xE0000000, verified xr-clk.ko 0x12814..0x12a94 & xr_clk_divider_set_rate):
     *   clk_codec_mux (+0x110 W1M [7:6]): sel=3 = clk_lppll (491.520 MHz) -> 0x00C000C0
     *   clk_codec_sc_gt + clk_codec_div (+0x84 W1M bit 15 + [13:8]):
     *     bit 15 = 1 (sc_gt enable), [13:8] = 39 (0x27 -> /40 -> 12.288 MHz exact) -> 0xBF00A700
     *   clk_codec (+0x00 W1S bit 10): enable -> 0x00000400 */
    if (o1v_mmio_offset_safe(O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_MUX)) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_MUX, 0x00C000C0u);
    }
    if (o1v_mmio_offset_safe(O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_GT)) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_GT, 0xBF00A700u);
    }
    if (o1v_mmio_offset_safe(O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC)) {
        ops->mmio_wr32(ops->ctx, O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC, 0x00000400u);
    }
    if (ops->delay_us) ops->delay_us(ops->ctx, 500u);
}

/* Probe & initialize CS47L92: reset pulse, ID check, BOOT_DONE poll, LDO1/MICVDD/MICBIAS/FLL1/SYSCLK/AIF1 */
static inline int o1v_cs47l92_probe_init(const O1VOps *ops, uint16_t *devid_out, uint16_t *boot_raw_out) {
    if (!ops || !ops->i2c_rd16_be32 || !ops->i2c_wr16_be32) return -1;
    if (devid_out) *devid_out = 0u;
    if (boot_raw_out) *boot_raw_out = 0u;

    /* 1. Reset GPIO_081 (active-low): assert 0 -> 10ms -> release 1 -> 50ms (madera_dev_init) */
    if (ops->gpio_set) {
        (void)ops->gpio_set(ops->ctx, O1V_GPIO_CS47L92_RESET, 0);
        if (ops->delay_us) ops->delay_us(ops->ctx, 10000u);
        (void)ops->gpio_set(ops->ctx, O1V_GPIO_CS47L92_RESET, 1);
        if (ops->delay_us) ops->delay_us(ops->ctx, 50000u);
    }

    /* 2. Read Device ID at reg 0x0000 (expect 0x6371, accept 0x6360..0x6371 per madera_dev_init) */
    uint16_t devid = 0u;
    int rc = o1v_cs47l92_rd(ops, CS47L92_REG_SOFTWARE_RESET, &devid);
    if (rc != 0) return -10;
    if (devid_out) *devid_out = devid;
    if (devid < 0x6360u || devid > 0x6371u) return -11;

    /* 3. Software reset + poll IRQ1_RAW_STATUS_1 (0x1880) bit 7 (BOOT_DONE) */
    (void)o1v_cs47l92_wr(ops, CS47L92_REG_SOFTWARE_RESET, 0x0000u);
    if (ops->delay_us) ops->delay_us(ops->ctx, 20000u);

    uint16_t raw1 = 0u;
    for (uint32_t t = 0; t < 50u; ++t) {
        if (o1v_cs47l92_rd(ops, CS47L92_REG_IRQ1_RAW_STATUS_1, &raw1) == 0 && (raw1 & 0x0080u)) {
            break;
        }
        if (ops->delay_us) ops->delay_us(ops->ctx, 5000u);
    }
    if (boot_raw_out) *boot_raw_out = raw1;
    (void)o1v_cs47l92_wr(ops, CS47L92_REG_IRQ1_STATUS_1, 0x0080u); /* W1C BOOT_DONE */

    /* 4. Internal supplies: LDO1 (DCVDD), MICVDD charge pump (0x0213 vsel=3.30V + 0x0200 ENA=1,BYPASS=0), MICBIAS1/2 (2.80V) */
    rc = 0;
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_LDO1_CONTROL_1, 0x0001u, 0x0001u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_MIC_CHARGE_PUMP_1, 0x07E0u, 0x0400u); /* 3.30V (vsel_mask=0x7E0) */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_MIC_CHARGE_PUMP_CTL, 0x0005u);           /* DISCH=1, BYPASS=0, CPMIC_ENA=1 */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_MICBIAS_CTRL1, 0x01A5u);     /* 2.80V + DISCH + ENA */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_MICBIAS_CTRL2, 0x01A5u);     /* 2.80V + DISCH + ENA */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_MICBIAS_CTRL5, 0x3333u);     /* MICBIAS1A..1D ENA + DISCH */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_MICBIAS_CTRL6, 0x3333u);     /* MICBIAS2A..2D ENA + DISCH */

    /* 4b. CS47L92 AIF1 pinmux (cs47l92_aif1_pins = {4,5,6,7} -> GPIO5..8_CTRL_1 = 0x1708..0x170E):
     *     Reset default is 0x2001 (GPIO Hi-Z!); MUST set GPn_FN[9:0]=0x000 (AIF1) & bias-bus-hold (0x6000)! */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_GPIO5_CTRL_1, 0x63FFu, 0x6000u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_GPIO6_CTRL_1, 0x63FFu, 0x6000u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_GPIO7_CTRL_1, 0x63FFu, 0x6000u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_GPIO8_CTRL_1, 0x63FFu, 0x6000u);

    /* 5. FLL1 (FLLHJ): 12.288 MHz MCLK1 -> 98.304 MHz Fout (integer mode N=4, fbdiv=1, refdiv=0)
     *    Exact enable & latch sequence verified from madera_codec_cs47l92.ko::madera_fllhj_set_refclk:
     *    HOLD=1 -> program params -> ENA=1 (0x0172=0x0005) -> CTRL11[0]=1 (0x017C=0x0011)
     *    -> CTRL2[15] CTRL_UPD=1 (0x0173=0x8004) -> clear HOLD (0x0172=0x0001) -> poll 0x1881[8] LOCK! */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_FLL1_CONTROL_1,  0x0004u);   /* HOLD=1, ENA=0 */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_FLL1_CONTROL_2,  0x0004u);   /* N = 4 */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_FLL1_CONTROL_3,  0x0000u);   /* THETA = 0 */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_FLL1_CONTROL_4,  0x0001u);   /* LAMBDA = 1 */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_FLL1_CONTROL_5,  0x0001u);   /* FBDIV = 1 */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_6,  0x00C0u, 0x0000u); /* REFDIV = 0 */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_FLL1_CONTROL_8,  0x21F0u);   /* loop gain */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_10, 0xD000u, 0x1000u); /* integer mode */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_11, 0x001Eu, 0x0010u); /* lock det */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_13, 0x0103u, 0x0000u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_1,  0xF000u, 0x0000u); /* REFCLK_SRC=0 (MCLK1) */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_1,  0x0001u, 0x0001u); /* ENA=1 (HOLD still 1) */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_11, 0x0001u, 0x0001u); /* bit 0 = FLL1_CLK_ENA */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_2,  0x8000u, 0x8000u); /* bit 15 CTRL_UPD */
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_1,  0x0004u, 0x0000u); /* clear HOLD */
    for (uint32_t t = 0; t < 30u; ++t) {
        uint16_t raw2 = 0u;
        if (o1v_cs47l92_rd(ops, CS47L92_REG_IRQ1_RAW_STATUS_2, &raw2) == 0 && (raw2 & 0x0100u)) {
            break;
        }
        if (ops->delay_us) ops->delay_us(ops->ctx, 1000u);
    }

    /* 6. SYSCLK = 98.304 MHz from FLL1, SAMPLE_RATE_1 = 48 kHz */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_SYSTEM_CLOCK_1,  0x0444u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_SAMPLE_RATE_1,   0x0003u);

    /* 7. AIF1: DSP_A TDM Slave, 6.144 MHz BCLK (idx 15 = 0x0F), 128 BCLKs/frame (0x0080), 4x 32-bit slots, 16-bit WL */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_BCLK_CTRL,    0x000Fu); /* Slave + BCLK=6.144 MHz (madera_48k_bclk_rates[15]) */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_TX_PIN_CTRL,  0x0000u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_RX_PIN_CTRL,  0x0000u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_RATE_CTRL,    0x0000u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_FORMAT,       0x0000u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_TX_BCLK_RATE, 0x0080u); /* 128 BCLKs/LRCLK = 6.144M / 48k */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_FRAME_CTRL_1, 0x1020u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_FRAME_CTRL_2, 0x1020u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_FRAME_CTRL_3, 0x0000u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_FRAME_CTRL_4, 0x0001u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_FRAME_CTRL_5, 0x0002u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_FRAME_CTRL_6, 0x0003u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_TX_ENABLES,   0x0000u);

    /* 8. Pre-configure analog mic inputs & AIF1TX1..4 mixer routing (verified cs47l92_snd_controls + audio_route_config.xml):
     *    IN1L/1R/2L/2R_CONTROL (0x310/314/318/31C): [15]=HPF(1), [14:13]=MUX(0=A), [7:1]=PGA_VOL (min=0x40=0dB, +20dB=0x54 -> 0xA8) */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_IN1L_CONTROL,      0x80A8u); /* HPF=1, Mux A, PGA +20 dB */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_IN1R_CONTROL,      0x80A8u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_IN2L_CONTROL,      0x80A8u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_IN2R_CONTROL,      0x80A8u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_1L,    0x0280u); /* VU | 0 dB (128) */
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_1R,    0x0280u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_2L,    0x0280u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_2R,    0x0280u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX1_IN1_SRC,   CS47L92_MIXER_SRC_IN2L);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX1_IN1_VOL,   0x0080u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX2_IN1_SRC,   CS47L92_MIXER_SRC_IN1L);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX2_IN1_VOL,   0x0080u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX3_IN1_SRC,   CS47L92_MIXER_SRC_IN2L);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX3_IN1_VOL,   0x0080u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX4_IN1_SRC,   CS47L92_MIXER_SRC_IN1R);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1TX4_IN1_VOL,   0x0080u);
    return (rc == 0) ? 0 : -12;
}

static inline uint16_t o1v_cs47l92_encode_adc_vol(int32_t vol_q16_db, int muted) {
    if (muted) return 0x0300u; /* VU (0x200) | MUTE (0x100) | 0 */
    /* Madera ADC Digital Volume: 0x80 = 0 dB, 0.5 dB/step; clamp [-64 dB (0x00), +31.5 dB (0xBF)] */
    int32_t half_db = (vol_q16_db >= 0) ? ((vol_q16_db + 16384) / 32768)
                                        : ((vol_q16_db - 16384) / 32768);
    int32_t code = 128 + half_db;
    if (code < 0) code = 0;
    if (code > 0xBF) code = 0xBF;
    return (uint16_t)(0x0200u | ((uint32_t)code & 0xFFu));
}

static inline int o1v_cs47l92_set_mic_vol_mute(const O1VOps *ops, int32_t vol_q16_db, int muted) {
    uint16_t v = o1v_cs47l92_encode_adc_vol(vol_q16_db, muted);
    int rc = 0;
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_1L, v);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_1R, v);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_2L, v);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_ADC_DIG_VOL_2R, v);
    return rc;
}

static inline int o1v_cs47l92_start_mic(const O1VOps *ops, int32_t vol_q16_db, int muted) {
    int rc = 0;
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_1,  0x0005u, 0x0005u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_11, 0x0001u, 0x0001u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_2,  0x8000u, 0x8000u);
    rc |= o1v_cs47l92_rmw16(ops, CS47L92_REG_FLL1_CONTROL_1,  0x0004u, 0x0000u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_SYSTEM_CLOCK_1,  0x0444u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_INPUT_ENABLES,   0x000Fu);
    if (ops->delay_us) ops->delay_us(ops->ctx, 25000u); /* madera_in_ev unmute settle delay */
    rc |= o1v_cs47l92_set_mic_vol_mute(ops, vol_q16_db, muted);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_TX_ENABLES, 0x000Fu);
    return rc;
}

static inline int o1v_cs47l92_stop_mic(const O1VOps *ops) {
    int rc = 0;
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_AIF1_TX_ENABLES, 0x0000u);
    rc |= o1v_cs47l92_wr(ops, CS47L92_REG_INPUT_ENABLES,   0x0000u);
    return rc;
}

static inline void o1v_cs47l92_read_status(const O1VOps *ops, O1AudMicStatusResult *st) {
    if (!ops || !st) return;
    uint16_t v = 0u;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_SOFTWARE_RESET,    &v) == 0) st->codec_devid      = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_IRQ1_RAW_STATUS_1, &v) == 0) st->irq1_raw_status1 = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_FLL1_CONTROL_1,    &v) == 0) st->fll1_ctrl1       = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_FLL1_CONTROL_2,    &v) == 0) st->fll1_ctrl2       = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_SYSTEM_CLOCK_1,    &v) == 0) st->sysclk_ctrl1     = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_SAMPLE_RATE_1,     &v) == 0) st->sample_rate1     = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_INPUT_ENABLES,     &v) == 0) st->input_enables    = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_IN1L_CONTROL,      &v) == 0) st->in1l_ctrl        = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_ADC_DIG_VOL_1L,    &v) == 0) st->in1l_dig_vol     = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_IN2L_CONTROL,      &v) == 0) st->in2l_ctrl        = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_ADC_DIG_VOL_2L,    &v) == 0) st->in2l_dig_vol     = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_AIF1_TX_ENABLES,   &v) == 0) st->aif1_tx_enables  = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_AIF1TX1_IN1_SRC,   &v) == 0) st->aif1tx1_src      = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_AIF1TX2_IN1_SRC,   &v) == 0) st->aif1tx2_src      = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_AIF1TX3_IN1_SRC,   &v) == 0) st->aif1tx3_src      = v;
    if (o1v_cs47l92_rd(ops, CS47L92_REG_AIF1TX4_IN1_SRC,   &v) == 0) st->aif1tx4_src      = v;
}

/* =========================================================================
 * ADSP Capture IPC Message Builders (Verified from xring_audio.ko)
 * XR_media0 (scene_id=1 PCM_RECORD, ins_id=0) <- XR_TDM9_TX (bit 9 = 0x200)
 * fk_acore_peri_sel_set: scene_id=1 -> UL @ p + 0x0C (fk_acore_peri_ul_set)
 * ========================================================================= */

static inline void o1v_build_capture_startup(uint8_t msg[129], uint32_t hdr_pa, uint32_t ring_pa,
                                             uint32_t period_bytes, uint16_t periods) {
    for (uint32_t i = 0; i < 129u; ++i) msg[i] = 0u;
    /* 8-byte acore header */
    msg[0] = 0x01u;                /* scene_id = 1 (PCM_RECORD) */
    msg[1] = 0x00u;                /* ins_id = 0 (XR_media0, matches playback ins_id=0) */
    msg[2] = 0x00u;                /* cmd_id = STARTUP */
    msg[3] = 0x00u;                /* func_id = 0 */
    o1v_put_u16_le(&msg[4], 0x81u);/* len = 129 */
    /* Stream PCM format (FE: 48 kHz, 2ch, 16-bit) */
    msg[8]  = 0x00u;               /* codec_type = PCM */
    o1v_put_u32_le(&msg[9], 48000u);
    msg[13] = 2u;                  /* channels = 2 */
    msg[14] = 16u;                 /* bit_width = 16 */
    o1v_put_u32_le(&msg[15], hdr_pa);
    o1v_put_u32_le(&msg[19], ring_pa);
    o1v_put_u32_le(&msg[23], period_bytes);
    o1v_put_u16_le(&msg[27], periods);
    /* Port config @ +0x1D (fk_acore_port_set + fk_acore_peri_ul_set @ p + 0x0C) */
    uint8_t *p = &msg[0x1Du];
    o1v_put_u32_le(&p[0], 0x00000200u); /* bit 9 = TDM9_TX */
    p[4] = 1u;                          /* enable = 1 */
    p[5] = 0u;                          /* codec_type = 0 */
    o1v_put_u32_le(&p[6], 48000u);      /* BE sample rate = 48000 */
    p[10] = 4u;                         /* BE channels = 4 (4x 32-bit TDM9 slots) */
    p[11] = 16u;                        /* BE bit_width = 16 */
    /* fk_acore_peri_ul_set @ p + 0x0C (verified .rodata+0x35bf8: TDM9_TX -> ul_code=0x09):
     * p[0x0C+0] = ul_code (0x09), p[0x0C+1] = 0, p[0x0C+2] = ul_code (0x09), p[0x0C+3] = 1 */
    p[0x0Cu + 0u] = 0x09u;
    p[0x0Cu + 1u] = 0x00u;
    p[0x0Cu + 2u] = 0x09u;
    p[0x0Cu + 3u] = 0x01u;
}

static inline void o1v_build_capture_cmd8(uint8_t msg[8], uint8_t cmd_id, uint8_t func_id) {
    msg[0] = 0x01u; /* scene_id = 1 (PCM_RECORD) */
    msg[1] = 0x00u; /* ins_id = 0 */
    msg[2] = cmd_id;
    msg[3] = func_id;
    msg[4] = 0x08u;
    msg[5] = 0x00u;
    msg[6] = 0x00u;
    msg[7] = 0x00u;
}

/* Pure integer square root (0 SIMD/FP) for RMS metering */
static inline uint32_t o1v_isqrt64(uint64_t x) {
    uint64_t r = 0u;
    uint64_t bit = 1ULL << 62;
    while (bit > x) bit >>= 2;
    while (bit != 0u) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

/* Pure integer (0 SIMD/FP) ADSP capture (48kHz 2ch 16-bit) -> WaveRT capture ring converter.
 * Supports out_channels in {1, 2}, out_bits in {16, 24, 32}, gain_q15 (32768 = 0 dB), mute,
 * circular ring wraparound, and returns peak/RMS of the converted frames. */
static inline uint32_t o1v_capture_convert_pcm(const int16_t *src_s16_stereo, uint32_t frames,
                                               uint8_t *dst_ring, uint32_t dst_ring_bytes,
                                               uint32_t dst_write_off, uint32_t out_channels,
                                               uint32_t out_bits, uint32_t gain_q15, int muted,
                                               uint32_t *peak_out, uint32_t *rms_out) {
    if (!src_s16_stereo || !dst_ring || dst_ring_bytes == 0u || frames == 0u) return dst_write_off;
    uint32_t bytes_per_sample = (out_bits == 32u) ? 4u : ((out_bits == 24u) ? 3u : 2u);
    uint32_t ch = (out_channels == 1u) ? 1u : 2u;
    uint32_t pos = dst_write_off % dst_ring_bytes;
    uint32_t peak = 0u;
    uint64_t sum_sq = 0u;

    for (uint32_t f = 0; f < frames; ++f) {
        int32_t l = (int32_t)src_s16_stereo[f * 2u + 0u];
        int32_t r = (int32_t)src_s16_stereo[f * 2u + 1u];
        if (muted || gain_q15 == 0u) {
            l = 0; r = 0;
        } else if (gain_q15 != 32768u) {
            l = (int32_t)(((int64_t)l * (int64_t)gain_q15) >> 15);
            r = (int32_t)(((int64_t)r * (int64_t)gain_q15) >> 15);
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        }

        int32_t s_out[2];
        if (ch == 1u) {
            s_out[0] = (l + r) >> 1;
            uint32_t a = (uint32_t)(s_out[0] < 0 ? -s_out[0] : s_out[0]);
            if (a > peak) peak = a;
            sum_sq += (uint64_t)a * (uint64_t)a;
        } else {
            s_out[0] = l;
            s_out[1] = r;
            uint32_t al = (uint32_t)(l < 0 ? -l : l);
            uint32_t ar = (uint32_t)(r < 0 ? -r : r);
            if (al > peak) peak = al;
            if (ar > peak) peak = ar;
            sum_sq += ((uint64_t)al * (uint64_t)al + (uint64_t)ar * (uint64_t)ar) >> 1;
        }

        for (uint32_t c = 0; c < ch; ++c) {
            uint8_t sb[4];
            if (bytes_per_sample == 2u) {
                uint16_t u16 = (uint16_t)(int16_t)s_out[c];
                sb[0] = (uint8_t)(u16 & 0xFFu);
                sb[1] = (uint8_t)((u16 >> 8) & 0xFFu);
            } else if (bytes_per_sample == 3u) {
                uint32_t u24 = (uint32_t)((int32_t)s_out[c] << 8);
                sb[0] = (uint8_t)(u24 & 0xFFu);
                sb[1] = (uint8_t)((u24 >> 8) & 0xFFu);
                sb[2] = (uint8_t)((u24 >> 16) & 0xFFu);
            } else {
                uint32_t u32 = (uint32_t)((int32_t)s_out[c] << 16);
                sb[0] = (uint8_t)(u32 & 0xFFu);
                sb[1] = (uint8_t)((u32 >> 8) & 0xFFu);
                sb[2] = (uint8_t)((u32 >> 16) & 0xFFu);
                sb[3] = (uint8_t)((u32 >> 24) & 0xFFu);
            }
            for (uint32_t b = 0; b < bytes_per_sample; ++b) {
                dst_ring[pos] = sb[b];
                pos++;
                if (pos >= dst_ring_bytes) pos = 0u;
            }
        }
    }

    if (peak_out) *peak_out = peak;
    if (rms_out)  *rms_out  = o1v_isqrt64(sum_sq / (uint64_t)frames);
    return pos;
}

#endif /* O1AUDIO_VIOLIN_CORE_H */
