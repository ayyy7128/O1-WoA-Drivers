/*
 * o1batt_mipps.h - Freestanding, integer-only SHA-256 / HMAC-SHA256 & Xiaomi
 *                  MIPPS (SVID 0x2717) PD 3.0 UVDM bidirectional authentication
 *                  engine for XRING O1 (violin / Xiaomi Pad 7S Pro).
 *
 * Strictly zero floating-point / SIMD types or operations (-mgeneral-regs-only).
 * Verified byte-for-byte against stock /vendor/bin/batterysecret, mca_pd_auth.ko,
 * and ex_pd_protocol.ko.
 */
#ifndef O1BATT_MIPPS_H
#define O1BATT_MIPPS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. USB-PD 3.0 VDM & Xiaomi MIPPS Constants
 * ========================================================================= */

#define PD_DATA_VENDOR_DEFINED          0x0FU   /* Data Message Type 15 = VDM */

#define PD_SVID_STD                     0xFF00U /* Standard USB-IF SVID */
#define PD_SVID_XIAOMI                  0x2717U /* Xiaomi USB-IF VID/SVID */

/* Structured VDM Header: SVID[31:16] | Structured[15]=1 | Ver[14:13] | ObjPos[10:8] | CmdType[7:6] | Cmd[4:0] */
#define PD_SVDM_CMD_DISCOVER_IDENTITY   1U
#define PD_SVDM_CMD_DISCOVER_SVIDS      2U
#define PD_SVDM_CMD_TYPE_REQ            0U
#define PD_SVDM_CMD_TYPE_ACK            1U
#define PD_SVDM_CMD_TYPE_NAK            2U
#define PD_SVDM_CMD_TYPE_BUSY           3U

/* PD 3.0 Structured VDM v2.0 (ver=1 << 13) */
#define PD_SVDM_HDR(svid, cmd, ctype) \
    (((uint32_t)(svid) << 16) | (1U << 15) | (1U << 13) | (((uint32_t)(ctype) & 3U) << 6) | ((uint32_t)(cmd) & 0x1FU))

/* Xiaomi Unstructured VDM Header: (0x2717 << 16) | 0x0100 | cmd */
#define MIPPS_UVDM_HDR(cmd) \
    (((uint32_t)PD_SVID_XIAOMI << 16) | 0x0100U | ((uint32_t)(cmd) & 0xFFU))

#define MIPPS_CMD_GET_TA_VERSION        1U
#define MIPPS_CMD_GET_TA_VOLTAGE        2U
#define MIPPS_CMD_GET_TA_TEMP           3U
#define MIPPS_CMD_SESSION_SEED          4U
#define MIPPS_CMD_RANDOM_DIGEST         5U
#define MIPPS_CMD_VERIFY_RESULT         6U
#define MIPPS_CMD_REMOVE_CURR_COMP      7U
#define MIPPS_CMD_REVERSE_AUTH          8U

/* Auth status codes (stored in O1BATT_MIPPS_STATE.auth_state) */
#define MIPPS_AUTH_IDLE                 0U
#define MIPPS_AUTH_OK                   1U
#define MIPPS_AUTH_NO_PD                2U
#define MIPPS_AUTH_DR_SWAP_FAIL         3U
#define MIPPS_AUTH_DISCOVER_ID_FAIL     4U
#define MIPPS_AUTH_NOT_XIAOMI           5U
#define MIPPS_AUTH_UVDM_TIMEOUT         6U
#define MIPPS_AUTH_DIGEST_MISMATCH      7U
#define MIPPS_AUTH_REVERSE_FAIL         8U

/* =========================================================================
 * 2. Stock Xiaomi MIPPS Session Seed & HMAC-SHA256 Key Tables (10 pairs)
 *    Extracted from stock /vendor/bin/batterysecret .data @ 0xc058 / 0xc0f8
 * ========================================================================= */

static const uint8_t g_mipps_session_seeds[10][16] = {
    { 0xd6,0xe9,0x77,0x05, 0x06,0xc7,0xf5,0xf4, 0xdf,0x7a,0x40,0x00, 0x8c,0x74,0x67,0xb8 },
    { 0x09,0x60,0x4e,0xb9, 0xad,0x37,0xe1,0x7b, 0xd6,0xb2,0xa4,0xf2, 0xa3,0x51,0x59,0x84 },
    { 0xf6,0x29,0x5c,0xe3, 0xbd,0xe8,0x67,0x8c, 0x9f,0xfe,0xab,0x61, 0x60,0x98,0xab,0xa0 },
    { 0xae,0x0c,0x8e,0xe9, 0xb0,0x5b,0xa2,0x33, 0x79,0x9b,0xad,0xcb, 0x9f,0xa2,0x2b,0x41 },
    { 0x56,0xb7,0x47,0x0c, 0x9d,0x6f,0x22,0xca, 0x00,0x3e,0x40,0x32, 0x6f,0xa7,0x7e,0xb5 },
    { 0x60,0x19,0xb4,0x57, 0xcd,0x77,0xfd,0x5f, 0xed,0xff,0xdc,0x3d, 0x0e,0xd0,0x61,0x06 },
    { 0x09,0xe4,0x7c,0x32, 0x76,0x0f,0xb2,0xfa, 0xcf,0xc5,0x84,0x3d, 0xf0,0x71,0x64,0x65 },
    { 0xa6,0x01,0x93,0x4c, 0x14,0x03,0xbf,0xd9, 0x55,0xeb,0xd7,0x7f, 0x50,0x9b,0xa1,0x7f },
    { 0x3e,0x02,0xb4,0x4e, 0x19,0xdc,0x24,0xf4, 0x38,0xe6,0x2f,0x02, 0x6a,0xde,0x4a,0xa7 },
    { 0x34,0x3d,0x6b,0x41, 0xb9,0x00,0xbe,0xb4, 0xc8,0xbf,0x0e,0x8f, 0xa7,0xdf,0x8c,0x13 }
};

static const uint8_t g_mipps_pd_keys[10][32] = {
    { 0x5c,0x4d,0x41,0x79,0xda,0x15,0x01,0xed, 0x11,0x74,0x74,0x92,0xe2,0x60,0x83,0xd9,
      0x6b,0x8f,0xbc,0x73,0xc8,0x2e,0x7b,0xdf, 0x5d,0x32,0x55,0xc2,0xa0,0x36,0xa1,0xdc },
    { 0x45,0x54,0xea,0x90,0x7f,0xc3,0x25,0x0d, 0x20,0x78,0xbd,0x62,0x77,0xd6,0xcf,0x0c,
      0xb8,0x23,0xe6,0x22,0x58,0xd0,0x87,0x37, 0x8a,0xf2,0x9c,0x46,0x6b,0x10,0x10,0x26 },
    { 0x83,0xd3,0x06,0x25,0xcb,0x0f,0x7c,0xe6, 0xd4,0x96,0x49,0xff,0x4c,0xfc,0xf9,0xce,
      0xbe,0x62,0x46,0x9b,0x57,0xe3,0x1b,0xa6, 0x2d,0x01,0xde,0x28,0x10,0xff,0x62,0x1a },
    { 0xa1,0x44,0x73,0x05,0x16,0x6b,0x4a,0x78, 0x6d,0xf5,0xdd,0xd7,0x07,0xa8,0x36,0x0a,
      0x73,0x28,0xce,0xd7,0x03,0x84,0x87,0x60, 0x7f,0xa2,0x11,0x28,0xa1,0x5d,0x18,0x64 },
    { 0xe4,0xfb,0x00,0xaf,0xd1,0x51,0x86,0xaf, 0x1a,0x44,0x50,0x20,0x05,0xd3,0xd1,0xb0,
      0xb1,0xe9,0xd1,0xa6,0x36,0xa5,0x1c,0x26, 0x34,0x94,0x22,0xe7,0xdb,0xad,0xc2,0x73 },
    { 0x46,0xb8,0xca,0xe9,0xa4,0x6a,0x32,0x54, 0xee,0x55,0x12,0x82,0xcf,0x07,0xb7,0xbb,
      0x6b,0x2e,0xf1,0x2b,0xf6,0x15,0x46,0x3c, 0x23,0x9b,0xb6,0x3b,0x98,0x4e,0x42,0xa9 },
    { 0xea,0xf4,0x5b,0x6f,0xf3,0xcc,0xce,0x76, 0x9e,0x82,0xbd,0x0b,0x00,0x7b,0x69,0xc4,
      0x06,0xa6,0x6b,0x98,0xf4,0x27,0xa2,0xbb, 0xe4,0x55,0xd1,0xff,0xcb,0x1e,0xcd,0xcc },
    { 0xe7,0x87,0xdb,0x56,0x8b,0x7d,0x70,0x4d, 0x29,0xcc,0x50,0xa2,0xbb,0x1e,0x97,0x1f,
      0x6f,0x1f,0xd7,0xfe,0x96,0x04,0xde,0xb4, 0xd4,0xa1,0xa7,0xa7,0x2c,0x63,0xff,0x42 },
    { 0xb5,0xf7,0x04,0xa7,0x5d,0x0d,0xb5,0x4a, 0x0b,0x5e,0x73,0x17,0x79,0x94,0x9b,0x32,
      0x11,0x05,0xad,0xc9,0xd5,0xc0,0x85,0x8c, 0x50,0xef,0xc9,0xbf,0x92,0x89,0x2c,0xf4 },
    { 0xdf,0x47,0xcc,0x32,0x49,0x83,0x3b,0xde, 0xfe,0xb4,0xa0,0x4a,0x25,0x74,0x89,0xfc,
      0x75,0x00,0xd8,0x27,0xb2,0xb6,0x6b,0x26, 0x89,0xbd,0xed,0x7f,0xfe,0x49,0x46,0x5e }
};

/* =========================================================================
 * 3. Freestanding Integer-Only SHA-256 & HMAC-SHA256 (FIPS 180-4 / RFC 2104)
 * ========================================================================= */

typedef struct _O1_SHA256_CTX {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    uint32_t buflen;
} O1_SHA256_CTX;

static inline uint32_t o1_rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32U - n));
}

static inline uint32_t o1_be32_load(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static inline void o1_be32_store(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFU);
    p[1] = (uint8_t)((v >> 16) & 0xFFU);
    p[2] = (uint8_t)((v >> 8)  & 0xFFU);
    p[3] = (uint8_t)(v & 0xFFU);
}

static inline void o1_sha256_transform(O1_SHA256_CTX *ctx, const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
        0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
        0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
        0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
        0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
        0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
        0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
        0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
    };
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h, i;

    for (i = 0U; i < 16U; i++) {
        w[i] = o1_be32_load(&block[i * 4U]);
    }
    for (i = 16U; i < 64U; i++) {
        uint32_t s0 = o1_rotr32(w[i - 15U], 7U) ^ o1_rotr32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3);
        uint32_t s1 = o1_rotr32(w[i - 2U], 17U) ^ o1_rotr32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    a = ctx->state[0]; b = ctx->state[1]; c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5]; g = ctx->state[6]; h = ctx->state[7];

    for (i = 0U; i < 64U; i++) {
        uint32_t S1  = o1_rotr32(e, 6U) ^ o1_rotr32(e, 11U) ^ o1_rotr32(e, 25U);
        uint32_t ch  = (e & f) ^ ((~e) & g);
        uint32_t t1  = h + S1 + ch + k[i] + w[i];
        uint32_t S0  = o1_rotr32(a, 2U) ^ o1_rotr32(a, 13U) ^ o1_rotr32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2  = S0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static inline void o1_sha256_init(O1_SHA256_CTX *ctx) {
    ctx->state[0] = 0x6a09e667U; ctx->state[1] = 0xbb67ae85U;
    ctx->state[2] = 0x3c6ef372U; ctx->state[3] = 0xa54ff53aU;
    ctx->state[4] = 0x510e527fU; ctx->state[5] = 0x9b05688cU;
    ctx->state[6] = 0x1f83d9abU; ctx->state[7] = 0x5be0cd19U;
    ctx->bitlen   = 0ULL;
    ctx->buflen   = 0U;
}

static inline void o1_sha256_update(O1_SHA256_CTX *ctx, const uint8_t *data, size_t len) {
    size_t i;
    for (i = 0U; i < len; i++) {
        ctx->buf[ctx->buflen++] = data[i];
        if (ctx->buflen == 64U) {
            o1_sha256_transform(ctx, ctx->buf);
            ctx->bitlen += 512ULL;
            ctx->buflen = 0U;
        }
    }
}

static inline void o1_sha256_final(O1_SHA256_CTX *ctx, uint8_t out[32]) {
    uint32_t i = ctx->buflen;
    uint64_t total_bits = ctx->bitlen + ((uint64_t)ctx->buflen * 8ULL);

    ctx->buf[i++] = 0x80U;
    if (i > 56U) {
        while (i < 64U) ctx->buf[i++] = 0U;
        o1_sha256_transform(ctx, ctx->buf);
        i = 0U;
    }
    while (i < 56U) ctx->buf[i++] = 0U;

    o1_be32_store(&ctx->buf[56], (uint32_t)(total_bits >> 32));
    o1_be32_store(&ctx->buf[60], (uint32_t)(total_bits & 0xFFFFFFFFULL));
    o1_sha256_transform(ctx, ctx->buf);

    for (i = 0U; i < 8U; i++) {
        o1_be32_store(&out[i * 4U], ctx->state[i]);
    }
}

static inline void o1_hmac_sha256(
    const uint8_t *key, size_t key_len,
    const uint8_t *msg, size_t msg_len,
    uint8_t out[32]
) {
    O1_SHA256_CTX ctx;
    uint8_t kblock[64];
    uint8_t pad[64];
    uint8_t inner[32];
    size_t i;

    for (i = 0U; i < 64U; i++) kblock[i] = 0U;
    if (key_len > 64U) {
        o1_sha256_init(&ctx);
        o1_sha256_update(&ctx, key, key_len);
        o1_sha256_final(&ctx, kblock);
    } else {
        for (i = 0U; i < key_len; i++) kblock[i] = key[i];
    }

    for (i = 0U; i < 64U; i++) pad[i] = (uint8_t)(kblock[i] ^ 0x36U);
    o1_sha256_init(&ctx);
    o1_sha256_update(&ctx, pad, 64U);
    o1_sha256_update(&ctx, msg, msg_len);
    o1_sha256_final(&ctx, inner);

    for (i = 0U; i < 64U; i++) pad[i] = (uint8_t)(kblock[i] ^ 0x5CU);
    o1_sha256_init(&ctx);
    o1_sha256_update(&ctx, pad, 64U);
    o1_sha256_update(&ctx, inner, 32U);
    o1_sha256_final(&ctx, out);
}

/* =========================================================================
 * 4. Xiaomi MIPPS Wire & Digest Helpers (Exact match to batterysecret)
 * ========================================================================= */

static inline uint32_t o1_bswap32(uint32_t v) {
    return ((v & 0x000000FFU) << 24) |
           ((v & 0x0000FF00U) << 8)  |
           ((v & 0x00FF0000U) >> 8)  |
           ((v & 0xFF000000U) >> 24);
}

/* Pack 16 raw bytes (big-endian hex byte stream) into 4 PD VDOs using ex_pd_protocol's rev32 rule:
 * ex_pd_protocol receives bytes[0..15] from sysfs hex2bin, loads LE u32, and rev32's each word
 * -> VDO[k] = be32_load(&bytes[4*k]). */
static inline void o1batt_mipps_bytes_to_vdos(const uint8_t bytes[16], uint32_t vdos[4]) {
    vdos[0] = o1_be32_load(&bytes[0]);
    vdos[1] = o1_be32_load(&bytes[4]);
    vdos[2] = o1_be32_load(&bytes[8]);
    vdos[3] = o1_be32_load(&bytes[12]);
}

/* Unpack 4 received PD VDOs into 16 digest bytes matching mca_pd_auth "%08lx" + batterysecret hex2bin:
 * VDO[k] -> 4 big-endian bytes at out[4*k..4*k+3]. */
static inline void o1batt_mipps_vdos_to_bytes(const uint32_t vdos[4], uint8_t out[16]) {
    o1_be32_store(&out[0],  vdos[0]);
    o1_be32_store(&out[4],  vdos[1]);
    o1_be32_store(&out[8],  vdos[2]);
    o1_be32_store(&out[12], vdos[3]);
}

/* Compute Xiaomi MIPPS 32-byte HMAC-SHA256 digest:
 *   key = g_mipps_pd_keys[key_idx % 10] (32 bytes)
 *   msg = random_vdos[0..3] in big-endian (16 bytes) || adapter_id in big-endian (4 bytes)
 * Output:
 *   out32[0..15]  = expected adapter digest (compare with Cmd 5 RX VDO1..4)
 *   out32[16..31] = reverse-auth response (send in Cmd 8 TX VDO1..4) */
static inline void o1batt_mipps_compute_digest(
    uint32_t       key_idx,
    const uint32_t random_vdos[4],
    uint32_t       adapter_id,
    uint8_t        out32[32]
) {
    uint8_t msg[20];
    uint32_t idx = key_idx % 10U;
    o1_be32_store(&msg[0],  random_vdos[0]);
    o1_be32_store(&msg[4],  random_vdos[1]);
    o1_be32_store(&msg[8],  random_vdos[2]);
    o1_be32_store(&msg[12], random_vdos[3]);
    o1_be32_store(&msg[16], adapter_id);
    o1_hmac_sha256(g_mipps_pd_keys[idx], 32U, msg, 20U, out32);
}

/* Verify Cmd 5 adapter response VDOs against expected out32[0..15] */
static inline int o1batt_mipps_verify_adapter_digest(
    const uint32_t rx_vdos[4],
    const uint8_t  expected32[32]
) {
    uint8_t rx_bytes[16];
    uint32_t i, diff = 0U;
    o1batt_mipps_vdos_to_bytes(rx_vdos, rx_bytes);
    for (i = 0U; i < 16U; i++) {
        diff |= (uint32_t)(rx_bytes[i] ^ expected32[i]);
    }
    return (diff == 0U) ? 1 : 0;
}

/* Decode PD 3.0 Source PDO (Fixed / PPS APDO) into human-readable parameters.
 * Returns supply_type: 0=Fixed, 1=Battery, 2=Variable, 3=APDO (PPS if subtype==0). */
static inline uint32_t o1batt_pd_decode_pdo(
    uint32_t  pdo,
    uint32_t *min_mv_out,
    uint32_t *max_mv_out,
    uint32_t *max_ma_out,
    uint32_t *is_pps_out
) {
    uint32_t stype = (pdo >> 30) & 0x03U;
    uint32_t min_mv = 0U, max_mv = 0U, max_ma = 0U, is_pps = 0U;

    if (stype == 0U) {
        /* Fixed Supply PDO */
        uint32_t mv = ((pdo >> 10) & 0x3FFU) * 50U;
        min_mv = mv;
        max_mv = mv;
        max_ma = (pdo & 0x3FFU) * 10U;
    } else if (stype == 3U) {
        /* Augmented PDO (PD 3.0) */
        uint32_t apdo_type = (pdo >> 28) & 0x03U;
        if (apdo_type == 0U) {
            /* SPR Programmable Power Supply (PPS):
             * Max Voltage [24:17] * 100 mV, Min Voltage [15:8] * 100 mV, Max Current [6:0] * 50 mA */
            is_pps = 1U;
            min_mv = ((pdo >> 8)  & 0xFFU) * 100U;
            max_mv = ((pdo >> 17) & 0xFFU) * 100U;
            max_ma = (pdo & 0x7FU) * 50U;
        }
    }

    if (min_mv_out) *min_mv_out = min_mv;
    if (max_mv_out) *max_mv_out = max_mv;
    if (max_ma_out) *max_ma_out = max_ma;
    if (is_pps_out) *is_pps_out = is_pps;
    return stype;
}

#ifdef __cplusplus
}
#endif

#endif /* O1BATT_MIPPS_H */
