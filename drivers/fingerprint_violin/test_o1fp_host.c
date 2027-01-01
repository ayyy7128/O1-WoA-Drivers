/*
 * test_o1fp_host.c - Host unit tests for o1fp_match.c (132x32 ridge matcher)
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include "o1fp_match.h"

/* Generate a synthetic fingerprint-like curved ridge pattern with given phase/curvature + shift/rot */
static void gen_finger(uint8_t out[O1FP_NPX], int finger_id, double shift_x, double shift_y, double deg, uint32_t noise_seed) {
    double rad = deg * 3.1415926535 / 180.0;
    double cs = cos(rad), sn = sin(rad);
    uint32_t rng = noise_seed;
    for (int y = 0; y < O1FP_H; ++y) {
        for (int x = 0; x < O1FP_W; ++x) {
            double rx = (x - O1FP_W * 0.5) - shift_x;
            double ry = (y - O1FP_H * 0.5) - shift_y;
            double u = rx * cs - ry * sn;
            double v = rx * sn + ry * cs;
            double ridge;
            if (finger_id == 1) {
                double r = sqrt((u - 5.0) * (u - 5.0) + (v - 10.0) * (v - 10.0));
                ridge = sin(r * 0.90 + sin(u * 0.21 + 0.5) * 2.1 + cos(v * 0.13) * 1.7);
            } else {
                /* Distinct whorl/diagonal ridge pattern with different spacing & orientation */
                double p = u * 0.65 - v * 0.52;
                ridge = sin(p * 1.15 + sin(v * 0.23 - u * 0.11) * 2.4 + cos(u * 0.19) * 1.9);
            }
            rng = rng * 1664525u + 1013904223u;
            double noise = ((double)((rng >> 16) & 0xFF) / 255.0 - 0.5) * 16.0;
            double val = 128.0 + ridge * 55.0 + noise + (y * 0.25);
            if (val < 0.0) val = 0.0;
            if (val > 255.0) val = 255.0;
            out[y * O1FP_W + x] = (uint8_t)val;
        }
    }
}

int main(void) {
    uint8_t blank[O1FP_NPX];
    for (int i = 0; i < O1FP_NPX; ++i) blank[i] = 120;
    uint32_t q_blank = o1fp_frame_quality(blank);
    printf("blank quality = %u\n", q_blank);
    assert(q_blank < 8u);

    uint8_t fA1[O1FP_NPX], fA2[O1FP_NPX], fB1[O1FP_NPX];
    gen_finger(fA1, 1,  0.0,  0.0,  0.0, 111u);
    gen_finger(fA2, 1,  4.0, -9.0,  3.0, 222u); /* same finger, shifted (4,-9) + rotated 3 deg */
    gen_finger(fB1, 2,  0.0,  0.0,  0.0, 333u); /* completely different finger */

    uint32_t qA1 = o1fp_frame_quality(fA1);
    int s_same = o1fp_match_pair(fA1, fA2);
    int s_diff = o1fp_match_pair(fA1, fB1);
    printf("quality(fA1)=%u, score(same shifted+rot)=%d, score(diff)=%d\n", qA1, s_same, s_diff);
    assert(qA1 >= 50u);
    assert(s_same >= 650);
    assert(s_diff < 250);

    O1FP_TEMPLATE tpl;
    o1fp_template_init(&tpl);
    for (int i = 0; i < (int)O1FP_MAX_VIEWS; ++i) {
        uint8_t v[O1FP_NPX];
        gen_finger(v, 1, (double)(i - 4), (double)((i - 4) * 2), (double)(i - 4) * 0.5, 1000u + (uint32_t)i);
        assert(o1fp_template_add(&tpl, v) == 0);
    }
    int st_same = o1fp_match_template(fA2, &tpl);
    int st_diff = o1fp_match_template(fB1, &tpl);
    printf("template match: same=%d diff=%d\n", st_same, st_diff);
    assert(st_same >= 700);
    assert(st_diff < 260);
    printf("[PASS] test_o1fp_host\n");
    return 0;
}
