/*
 * espnow_auth_hmac — SHA-256 and HMAC-SHA256, pure C.
 *
 * Self-contained on purpose: the host tests and the target run the very same
 * code, with no mbedTLS on the host. The rates involved are tiny (a few dozen
 * 30-byte frames a second at most), so hardware acceleration buys nothing.
 *
 * Checked against the FIPS 180-4 and RFC 4231 known-answer vectors in
 * host_test/test_espnow_auth.c.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ESPNOW_SHA256_LEN   32u
#define ESPNOW_SHA256_BLOCK 64u

typedef struct {
    uint32_t state[8];
    uint64_t total;                     /* bytes absorbed */
    uint8_t  buf[ESPNOW_SHA256_BLOCK];
    size_t   buf_len;
} espnow_sha256_t;

void espnow_sha256_init(espnow_sha256_t *c);
void espnow_sha256_update(espnow_sha256_t *c, const uint8_t *data, size_t len);
void espnow_sha256_final(espnow_sha256_t *c, uint8_t out[ESPNOW_SHA256_LEN]);

/* One-shot SHA-256. */
void espnow_sha256(const uint8_t *data, size_t len, uint8_t out[ESPNOW_SHA256_LEN]);

/*
 * HMAC-SHA256 over the concatenation of two message parts (part2 may be
 * NULL/0). Two parts because the frame tag covers the sender MAC, which is
 * not on the wire, followed by the frame bytes -- this avoids building a
 * temporary copy of both.
 */
void espnow_hmac_sha256(const uint8_t *key, size_t key_len,
                        const uint8_t *part1, size_t len1,
                        const uint8_t *part2, size_t len2,
                        uint8_t out[ESPNOW_SHA256_LEN]);

#ifdef __cplusplus
}
#endif
