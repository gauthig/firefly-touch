#include "valve_relay.h"

#include <assert.h>
#include <stdio.h>

#define CLOSE 0
#define OPEN  1

/* Both ends joined by a radio that loses frames, driven in 10 ms steps. */
typedef struct {
    valve_relay_t      gw;
    valve_relay_last_t node[VALVE_RELAY_VALVES];
    unsigned acted[2][2];
    unsigned frames;
} world_t;

static void step(world_t *w, uint32_t now, unsigned lose_cmds, unsigned lose_replies)
{
    valve_relay_cmd_t c;
    while (valve_relay_poll(&w->gw, now, &c)) {
        const unsigned n = w->frames++;
        if (n < lose_cmds) {
            continue;
        }
        if (!valve_relay_is_repeat(&w->node[c.valve], c.id, now)) {
            valve_relay_note(&w->node[c.valve], c.id, now);
            w->acted[c.valve][c.action]++;
        }
        if (n >= lose_cmds + lose_replies) {
            (void)valve_relay_status(&w->gw, c.valve, 1, c.id, now);
        }
    }
}

static void test_delivery(void)
{
    /* Good link, lost commands, lost replies: always exactly one action. */
    const unsigned lose[][2] = { { 0, 0 }, { 5, 0 }, { 0, 5 }, { 4, 4 } };
    for (unsigned i = 0; i < sizeof(lose) / sizeof(lose[0]); i++) {
        world_t w = { 0 };
        valve_relay_init(&w.gw, 0xFFFE);   /* ids run through 0 */
        const uint32_t t0 = 0xFFFFFF00u;   /* and the clock wraps */
        const bool ok = valve_relay_submit(&w.gw, 0, OPEN, t0);
        assert(ok);
        for (uint32_t t = 0; t < 3000; t += 10) {
            step(&w, t0 + t, lose[i][0], lose[i][1]);
        }
        assert(w.acted[0][OPEN] == 1 && w.acted[0][CLOSE] == 0 && w.acted[1][OPEN] == 0);
        assert(w.gw.confirmed == 1 && w.gw.gave_up == 0 && !valve_relay_pending(&w.gw));
        assert(w.frames == lose[i][0] + lose[i][1] + 1);
    }

    /* Nobody there: stops after its time, and never sends again. */
    world_t w = { 0 };
    valve_relay_init(&w.gw, 7);
    (void)valve_relay_submit(&w.gw, 1, OPEN, 0);
    for (uint32_t t = 0; t < VALVE_RELAY_TRY_MS; t += 10) {
        step(&w, t, 1000, 0);
    }
    const unsigned sent = w.frames;
    assert(sent == 10);
    for (uint32_t t = VALVE_RELAY_TRY_MS; t < 60000; t += 10) {
        step(&w, t, 1000, 0);
    }
    assert(w.frames == sent && w.gw.gave_up == 1 && !valve_relay_pending(&w.gw));
    printf("PASS delivery\n");
}

static void test_newer_wins(void)
{
    valve_relay_t r;
    valve_relay_cmd_t a, b;
    valve_relay_init(&r, 100);
    (void)valve_relay_submit(&r, 0, OPEN, 0);
    bool got = valve_relay_poll(&r, 0, &a);
    assert(got && a.action == OPEN);

    /* The same tap again is the same command. */
    (void)valve_relay_submit(&r, 0, OPEN, 50);
    got = valve_relay_poll(&r, 150, &b);
    assert(got && b.id == a.id);

    /* CLOSE replaces the OPEN at once; the OPEN's late reply changes nothing. */
    (void)valve_relay_submit(&r, 0, CLOSE, 160);
    (void)valve_relay_status(&r, 0, 1, a.id, 165);
    assert(valve_relay_pending(&r));
    got = valve_relay_poll(&r, 165, &b);
    assert(got && b.action == CLOSE && b.id != a.id);
    for (uint32_t t = 170; t < 5000; t += 10) {
        if (valve_relay_poll(&r, t, &b)) {
            assert(b.action == CLOSE);
        }
    }

    /* The other valve has its own command. */
    (void)valve_relay_submit(&r, 0, CLOSE, 6000);
    (void)valve_relay_submit(&r, 1, OPEN, 6000);
    got = valve_relay_poll(&r, 6000, &a);
    assert(got && a.valve == 0);
    got = valve_relay_poll(&r, 6000, &b);
    assert(got && b.valve == 1 && a.id != b.id);
    got = valve_relay_poll(&r, 6000, &b);
    assert(!got);

    got = valve_relay_submit(&r, 2, CLOSE, 0);
    assert(!got);
    got = valve_relay_submit(&r, 0, 2, 0);
    assert(!got);
    printf("PASS newer wins\n");
}

static void test_status(void)
{
    valve_relay_t r;
    valve_relay_init(&r, 1);
    assert(!r.slot[0].fresh);
    bool news = valve_relay_status(&r, 0, 1, 0, 1000);
    assert(news && r.slot[0].fresh && !r.slot[1].fresh);
    news = valve_relay_status(&r, 0, 1, 0, 16000);
    assert(!news);
    news = valve_relay_status(&r, 0, 2, 0, 17000);
    assert(news && r.slot[0].position == 2);
    news = valve_relay_status(&r, 0, 77, 0, 18000);
    assert(news && r.slot[0].position == 0);
    news = valve_relay_status(&r, 2, 1, 0, 18000);
    assert(!news);

    bool lost = valve_relay_expire(&r, 18000 + VALVE_RELAY_FRESH_MS - 1);
    assert(!lost && r.slot[0].fresh);
    lost = valve_relay_expire(&r, 18000 + VALVE_RELAY_FRESH_MS);
    assert(lost && !r.slot[0].fresh);
    lost = valve_relay_expire(&r, 18001);   /* the clock came round again */
    assert(!lost && !r.slot[0].fresh);
    news = valve_relay_status(&r, 0, 0, 0, 99000);
    assert(news && r.slot[0].fresh);
    printf("PASS status\n");
}

static void test_repeat(void)
{
    valve_relay_last_t l = { 0 };
    assert(!valve_relay_is_repeat(&l, 0, 0));
    valve_relay_note(&l, 5, 1000);
    assert(valve_relay_is_repeat(&l, 5, 1000) && !valve_relay_is_repeat(&l, 6, 1000));
    /* A gateway that restarted and drew the same number is not a repeat. */
    assert(!valve_relay_is_repeat(&l, 5, 1000 + VALVE_RELAY_REPEAT_MS));
    printf("PASS repeat\n");
}

/* Gateway and node in 1 s steps. Returns how often the node restarted. */
static unsigned restart_world(valve_restart_t *gw, int64_t node_up, unsigned lose_asks,
                              unsigned lose_answers, uint32_t busy_until, uint32_t gone_until)
{
    unsigned restarts = 0, n = 0;
    for (uint32_t t = 0; t < 2 * VALVE_RESTART_WINDOW_MS; t += 1000, node_up += 1000) {
        if (!valve_restart_poll(gw, t, false) || n++ < lose_asks || t < gone_until) {
            continue;
        }
        const valve_restart_code_t c = valve_restart_decide(node_up, node_up, t < busy_until);
        if (c == VALVE_RESTART_STARTING) {
            restarts++;
            node_up = 0;
        }
        if (n > lose_asks + lose_answers) {
            (void)valve_restart_answer(gw, (uint8_t)c);
        }
    }
    return restarts;
}

static void test_restart(void)
{
    const int64_t day = 86400000;
    /* Good link, lost requests, lost answers, node busy at first: one restart. */
    const unsigned cases[][3] = { { 0, 0, 0 }, { 6, 0, 0 }, { 0, 1, 0 }, { 3, 8, 0 }, { 0, 0, 60000 } };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        valve_restart_t gw = { 0 };
        const unsigned n = restart_world(&gw, 60 * day, cases[i][0], cases[i][1], cases[i][2], 0);
        assert(n == 1 && gw.done);
    }
    /* The node started together with the gateway: nothing to do. */
    valve_restart_t gw = { 0 };
    unsigned n = restart_world(&gw, 0, 0, 0, 0, 0);
    assert(n == 0 && gw.done && !gw.starting);

    /* Node off: the gateway stops asking, also after its clock wraps. */
    gw = (valve_restart_t){ 0 };
    n = restart_world(&gw, 60 * day, 0, 0, 0, 0xFFFFFFFFu);
    assert(n == 0 && gw.done && !valve_restart_poll(&gw, VALVE_RESTART_FIRST_MS, false));

    /* A waiting valve command goes first, and an answer nobody asked for is nothing. */
    gw = (valve_restart_t){ 0 };
    bool b = valve_restart_answer(&gw, VALVE_RESTART_JUST_STARTED);
    assert(!b && !gw.done);
    b = valve_restart_poll(&gw, VALVE_RESTART_FIRST_MS, true);
    assert(!b);
    b = valve_restart_poll(&gw, VALVE_RESTART_FIRST_MS, false);
    assert(b);

    /* Never with a valve moving or just used. */
    assert(valve_restart_decide(60 * day, 60 * day, true) == VALVE_RESTART_BUSY);
    assert(valve_restart_decide(60 * day, VALVE_RESTART_QUIET_MS - 1, false) == VALVE_RESTART_BUSY);
    assert(valve_restart_decide(60 * day, VALVE_RESTART_QUIET_MS, false) == VALVE_RESTART_STARTING);
    assert(valve_restart_decide(VALVE_RESTART_MIN_UP_MS - 1, 0, true) == VALVE_RESTART_JUST_STARTED);
    printf("PASS restart\n");
}

int main(void)
{
    test_delivery();
    test_newer_wins();
    test_status();
    test_repeat();
    test_restart();
    printf("all valve_relay tests passed\n");
    return 0;
}
