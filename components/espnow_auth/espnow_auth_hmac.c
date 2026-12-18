/*
 * SHA-256 (FIPS 180-4) and HMAC-SHA256 (RFC 2104). Written for this project,
 * MIT licensed like the rest of it. See espnow_auth_hmac.h.
 */
#include "espnow_auth_hmac.h"

#include <string.h>

static const uint32_t k_round[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t rotr(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void compress(uint32_t state[8], const uint8_t block[ESPNOW_SHA256_BLOCK])
{
    uint32_t w[64];
    for (unsigned i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[4 * i] << 24) | ((uint32_t)block[4 * i + 1] << 16) |
               ((uint32_t)block[4 * i + 2] << 8) | (uint32_t)block[4 * i + 3];
    }
    for (unsigned i = 16; i < 64; i++) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned i = 0; i < 64; i++) {
        const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = h + s1 + ch + k_round[i] + w[i];
        const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void espnow_sha256_init(espnow_sha256_t *c)
{
    static const uint32_t iv[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    memcpy(c->state, iv, sizeof(iv));
    c->total = 0;
    c->buf_len = 0;
}

void espnow_sha256_update(espnow_sha256_t *c, const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0) {
        return;
    }
    c->total += len;
    while (len > 0) {
        size_t take = ESPNOW_SHA256_BLOCK - c->buf_len;
        if (take > len) {
            take = len;
        }
        memcpy(c->buf + c->buf_len, data, take);
        c->buf_len += take;
        data += take;
        len -= take;
        if (c->buf_len == ESPNOW_SHA256_BLOCK) {
            compress(c->state, c->buf);
            c->buf_len = 0;
        }
    }
}

void espnow_sha256_final(espnow_sha256_t *c, uint8_t out[ESPNOW_SHA256_LEN])
{
    const uint64_t bits = c->total * 8u;
    c->buf[c->buf_len++] = 0x80u;
    if (c->buf_len > ESPNOW_SHA256_BLOCK - 8u) {
        memset(c->buf + c->buf_len, 0, ESPNOW_SHA256_BLOCK - c->buf_len);
        compress(c->state, c->buf);
        c->buf_len = 0;
    }
    memset(c->buf + c->buf_len, 0, ESPNOW_SHA256_BLOCK - 8u - c->buf_len);
    for (unsigned i = 0; i < 8; i++) {
        c->buf[ESPNOW_SHA256_BLOCK - 1u - i] = (uint8_t)(bits >> (8u * i));
    }
    compress(c->state, c->buf);
    for (unsigned i = 0; i < 8; i++) {
        out[4 * i]     = (uint8_t)(c->state[i] >> 24);
        out[4 * i + 1] = (uint8_t)(c->state[i] >> 16);
        out[4 * i + 2] = (uint8_t)(c->state[i] >> 8);
        out[4 * i + 3] = (uint8_t)c->state[i];
    }
}

void espnow_sha256(const uint8_t *data, size_t len, uint8_t out[ESPNOW_SHA256_LEN])
{
    espnow_sha256_t c;
    espnow_sha256_init(&c);
    espnow_sha256_update(&c, data, len);
    espnow_sha256_final(&c, out);
}

void espnow_hmac_sha256(const uint8_t *key, size_t key_len,
                        const uint8_t *part1, size_t len1,
                        const uint8_t *part2, size_t len2,
                        uint8_t out[ESPNOW_SHA256_LEN])
{
    uint8_t k[ESPNOW_SHA256_BLOCK] = { 0 };
    if (key_len > ESPNOW_SHA256_BLOCK) {
        espnow_sha256(key, key_len, k);   /* long keys are hashed first */
    } else if (key_len > 0) {
        memcpy(k, key, key_len);
    }

    uint8_t pad[ESPNOW_SHA256_BLOCK];
    uint8_t inner[ESPNOW_SHA256_LEN];
    espnow_sha256_t c;

    for (unsigned i = 0; i < ESPNOW_SHA256_BLOCK; i++) {
        pad[i] = k[i] ^ 0x36u;
    }
    espnow_sha256_init(&c);
    espnow_sha256_update(&c, pad, sizeof(pad));
    espnow_sha256_update(&c, part1, len1);
    espnow_sha256_update(&c, part2, len2);
    espnow_sha256_final(&c, inner);

    for (unsigned i = 0; i < ESPNOW_SHA256_BLOCK; i++) {
        pad[i] = k[i] ^ 0x5cu;
    }
    espnow_sha256_init(&c);
    espnow_sha256_update(&c, pad, sizeof(pad));
    espnow_sha256_update(&c, inner, sizeof(inner));
    espnow_sha256_final(&c, out);
}
