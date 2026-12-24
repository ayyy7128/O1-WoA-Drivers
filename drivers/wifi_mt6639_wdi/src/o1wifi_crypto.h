/*
 * o1wifi_crypto.h — Self-contained FIPS-180-4 SHA-1, HMAC-SHA1, PBKDF2-HMAC-SHA1,
 * IEEE 802.11i PRF-384, AES-128 ECB Decrypt, RFC 3394 Key Unwrap, RSN IE & GTK KDE.
 */
#ifndef O1WIFI_CRYPTO_H
#define O1WIFI_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

typedef struct _O1_RSN_CAPS {
    uint8_t group_cipher;
    uint8_t has_ccmp;
    uint8_t has_psk;
    uint8_t has_psk_256;
    uint8_t has_sae;
} O1_RSN_CAPS;

static void o1_sec_zero(void *ptr, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    for (size_t i = 0; i < len; ++i) p[i] = 0;
}

static int o1_ct_eq(const uint8_t *a, const uint8_t *b, size_t len)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

/* ---------- FIPS 180-4 SHA-1 ---------- */

typedef struct _O1_SHA1_CTX {
    uint32_t h[5];
    uint64_t total_bits;
    uint8_t buf[64];
    size_t buf_len;
} O1_SHA1_CTX;

static inline uint32_t sha1_rol32(uint32_t v, unsigned n)
{
    return (v << n) | (v >> (32u - n));
}

static void o1_sha1_transform(uint32_t h[5], const uint8_t blk[64])
{
    uint32_t w[80];
    for (unsigned i = 0; i < 16u; ++i) {
        w[i] = ((uint32_t)blk[i * 4u] << 24) | ((uint32_t)blk[i * 4u + 1u] << 16) |
               ((uint32_t)blk[i * 4u + 2u] << 8) | (uint32_t)blk[i * 4u + 3u];
    }
    for (unsigned i = 16u; i < 80u; ++i) {
        w[i] = sha1_rol32(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1u);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (unsigned i = 0; i < 80u; ++i) {
        uint32_t f, k;
        if (i < 20u) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
        else if (i < 40u) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
        else if (i < 60u) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
        uint32_t tmp = sha1_rol32(a, 5u) + f + e + k + w[i];
        e = d; d = c; c = sha1_rol32(b, 30u); b = a; a = tmp;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

static void o1_sha1_init(O1_SHA1_CTX *ctx)
{
    ctx->h[0] = 0x67452301u;
    ctx->h[1] = 0xEFCDAB89u;
    ctx->h[2] = 0x98BADCFEu;
    ctx->h[3] = 0x10325476u;
    ctx->h[4] = 0xC3D2E1F0u;
    ctx->total_bits = 0;
    ctx->buf_len = 0;
}

static void o1_sha1_update(O1_SHA1_CTX *ctx, const uint8_t *data, size_t len)
{
    ctx->total_bits += (uint64_t)len * 8ULL;
    size_t off = 0;
    if (ctx->buf_len > 0) {
        while (off < len && ctx->buf_len < 64u) ctx->buf[ctx->buf_len++] = data[off++];
        if (ctx->buf_len == 64u) {
            o1_sha1_transform(ctx->h, ctx->buf);
            ctx->buf_len = 0;
        }
    }
    while (off + 64u <= len) {
        o1_sha1_transform(ctx->h, data + off);
        off += 64u;
    }
    while (off < len) ctx->buf[ctx->buf_len++] = data[off++];
}

static void o1_sha1_final(O1_SHA1_CTX *ctx, uint8_t out[20])
{
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        while (ctx->buf_len < 64u) ctx->buf[ctx->buf_len++] = 0;
        o1_sha1_transform(ctx->h, ctx->buf);
        ctx->buf_len = 0;
    }
    while (ctx->buf_len < 56u) ctx->buf[ctx->buf_len++] = 0;
    for (int i = 7; i >= 0; --i)
        ctx->buf[ctx->buf_len++] = (uint8_t)((ctx->total_bits >> (i * 8)) & 0xFFu);
    o1_sha1_transform(ctx->h, ctx->buf);
    for (unsigned i = 0; i < 5u; ++i) {
        out[i * 4u + 0u] = (uint8_t)(ctx->h[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(ctx->h[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(ctx->h[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)(ctx->h[i]);
    }
    o1_sec_zero(ctx, sizeof(*ctx));
}

static void o1_hmac_sha1(const uint8_t *key, size_t key_len,
                         const uint8_t *data, size_t data_len,
                         uint8_t out[20])
{
    uint8_t kblk[64], ipad[64], opad[64], inner[20];
    o1_sec_zero(kblk, sizeof(kblk));
    if (key_len > 64u) {
        O1_SHA1_CTX kc;
        o1_sha1_init(&kc);
        o1_sha1_update(&kc, key, key_len);
        o1_sha1_final(&kc, kblk);
    } else {
        for (size_t i = 0; i < key_len; ++i) kblk[i] = key[i];
    }
    for (unsigned i = 0; i < 64u; ++i) {
        ipad[i] = (uint8_t)(kblk[i] ^ 0x36u);
        opad[i] = (uint8_t)(kblk[i] ^ 0x5Cu);
    }
    O1_SHA1_CTX c;
    o1_sha1_init(&c);
    o1_sha1_update(&c, ipad, 64u);
    o1_sha1_update(&c, data, data_len);
    o1_sha1_final(&c, inner);

    o1_sha1_init(&c);
    o1_sha1_update(&c, opad, 64u);
    o1_sha1_update(&c, inner, 20u);
    o1_sha1_final(&c, out);
    o1_sec_zero(kblk, sizeof(kblk));
    o1_sec_zero(ipad, sizeof(ipad));
    o1_sec_zero(opad, sizeof(opad));
    o1_sec_zero(inner, sizeof(inner));
}

/* ---------- AES-128 ECB Decrypt (FIPS 197) ---------- */

static const uint8_t g_aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t g_aes_inv_sbox[256] = {
    0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
    0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
    0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
    0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
    0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
    0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
    0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
    0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
    0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
    0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
    0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
    0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
    0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
    0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
    0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
    0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d
};

static uint8_t aes_xtime(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80u) ? 0x1Bu : 0u)); }
static uint8_t aes_mul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    for (unsigned i = 0; i < 8u; ++i) {
        if (b & 1u) r ^= a;
        a = aes_xtime(a);
        b >>= 1;
    }
    return r;
}

static void o1_aes128_ecb_decrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    static const uint8_t rcon[10] = { 0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36 };
    uint8_t rk[176];
    for (unsigned i = 0; i < 16u; ++i) rk[i] = key[i];
    for (unsigned r = 0; r < 10u; ++r) {
        uint8_t *prev = rk + r * 16u;
        uint8_t *cur = prev + 16u;
        cur[0] = (uint8_t)(prev[0] ^ g_aes_sbox[prev[13]] ^ rcon[r]);
        cur[1] = (uint8_t)(prev[1] ^ g_aes_sbox[prev[14]]);
        cur[2] = (uint8_t)(prev[2] ^ g_aes_sbox[prev[15]]);
        cur[3] = (uint8_t)(prev[3] ^ g_aes_sbox[prev[12]]);
        for (unsigned j = 4u; j < 16u; ++j) cur[j] = (uint8_t)(prev[j] ^ cur[j - 4u]);
    }

    uint8_t s[16];
    for (unsigned i = 0; i < 16u; ++i) s[i] = (uint8_t)(in[i] ^ rk[160u + i]);

    for (int r = 9; r >= 0; --r) {
        /* InvShiftRows */
        uint8_t t;
        t = s[13]; s[13] = s[9];  s[9]  = s[5];  s[5]  = s[1];  s[1]  = t;
        t = s[2];  s[2]  = s[10]; s[10] = t;
        t = s[6];  s[6]  = s[14]; s[14] = t;
        t = s[3];  s[3]  = s[7];  s[7]  = s[11]; s[11] = s[15]; s[15] = t;
        /* InvSubBytes + AddRoundKey */
        const uint8_t *k = rk + (unsigned)r * 16u;
        for (unsigned i = 0; i < 16u; ++i) s[i] = (uint8_t)(g_aes_inv_sbox[s[i]] ^ k[i]);
        if (r > 0) {
            /* InvMixColumns */
            for (unsigned c = 0; c < 4u; ++c) {
                uint8_t a0 = s[c*4u+0u], a1 = s[c*4u+1u], a2 = s[c*4u+2u], a3 = s[c*4u+3u];
                s[c*4u+0u] = (uint8_t)(aes_mul(a0,14)^aes_mul(a1,11)^aes_mul(a2,13)^aes_mul(a3,9));
                s[c*4u+1u] = (uint8_t)(aes_mul(a0,9) ^aes_mul(a1,14)^aes_mul(a2,11)^aes_mul(a3,13));
                s[c*4u+2u] = (uint8_t)(aes_mul(a0,13)^aes_mul(a1,9) ^aes_mul(a2,14)^aes_mul(a3,11));
                s[c*4u+3u] = (uint8_t)(aes_mul(a0,11)^aes_mul(a1,13)^aes_mul(a2,9) ^aes_mul(a3,14));
            }
        }
    }
    for (unsigned i = 0; i < 16u; ++i) out[i] = s[i];
    o1_sec_zero(rk, sizeof(rk));
    o1_sec_zero(s, sizeof(s));
}

/* ---------- WPA2-PSK Functions ---------- */

static int o1_wpa2_pbkdf2(const uint8_t *psk, size_t psk_len,
                          const uint8_t *ssid, size_t ssid_len,
                          uint8_t pmk_out[32])
{
    if (!psk || !ssid || !pmk_out || psk_len < 8u || psk_len > 63u || ssid_len == 0 || ssid_len > 32u)
        return -1;
    uint8_t salt[36], u[20], t[20];
    for (size_t i = 0; i < ssid_len; ++i) salt[i] = ssid[i];
    for (uint32_t blk = 1u; blk <= 2u; ++blk) {
        salt[ssid_len + 0u] = 0; salt[ssid_len + 1u] = 0;
        salt[ssid_len + 2u] = 0; salt[ssid_len + 3u] = (uint8_t)blk;
        o1_hmac_sha1(psk, psk_len, salt, ssid_len + 4u, u);
        for (unsigned k = 0; k < 20u; ++k) t[k] = u[k];
        for (uint32_t it = 1u; it < 4096u; ++it) {
            o1_hmac_sha1(psk, psk_len, u, 20u, u);
            for (unsigned k = 0; k < 20u; ++k) t[k] ^= u[k];
        }
        if (blk == 1u) { for (unsigned k = 0; k < 20u; ++k) pmk_out[k] = t[k]; }
        else           { for (unsigned k = 0; k < 12u; ++k) pmk_out[20u + k] = t[k]; }
    }
    o1_sec_zero(salt, sizeof(salt)); o1_sec_zero(u, sizeof(u)); o1_sec_zero(t, sizeof(t));
    return 0;
}

static int o1_memcmp_c(const uint8_t *a, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i]) return (int)a[i] - (int)b[i];
    }
    return 0;
}

static int o1_wpa2_prf384(const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6],
                          const uint8_t anonce[32], const uint8_t snonce[32], uint8_t ptk_out[48])
{
    static const char label[23] = "Pairwise key expansion";
    uint8_t msg[100], dig[20];
    for (unsigned i = 0; i < 23u; ++i) msg[i] = (uint8_t)label[i];
    const uint8_t *m0 = (o1_memcmp_c(aa, spa, 6u) < 0) ? aa : spa;
    const uint8_t *m1 = (m0 == aa) ? spa : aa;
    for (unsigned i = 0; i < 6u; ++i) { msg[23u + i] = m0[i]; msg[29u + i] = m1[i]; }
    const uint8_t *n0 = (o1_memcmp_c(anonce, snonce, 32u) < 0) ? anonce : snonce;
    const uint8_t *n1 = (n0 == anonce) ? snonce : anonce;
    for (unsigned i = 0; i < 32u; ++i) { msg[35u + i] = n0[i]; msg[67u + i] = n1[i]; }
    for (uint8_t ctr = 0; ctr < 3u; ++ctr) {
        msg[99] = ctr;
        o1_hmac_sha1(pmk, 32u, msg, sizeof(msg), dig);
        size_t off = (size_t)ctr * 20u;
        size_t cp = (off + 20u <= 48u) ? 20u : (48u - off);
        for (size_t i = 0; i < cp; ++i) ptk_out[off + i] = dig[i];
    }
    o1_sec_zero(msg, sizeof(msg)); o1_sec_zero(dig, sizeof(dig));
    return 0;
}

static int o1_wpa2_eapol_mic(const uint8_t kck[16], uint8_t ver,
                             const uint8_t *frame, size_t len, uint8_t mic_out[16])
{
    if (!kck || !frame || !mic_out || ver != 2u || len < 99u || len > 512u) return -1;
    uint8_t copy[512], dig[20];
    for (size_t i = 0; i < len; ++i) copy[i] = frame[i];
    for (unsigned i = 0; i < 16u; ++i) copy[81u + i] = 0;
    o1_hmac_sha1(kck, 16u, copy, len, dig);
    for (unsigned i = 0; i < 16u; ++i) mic_out[i] = dig[i];
    o1_sec_zero(copy, len); o1_sec_zero(dig, sizeof(dig));
    return 0;
}

static int o1_wpa2_aes_unwrap(const uint8_t kek[16], const uint8_t *cipher, size_t clen,
                              uint8_t *plain_out, size_t pcap, size_t *plen_out)
{
    if (!kek || !cipher || !plain_out || clen < 24u || (clen & 7u) != 0) return -1;
    size_t n = (clen / 8u) - 1u;
    size_t olen = n * 8u;
    if (olen > pcap || n > 64u) return -2;
    uint8_t a[8], b[16], blk[16];
    for (unsigned i = 0; i < 8u; ++i) a[i] = cipher[i];
    for (size_t i = 0; i < olen; ++i) plain_out[i] = cipher[8u + i];
    for (int j = 5; j >= 0; --j) {
        for (size_t i = n; i >= 1u; --i) {
            uint64_t t = (uint64_t)n * (uint64_t)j + (uint64_t)i;
            for (unsigned k = 0; k < 8u; ++k) blk[k] = a[k];
            for (int k = 0; k < 8; ++k) blk[7 - k] ^= (uint8_t)((t >> (k * 8)) & 0xFFu);
            for (unsigned k = 0; k < 8u; ++k) blk[8u + k] = plain_out[(i - 1u) * 8u + k];
            o1_aes128_ecb_decrypt(kek, blk, b);
            for (unsigned k = 0; k < 8u; ++k) { a[k] = b[k]; plain_out[(i - 1u) * 8u + k] = b[8u + k]; }
        }
    }
    static const uint8_t iv[8] = { 0xA6,0xA6,0xA6,0xA6,0xA6,0xA6,0xA6,0xA6 };
    int ok = o1_ct_eq(a, iv, 8u);
    o1_sec_zero(a, sizeof(a)); o1_sec_zero(b, sizeof(b)); o1_sec_zero(blk, sizeof(blk));
    if (!ok) { o1_sec_zero(plain_out, olen); return -4; }
    if (plen_out) *plen_out = olen;
    return 0;
}

static int o1_wpa2_parse_rsn_ie(const uint8_t *body, size_t len, O1_RSN_CAPS *out)
{
    static const uint8_t oui[3] = { 0x00, 0x0F, 0xAC };
    if (!body || !out || len < 8u) return 0;
    o1_sec_zero(out, sizeof(*out));
    uint16_t ver = (uint16_t)(body[0] | ((uint16_t)body[1] << 8));
    if (ver != 1u) return 0;
    if (o1_memcmp_c(body + 2u, oui, 3u) == 0) out->group_cipher = body[5];
    size_t p = 6u;
    if (p + 2u > len) return 1;
    uint16_t pw_cnt = (uint16_t)(body[p] | ((uint16_t)body[p + 1u] << 8)); p += 2u;
    if (p + (size_t)pw_cnt * 4u > len) return 0;
    for (uint16_t i = 0; i < pw_cnt; ++i) {
        if (o1_memcmp_c(body + p, oui, 3u) == 0 && body[p + 3u] == 4u) out->has_ccmp = 1;
        p += 4u;
    }
    if (p + 2u > len) return 1;
    uint16_t akm_cnt = (uint16_t)(body[p] | ((uint16_t)body[p + 1u] << 8)); p += 2u;
    if (p + (size_t)akm_cnt * 4u > len) return 0;
    for (uint16_t i = 0; i < akm_cnt; ++i) {
        if (o1_memcmp_c(body + p, oui, 3u) == 0) {
            if (body[p + 3u] == 2u) out->has_psk = 1;
            else if (body[p + 3u] == 6u) out->has_psk_256 = 1;
            else if (body[p + 3u] == 8u) out->has_sae = 1;
        }
        p += 4u;
    }
    return 1;
}

static size_t o1_wpa2_build_rsn_ie(uint8_t out[22], uint8_t grp)
{
    uint8_t g = (grp == 2u || grp == 4u) ? grp : 4u;
    const uint8_t tmpl[22] = {
        0x30, 20, 0x01, 0x00, 0x00, 0x0F, 0xAC, g,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04,
        0x01, 0x00, 0x00, 0x0F, 0xAC, 0x02, 0x00, 0x00
    };
    for (unsigned i = 0; i < 22u; ++i) out[i] = tmpl[i];
    return 22u;
}

static int o1_wpa2_parse_gtk_kde(const uint8_t *data, size_t len, uint8_t gtk[16], uint8_t *kid)
{
    static const uint8_t oui[3] = { 0x00, 0x0F, 0xAC };
    size_t p = 0;
    while (p + 2u <= len) {
        uint8_t tag = data[p], el = data[p + 1u];
        if (tag == 0xDDu && el == 0) break;
        if (p + 2u + el > len) break;
        if (tag == 0xDDu && el >= 22u && o1_memcmp_c(data + p + 2u, oui, 3u) == 0 && data[p + 5u] == 1u) {
            if (kid) *kid = (uint8_t)(data[p + 6u] & 3u);
            for (unsigned i = 0; i < 16u; ++i) gtk[i] = data[p + 8u + i];
            return 1;
        }
        p += 2u + el;
    }
    return 0;
}

#endif /* O1WIFI_CRYPTO_H */
