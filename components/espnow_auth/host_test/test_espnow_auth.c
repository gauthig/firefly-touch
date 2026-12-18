/*
 * Host tests for espnow_auth. Any host compiler:
 *
 *   cd components/espnow_auth/host_test
 *   gcc -Wall -Wextra -Werror -I../include ../espnow_auth_hmac.c ../espnow_auth.c \
 *       test_espnow_auth.c -o test_espnow_auth && ./test_espnow_auth
 */
#include <stdio.h>
#include <string.h>

#include "espnow_auth.h"
#include "espnow_auth_hmac.h"

static int s_fail;
static int s_run;

#define CHECK(cond)                                                          \
    do {                                                                     \
        s_run++;                                                             \
        if (!(cond)) {                                                       \
            s_fail++;                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                    \
    } while (0)

static void hex_to_bytes(const char *hex, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static bool digest_is(const uint8_t *d, const char *hex)
{
    uint8_t want[32];
    hex_to_bytes(hex, want, 32);
    return memcmp(d, want, 32) == 0;
}

/* ------------------------------------------------- FIPS 180-4 vectors --- */

static void test_sha256(void)
{
    uint8_t d[32];

    espnow_sha256((const uint8_t *)"", 0, d);
    CHECK(digest_is(d, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

    espnow_sha256((const uint8_t *)"abc", 3, d);
    CHECK(digest_is(d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));

    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    espnow_sha256((const uint8_t *)two, strlen(two), d);
    CHECK(digest_is(d, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));

    /* One million 'a', fed in uneven chunks to exercise the buffering. */
    espnow_sha256_t c;
    espnow_sha256_init(&c);
    uint8_t chunk[997];
    memset(chunk, 'a', sizeof(chunk));
    size_t left = 1000000;
    while (left > 0) {
        const size_t n = left < sizeof(chunk) ? left : sizeof(chunk);
        espnow_sha256_update(&c, chunk, n);
        left -= n;
    }
    espnow_sha256_final(&c, d);
    CHECK(digest_is(d, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

/* ---------------------------------------------------- RFC 4231 vectors --- */

static void test_hmac(void)
{
    uint8_t d[32];

    /* Case 1 */
    uint8_t k1[20];
    memset(k1, 0x0b, sizeof(k1));
    espnow_hmac_sha256(k1, sizeof(k1), (const uint8_t *)"Hi There", 8, NULL, 0, d);
    CHECK(digest_is(d, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));

    /* Case 2, message split across both parts */
    espnow_hmac_sha256((const uint8_t *)"Jefe", 4, (const uint8_t *)"what do ya want ", 16,
                       (const uint8_t *)"for nothing?", 12, d);
    CHECK(digest_is(d, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));

    /* Case 6: a 131-byte key, longer than the block, hashed first */
    uint8_t k6[131];
    memset(k6, 0xaa, sizeof(k6));
    const char *m6 = "Test Using Larger Than Block-Size Key - Hash Key First";
    espnow_hmac_sha256(k6, sizeof(k6), (const uint8_t *)m6, strlen(m6), NULL, 0, d);
    CHECK(digest_is(d, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));
}

/* ---------------------------------------------------------- key parse --- */

static void test_parse_key(void)
{
    uint8_t key[32];
    bool test = false;

    CHECK(!espnow_auth_parse_key(NULL, key, &test));
    CHECK(!espnow_auth_parse_key("", key, &test));

    const char *hex = "000102030405060708090a0b0c0d0e0f101112131415161718191A1B1C1D1E1F";
    CHECK(espnow_auth_parse_key(hex, key, &test));
    CHECK(!test);
    for (unsigned i = 0; i < 32; i++) {
        CHECK(key[i] == i);
    }

    /* Not 64 hex -> hashed; the test default is flagged. */
    CHECK(espnow_auth_parse_key("TEST-ONLY-firefly-touch-public-key", key, &test));
    CHECK(test);
    uint8_t h[32];
    espnow_sha256((const uint8_t *)"TEST-ONLY-firefly-touch-public-key", 34, h);
    CHECK(memcmp(key, h, 32) == 0);

    /* 64 chars with a non-hex character is a passphrase, not a raw key. */
    const char *not_hex = "g00102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
    CHECK(strlen(not_hex) == 64);
    CHECK(espnow_auth_parse_key(not_hex, key, &test));
    CHECK(!test);
    espnow_sha256((const uint8_t *)not_hex, 64, h);
    CHECK(memcmp(key, h, 32) == 0);
}

/* ------------------------------------------------------- seal / open --- */

static const uint8_t k_mac_a[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const uint8_t k_mac_b[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x56 };

static void test_seal_open(void)
{
    uint8_t key[32], other[32];
    espnow_auth_parse_key("TEST-ONLY-a", key, NULL);
    espnow_auth_parse_key("TEST-ONLY-b", other, NULL);

    const uint8_t payload[16] = { 25, 2, 200, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    uint8_t f[ESPNOW_AUTH_MAX_FRAME];
    const size_t n = espnow_auth_seal(key, k_mac_a, 0x01020304u, 1, payload, sizeof(payload),
                                      f, sizeof(f));
    CHECK(n == ESPNOW_AUTH_OVERHEAD + sizeof(payload));
    CHECK(f[0] == ESPNOW_AUTH_MARKER);
    CHECK(f[1] == 1);
    CHECK(f[2] == 0x04 && f[3] == 0x03 && f[4] == 0x02 && f[5] == 0x01);

    espnow_auth_msg_t m;
    CHECK(espnow_auth_open(key, k_mac_a, f, n, &m));
    CHECK(m.type == 1);
    CHECK(m.counter == 0x01020304u);
    CHECK(m.payload_len == sizeof(payload));
    CHECK(memcmp(m.payload, payload, sizeof(payload)) == 0);

    /* Every single-bit flip anywhere in the frame must be caught. */
    int caught = 0;
    for (size_t byte = 0; byte < n; byte++) {
        for (unsigned bit = 0; bit < 8; bit++) {
            f[byte] ^= (uint8_t)(1u << bit);
            if (!espnow_auth_open(key, k_mac_a, f, n, &m)) {
                caught++;
            }
            f[byte] ^= (uint8_t)(1u << bit);
        }
    }
    CHECK(caught == (int)(n * 8));

    CHECK(!espnow_auth_open(other, k_mac_a, f, n, &m));      /* wrong key */
    CHECK(!espnow_auth_open(key, k_mac_b, f, n, &m));        /* re-attributed sender */
    CHECK(!espnow_auth_open(key, k_mac_a, f, n - 1, &m));    /* truncated */
    CHECK(!espnow_auth_open(key, k_mac_a, f, 3, &m));        /* runt */

    /* A frame with a valid layout but a forged tag. */
    uint8_t forged[ESPNOW_AUTH_MAX_FRAME];
    memcpy(forged, f, n);
    memset(&forged[n - ESPNOW_AUTH_TAG_LEN], 0, ESPNOW_AUTH_TAG_LEN);
    CHECK(!espnow_auth_open(key, k_mac_a, forged, n, &m));

    /* Empty payload (HELLO) round-trips. */
    const size_t hn = espnow_auth_seal(key, k_mac_a, 7, ESPNOW_AUTH_TYPE_HELLO, NULL, 0,
                                       f, sizeof(f));
    CHECK(hn == ESPNOW_AUTH_OVERHEAD);
    CHECK(espnow_auth_open(key, k_mac_a, f, hn, &m));
    CHECK(m.type == ESPNOW_AUTH_TYPE_HELLO && m.payload_len == 0 && m.counter == 7);

    /* Oversized payload and short buffer are refused. */
    uint8_t big[ESPNOW_AUTH_MAX_PAYLOAD + 1] = { 0 };
    CHECK(espnow_auth_seal(key, k_mac_a, 1, 1, big, sizeof(big), f, sizeof(f)) == 0);
    CHECK(espnow_auth_seal(key, k_mac_a, 1, 1, payload, sizeof(payload), f, 10) == 0);
}

/* ------------------------------------------------------------ replay --- */

static void test_replay(void)
{
    espnow_auth_replay_t r;
    espnow_auth_replay_init(&r);

    /* An actuating frame from a sender never heard from: refused, and it does
     * not sync the sender. */
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 100, true, 1000) == ESPNOW_AUTH_UNSYNCED);
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 101, true, 1001) == ESPNOW_AUTH_UNSYNCED);

    /* HELLO syncs it. */
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 200, false, 2000) == ESPNOW_AUTH_ACCEPT);
    /* A command recorded before that HELLO is now too old. */
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 150, true, 2100) == ESPNOW_AUTH_REPLAY);
    /* A fresh command is accepted; an exact copy of it is not. */
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 201, true, 2200) == ESPNOW_AUTH_ACCEPT);
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 201, true, 2300) == ESPNOW_AUTH_REPLAY);
    /* Read-only copies are dropped too. */
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 201, false, 2400) == ESPNOW_AUTH_REPLAY);

    /* Senders are independent. */
    CHECK(espnow_auth_replay_check(&r, k_mac_b, 5, false, 2500) == ESPNOW_AUTH_ACCEPT);
    CHECK(espnow_auth_replay_check(&r, k_mac_b, 6, true, 2600) == ESPNOW_AUTH_ACCEPT);

    /* Sync goes stale after the window with no read-only frame... */
    const uint32_t later = 2000 + ESPNOW_AUTH_SYNC_WINDOW_MS + 1;
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 300, true, later) == ESPNOW_AUTH_UNSYNCED);
    /* ...and a HELLO brings it back. */
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 301, false, later + 1) == ESPNOW_AUTH_ACCEPT);
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 302, true, later + 2) == ESPNOW_AUTH_ACCEPT);

    /* Clock wrap is harmless. */
    espnow_auth_replay_init(&r);
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 1, false, 0xFFFFFF00u) == ESPNOW_AUTH_ACCEPT);
    CHECK(espnow_auth_replay_check(&r, k_mac_a, 2, true, 0x00000100u) == ESPNOW_AUTH_ACCEPT);

    /* A full table evicts the sender heard from longest ago. */
    espnow_auth_replay_init(&r);
    uint8_t mac[6] = { 0x02, 0, 0, 0, 0, 0 };
    for (unsigned i = 0; i < ESPNOW_AUTH_MAX_PEERS; i++) {
        mac[5] = (uint8_t)i;
        CHECK(espnow_auth_replay_check(&r, mac, 10, false, 1000 + i) == ESPNOW_AUTH_ACCEPT);
    }
    mac[5] = 0xEE;
    CHECK(espnow_auth_replay_check(&r, mac, 10, false, 5000) == ESPNOW_AUTH_ACCEPT);
    mac[5] = 0;    /* the oldest: evicted, so it is unknown again */
    CHECK(espnow_auth_replay_check(&r, mac, 11, true, 5001) == ESPNOW_AUTH_UNSYNCED);
    mac[5] = 1;    /* the next oldest survived */
    CHECK(espnow_auth_replay_check(&r, mac, 11, true, 5002) == ESPNOW_AUTH_ACCEPT);
}

int main(void)
{
    test_sha256();
    test_hmac();
    test_parse_key();
    test_seal_open();
    test_replay();
    printf("%d/%d checks passed\n", s_run - s_fail, s_run);
    return s_fail == 0 ? 0 : 1;
}
