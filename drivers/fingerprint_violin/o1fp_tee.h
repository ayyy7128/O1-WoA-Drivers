/*
 * o1fp_tee.h - Goodix Milan Dubai (0x2E) OS4 MiTEE Client for Windows Hello WBF
 */
#ifndef O1FP_TEE_H
#define O1FP_TEE_H

#include <stdint.h>

#define O1FP_IMG_H      132u
#define O1FP_IMG_W       32u
#define O1FP_IMG_PIXELS (O1FP_IMG_H * O1FP_IMG_W) /* 4224 bytes */

typedef struct O1FP_TEE_CTX O1FP_TEE_CTX;

typedef struct O1FP_FRAME {
    uint8_t  pixels[O1FP_IMG_PIXELS]; /* 132x32 8-bit grayscale preprocessed image */
    uint32_t quality;
    uint32_t valid_area;
    uint32_t gf_err;
    uint32_t irq_type;
    uint32_t op_code;
} O1FP_FRAME;

/* Simple append logger (writes to C:\Windows\O1Drivers\o1fp_wbf.log) */
void o1fp_log(const char *msg);
void o1fp_log_kv(const char *tag, int64_t v1, int64_t v2, int64_t v3);

/* Open \\.\O1Tee, power on sensor, load Goodix OS4 TA + ASP/Palm models, finish init. */
int o1fp_tee_open(O1FP_TEE_CTX **out_ctx);

/* Cleanly close Goodix TA session and \\.\O1Tee handle. */
void o1fp_tee_close(O1FP_TEE_CTX *ctx);

/* Capture one 132x32 fingerprint image frame (blocks until finger touch or *cancel_flag != 0).
 * Returns:
 *   0  = captured frame in *out_frame (check out_frame->gf_err == 0)
 *   1  = canceled (*cancel_flag != 0)
 *   2  = timeout
 *  <0  = hardware / TEE error
 */
int o1fp_tee_capture_frame(O1FP_TEE_CTX *ctx, O1FP_FRAME *out_frame,
                           volatile long *cancel_flag, uint32_t timeout_ms, int use_bmp_cmd);

#endif /* O1FP_TEE_H */
