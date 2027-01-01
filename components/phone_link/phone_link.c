/*
 * phone_link -- see phone_link.h. Pure C.
 */
#include "phone_link.h"

#include <string.h>

#include "espnow_auth_hmac.h"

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

/* ------------------------------------------------------------- session -- */

static const uint8_t k_answer_label[] = "firefly-phone-answer";

void pl_answer(const uint8_t secret[PL_SECRET_LEN], const uint8_t challenge[PL_CHALLENGE_LEN],
               uint8_t out[PL_ANSWER_LEN])
{
    espnow_hmac_sha256(secret, PL_SECRET_LEN, k_answer_label, sizeof(k_answer_label) - 1u,
                       challenge, PL_CHALLENGE_LEN, out);
}

void pl_session_begin(pl_session_t *s, const pl_bond_t *bond, bool fresh, uint32_t paired_ms)
{
    memset(s, 0, sizeof(*s));
    if (bond != NULL) {
        s->bond = *bond;
    }
    s->fresh = fresh;
    s->paired_ms = paired_ms;
}

static bool still_fresh(const pl_session_t *s, uint32_t now_ms)
{
    return s->fresh && now_ms - s->paired_ms < PL_SECRET_WINDOW_MS;
}

static pl_step_t drop(uint8_t *result, uint8_t why)
{
    *result = why;
    return PL_STEP_RESULT_THEN_DROP;
}

static pl_step_t on_hello(pl_session_t *s, const uint8_t *m, uint32_t now_ms, uint8_t *result)
{
    const uint8_t version = m[1];
    const uint8_t role = m[2];
    /* A HELLO on a link already in use starts the handshake over: the
     * operating system keeps a bonded link open when the app closes, so the
     * next app start arrives on the same connection. Signed-in is cleared, so
     * it must answer a fresh challenge. (#154, seen on Windows.) */
    s->helloed = false;
    s->authed = false;
    s->challenge_live = false;
    if (version < PL_PROTOCOL_VERSION) {
        return drop(result, PL_RES_OLD_PROTOCOL);
    }
    if (role != PL_ROLE_PHONE && role != PL_ROLE_LAPTOP) {
        return drop(result, PL_RES_REFUSED);
    }
    s->helloed = true;

    if (s->bond.role == PL_ROLE_NONE) {
        /* The first HELLO after pairing says what this device is, once. */
        if (!still_fresh(s, now_ms)) {
            return drop(result, PL_RES_PAIR_AGAIN);
        }
        s->bond.role = role;
        if (role == PL_ROLE_LAPTOP) {
            s->authed = true;
            *result = PL_RES_LAPTOP_OK;
        } else {
            *result = PL_RES_NEED_SECRET;
        }
        return PL_STEP_SAVE_AND_RESULT;
    }
    if (s->bond.role != role) {
        return drop(result, PL_RES_REFUSED);   /* a phone's bond cannot act as a laptop */
    }
    if (role == PL_ROLE_LAPTOP) {
        s->authed = true;
        *result = PL_RES_LAPTOP_OK;
        return PL_STEP_RESULT;
    }
    if (s->bond.has_secret) {
        return PL_STEP_CHALLENGE;
    }
    if (still_fresh(s, now_ms)) {
        *result = PL_RES_NEED_SECRET;
        return PL_STEP_RESULT;
    }
    return drop(result, PL_RES_PAIR_AGAIN);
}

static pl_step_t on_set_secret(pl_session_t *s, const uint8_t *m, uint32_t now_ms,
                               uint8_t *result)
{
    if (!s->helloed || s->bond.role != PL_ROLE_PHONE || s->bond.has_secret ||
        !still_fresh(s, now_ms)) {
        return drop(result, PL_RES_REFUSED);
    }
    uint8_t any = 0;
    for (unsigned i = 0; i < PL_SECRET_LEN; i++) {
        any |= m[1 + i];
    }
    if (any == 0u) {
        return drop(result, PL_RES_REFUSED);   /* all zeros: not a random secret */
    }
    memcpy(s->bond.secret, &m[1], PL_SECRET_LEN);
    s->bond.has_secret = true;
    return PL_STEP_SAVE_AND_CHALLENGE;
}

static pl_step_t on_answer(pl_session_t *s, const uint8_t *m, uint8_t *result)
{
    if (!s->challenge_live || !s->bond.has_secret) {
        return drop(result, PL_RES_REFUSED);
    }
    s->challenge_live = false;                 /* one answer per challenge */
    uint8_t want[PL_ANSWER_LEN];
    pl_answer(s->bond.secret, s->challenge, want);
    uint8_t diff = 0;
    for (unsigned i = 0; i < PL_ANSWER_LEN; i++) {
        diff |= (uint8_t)(want[i] ^ m[1 + i]);
    }
    if (diff != 0u) {
        return drop(result, PL_RES_WRONG);
    }
    s->authed = true;
    *result = PL_RES_OK;
    return PL_STEP_RESULT;
}

pl_step_t pl_session_write(pl_session_t *s, const uint8_t *msg, size_t len, uint32_t now_ms,
                           uint8_t *result)
{
    *result = PL_RES_REFUSED;
    if (msg == NULL || len == 0u) {
        return drop(result, PL_RES_REFUSED);
    }
    switch (msg[0]) {
    case PL_SES_HELLO:
        return len == 3u ? on_hello(s, msg, now_ms, result) : drop(result, PL_RES_REFUSED);
    case PL_SES_SET_SECRET:
        return len == 1u + PL_SECRET_LEN ? on_set_secret(s, msg, now_ms, result)
                                         : drop(result, PL_RES_REFUSED);
    case PL_SES_ANSWER:
        return len == 1u + PL_ANSWER_LEN ? on_answer(s, msg, result) : drop(result, PL_RES_REFUSED);
    default:
        return drop(result, PL_RES_REFUSED);
    }
}

size_t pl_session_challenge(pl_session_t *s, const uint8_t random[PL_CHALLENGE_LEN],
                            uint8_t out[1u + PL_CHALLENGE_LEN])
{
    memcpy(s->challenge, random, PL_CHALLENGE_LEN);
    s->challenge_live = true;
    out[0] = PL_SES_CHALLENGE;
    memcpy(&out[1], random, PL_CHALLENGE_LEN);
    return 1u + PL_CHALLENGE_LEN;
}

bool pl_session_may_command(const pl_session_t *s)
{
    return s->authed && s->bond.role == PL_ROLE_PHONE;
}

size_t pl_encode_result(uint8_t result, uint8_t out[2])
{
    out[0] = PL_SES_RESULT;
    out[1] = result;
    return 2u;
}

/* ------------------------------------------------------------- catalog -- */

/* Same lights and order as main/ui/coach_lights.c (the host test checks). */
static const pl_light_t k_catalog[] = {
    { { 24, 0 }, true, "Entry" },
    { { 25, 0 }, true, "Center spots" },
    { { 26, 27 }, true, "Ceiling diamonds" },
    { { 30, 0 }, true, "Side ceiling, seats" },
    { { 31, 0 }, true, "Side ceiling, sofa" },
    { { 32, 0 }, true, "Theater seating" },
    { { 33, 0 }, true, "Dinette" },
    { { 34, 0 }, true, "Sink / counter" },
    { { 35, 0 }, true, "Midship" },
    { { 22, 0 }, true, "Stool room" },
    { { 17, 0 }, true, "Bedroom ceiling" },
    { { 18, 0 }, true, "Bed reading" },
    { { 19, 0 }, true, "Bedroom accent" },
    { { 20, 0 }, true, "Vanity" },
    { { 21, 0 }, true, "Step" },
    { { 13, 14 }, true, "Rear bath ceiling" },
    { { 16, 0 }, true, "Bath accent" },
    { { 38, 0 }, false, "Awning, driver" },
    { { 39, 0 }, false, "Awning, passenger" },
    { { 42, 0 }, false, "Porch" },
    { { 37, 0 }, false, "Under slide" },
    { { 43, 0 }, false, "Cargo bays" },
    { { 44, 45 }, false, "Hitch / patio" },
    { { 46, 0 }, false, "Motion" },
};
#define N_CATALOG (sizeof(k_catalog) / sizeof(k_catalog[0]))

uint8_t pl_catalog_count(void)
{
    return (uint8_t)N_CATALOG;
}

const pl_light_t *pl_catalog_get(uint8_t index)
{
    return index < N_CATALOG ? &k_catalog[index] : NULL;
}

size_t pl_encode_catalog(uint8_t index, uint8_t out[PL_MAX_MSG])
{
    const pl_light_t *l = pl_catalog_get(index);
    if (l == NULL) {
        return 0u;
    }
    size_t n = strlen(l->name);
    if (n > PL_NAME_MAX) {
        n = PL_NAME_MAX;
    }
    out[0] = PL_MSG_CATALOG;
    out[1] = index;
    out[2] = (uint8_t)N_CATALOG;
    out[3] = l->inst[0];
    out[4] = l->inst[1];
    out[5] = l->inside ? 1u : 0u;
    out[6] = (uint8_t)n;
    memcpy(&out[7], l->name, n);
    return 7u + n;
}

/* -------------------------------------------------------------- status -- */

size_t pl_encode_light(uint8_t instance, uint8_t level, bool on, uint8_t out[4])
{
    out[0] = PL_MSG_LIGHT;
    out[1] = instance;
    out[2] = level;
    out[3] = on ? 1u : 0u;
    return 4u;
}

size_t pl_encode_tank(const uint8_t data[8], uint8_t out[9])
{
    out[0] = PL_MSG_TANK;
    memcpy(&out[1], data, 8);
    return 9u;
}

size_t pl_encode_dgn(uint8_t dgn_low, const uint8_t data[8], uint8_t out[10])
{
    out[0] = PL_MSG_DGN;
    out[1] = dgn_low;
    memcpy(&out[2], data, 8);
    return 10u;
}

size_t pl_encode_link(uint8_t flags, uint8_t major, uint8_t minor, int8_t dbm, uint8_t out[5])
{
    out[0] = PL_MSG_LINK;
    out[1] = flags;
    out[2] = major;
    out[3] = minor;
    out[4] = (uint8_t)dbm;
    return 5u;
}

/* ------------------------------------------------------------ commands -- */

size_t pl_encode_dimmer(uint8_t instance, uint8_t action, uint8_t level, uint8_t out[4])
{
    out[0] = PL_CMD_DIMMER;
    out[1] = instance;
    out[2] = action;
    out[3] = level;
    return 4u;
}

bool pl_decode_command(const uint8_t *m, size_t len, pl_command_t *c)
{
    if (m == NULL || len == 0u) {
        return false;
    }
    memset(c, 0, sizeof(*c));
    c->type = m[0];
    switch (m[0]) {
    case PL_CMD_DIMMER:
        if (len != 4u || m[1] == 0u || m[2] > PL_DIM_STOP || m[3] > 200u) {
            return false;
        }
        c->u.dimmer.instance = m[1];
        c->u.dimmer.action = m[2];
        c->u.dimmer.level = m[3];
        return true;
    case PL_CMD_SWEEP:
        if (len != 2u || m[1] > 1u) {
            return false;
        }
        c->u.sweep_on = m[1] != 0u;
        return true;
    case PL_CMD_HVAC:
        if (len != 9u) {
            return false;
        }
        memcpy(c->u.hvac, &m[1], 8);
        return true;
    case PL_CMD_TIME:
        if (len != 7u) {
            return false;
        }
        c->u.time.unix_s = get32(&m[1]);
        c->u.time.utc_offset_min = (int16_t)(m[5] | (m[6] << 8));
        return c->u.time.utc_offset_min >= -14 * 60 && c->u.time.utc_offset_min <= 14 * 60;
    case PL_CMD_POWER: {
        if (len != 2u) {
            return false;
        }
        const int8_t d = (int8_t)m[1];
        if (d != 3 && d != 6 && d != 9 && d != 12 && d != 15 && d != 18 && d != 20) {
            return false;
        }
        c->u.dbm = d;
        return true;
    }
    case PL_CMD_SYNC:
        return len == 1u;
    default:
        return false;
    }
}

size_t pl_encode_time(uint32_t unix_s, int16_t utc_offset_min, uint8_t out[7])
{
    out[0] = PL_CMD_TIME;
    put32(&out[1], unix_s);
    out[5] = (uint8_t)((uint16_t)utc_offset_min & 0xFFu);
    out[6] = (uint8_t)((uint16_t)utc_offset_min >> 8);
    return 7u;
}
