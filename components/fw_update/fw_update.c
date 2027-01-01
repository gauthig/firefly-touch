#include "fw_update.h"

#include <string.h>

/* -------------------------------------------------------------- helpers -- */

static const uint8_t k_magic[4] = { 'F', 'W', 'M', '1' };
/* Domain label: a manifest tag can never stand in for a radio-frame tag. */
static const uint8_t k_label[] = "firefly-fw-manifest";

#define BODY_LEN (FW_MANIFEST_LEN - FW_MANIFEST_TAG_LEN)

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void tag(const uint8_t key[32], const uint8_t body[BODY_LEN], uint8_t out[FW_MANIFEST_TAG_LEN])
{
    uint8_t full[ESPNOW_SHA256_LEN];
    espnow_hmac_sha256(key, 32, k_label, sizeof(k_label) - 1u, body, BODY_LEN, full);
    memcpy(out, full, FW_MANIFEST_TAG_LEN);
}

/* ------------------------------------------------------------- manifest -- */

void fw_manifest_seal(const uint8_t key[32], const fw_manifest_t *m, uint8_t out[FW_MANIFEST_LEN])
{
    memset(out, 0, FW_MANIFEST_LEN);
    memcpy(out, k_magic, sizeof(k_magic));
    out[4] = m->role;
    out[5] = m->ver_major;
    out[6] = m->ver_minor;
    out[7] = m->flags;
    put32(&out[8], m->size);
    put32(&out[12], m->counter);
    memcpy(&out[16], m->sha256, ESPNOW_SHA256_LEN);
    tag(key, out, &out[BODY_LEN]);
}

bool fw_manifest_open(const uint8_t key[32], const uint8_t *buf, uint32_t len, fw_manifest_t *m)
{
    if (buf == NULL || len != FW_MANIFEST_LEN || memcmp(buf, k_magic, sizeof(k_magic)) != 0) {
        return false;
    }
    uint8_t t[FW_MANIFEST_TAG_LEN];
    tag(key, buf, t);
    uint8_t diff = 0;                       /* constant time */
    for (uint32_t i = 0; i < FW_MANIFEST_TAG_LEN; i++) {
        diff |= (uint8_t)(t[i] ^ buf[BODY_LEN + i]);
    }
    if (diff != 0) {
        return false;
    }
    m->role = buf[4];
    m->ver_major = buf[5];
    m->ver_minor = buf[6];
    m->flags = buf[7];
    m->size = get32(&buf[8]);
    m->counter = get32(&buf[12]);
    memcpy(m->sha256, &buf[16], ESPNOW_SHA256_LEN);
    return true;
}

/* ---------------------------------------------------------------- check -- */

fw_check_t fw_update_check(const fw_manifest_t *m, const fw_device_t *me)
{
    if (m->role == FW_ROLE_NONE || m->role != me->role) {
        return FW_CHECK_WRONG_ROLE;
    }
    if (m->size == 0u || m->size > me->slot_size) {
        return FW_CHECK_BAD_SIZE;
    }
    if (m->counter <= me->last_counter) {
        return FW_CHECK_REPLAY;
    }
    const uint32_t have = ((uint32_t)me->ver_major << 8) | me->ver_minor;
    const uint32_t offer = ((uint32_t)m->ver_major << 8) | m->ver_minor;
    if (offer <= have && (m->flags & FW_FLAG_ALLOW_DOWNGRADE) == 0u) {
        return FW_CHECK_DOWNGRADE;
    }
    return FW_CHECK_OK;
}

/* ------------------------------------------------------------- receiver -- */

uint32_t fw_chunk_len(uint32_t size, uint32_t offset)
{
    if (offset >= size) {
        return 0u;
    }
    const uint32_t left = size - offset;
    return left < FW_CHUNK_LEN ? left : FW_CHUNK_LEN;
}

void fw_rx_begin(fw_rx_t *rx, const fw_manifest_t *m, uint32_t now_ms)
{
    memset(rx, 0, sizeof(*rx));
    rx->active = true;
    rx->size = m->size;
    rx->last_ms = now_ms;
    memcpy(rx->want, m->sha256, ESPNOW_SHA256_LEN);
    espnow_sha256_init(&rx->sha);
}

fw_rx_result_t fw_rx_chunk(fw_rx_t *rx, uint32_t offset, const uint8_t *data, uint32_t len, uint32_t now_ms)
{
    if (!rx->active || data == NULL || offset % FW_CHUNK_LEN != 0u ||
        len == 0u || len != fw_chunk_len(rx->size, offset)) {
        return FW_RX_BAD;
    }
    rx->last_ms = now_ms;
    if (offset < rx->next) {
        return FW_RX_DUPLICATE;
    }
    if (offset > rx->next) {
        return FW_RX_AHEAD;
    }
    espnow_sha256_update(&rx->sha, data, len);
    rx->next += len;
    return FW_RX_WRITE;
}

uint32_t fw_rx_ack(const fw_rx_t *rx)
{
    return rx->next;
}

fw_rx_finish_t fw_rx_finish(fw_rx_t *rx)
{
    if (!rx->active || rx->next != rx->size) {
        return FW_RX_INCOMPLETE;
    }
    uint8_t got[ESPNOW_SHA256_LEN];
    espnow_sha256_final(&rx->sha, got);
    rx->active = false;
    return memcmp(got, rx->want, ESPNOW_SHA256_LEN) == 0 ? FW_RX_IMAGE_OK : FW_RX_IMAGE_BAD;
}

bool fw_rx_timed_out(const fw_rx_t *rx, uint32_t now_ms)
{
    return rx->active && now_ms - rx->last_ms >= FW_RX_IDLE_MS;
}

void fw_rx_abort(fw_rx_t *rx)
{
    rx->active = false;
}

/* --------------------------------------------------------------- sender -- */

void fw_tx_begin(fw_tx_t *tx, uint32_t size, uint32_t now_ms)
{
    memset(tx, 0, sizeof(*tx));
    tx->size = size;
    tx->last_ms = now_ms;
    tx->progress_ms = now_ms;
    tx->wait_ms = FW_TX_RESEND_MS;
    tx->state = size == 0u ? FW_TX_FAILED : FW_TX_SENDING;
}

bool fw_tx_poll(fw_tx_t *tx, uint32_t now_ms, uint32_t *offset, uint32_t *len)
{
    if (tx->state != FW_TX_SENDING) {
        return false;
    }
    if (tx->sent < tx->size && tx->sent < tx->acked + FW_TX_WINDOW * FW_CHUNK_LEN) {
        *offset = tx->sent;
        *len = fw_chunk_len(tx->size, tx->sent);
        tx->sent += *len;
        tx->pieces++;
        if (tx->sent > tx->high) {
            tx->high = tx->sent;
        }
        return true;
    }
    /* Signed: an ack stamped a moment after this poll's clock reading must not
     * look like 49 days of silence. */
    if ((int32_t)(now_ms - tx->progress_ms) >= (int32_t)FW_TX_GIVE_UP_MS) {
        tx->state = FW_TX_FAILED;
        return false;
    }
    if (now_ms - tx->last_ms < tx->wait_ms) {
        return false;                      /* window full: wait for an ack */
    }
    /* Back off: the next go-back, if this one brings no progress either,
     * waits twice as long. */
    tx->wait_ms = tx->wait_ms * 2u > FW_TX_RESEND_MAX_MS ? FW_TX_RESEND_MAX_MS : tx->wait_ms * 2u;
    tx->resends++;
    tx->last_ms = now_ms;
    tx->sent = tx->acked;                  /* go back to the first gap */
    *offset = tx->sent;
    *len = fw_chunk_len(tx->size, tx->sent);
    tx->sent += *len;
    tx->pieces++;
    return true;
}

void fw_tx_unsend(fw_tx_t *tx, uint32_t offset)
{
    const uint32_t len = fw_chunk_len(tx->size, offset);
    if (tx->state != FW_TX_SENDING || len == 0u || offset < tx->acked || offset + len != tx->sent) {
        return;                            /* not the chunk just handed out */
    }
    tx->sent = offset;
    tx->pieces--;
    if (tx->high == offset + len) {
        tx->high = offset;
    }
}

void fw_tx_ack(fw_tx_t *tx, uint32_t next, uint32_t now_ms)
{
    if (tx->state != FW_TX_SENDING || next <= tx->acked || next > tx->size ||
        (next != tx->size && next % FW_CHUNK_LEN != 0u)) {
        return;                            /* stale, duplicate or nonsense */
    }
    tx->acked = next;
    if (tx->sent < next) {
        tx->sent = next;
    }
    tx->last_ms = now_ms;
    tx->progress_ms = now_ms;
    tx->resends = 0u;
    tx->wait_ms = tx->wait_ms / 2u < FW_TX_RESEND_MS ? FW_TX_RESEND_MS : tx->wait_ms / 2u;
    if (tx->acked == tx->size) {
        tx->state = FW_TX_DONE;
    }
}

/* ------------------------------------------------------------ encryption -- */

static const uint8_t k_ckey_label[] = "firefly-fw-chunk-key";
static const uint8_t k_block_label[] = "firefly-fw-chunk";

void fw_crypt_key(const uint8_t net_key[32], uint8_t out[FW_CRYPT_KEY_LEN])
{
    static const uint8_t k = 'K';
    espnow_hmac_sha256(net_key, 32, k_ckey_label, sizeof(k_ckey_label) - 1u, &k, 1u, out);
}

void fw_chunk_crypt(const uint8_t ckey[FW_CRYPT_KEY_LEN], uint8_t role, uint32_t xfer,
                    uint32_t offset, uint8_t *data, uint32_t len)
{
    for (uint32_t pos = 0; pos < len; pos += ESPNOW_SHA256_LEN) {
        uint8_t msg[9];
        msg[0] = role;
        put32(&msg[1], xfer);
        put32(&msg[5], offset + pos);
        uint8_t ks[ESPNOW_SHA256_LEN];
        espnow_hmac_sha256(ckey, FW_CRYPT_KEY_LEN, k_block_label, sizeof(k_block_label) - 1u,
                           msg, sizeof(msg), ks);
        const uint32_t n = len - pos < ESPNOW_SHA256_LEN ? len - pos : ESPNOW_SHA256_LEN;
        for (uint32_t i = 0; i < n; i++) {
            data[pos + i] ^= ks[i];
        }
    }
}

static const uint8_t k_pair_label[] = "firefly-pair-code";

uint32_t fw_pair_code_crypt(const uint8_t ckey[FW_CRYPT_KEY_LEN], uint32_t nonce, uint32_t code)
{
    uint8_t msg[4];
    put32(msg, nonce);
    uint8_t ks[ESPNOW_SHA256_LEN];
    espnow_hmac_sha256(ckey, FW_CRYPT_KEY_LEN, k_pair_label, sizeof(k_pair_label) - 1u, msg,
                       sizeof(msg), ks);
    return code ^ get32(ks);
}

/* ----------------------------------------------------------------- wire -- */

uint32_t fw_wire_chunk(uint8_t role, uint32_t xfer, uint32_t offset, const uint8_t *data,
                       uint32_t len, uint8_t out[FW_CHUNK_MAX_LEN])
{
    if (len > FW_CHUNK_LEN || (len > 0u && data == NULL)) {
        return 0u;
    }
    out[0] = role;
    put32(&out[1], xfer);
    put32(&out[5], offset);
    if (len > 0u) {
        memcpy(&out[FW_CHUNK_HDR_LEN], data, len);
    }
    return FW_CHUNK_HDR_LEN + len;
}

uint32_t fw_wire_reply(const fw_reply_t *r, uint8_t out[FW_REPLY_LEN])
{
    out[0] = r->role;
    put32(&out[1], r->xfer);
    out[5] = r->code;
    put32(&out[6], r->next);
    return FW_REPLY_LEN;
}

uint32_t fw_wire_report(const fw_report_t *r, uint8_t out[FW_REPORT_LEN])
{
    out[0] = r->role;
    out[1] = r->ver_major;
    out[2] = r->ver_minor;
    out[3] = r->state;
    return FW_REPORT_LEN;
}

bool fw_wire_read_chunk(const uint8_t *p, uint32_t len, fw_chunk_t *c)
{
    if (p == NULL || len <= FW_CHUNK_HDR_LEN || len > FW_CHUNK_MAX_LEN) {
        return false;
    }
    c->role = p[0];
    c->xfer = get32(&p[1]);
    c->offset = get32(&p[5]);
    c->data = &p[FW_CHUNK_HDR_LEN];
    c->len = len - FW_CHUNK_HDR_LEN;
    return true;
}

bool fw_wire_read_reply(const uint8_t *p, uint32_t len, fw_reply_t *r)
{
    if (p == NULL || len != FW_REPLY_LEN) {
        return false;
    }
    r->role = p[0];
    r->xfer = get32(&p[1]);
    r->code = p[5];
    r->next = get32(&p[6]);
    return true;
}

bool fw_wire_read_report(const uint8_t *p, uint32_t len, fw_report_t *r)
{
    if (p == NULL || len != FW_REPORT_LEN) {
        return false;
    }
    r->role = p[0];
    r->ver_major = p[1];
    r->ver_minor = p[2];
    r->state = p[3];
    return true;
}

uint32_t fw_wire_net_cmd(const fw_net_cmd_t *c, uint8_t out[FW_NET_CMD_LEN])
{
    out[0] = c->role;
    out[1] = c->action;
    return FW_NET_CMD_LEN;
}

uint32_t fw_wire_net_state(const fw_net_state_t *s, uint8_t out[FW_NET_STATE_LEN])
{
    out[0] = s->on ? 1u : 0u;
    out[1] = s->busy ? 1u : 0u;
    out[2] = (uint8_t)(s->minutes_left & 0xFFu);
    out[3] = (uint8_t)(s->minutes_left >> 8);
    return FW_NET_STATE_LEN;
}

bool fw_wire_read_net_cmd(const uint8_t *p, uint32_t len, fw_net_cmd_t *c)
{
    if (p == NULL || len != FW_NET_CMD_LEN || (p[1] != FW_NET_ON && p[1] != FW_NET_OFF)) {
        return false;
    }
    c->role = p[0];
    c->action = p[1];
    return true;
}

bool fw_wire_read_net_state(const uint8_t *p, uint32_t len, fw_net_state_t *s)
{
    if (p == NULL || len != FW_NET_STATE_LEN || p[0] > 1u || p[1] > 1u) {
        return false;
    }
    s->on = p[0] != 0u;
    s->busy = p[1] != 0u;
    s->minutes_left = (uint16_t)(p[2] | (p[3] << 8));
    if (!s->on && s->minutes_left != 0u) {
        return false;
    }
    return true;
}

uint32_t fw_wire_pair_cmd(const fw_pair_cmd_t *c, uint8_t out[FW_PAIR_CMD_LEN])
{
    out[0] = c->role;
    out[1] = c->action;
    out[2] = (uint8_t)(c->req & 0xFFu);
    out[3] = (uint8_t)(c->req >> 8);
    return FW_PAIR_CMD_LEN;
}

uint32_t fw_wire_pair_state(const fw_pair_state_t *s, uint8_t out[FW_PAIR_STATE_LEN])
{
    out[0] = s->state;
    out[1] = s->secs_left;
    out[2] = s->count;
    out[3] = s->max;
    out[4] = (uint8_t)(s->req & 0xFFu);
    out[5] = (uint8_t)(s->req >> 8);
    put32(&out[6], s->nonce);
    put32(&out[10], s->code_enc);
    return FW_PAIR_STATE_LEN;
}

bool fw_wire_read_pair_cmd(const uint8_t *p, uint32_t len, fw_pair_cmd_t *c)
{
    if (p == NULL || len != FW_PAIR_CMD_LEN || p[1] < FW_PAIR_OPEN || p[1] > FW_PAIR_FORGET) {
        return false;
    }
    c->role = p[0];
    c->action = p[1];
    c->req = (uint16_t)(p[2] | (p[3] << 8));
    return true;
}

bool fw_wire_read_pair_state(const uint8_t *p, uint32_t len, fw_pair_state_t *s)
{
    if (p == NULL || len != FW_PAIR_STATE_LEN || p[0] > FW_PAIR_STATE_LAST || p[2] > p[3]) {
        return false;
    }
    s->state = p[0];
    s->secs_left = p[1];
    s->count = p[2];
    s->max = p[3];
    s->req = (uint16_t)(p[4] | (p[5] << 8));
    s->nonce = get32(&p[6]);
    s->code_enc = get32(&p[10]);
    return true;
}

/* --------------------------------------------------------------- window -- */

void fw_window_toggle(fw_window_t *w, uint32_t now_ms)
{
    if (fw_window_is_open(w, now_ms)) {
        memset(w, 0, sizeof(*w));
        return;
    }
    memset(w, 0, sizeof(*w));
    w->on = true;
    w->on_ms = now_ms;
}

void fw_window_open(fw_window_t *w, uint32_t now_ms, uint32_t max_ms)
{
    const bool busy = w->on && w->busy;
    memset(w, 0, sizeof(*w));
    w->on = true;
    w->busy = busy;
    w->on_ms = now_ms;
    w->max_ms = max_ms;
}

void fw_window_close(fw_window_t *w)
{
    if (w->on && w->busy) {
        w->max_ms = 1u;          /* already past: closes when the upload ends */
        return;
    }
    memset(w, 0, sizeof(*w));
}

static uint32_t window_limit(const fw_window_t *w)
{
    return w->max_ms != 0u ? w->max_ms : FW_WINDOW_MAX_MS;
}

void fw_window_upload(fw_window_t *w, bool busy, uint32_t now_ms)
{
    if (!w->on) {
        return;
    }
    w->busy = busy;
    w->uploaded = true;
    w->last_upload_ms = now_ms;
}

bool fw_window_is_open(fw_window_t *w, uint32_t now_ms)
{
    if (!w->on) {
        return false;
    }
    if (w->busy) {
        return true;
    }
    if (now_ms - w->on_ms >= window_limit(w) ||
        (w->uploaded && now_ms - w->last_upload_ms >= FW_WINDOW_IDLE_MS)) {
        memset(w, 0, sizeof(*w));
        return false;
    }
    return true;
}

uint32_t fw_window_minutes_left(fw_window_t *w, uint32_t now_ms)
{
    if (!fw_window_is_open(w, now_ms)) {
        return 0u;
    }
    const uint32_t on_for = now_ms - w->on_ms;
    const uint32_t limit = window_limit(w);
    uint32_t left = on_for < limit ? limit - on_for : 0u;
    if (w->uploaded && !w->busy) {
        const uint32_t idle_left = FW_WINDOW_IDLE_MS - (now_ms - w->last_upload_ms);
        if (idle_left < left) {
            left = idle_left;
        }
    }
    if (w->busy && left == 0u) {
        return 1u;                          /* past the hour, held open by an upload */
    }
    return (left + 59999u) / 60000u;
}
