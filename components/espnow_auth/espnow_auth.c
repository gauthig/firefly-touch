/*
 * espnow_auth — signed frames and replay rules. See include/espnow_auth.h.
 */
#include "espnow_auth.h"

#include <string.h>

#include "espnow_auth_hmac.h"

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool espnow_auth_parse_key(const char *str, uint8_t key[ESPNOW_AUTH_KEY_LEN], bool *is_test)
{
    if (is_test != NULL) {
        *is_test = false;
    }
    if (str == NULL || str[0] == '\0' || key == NULL) {
        return false;
    }
    const size_t n = strlen(str);
    if (is_test != NULL) {
        *is_test = strncmp(str, ESPNOW_AUTH_TEST_KEY_PREFIX,
                           sizeof(ESPNOW_AUTH_TEST_KEY_PREFIX) - 1u) == 0;
    }

    bool all_hex = (n == 2u * ESPNOW_AUTH_KEY_LEN);
    for (size_t i = 0; all_hex && i < n; i++) {
        all_hex = hex_val(str[i]) >= 0;
    }
    if (all_hex) {
        for (size_t i = 0; i < ESPNOW_AUTH_KEY_LEN; i++) {
            key[i] = (uint8_t)((hex_val(str[2 * i]) << 4) | hex_val(str[2 * i + 1]));
        }
    } else {
        espnow_sha256((const uint8_t *)str, n, key);
    }
    return true;
}

static void put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void compute_tag(const uint8_t key[ESPNOW_AUTH_KEY_LEN], const uint8_t src_mac[6],
                        const uint8_t *body, size_t body_len, uint8_t tag[ESPNOW_AUTH_TAG_LEN])
{
    uint8_t full[ESPNOW_SHA256_LEN];
    espnow_hmac_sha256(key, ESPNOW_AUTH_KEY_LEN, src_mac, 6u, body, body_len, full);
    memcpy(tag, full, ESPNOW_AUTH_TAG_LEN);
}

size_t espnow_auth_seal(const uint8_t key[ESPNOW_AUTH_KEY_LEN], const uint8_t src_mac[6],
                        uint32_t counter, uint8_t type, const uint8_t *payload,
                        size_t payload_len, uint8_t *out, size_t out_cap)
{
    if (key == NULL || src_mac == NULL || out == NULL || payload_len > ESPNOW_AUTH_MAX_PAYLOAD ||
        (payload_len > 0 && payload == NULL)) {
        return 0;
    }
    const size_t body = ESPNOW_AUTH_HDR_LEN + payload_len;
    const size_t total = body + ESPNOW_AUTH_TAG_LEN;
    if (out_cap < total) {
        return 0;
    }
    out[0] = ESPNOW_AUTH_MARKER;
    out[1] = type;
    put_u32le(&out[2], counter);
    if (payload_len > 0) {
        memcpy(&out[ESPNOW_AUTH_HDR_LEN], payload, payload_len);
    }
    compute_tag(key, src_mac, out, body, &out[body]);
    return total;
}

bool espnow_auth_open(const uint8_t key[ESPNOW_AUTH_KEY_LEN], const uint8_t src_mac[6],
                      const uint8_t *frame, size_t len, espnow_auth_msg_t *out)
{
    if (key == NULL || src_mac == NULL || frame == NULL || out == NULL ||
        len < ESPNOW_AUTH_OVERHEAD || len > ESPNOW_AUTH_MAX_FRAME ||
        frame[0] != ESPNOW_AUTH_MARKER) {
        return false;
    }
    const size_t body = len - ESPNOW_AUTH_TAG_LEN;
    uint8_t want[ESPNOW_AUTH_TAG_LEN];
    compute_tag(key, src_mac, frame, body, want);

    /* Constant-time: never stop at the first differing byte. */
    uint8_t diff = 0;
    for (size_t i = 0; i < ESPNOW_AUTH_TAG_LEN; i++) {
        diff |= (uint8_t)(want[i] ^ frame[body + i]);
    }
    if (diff != 0) {
        return false;
    }
    out->type = frame[1];
    out->counter = get_u32le(&frame[2]);
    out->payload = &frame[ESPNOW_AUTH_HDR_LEN];
    out->payload_len = body - ESPNOW_AUTH_HDR_LEN;
    return true;
}

/* ------------------------------------------------------------ replay --- */

void espnow_auth_replay_init(espnow_auth_replay_t *r)
{
    if (r != NULL) {
        memset(r, 0, sizeof(*r));
    }
}

static espnow_auth_peer_t *find_peer(espnow_auth_replay_t *r, const uint8_t mac[6])
{
    for (size_t i = 0; i < ESPNOW_AUTH_MAX_PEERS; i++) {
        if (r->peers[i].used && memcmp(r->peers[i].mac, mac, 6) == 0) {
            return &r->peers[i];
        }
    }
    return NULL;
}

/* A free slot, else the one heard from longest ago. */
static espnow_auth_peer_t *claim_slot(espnow_auth_replay_t *r, uint32_t now_ms)
{
    espnow_auth_peer_t *oldest = &r->peers[0];
    for (size_t i = 0; i < ESPNOW_AUTH_MAX_PEERS; i++) {
        espnow_auth_peer_t *p = &r->peers[i];
        if (!p->used) {
            return p;
        }
        if ((uint32_t)(now_ms - p->seen_ms) > (uint32_t)(now_ms - oldest->seen_ms)) {
            oldest = p;
        }
    }
    return oldest;
}

espnow_auth_verdict_t espnow_auth_replay_check(espnow_auth_replay_t *r, const uint8_t mac[6],
                                               uint32_t counter, bool actuating,
                                               uint32_t now_ms)
{
    espnow_auth_peer_t *p = find_peer(r, mac);

    if (actuating) {
        if (p == NULL || (uint32_t)(now_ms - p->synced_ms) > ESPNOW_AUTH_SYNC_WINDOW_MS) {
            return ESPNOW_AUTH_UNSYNCED;
        }
        if (counter <= p->last_counter) {
            return ESPNOW_AUTH_REPLAY;
        }
        p->last_counter = counter;
        p->seen_ms = now_ms;
        return ESPNOW_AUTH_ACCEPT;
    }

    if (p == NULL) {
        p = claim_slot(r, now_ms);
        memset(p, 0, sizeof(*p));
        p->used = true;
        memcpy(p->mac, mac, 6);
    } else if (counter <= p->last_counter) {
        return ESPNOW_AUTH_REPLAY;
    }
    p->last_counter = counter;
    p->synced_ms = now_ms;
    p->seen_ms = now_ms;
    return ESPNOW_AUTH_ACCEPT;
}
