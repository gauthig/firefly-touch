/* Host tests for phone_link (#154). Spec §12. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "coach_lights.h"
#include "phone_link.h"

static const uint32_t T0 = 1000u;

static void hello(uint8_t *m, uint8_t version, uint8_t role)
{
    m[0] = PL_SES_HELLO;
    m[1] = version;
    m[2] = role;
}

static void secret_msg(uint8_t *m, uint8_t fill)
{
    m[0] = PL_SES_SET_SECRET;
    memset(&m[1], fill, PL_SECRET_LEN);
}

/* Fresh phone: HELLO -> NEED_SECRET, SET_SECRET -> challenge, right answer -> OK. */
static void test_fresh_phone(void)
{
    pl_session_t s;
    uint8_t m[40], r;
    pl_session_begin(&s, NULL, true, T0);
    assert(!pl_session_may_command(&s));
    hello(m, 1, PL_ROLE_PHONE);
    assert(pl_session_write(&s, m, 3, T0 + 5, &r) == PL_STEP_SAVE_AND_RESULT &&
           r == PL_RES_NEED_SECRET && s.bond.role == PL_ROLE_PHONE);
    assert(!pl_session_may_command(&s));
    secret_msg(m, 0x5A);
    assert(pl_session_write(&s, m, 33, T0 + 10, &r) == PL_STEP_SAVE_AND_CHALLENGE &&
           s.bond.has_secret);
    uint8_t rnd[PL_CHALLENGE_LEN], ch[1 + PL_CHALLENGE_LEN];
    memset(rnd, 0x11, sizeof(rnd));
    assert(pl_session_challenge(&s, rnd, ch) == 17u && ch[0] == PL_SES_CHALLENGE);
    uint8_t secret[PL_SECRET_LEN];
    memset(secret, 0x5A, sizeof(secret));
    m[0] = PL_SES_ANSWER;
    pl_answer(secret, &ch[1], &m[1]);
    assert(pl_session_write(&s, m, 33, T0 + 20, &r) == PL_STEP_RESULT && r == PL_RES_OK);
    assert(pl_session_may_command(&s));
    /* A second secret on the same bond is refused. */
    secret_msg(m, 0x33);
    assert(pl_session_write(&s, m, 33, T0 + 30, &r) == PL_STEP_RESULT_THEN_DROP &&
           r == PL_RES_REFUSED);
}

/* Returning phone: challenge on HELLO; wrong answer drops; a replayed answer fails. */
static void test_returning_phone(void)
{
    pl_bond_t b = { PL_ROLE_PHONE, true, { 0 } };
    memset(b.secret, 0x77, PL_SECRET_LEN);
    pl_session_t s;
    uint8_t m[40], r, ch[17], rnd[16], rnd2[16];
    memset(rnd2, 0x5a, sizeof(rnd2));
    pl_session_begin(&s, &b, false, 0);
    hello(m, 1, PL_ROLE_PHONE);
    assert(pl_session_write(&s, m, 3, 50000000u, &r) == PL_STEP_CHALLENGE);
    /* Commands before the answer: refused. */
    assert(!pl_session_may_command(&s));
    memset(rnd, 0x22, 16);
    pl_session_challenge(&s, rnd, ch);
    uint8_t good[33];
    good[0] = PL_SES_ANSWER;
    pl_answer(b.secret, rnd, &good[1]);
    uint8_t bad[33];
    memcpy(bad, good, 33);
    bad[5] ^= 1u;
    assert(pl_session_write(&s, bad, 33, 1, &r) == PL_STEP_RESULT_THEN_DROP && r == PL_RES_WRONG);
    assert(!pl_session_may_command(&s));
    /* The challenge was used up: even the right answer now fails. */
    assert(pl_session_write(&s, good, 33, 1, &r) == PL_STEP_RESULT_THEN_DROP &&
           r == PL_RES_REFUSED);

    /* A new connection, a new challenge: the old answer (replay) fails. */
    pl_session_begin(&s, &b, false, 0);
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_CHALLENGE);
    memset(rnd, 0x23, 16);
    pl_session_challenge(&s, rnd, ch);
    assert(pl_session_write(&s, good, 33, 1, &r) == PL_STEP_RESULT_THEN_DROP && r == PL_RES_WRONG);

    /* The right answer to this challenge passes. */
    pl_session_begin(&s, &b, false, 0);
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_CHALLENGE);
    pl_session_challenge(&s, rnd, ch);
    pl_answer(b.secret, rnd, &good[1]);
    assert(pl_session_write(&s, good, 33, 1, &r) == PL_STEP_RESULT && r == PL_RES_OK);
    assert(pl_session_may_command(&s));
    /* A second HELLO on one connection (the app restarted, the link stayed up)
     * starts over: signed out, a fresh challenge, the old answer no longer works. */
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_CHALLENGE);
    assert(!pl_session_may_command(&s));
    pl_session_challenge(&s, rnd2, ch);
    assert(pl_session_write(&s, good, 33, 1, &r) == PL_STEP_RESULT_THEN_DROP && r == PL_RES_WRONG);
    assert(!pl_session_may_command(&s));
}

/* The 10-minute window for setting a secret. */
static void test_secret_window(void)
{
    pl_session_t s;
    uint8_t m[40], r;
    /* A phone bond with no secret, too late: pair again. */
    pl_bond_t b = { PL_ROLE_PHONE, false, { 0 } };
    pl_session_begin(&s, &b, false, 0);
    hello(m, 1, PL_ROLE_PHONE);
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_RESULT_THEN_DROP && r == PL_RES_PAIR_AGAIN);

    /* Fresh, but the secret arrives after 10 minutes: refused. */
    pl_session_begin(&s, NULL, true, T0);
    assert(pl_session_write(&s, m, 3, T0 + 1, &r) == PL_STEP_SAVE_AND_RESULT);
    secret_msg(m, 0x44);
    assert(pl_session_write(&s, m, 33, T0 + PL_SECRET_WINDOW_MS, &r) == PL_STEP_RESULT_THEN_DROP);
    assert(!s.bond.has_secret);

    /* Just inside the window: taken (and the clock wrapping does not matter). */
    const uint32_t near_wrap = 0xFFFFFF00u;
    pl_session_begin(&s, NULL, true, near_wrap);
    hello(m, 1, PL_ROLE_PHONE);
    assert(pl_session_write(&s, m, 3, near_wrap + 10u, &r) == PL_STEP_SAVE_AND_RESULT);
    secret_msg(m, 0x44);
    assert(pl_session_write(&s, m, 33, near_wrap + PL_SECRET_WINDOW_MS - 1u, &r) ==
           PL_STEP_SAVE_AND_CHALLENGE);

    /* An all-zero secret is refused. */
    pl_session_begin(&s, NULL, true, T0);
    hello(m, 1, PL_ROLE_PHONE);
    assert(pl_session_write(&s, m, 3, T0, &r) == PL_STEP_SAVE_AND_RESULT);
    secret_msg(m, 0);
    assert(pl_session_write(&s, m, 33, T0, &r) == PL_STEP_RESULT_THEN_DROP);

    /* A brand-new bond that says nothing for 10 minutes cannot become anything. */
    pl_session_begin(&s, NULL, true, T0);
    hello(m, 1, PL_ROLE_LAPTOP);
    assert(pl_session_write(&s, m, 3, T0 + PL_SECRET_WINDOW_MS, &r) == PL_STEP_RESULT_THEN_DROP &&
           r == PL_RES_PAIR_AGAIN);
}

/* Laptops: updates only, never commands; a phone bond cannot claim to be one. */
static void test_roles(void)
{
    pl_session_t s;
    uint8_t m[40], r;
    pl_session_begin(&s, NULL, true, T0);
    hello(m, 1, PL_ROLE_LAPTOP);
    assert(pl_session_write(&s, m, 3, T0, &r) == PL_STEP_SAVE_AND_RESULT && r == PL_RES_LAPTOP_OK);
    assert(s.authed && !pl_session_may_command(&s));
    /* A laptop cannot set a secret. */
    secret_msg(m, 0x44);
    assert(pl_session_write(&s, m, 33, T0, &r) == PL_STEP_RESULT_THEN_DROP);

    pl_bond_t laptop = { PL_ROLE_LAPTOP, false, { 0 } };
    pl_session_begin(&s, &laptop, false, 0);
    hello(m, 1, PL_ROLE_LAPTOP);
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_RESULT && r == PL_RES_LAPTOP_OK);

    pl_bond_t phone = { PL_ROLE_PHONE, true, { 1 } };
    pl_session_begin(&s, &phone, false, 0);
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_RESULT_THEN_DROP && r == PL_RES_REFUSED);
    assert(!s.authed);

    /* Old protocol, unknown role, bad lengths, unknown types. */
    pl_session_begin(&s, &phone, false, 0);
    hello(m, 0, PL_ROLE_PHONE);
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_RESULT_THEN_DROP && r == PL_RES_OLD_PROTOCOL);
    pl_session_begin(&s, &phone, false, 0);
    hello(m, 1, 7);
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_RESULT_THEN_DROP);
    pl_session_begin(&s, &phone, false, 0);
    hello(m, 1, PL_ROLE_PHONE);
    assert(pl_session_write(&s, m, 4, 1, &r) == PL_STEP_RESULT_THEN_DROP);
    assert(pl_session_write(&s, m, 0, 1, &r) == PL_STEP_RESULT_THEN_DROP);
    m[0] = 0x55;
    assert(pl_session_write(&s, m, 3, 1, &r) == PL_STEP_RESULT_THEN_DROP);
    /* An answer with no challenge out. */
    pl_session_begin(&s, &phone, false, 0);
    m[0] = PL_SES_ANSWER;
    assert(pl_session_write(&s, m, 33, 1, &r) == PL_STEP_RESULT_THEN_DROP);
}

static void test_commands(void)
{
    uint8_t m[12];
    pl_command_t c;
    assert(pl_encode_dimmer(24, PL_DIM_ON, 200, m) == 4u);
    assert(pl_decode_command(m, 4, &c) && c.type == PL_CMD_DIMMER && c.u.dimmer.instance == 24 &&
           c.u.dimmer.action == PL_DIM_ON && c.u.dimmer.level == 200);
    assert(!pl_decode_command(m, 3, &c) && !pl_decode_command(m, 5, &c));
    m[3] = 201;
    assert(!pl_decode_command(m, 4, &c));                 /* level above 100 % */
    m[3] = 0; m[2] = 6;
    assert(!pl_decode_command(m, 4, &c));                 /* unknown action */
    m[2] = 0; m[1] = 0;
    assert(!pl_decode_command(m, 4, &c));                 /* instance 0 */

    const uint8_t sw[] = { PL_CMD_SWEEP, 1 };
    assert(pl_decode_command(sw, 2, &c) && c.u.sweep_on);
    const uint8_t sw2[] = { PL_CMD_SWEEP, 2 };
    assert(!pl_decode_command(sw2, 2, &c));

    uint8_t hv[9] = { PL_CMD_HVAC, 1, 2, 3, 4, 5, 6, 7, 8 };
    assert(pl_decode_command(hv, 9, &c) && c.u.hvac[7] == 8);
    assert(!pl_decode_command(hv, 8, &c));

    assert(pl_encode_time(1798800000u, -420, m) == 7u);
    assert(pl_decode_command(m, 7, &c) && c.u.time.unix_s == 1798800000u &&
           c.u.time.utc_offset_min == -420);
    assert(pl_encode_time(1u, 15 * 60, m) == 7u && !pl_decode_command(m, 7, &c));

    const int8_t ok[] = { 3, 6, 9, 12, 15, 18, 20 };
    for (unsigned i = 0; i < sizeof(ok); i++) {
        const uint8_t p[] = { PL_CMD_POWER, (uint8_t)ok[i] };
        assert(pl_decode_command(p, 2, &c) && c.u.dbm == ok[i]);
    }
    const uint8_t p10[] = { PL_CMD_POWER, 10 };
    const uint8_t pneg[] = { PL_CMD_POWER, (uint8_t)-3 };
    assert(!pl_decode_command(p10, 2, &c) && !pl_decode_command(pneg, 2, &c));
    const uint8_t sync[] = { PL_CMD_SYNC, 0 };
    assert(pl_decode_command(sync, 1, &c) && c.type == PL_CMD_SYNC);
    assert(!pl_decode_command(sync, 2, &c));
    const uint8_t unk[] = { 0x7F };
    assert(!pl_decode_command(unk, 1, &c) && !pl_decode_command(NULL, 0, &c));
}

static void test_status(void)
{
    uint8_t m[PL_MAX_MSG];
    assert(pl_encode_light(24, 200, true, m) == 4u && m[0] == PL_MSG_LIGHT && m[3] == 1);
    const uint8_t d[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    assert(pl_encode_tank(d, m) == 9u && m[0] == PL_MSG_TANK && m[8] == 8);
    assert(pl_encode_dgn(0xC0, d, m) == 10u && m[1] == 0xC0 && m[9] == 8);
    assert(pl_encode_link(PL_LINK_G6 | PL_LINK_GATEWAY, 2, 14, 9, m) == 5u && m[1] == 3 && m[4] == 9);
    assert(pl_encode_result(PL_RES_OK, m) == 2u && m[0] == PL_SES_RESULT);
    for (uint8_t i = 0; i < pl_catalog_count(); i++) {
        const size_t n = pl_encode_catalog(i, m);
        assert(n >= 8u && n <= PL_MAX_MSG && m[1] == i && m[2] == pl_catalog_count());
        assert(m[6] == strlen(pl_catalog_get(i)->name));   /* no name cut short */
    }
    assert(pl_encode_catalog(pl_catalog_count(), m) == 0u);
}

/* The catalog's inside lights are exactly coach_lights', in the same order. */
static void test_catalog_matches_coach_lights(void)
{
    uint8_t list[COACH_LIGHTS_MAX_INSTANCES];
    const uint8_t n = coach_lights_list(list);
    uint8_t k = 0;
    for (uint8_t i = 0; i < pl_catalog_count(); i++) {
        const pl_light_t *l = pl_catalog_get(i);
        if (!l->inside) {
            continue;
        }
        for (unsigned j = 0; j < 2u && l->inst[j] != 0u; j++) {
            assert(k < n && list[k] == l->inst[j]);
            k++;
        }
    }
    assert(k == n);
}

int main(void)
{
    test_fresh_phone();
    test_returning_phone();
    test_secret_window();
    test_roles();
    test_commands();
    test_status();
    test_catalog_matches_coach_lights();
    puts("phone_link: ALL PASS");
    return 0;
}
