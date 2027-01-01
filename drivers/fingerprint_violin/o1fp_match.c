/*
 * o1fp_match.c - Pure C 132x32 Fingerprint Quality & Multi-Angle Coarse-to-Fine
 *                ZNCC + 3-Segment Consistency Matcher.
 *
 * Calibrated on live Xiaomi Pad 7S Pro Goodix Milan Dubai (0x2E) 132x32 frames:
 *   - Coarse search on 2x2 downsampled 66x16 across 5 angles (-12,-6,0,+6,+12 deg)
 *     and wide shift window (dx in [-18..+18], dy in [-64..+64], min_ov 33%).
 *   - Fine 1px + 3-deg refinement around top 4 distinct coarse peaks.
 *   - Final score combines global ZNCC (60%) + worst of 3 vertical segments (40%)
 *     so periodic parallel-ridge impostors cannot produce false matches.
 * Zero CRT / zero math.h dependencies.
 */

#include <stddef.h>
#include <stdint.h>
#include "o1fp_match.h"

/* Integer sqrt */
static uint32_t isqrt32(uint32_t n) {
    uint32_t x = n, y = (x + 1u) >> 1;
    while (y < x) { x = y; y = (x + n / x) >> 1; }
    return x;
}

static uint64_t isqrt64(uint64_t n) {
    if (n == 0) return 0;
    uint64_t x = 1ULL << 31;
    while (x > n) x >>= 1;
    uint64_t y = (x + n / x) >> 1;
    while (y < x) { x = y; y = (x + n / x) >> 1; }
    return x;
}

/* Local 7x7 box-mean subtraction -> zero-mean ridge signal in [-127, 127]. */
static void normalize_local(const uint8_t src[O1FP_NPX], int8_t out[O1FP_NPX]) {
    const int r = 3;
    for (int y = 0; y < O1FP_H; ++y) {
        int y0 = (y - r < 0) ? 0 : (y - r);
        int y1 = (y + r + 1 > O1FP_H) ? O1FP_H : (y + r + 1);
        for (int x = 0; x < O1FP_W; ++x) {
            int x0 = (x - r < 0) ? 0 : (x - r);
            int x1 = (x + r + 1 > O1FP_W) ? O1FP_W : (x + r + 1);
            int32_t sum = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const uint8_t *row = src + yy * O1FP_W;
                for (int xx = x0; xx < x1; ++xx) sum += (int32_t)row[xx];
            }
            int32_t cnt = (y1 - y0) * (x1 - x0);
            int32_t mean = sum / cnt;
            int32_t v = ((int32_t)src[y * O1FP_W + x] - mean) * 2;
            if (v > 127) v = 127;
            if (v < -127) v = -127;
            out[y * O1FP_W + x] = (int8_t)v;
        }
    }
}

#define CW (O1FP_W / 2)   /* 16 */
#define CH (O1FP_H / 2)   /* 66 */
#define CNPX (CW * CH)    /* 1056 */

static void downsample2(const int8_t src[O1FP_NPX], int8_t dst[CNPX]) {
    for (int y = 0; y < CH; ++y) {
        int sy = y * 2;
        for (int x = 0; x < CW; ++x) {
            int sx = x * 2;
            int32_t s = (int32_t)src[sy * O1FP_W + sx]
                      + (int32_t)src[sy * O1FP_W + sx + 1]
                      + (int32_t)src[(sy + 1) * O1FP_W + sx]
                      + (int32_t)src[(sy + 1) * O1FP_W + sx + 1];
            dst[y * CW + x] = (int8_t)(s >> 2);
        }
    }
}

/* Q10 (1024) cos/sin table for angles -15, -12, -9, -6, -3, 0, +3, +6, +9, +12, +15 deg */
#define NUM_ANGLES 11
static const int32_t g_cos_q10[NUM_ANGLES] = {
     989, 1002, 1011, 1018, 1023, 1024, 1023, 1018, 1011, 1002,  989
};
static const int32_t g_sin_q10[NUM_ANGLES] = {
    -265, -213, -160, -107,  -54,    0,   54,  107,  160,  213,  265
};

static void rotate_img(const int8_t *src, int8_t *dst, int w, int h, int ai) {
    if (ai == 5) {
        for (int i = 0; i < w * h; ++i) dst[i] = src[i];
        return;
    }
    int32_t cs = g_cos_q10[ai];
    int32_t sn = g_sin_q10[ai];
    int cx = w / 2;
    int cy = h / 2;
    for (int y = 0; y < h; ++y) {
        int32_t ry = y - cy;
        for (int x = 0; x < w; ++x) {
            int32_t rx = x - cx;
            int32_t sx = ((rx * cs - ry * sn + 512) >> 10) + cx;
            int32_t sy = ((rx * sn + ry * cs + 512) >> 10) + cy;
            if (sx >= 0 && sx < w && sy >= 0 && sy < h) {
                dst[y * w + x] = src[sy * w + sx];
            } else {
                dst[y * w + x] = 0;
            }
        }
    }
}

uint32_t o1fp_frame_quality(const uint8_t img[O1FP_NPX]) {
    int8_t norm[O1FP_NPX];
    normalize_local(img, norm);
    uint64_t sum_sq = 0;
    for (int i = 0; i < O1FP_NPX; ++i) {
        int32_t v = norm[i];
        sum_sq += (uint64_t)(v * v);
    }
    uint32_t rms = isqrt32((uint32_t)(sum_sq / O1FP_NPX));
    uint32_t q = (rms * 100u) / 35u;
    if (q > 100u) q = 100u;
    return q;
}

void o1fp_template_init(O1FP_TEMPLATE *tpl) {
    uint8_t *p = (uint8_t *)tpl;
    for (size_t i = 0; i < sizeof(*tpl); ++i) p[i] = 0;
    tpl->magic   = O1FP_TPL_MAGIC;
    tpl->version = 1u;
    tpl->width   = O1FP_W;
    tpl->height  = O1FP_H;
    tpl->count   = 0u;
}

int o1fp_template_add(O1FP_TEMPLATE *tpl, const uint8_t img[O1FP_NPX]) {
    if (!tpl || tpl->magic != O1FP_TPL_MAGIC || tpl->count >= O1FP_MAX_VIEWS)
        return -1;
    if (o1fp_frame_quality(img) < 8u)
        return -2;
    uint8_t *dst = tpl->views[tpl->count];
    for (int i = 0; i < O1FP_NPX; ++i) dst[i] = img[i];
    tpl->count++;
    return 0;
}

static int zncc_rect(const int8_t *a, const int8_t *b, int w, int h, int dx, int dy, int min_cnt) {
    int x0 = (dx > 0) ? dx : 0;
    int x1 = (dx > 0) ? w : (w + dx);
    int y0 = (dy > 0) ? dy : 0;
    int y1 = (dy > 0) ? h : (h + dy);
    int ow = x1 - x0;
    int oh = y1 - y0;
    if (ow <= 0 || oh <= 0 || ow * oh < min_cnt) return 0;

    int64_t dot = 0, ea = 0, eb = 0;
    for (int y = y0; y < y1; ++y) {
        const int8_t *pa = a + y * w + x0;
        const int8_t *pb = b + (y - dy) * w + (x0 - dx);
        for (int x = 0; x < ow; ++x) {
            int32_t va = pa[x];
            int32_t vb = pb[x];
            dot += (int64_t)(va * vb);
            ea  += (int64_t)(va * va);
            eb  += (int64_t)(vb * vb);
        }
    }
    if (dot <= 0 || ea == 0 || eb == 0) return 0;
    uint64_t denom = isqrt64((uint64_t)ea) * isqrt64((uint64_t)eb);
    if (denom == 0) return 0;
    int sc = (int)((dot * 1000LL) / (int64_t)denom);
    return (sc > 1000) ? 1000 : sc;
}

/* Compute global + 3-vertical-segment consistency score on full-res aligned pair */
static int zncc_3seg_score(const int8_t *a, const int8_t *b, int dx, int dy) {
    int x0 = (dx > 0) ? dx : 0;
    int x1 = (dx > 0) ? O1FP_W : (O1FP_W + dx);
    int y0 = (dy > 0) ? dy : 0;
    int y1 = (dy > 0) ? O1FP_H : (O1FP_H + dy);
    int ow = x1 - x0;
    int oh = y1 - y0;
    if (ow < 12 || oh < 42 || ow * oh < 1350) return 0;

    int64_t gdot = 0, gea = 0, geb = 0;
    int min_seg = 1000;
    for (int s = 0; s < 3; ++s) {
        int sy0 = y0 + (oh * s) / 3;
        int sy1 = y0 + (oh * (s + 1)) / 3;
        int64_t dot = 0, ea = 0, eb = 0;
        for (int y = sy0; y < sy1; ++y) {
            const int8_t *pa = a + y * O1FP_W + x0;
            const int8_t *pb = b + (y - dy) * O1FP_W + (x0 - dx);
            for (int x = 0; x < ow; ++x) {
                int32_t va = pa[x];
                int32_t vb = pb[x];
                dot += (int64_t)(va * vb);
                ea  += (int64_t)(va * va);
                eb  += (int64_t)(vb * vb);
            }
        }
        gdot += dot; gea += ea; geb += eb;
        int seg_sc = 0;
        if (dot > 0 && ea > 0 && eb > 0) {
            uint64_t d = isqrt64((uint64_t)ea) * isqrt64((uint64_t)eb);
            if (d > 0) seg_sc = (int)((dot * 1000LL) / (int64_t)d);
            if (seg_sc > 1000) seg_sc = 1000;
        }
        if (seg_sc < min_seg) min_seg = seg_sc;
    }

    if (gdot <= 0 || gea == 0 || geb == 0) return 0;
    uint64_t gd = isqrt64((uint64_t)gea) * isqrt64((uint64_t)geb);
    if (gd == 0) return 0;
    int gsc = (int)((gdot * 1000LL) / (int64_t)gd);
    if (gsc > 1000) gsc = 1000;
    return (gsc * 6 + min_seg * 4) / 10;
}

typedef struct { int sc, ai, dx, dy; } PEAK;

static int iabs(int v) { return (v < 0) ? -v : v; }

int o1fp_match_pair(const uint8_t a[O1FP_NPX], const uint8_t b[O1FP_NPX]) {
    int8_t na[O1FP_NPX], nb[O1FP_NPX], nrot[O1FP_NPX];
    int8_t ca[CNPX], cb[CNPX], crot[CNPX];
    normalize_local(a, na);
    normalize_local(b, nb);
    downsample2(na, ca);
    downsample2(nb, cb);

    /* Coarse search over 5 angles (-12, -6, 0, +6, +12 deg -> indices 1,3,5,7,9) */
    static const int coarse_ai[5] = { 1, 3, 5, 7, 9 };
    PEAK peaks[6];
    for (int i = 0; i < 6; ++i) { peaks[i].sc = 0; peaks[i].ai = 5; peaks[i].dx = 0; peaks[i].dy = 0; }

    for (int ci = 0; ci < 5; ++ci) {
        int ai = coarse_ai[ci];
        rotate_img(cb, crot, CW, CH, ai);
        for (int dy = -32; dy <= 32; ++dy) {
            for (int dx = -9; dx <= 9; ++dx) {
                int s = zncc_rect(ca, crot, CW, CH, dx, dy, 340);
                if (s <= peaks[5].sc) continue;
                /* Suppress near-duplicate peak at same neighborhood */
                int merged = 0;
                for (int k = 0; k < 6; ++k) {
                    if (peaks[k].sc > 0 &&
                        iabs(peaks[k].ai - ai) <= 1 &&
                        iabs(peaks[k].dx - dx) <= 2 &&
                        iabs(peaks[k].dy - dy) <= 3) {
                        if (s > peaks[k].sc) {
                            peaks[k].sc = s; peaks[k].ai = ai; peaks[k].dx = dx; peaks[k].dy = dy;
                        }
                        merged = 1;
                        break;
                    }
                }
                if (!merged) {
                    peaks[5].sc = s; peaks[5].ai = ai; peaks[5].dx = dx; peaks[5].dy = dy;
                }
                /* Keep sorted descending */
                for (int k = 5; k > 0; --k) {
                    if (peaks[k].sc > peaks[k - 1].sc) {
                        PEAK tmp = peaks[k]; peaks[k] = peaks[k - 1]; peaks[k - 1] = tmp;
                    }
                }
            }
        }
    }

    /* Fine refinement around top 4 coarse peaks (+-3 deg, +-2 px) */
    int best = 0;
    int last_ai = -1;
    for (int k = 0; k < 4; ++k) {
        if (peaks[k].sc < 180) break;
        int bx = peaks[k].dx * 2;
        int by = peaks[k].dy * 2;
        int a0 = peaks[k].ai - 1; if (a0 < 0) a0 = 0;
        int a1 = peaks[k].ai + 1; if (a1 >= NUM_ANGLES) a1 = NUM_ANGLES - 1;
        for (int ai = a0; ai <= a1; ++ai) {
            if (ai != last_ai) {
                rotate_img(nb, nrot, O1FP_W, O1FP_H, ai);
                last_ai = ai;
            }
            for (int oy = -2; oy <= 2; ++oy) {
                for (int ox = -2; ox <= 2; ++ox) {
                    int s = zncc_3seg_score(na, nrot, bx + ox, by + oy);
                    if (s > best) best = s;
                }
            }
        }
    }
    return best;
}

int o1fp_match_template(const uint8_t probe[O1FP_NPX], const O1FP_TEMPLATE *tpl) {
    if (!tpl || tpl->magic != O1FP_TPL_MAGIC || tpl->count == 0u || tpl->count > O1FP_MAX_VIEWS)
        return 0;
    int best = 0;
    for (uint32_t i = 0; i < tpl->count; ++i) {
        int s = o1fp_match_pair(probe, tpl->views[i]);
        if (s > best) best = s;
        if (best >= 750) break; /* Early exit on strong match */
    }
    return best;
}
