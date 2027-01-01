#include "fw_update.h"
#include "espnow_auth.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t KEY[32] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32 };

static fw_manifest_t sample(void)
{
    fw_manifest_t m = { .role = FW_ROLE_GATEWAY, .ver_major = 2, .ver_minor = 8,
                        .flags = 0, .size = 1152976u, .counter = 1798000000u };
    for (unsigned i = 0; i < sizeof(m.sha256); i++) {
        m.sha256[i] = (uint8_t)(i * 7u + 3u);
    }
    return m;
}

/* ------------------------------------------------------------ manifest -- */

static void test_manifest(void)
{
    const fw_manifest_t m = sample();
    uint8_t buf[FW_MANIFEST_LEN];
    fw_manifest_seal(KEY, &m, buf);

    fw_manifest_t got;
    assert(fw_manifest_open(KEY, buf, sizeof(buf), &got));
    assert(memcmp(&got, &m, sizeof(m)) == 0);

    /* Every single flipped bit is refused. */
    for (unsigned i = 0; i < FW_MANIFEST_LEN * 8u; i++) {
        uint8_t bad[FW_MANIFEST_LEN];
        memcpy(bad, buf, sizeof(bad));
        bad[i / 8u] ^= (uint8_t)(1u << (i % 8u));
        assert(!fw_manifest_open(KEY, bad, sizeof(bad), &got));
    }
    uint8_t other[32];
    memcpy(other, KEY, sizeof(other));
    other[31] ^= 1u;
    assert(!fw_manifest_open(other, buf, sizeof(buf), &got));
    assert(!fw_manifest_open(KEY, buf, sizeof(buf) - 1u, &got));
    assert(!fw_manifest_open(KEY, NULL, sizeof(buf), &got));
}

/* The same manifest signed by tools/remote_flash.py (its manifest() with this
 * key and image). If this fails, the laptop tool and the devices disagree and
 * every remote update would be refused. */
static void test_manifest_matches_laptop_tool(void)
{
    static const char k_tool_hex[] =
        "46574d3101020800e8030000804d2b6b04a2a26617da9ddbb0b64cec2b6079d2"
        "cd760cf70691de063552c06ea8d153e248169e520590f19e4d8a046f7a0cbf94";
    uint8_t img[1000];
    for (unsigned i = 0; i < sizeof(img); i++) {
        img[i] = (uint8_t)(i * 31u + (i >> 8));
    }
    fw_manifest_t m = { .role = FW_ROLE_GATEWAY, .ver_major = 2, .ver_minor = 8, .flags = 0,
                        .size = sizeof(img), .counter = 1798000000u };
    espnow_sha256(img, sizeof(img), m.sha256);
    uint8_t buf[FW_MANIFEST_LEN];
    fw_manifest_seal(KEY, &m, buf);
    for (unsigned i = 0; i < FW_MANIFEST_LEN; i++) {
        unsigned v;
        sscanf(&k_tool_hex[2u * i], "%2x", &v);
        assert(buf[i] == (uint8_t)v);
    }
}

/* --------------------------------------------------------------- check -- */

static void test_check(void)
{
    fw_manifest_t m = sample();
    const fw_device_t me = { .role = FW_ROLE_GATEWAY, .ver_major = 2, .ver_minor = 7,
                             .slot_size = 0x400000u, .last_counter = 1797000000u };
    assert(fw_update_check(&m, &me) == FW_CHECK_OK);

    fw_manifest_t x = m;
    x.role = FW_ROLE_VALVES;
    assert(fw_update_check(&x, &me) == FW_CHECK_WRONG_ROLE);
    x = m; x.role = FW_ROLE_NONE;
    assert(fw_update_check(&x, &me) == FW_CHECK_WRONG_ROLE);
    x = m; x.size = 0;
    assert(fw_update_check(&x, &me) == FW_CHECK_BAD_SIZE);
    x = m; x.size = 0x400001u;
    assert(fw_update_check(&x, &me) == FW_CHECK_BAD_SIZE);
    x = m; x.counter = me.last_counter;
    assert(fw_update_check(&x, &me) == FW_CHECK_REPLAY);
    x = m; x.ver_minor = 7;                       /* same version */
    assert(fw_update_check(&x, &me) == FW_CHECK_DOWNGRADE);
    x.flags = FW_FLAG_ALLOW_DOWNGRADE;
    assert(fw_update_check(&x, &me) == FW_CHECK_OK);
    x = m; x.ver_major = 1; x.ver_minor = 99;     /* older major */
    assert(fw_update_check(&x, &me) == FW_CHECK_DOWNGRADE);
    x = m; x.ver_major = 3; x.ver_minor = 0;      /* newer major */
    assert(fw_update_check(&x, &me) == FW_CHECK_OK);
}

/* ------------------------------------------------------------ transfer -- */

#define IMG_MAX 20000u
static uint8_t s_img[IMG_MAX];
static uint8_t s_flash[IMG_MAX];

/* Scattered, repeatable loss: frame n is dropped with roughly pct % chance.
 * (A strictly periodic pattern is not a fair test: it can line up with the
 * resend burst and lose the same chunk every time, which real radio loss
 * does not.) */
typedef struct {
    unsigned pct, seed;
} loss_t;

static bool lost(const loss_t *l, unsigned n)
{
    uint32_t h = (n + l->seed) * 2654435761u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return l->pct != 0u && h % 100u < l->pct;
}

typedef struct {
    fw_tx_state_t tx_end;
    fw_rx_finish_t rx_end;
    unsigned frames;
    uint32_t ms;
} run_t;

/* One sender, one receiver, a frame takes 2 ms each way. corrupt_at: flip a
 * data byte in the first frame carrying that offset (-1 = never).
 * dup: deliver every data frame twice. */
static run_t transfer(uint32_t size, loss_t data_loss, loss_t ack_loss,
                      long corrupt_at, bool dup, bool dead_link)
{
    for (uint32_t i = 0; i < size; i++) {
        s_img[i] = (uint8_t)(i * 31u + (i >> 8));
    }
    memset(s_flash, 0, sizeof(s_flash));
    fw_manifest_t m = sample();
    m.size = size;
    espnow_sha256(s_img, size, m.sha256);
    uint8_t netkey[32] = { 9 };
    uint8_t ck[FW_CRYPT_KEY_LEN];
    fw_crypt_key(netkey, ck);

    fw_tx_t tx;
    fw_rx_t rx;
    uint32_t now = 0u - 5000u;                /* crosses the 32-bit wrap */
    fw_tx_begin(&tx, size, now);
    fw_rx_begin(&rx, &m, now);
    unsigned nd = 0, na = 0;
    bool corrupted = false;
    run_t r = { 0 };

    for (unsigned step = 0; step < 2000000u && tx.state == FW_TX_SENDING; step++) {
        uint32_t off, len;
        while (fw_tx_poll(&tx, now, &off, &len)) {
            r.frames++;
            uint8_t frame[FW_CHUNK_LEN];
            memcpy(frame, &s_img[off], len);
            fw_chunk_crypt(ck, m.role, m.counter, off, frame, len);   /* on the air: encrypted */
            if ((long)off == corrupt_at && !corrupted) {
                frame[len / 2u] ^= 0x40u;
                corrupted = true;
            }
            if (dead_link || lost(&data_loss, nd++)) {
                continue;
            }
            fw_chunk_crypt(ck, m.role, m.counter, off, frame, len);       /* the receiver decrypts */
            for (unsigned copy = 0; copy < (dup ? 2u : 1u); copy++) {
                const fw_rx_result_t res = fw_rx_chunk(&rx, off, frame, len, now + 2u);
                assert(res != FW_RX_BAD);
                if (res == FW_RX_WRITE) {
                    memcpy(&s_flash[off], frame, len);
                }
                if (!lost(&ack_loss, na++)) {
                    fw_tx_ack(&tx, fw_rx_ack(&rx), now + 4u);
                }
            }
        }
        now += 1u;
    }
    r.tx_end = tx.state;
    r.rx_end = fw_rx_finish(&rx);
    r.ms = now - (0u - 5000u);
    if (r.rx_end == FW_RX_IMAGE_OK) {
        assert(memcmp(s_flash, s_img, size) == 0);
    }
    return r;
}

static void test_transfer(void)
{
    const loss_t none = { 0, 0 };
    const uint32_t sizes[] = { 1u, FW_CHUNK_LEN - 1u, FW_CHUNK_LEN, FW_CHUNK_LEN + 1u, 19999u };
    const loss_t losses[][2] = {
        { { 0, 0 }, { 0, 0 } },                /* good link */
        { { 15, 1 }, { 0, 0 } },               /* 15 % of data frames lost */
        { { 0, 0 }, { 20, 2 } },               /* 20 % of acks lost */
        { { 30, 3 }, { 30, 4 } },              /* a bad link both ways */
    };
    for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        for (unsigned l = 0; l < sizeof(losses) / sizeof(losses[0]); l++) {
            const run_t r = transfer(sizes[s], losses[l][0], losses[l][1], -1, false, false);
            assert(r.tx_end == FW_TX_DONE);
            assert(r.rx_end == FW_RX_IMAGE_OK);
        }
    }
    /* Duplicated frames change nothing. */
    run_t r = transfer(19999u, none, none, -1, true, false);
    assert(r.tx_end == FW_TX_DONE && r.rx_end == FW_RX_IMAGE_OK);

    /* A byte changed in flight: every byte arrives, the hash refuses it. */
    r = transfer(19999u, none, none, (long)(5u * FW_CHUNK_LEN), false, false);
    assert(r.tx_end == FW_TX_DONE && r.rx_end == FW_RX_IMAGE_BAD);

    /* A dead link gives up, and the receiver never calls it complete. */
    r = transfer(19999u, none, none, -1, false, true);
    assert(r.tx_end == FW_TX_FAILED && r.rx_end == FW_RX_INCOMPLETE);
    assert(r.ms < 10000u);
}

static void test_rx_rules(void)
{
    fw_manifest_t m = sample();
    m.size = 3u * FW_CHUNK_LEN + 10u;
    uint8_t d[FW_CHUNK_LEN] = { 0 };
    fw_rx_t rx;
    fw_rx_begin(&rx, &m, 100u);
    assert(fw_rx_chunk(&rx, FW_CHUNK_LEN, d, FW_CHUNK_LEN, 100u) == FW_RX_AHEAD);
    assert(fw_rx_ack(&rx) == 0u);
    assert(fw_rx_chunk(&rx, 0, d, FW_CHUNK_LEN - 1u, 100u) == FW_RX_BAD);   /* short */
    assert(fw_rx_chunk(&rx, 5u, d, FW_CHUNK_LEN, 100u) == FW_RX_BAD);       /* misaligned */
    assert(fw_rx_chunk(&rx, 4u * FW_CHUNK_LEN, d, 10u, 100u) == FW_RX_BAD);  /* past the end */
    assert(fw_rx_chunk(&rx, 0, NULL, FW_CHUNK_LEN, 100u) == FW_RX_BAD);
    assert(fw_rx_chunk(&rx, 0, d, FW_CHUNK_LEN, 100u) == FW_RX_WRITE);
    assert(fw_rx_chunk(&rx, 0, d, FW_CHUNK_LEN, 100u) == FW_RX_DUPLICATE);
    assert(fw_rx_ack(&rx) == FW_CHUNK_LEN);
    assert(fw_rx_finish(&rx) == FW_RX_INCOMPLETE);
    /* The last chunk must be exactly the short remainder. */
    fw_rx_chunk(&rx, FW_CHUNK_LEN, d, FW_CHUNK_LEN, 100u);
    fw_rx_chunk(&rx, 2u * FW_CHUNK_LEN, d, FW_CHUNK_LEN, 100u);
    assert(fw_rx_chunk(&rx, 3u * FW_CHUNK_LEN, d, FW_CHUNK_LEN, 100u) == FW_RX_BAD);

    /* Timeout, wrap-safe, and nothing accepted after an abort. */
    assert(!fw_rx_timed_out(&rx, 100u + FW_RX_IDLE_MS - 1u));
    assert(fw_rx_timed_out(&rx, 100u + FW_RX_IDLE_MS));
    fw_rx_begin(&rx, &m, 0u - 1000u);
    assert(!fw_rx_timed_out(&rx, 5000u));
    assert(fw_rx_timed_out(&rx, FW_RX_IDLE_MS));
    fw_rx_abort(&rx);
    assert(!fw_rx_timed_out(&rx, FW_RX_IDLE_MS));
    assert(fw_rx_chunk(&rx, 0, d, FW_CHUNK_LEN, 0) == FW_RX_BAD);
}

static void test_tx_rules(void)
{
    fw_tx_t tx;
    fw_tx_begin(&tx, 0, 0);
    assert(tx.state == FW_TX_FAILED);
    fw_tx_begin(&tx, 10u * FW_CHUNK_LEN, 0);
    uint32_t off, len;
    for (unsigned i = 0; i < FW_TX_WINDOW; i++) {
        assert(fw_tx_poll(&tx, 0, &off, &len) && off == i * FW_CHUNK_LEN);
    }
    assert(!fw_tx_poll(&tx, 1, &off, &len));          /* window full */
    fw_tx_ack(&tx, 7u, 2);                             /* misaligned: ignored */
    fw_tx_ack(&tx, 11u * FW_CHUNK_LEN, 2);             /* past the end: ignored */
    assert(tx.acked == 0u);
    fw_tx_ack(&tx, FW_CHUNK_LEN, 2);
    assert(fw_tx_poll(&tx, 2, &off, &len) && off == FW_TX_WINDOW * FW_CHUNK_LEN);
    fw_tx_ack(&tx, 0u, 3);                             /* stale: ignored */
    assert(tx.acked == FW_CHUNK_LEN);
    /* No ack for a while: back to the first gap. */
    assert(!fw_tx_poll(&tx, 2u + FW_TX_RESEND_MS - 1u, &off, &len));
    assert(fw_tx_poll(&tx, 2u + FW_TX_RESEND_MS, &off, &len) && off == FW_CHUNK_LEN);
}

/* A refused send is handed out again at once; anything but the chunk just
 * handed out is ignored. high marks the furthest chunk that went out. */
static void test_tx_unsend(void)
{
    fw_tx_t tx;
    uint32_t off, len;
    fw_tx_begin(&tx, 2u * FW_CHUNK_LEN + 10u, 0);
    assert(fw_tx_poll(&tx, 0, &off, &len) && off == 0u);
    assert(fw_tx_poll(&tx, 0, &off, &len) && off == FW_CHUNK_LEN);
    assert(tx.pieces == 2u && tx.high == 2u * FW_CHUNK_LEN);
    fw_tx_unsend(&tx, 0u);                              /* not the last one: ignored */
    assert(tx.sent == 2u * FW_CHUNK_LEN);
    fw_tx_unsend(&tx, FW_CHUNK_LEN);
    assert(tx.sent == FW_CHUNK_LEN && tx.pieces == 1u && tx.high == FW_CHUNK_LEN);
    assert(fw_tx_poll(&tx, 0, &off, &len) && off == FW_CHUNK_LEN);   /* again, no wait */
    assert(fw_tx_poll(&tx, 0, &off, &len) && off == 2u * FW_CHUNK_LEN && len == 10u);
    assert(tx.high == tx.size);
    fw_tx_unsend(&tx, 2u * FW_CHUNK_LEN);               /* the short last piece */
    assert(tx.high == 2u * FW_CHUNK_LEN);
    assert(fw_tx_poll(&tx, 0, &off, &len) && off == 2u * FW_CHUNK_LEN);
    fw_tx_ack(&tx, FW_CHUNK_LEN, 1);
    fw_tx_unsend(&tx, 0u);                              /* below acked: ignored */
    assert(tx.sent == tx.size);

    /* Every piece went out, no answer came back (the device's last answers
     * lost): the sender fails, but high says the device may have it all. */
    fw_tx_begin(&tx, 3u * FW_CHUNK_LEN, 0);
    while (fw_tx_poll(&tx, 0, &off, &len)) {
    }
    for (uint32_t t = 0; tx.state == FW_TX_SENDING; t += 10u) {
        while (fw_tx_poll(&tx, t, &off, &len)) {
        }
    }
    assert(tx.state == FW_TX_FAILED && tx.high == tx.size);
}

/* Piece encryption: the same call both ways, a keystream that depends on the
 * key, role, transfer and offset, and on nothing else (how an image is cut
 * into pieces does not change the bytes on the air). */
static void test_crypt(void)
{
    uint8_t key[32], key2[32], ck[FW_CRYPT_KEY_LEN], ck2[FW_CRYPT_KEY_LEN];
    for (unsigned i = 0; i < 32u; i++) {
        key[i] = (uint8_t)(i * 7u + 1u);
        key2[i] = key[i];
    }
    key2[31] ^= 1u;
    fw_crypt_key(key, ck);
    fw_crypt_key(key2, ck2);
    assert(memcmp(ck, ck2, sizeof(ck)) != 0);
    assert(memcmp(ck, key, sizeof(ck)) != 0);

    uint8_t plain[FW_CHUNK_LEN] = { 0 };
    uint8_t a[FW_CHUNK_LEN], b[FW_CHUNK_LEN];
    for (unsigned i = 0; i < FW_CHUNK_LEN; i++) {
        plain[i] = (uint8_t)i;
    }
    memcpy(a, plain, sizeof(a));
    fw_chunk_crypt(ck, 4u, 1000u, 5u * FW_CHUNK_LEN, a, FW_CHUNK_LEN);
    unsigned same = 0;
    for (unsigned i = 0; i < FW_CHUNK_LEN; i++) {
        same += a[i] == plain[i];
    }
    assert(same < 8u);                                  /* scrambled */
    memcpy(b, a, sizeof(b));
    fw_chunk_crypt(ck, 4u, 1000u, 5u * FW_CHUNK_LEN, b, FW_CHUNK_LEN);
    assert(memcmp(b, plain, sizeof(b)) == 0);           /* and back */

    /* Two halves at their own offsets = the whole piece. */
    memcpy(b, plain, sizeof(b));
    fw_chunk_crypt(ck, 4u, 1000u, 5u * FW_CHUNK_LEN, b, 96u);
    fw_chunk_crypt(ck, 4u, 1000u, 5u * FW_CHUNK_LEN + 96u, &b[96], 96u);
    assert(memcmp(a, b, sizeof(a)) == 0);

    /* A short last piece. */
    memcpy(b, plain, 10u);
    fw_chunk_crypt(ck, 4u, 1000u, 5u * FW_CHUNK_LEN, b, 10u);
    assert(memcmp(a, b, 10u) == 0);

    /* Each input changes the keystream. */
    const struct { uint8_t role; uint32_t xfer, off; const uint8_t *k; } v[] = {
        { 1u, 1000u, 5u * FW_CHUNK_LEN, ck },
        { 4u, 1001u, 5u * FW_CHUNK_LEN, ck },
        { 4u, 1000u, 6u * FW_CHUNK_LEN, ck },
        { 4u, 1000u, 5u * FW_CHUNK_LEN, ck2 },
    };
    for (unsigned i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        memcpy(b, plain, sizeof(b));
        fw_chunk_crypt(v[i].k, v[i].role, v[i].xfer, v[i].off, b, FW_CHUNK_LEN);
        assert(memcmp(a, b, sizeof(a)) != 0);
    }
}

/* Back-off: each go-back in a row waits twice as long, up to the ceiling;
 * progress halves the wait; no progress for FW_TX_GIVE_UP_MS fails. */
static void test_tx_backoff(void)
{
    fw_tx_t tx;
    uint32_t off, len, t = 0u - 1000u;                 /* crosses the 32-bit wrap */
    fw_tx_begin(&tx, 100u * FW_CHUNK_LEN, t);
    while (fw_tx_poll(&tx, t, &off, &len)) {
    }
    uint32_t wait = FW_TX_RESEND_MS;
    for (unsigned i = 0; i < 6u; i++) {
        assert(!fw_tx_poll(&tx, t + wait - 1u, &off, &len));
        t += wait;
        assert(fw_tx_poll(&tx, t, &off, &len) && off == 0u);   /* go back */
        while (fw_tx_poll(&tx, t, &off, &len)) {
        }
        wait = wait * 2u > FW_TX_RESEND_MAX_MS ? FW_TX_RESEND_MAX_MS : wait * 2u;
    }
    assert(tx.wait_ms == FW_TX_RESEND_MAX_MS);
    fw_tx_ack(&tx, FW_CHUNK_LEN, t);                  /* progress: wait halves */
    assert(tx.wait_ms == FW_TX_RESEND_MAX_MS / 2u && tx.resends == 0u);
    for (unsigned i = 0; i < 8u; i++) {
        fw_tx_ack(&tx, (2u + i) * FW_CHUNK_LEN, t);
    }
    assert(tx.wait_ms == FW_TX_RESEND_MS);             /* never below the floor */

    /* Silence: fails once FW_TX_GIVE_UP_MS passes without progress. */
    const uint32_t p = t;
    for (; t - p < FW_TX_GIVE_UP_MS - 10u; t += 10u) {
        while (fw_tx_poll(&tx, t, &off, &len)) {
        }
    }
    assert(tx.state == FW_TX_SENDING);
    t = p + FW_TX_GIVE_UP_MS;
    assert(!fw_tx_poll(&tx, t, &off, &len) && tx.state == FW_TX_FAILED);
}

/* -------------------------------------------------------------- window -- */

static void test_window(void)
{
    const uint32_t MIN = 60000u;
    fw_window_t w = { 0 };
    assert(!fw_window_is_open(&w, 0));
    assert(fw_window_minutes_left(&w, 0) == 0u);
    fw_window_upload(&w, true, 0);                     /* ignored while off */
    assert(!fw_window_is_open(&w, 0));

    /* On, no upload: open for the full hour. */
    const uint32_t t0 = 0u - 10u * MIN;                /* crosses the wrap */
    fw_window_toggle(&w, t0);
    assert(fw_window_is_open(&w, t0 + 59u * MIN));
    assert(fw_window_minutes_left(&w, t0) == 60u);
    assert(fw_window_minutes_left(&w, t0 + 30u * MIN + 1u) == 30u);
    assert(!fw_window_is_open(&w, t0 + 60u * MIN));

    /* An upload ending at 10 min closes it 15 min later. */
    fw_window_toggle(&w, t0);
    fw_window_upload(&w, true, t0 + 5u * MIN);
    fw_window_upload(&w, false, t0 + 10u * MIN);
    assert(fw_window_minutes_left(&w, t0 + 10u * MIN) == 15u);
    assert(fw_window_is_open(&w, t0 + 25u * MIN - 1u));
    assert(!fw_window_is_open(&w, t0 + 25u * MIN));

    /* An upload running past the hour is not cut off, then it closes. */
    fw_window_toggle(&w, t0);
    fw_window_upload(&w, true, t0 + 58u * MIN);
    assert(fw_window_is_open(&w, t0 + 70u * MIN));
    assert(fw_window_minutes_left(&w, t0 + 70u * MIN) == 1u);
    fw_window_upload(&w, false, t0 + 71u * MIN);
    assert(!fw_window_is_open(&w, t0 + 71u * MIN));

    /* Power-up window: 30 min, then off; the idle rule still applies. */
    fw_window_open(&w, t0, 30u * MIN);
    assert(fw_window_minutes_left(&w, t0) == 30u);
    assert(fw_window_is_open(&w, t0 + 30u * MIN - 1u));
    assert(!fw_window_is_open(&w, t0 + 30u * MIN));
    fw_window_open(&w, t0, 30u * MIN);
    fw_window_upload(&w, false, t0 + 1u * MIN);
    assert(fw_window_minutes_left(&w, t0 + 1u * MIN) == 15u);
    assert(!fw_window_is_open(&w, t0 + 16u * MIN));

    /* USB "net on" while on restarts the clock; 0 means the hour. */
    fw_window_open(&w, t0, 30u * MIN);
    fw_window_open(&w, t0 + 20u * MIN, 0u);
    assert(fw_window_is_open(&w, t0 + 79u * MIN));
    assert(!fw_window_is_open(&w, t0 + 80u * MIN));

    /* Close: at once when idle; after the upload when one is running. */
    fw_window_open(&w, t0, 0u);
    fw_window_close(&w);
    assert(!fw_window_is_open(&w, t0));
    fw_window_open(&w, t0, 0u);
    fw_window_upload(&w, true, t0 + 1u * MIN);
    fw_window_close(&w);
    assert(fw_window_is_open(&w, t0 + 2u * MIN));
    fw_window_upload(&w, false, t0 + 3u * MIN);
    assert(!fw_window_is_open(&w, t0 + 3u * MIN));
    fw_window_close(&w);                               /* closing a closed one is harmless */
    assert(!fw_window_is_open(&w, t0));

    /* A second hold turns it off at once. */
    fw_window_toggle(&w, t0);
    fw_window_toggle(&w, t0 + MIN);
    assert(!fw_window_is_open(&w, t0 + MIN));
    /* ...and a hold after it has expired turns it on again, not off. */
    fw_window_toggle(&w, t0);
    fw_window_toggle(&w, t0 + 61u * MIN);
    assert(fw_window_is_open(&w, t0 + 61u * MIN));
}

/* ---------------------------------------------------------------- wire -- */

static void test_wire(void)
{
    uint8_t data[FW_CHUNK_LEN];
    for (unsigned i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)(255u - i);
    }
    uint8_t buf[FW_CHUNK_MAX_LEN];
    const uint32_t n = fw_wire_chunk(FW_ROLE_VALVES, 0x01020304u, 0x00AABB00u, data, FW_CHUNK_LEN, buf);
    assert(n == FW_CHUNK_MAX_LEN && n + 14u <= 250u);     /* + signed-frame overhead */
    assert(n <= ESPNOW_AUTH_MAX_PAYLOAD);
    assert(buf[1] == 0x04 && buf[4] == 0x01);             /* little-endian */
    fw_chunk_t c;
    assert(fw_wire_read_chunk(buf, n, &c));
    assert(c.role == FW_ROLE_VALVES && c.xfer == 0x01020304u && c.offset == 0x00AABB00u);
    assert(c.len == FW_CHUNK_LEN && memcmp(c.data, data, FW_CHUNK_LEN) == 0);
    assert(!fw_wire_read_chunk(buf, FW_CHUNK_HDR_LEN, &c));       /* no data */
    assert(!fw_wire_read_chunk(buf, n + 1u, &c));
    assert(fw_wire_chunk(1, 0, 0, data, FW_CHUNK_LEN + 1u, buf) == 0u);

    const fw_reply_t r = { FW_ROLE_GATEWAY, 77u, FW_REPLY_RECEIVING, 3840u };
    uint8_t rb[FW_REPLY_LEN];
    assert(fw_wire_reply(&r, rb) == FW_REPLY_LEN);
    fw_reply_t r2;
    assert(fw_wire_read_reply(rb, FW_REPLY_LEN, &r2));
    assert(r2.role == r.role && r2.xfer == r.xfer && r2.code == r.code && r2.next == r.next);
    assert(!fw_wire_read_reply(rb, FW_REPLY_LEN - 1u, &r2));

    const fw_report_t p = { FW_ROLE_HUB, 2, 1, FW_REPORT_CONFIRMED };
    uint8_t pb[FW_REPORT_LEN];
    assert(fw_wire_report(&p, pb) == FW_REPORT_LEN);
    fw_report_t p2;
    assert(fw_wire_read_report(pb, FW_REPORT_LEN, &p2) && memcmp(&p, &p2, sizeof(p)) == 0);
    assert(!fw_wire_read_report(pb, FW_REPORT_LEN + 1u, &p2));

    /* Update-network command and state (#140 step 5). */
    const fw_net_cmd_t nc = { FW_ROLE_MAIN_CABINET, FW_NET_ON };
    uint8_t nb[FW_NET_CMD_LEN];
    assert(fw_wire_net_cmd(&nc, nb) == FW_NET_CMD_LEN && nb[0] == 5 && nb[1] == 1);
    fw_net_cmd_t nc2;
    assert(fw_wire_read_net_cmd(nb, FW_NET_CMD_LEN, &nc2) && nc2.role == 5 && nc2.action == FW_NET_ON);
    assert(!fw_wire_read_net_cmd(nb, FW_NET_CMD_LEN + 1u, &nc2));
    nb[1] = 0;
    assert(!fw_wire_read_net_cmd(nb, FW_NET_CMD_LEN, &nc2));   /* not on or off */
    nb[1] = 3;
    assert(!fw_wire_read_net_cmd(nb, FW_NET_CMD_LEN, &nc2));

    const fw_net_state_t ns = { true, false, 300 };
    uint8_t sb[FW_NET_STATE_LEN];
    assert(fw_wire_net_state(&ns, sb) == FW_NET_STATE_LEN);
    assert(sb[0] == 1 && sb[1] == 0 && sb[2] == 0x2C && sb[3] == 0x01);   /* 300 LE */
    fw_net_state_t ns2;
    assert(fw_wire_read_net_state(sb, FW_NET_STATE_LEN, &ns2) && ns2.on && !ns2.busy &&
           ns2.minutes_left == 300);
    assert(!fw_wire_read_net_state(sb, FW_NET_STATE_LEN - 1u, &ns2));
    sb[0] = 0;
    assert(!fw_wire_read_net_state(sb, FW_NET_STATE_LEN, &ns2));   /* off with minutes left */
    sb[2] = 0; sb[3] = 0;
    assert(fw_wire_read_net_state(sb, FW_NET_STATE_LEN, &ns2) && !ns2.on && ns2.minutes_left == 0);
    sb[1] = 2;
    assert(!fw_wire_read_net_state(sb, FW_NET_STATE_LEN, &ns2));

    /* Refusal codes are the check reasons, unchanged. */
    assert(FW_CHECK_WRONG_ROLE == 1 && FW_CHECK_REPLAY == 4 && FW_REPLY_BUSY == 5);
}

/* Pairing frames and the encrypted code (#154). */
static void test_pair(void)
{
    uint8_t b[FW_PAIR_STATE_LEN];
    const fw_pair_cmd_t c = { 0x83, FW_PAIR_FORGET, 0xBEEF };
    assert(fw_wire_pair_cmd(&c, b) == FW_PAIR_CMD_LEN);
    fw_pair_cmd_t c2;
    assert(fw_wire_read_pair_cmd(b, FW_PAIR_CMD_LEN, &c2) && c2.role == 0x83 &&
           c2.action == FW_PAIR_FORGET && c2.req == 0xBEEF);
    assert(!fw_wire_read_pair_cmd(b, FW_PAIR_CMD_LEN + 1u, &c2));
    b[1] = 0;
    assert(!fw_wire_read_pair_cmd(b, FW_PAIR_CMD_LEN, &c2));
    b[1] = 4;
    assert(!fw_wire_read_pair_cmd(b, FW_PAIR_CMD_LEN, &c2));

    uint8_t net[32], ckey[FW_CRYPT_KEY_LEN];
    for (int i = 0; i < 32; i++) {
        net[i] = (uint8_t)(i * 7 + 1);
    }
    fw_crypt_key(net, ckey);
    const uint32_t enc = fw_pair_code_crypt(ckey, 12345u, 482915u);
    assert(enc != 482915u);
    assert(fw_pair_code_crypt(ckey, 12345u, enc) == 482915u);        /* same call decrypts */
    assert(fw_pair_code_crypt(ckey, 12346u, 482915u) != enc);        /* nonce changes it */
    uint8_t net2[32];
    memcpy(net2, net, 32);
    net2[0] ^= 1u;
    uint8_t ckey2[FW_CRYPT_KEY_LEN];
    fw_crypt_key(net2, ckey2);
    assert(fw_pair_code_crypt(ckey2, 12345u, enc) != 482915u);      /* wrong key, wrong code */

    const fw_pair_state_t s = { FW_PAIR_CODE, 107, 2, 6, 0xBEEF, 12345u, enc };
    assert(fw_wire_pair_state(&s, b) == FW_PAIR_STATE_LEN);
    fw_pair_state_t s2;
    assert(fw_wire_read_pair_state(b, FW_PAIR_STATE_LEN, &s2) && s2.state == FW_PAIR_CODE &&
           s2.secs_left == 107 && s2.count == 2 && s2.max == 6 && s2.req == 0xBEEF &&
           s2.nonce == 12345u && s2.code_enc == enc);
    assert(!fw_wire_read_pair_state(b, FW_PAIR_STATE_LEN - 1u, &s2));
    b[0] = FW_PAIR_STATE_LAST + 1u;
    assert(!fw_wire_read_pair_state(b, FW_PAIR_STATE_LEN, &s2));
    b[0] = FW_PAIR_IDLE;
    b[2] = 7;                                                         /* more bonds than slots */
    assert(!fw_wire_read_pair_state(b, FW_PAIR_STATE_LEN, &s2));
}

int main(void)
{
    test_wire();
    test_pair();
    test_manifest();
    test_manifest_matches_laptop_tool();
    test_check();
    test_rx_rules();
    test_tx_rules();
    test_tx_backoff();
    test_tx_unsend();
    test_crypt();
    test_transfer();
    test_window();
    puts("fw_update: ALL PASS");
    return 0;
}
