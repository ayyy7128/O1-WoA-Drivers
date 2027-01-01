/*
 * o1fp_match.h - Fingerprint Quality & Multi-View ZNCC + Gradient Orientation Matcher
 *                for 132x32 Goodix Milan Dubai capacitive sensor.
 */
#ifndef O1FP_MATCH_H
#define O1FP_MATCH_H

#include <stdint.h>

#define O1FP_W          32
#define O1FP_H          132
#define O1FP_NPX        (O1FP_W * O1FP_H) /* 4224 */
#define O1FP_MAX_VIEWS  8u
#define O1FP_TPL_MAGIC  0x3150464Fu       /* "O1FP" v1 */

/* Calibrated match threshold (0..1000 scale) on live Goodix 132x32 frames. */
#define O1FP_MATCH_THRESHOLD 460

typedef struct O1FP_TEMPLATE {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t count;
    uint32_t reserved[3];
    uint8_t  views[O1FP_MAX_VIEWS][O1FP_NPX];
} O1FP_TEMPLATE;

/* Compute simple contrast/ridge quality metric (0..100). Returns < 15 for blank/flat frames. */
uint32_t o1fp_frame_quality(const uint8_t img[O1FP_NPX]);

/* Initialize empty template. */
void o1fp_template_init(O1FP_TEMPLATE *tpl);

/* Append a captured view to template. Returns 0 on success, -1 if full or poor quality. */
int o1fp_template_add(O1FP_TEMPLATE *tpl, const uint8_t img[O1FP_NPX]);

/* Compare two 132x32 grayscale images with shift & small-angle tolerance.
 * Returns similarity score in [0..1000]. */
int o1fp_match_pair(const uint8_t a[O1FP_NPX], const uint8_t b[O1FP_NPX]);

/* Match a probe image against all views in a stored template.
 * Returns best score in [0..1000] (or 0 if invalid). */
int o1fp_match_template(const uint8_t probe[O1FP_NPX], const O1FP_TEMPLATE *tpl);

#endif /* O1FP_MATCH_H */
