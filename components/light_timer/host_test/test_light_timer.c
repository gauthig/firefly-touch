#include "light_timer.h"

#include <assert.h>
#include <stdio.h>

#define LIMIT (4u * 60u * 60u * 1000u)   /* 4 h */

/* Runs one call a second from `from` to `to` (exclusive) with a fixed status;
 * counts the OFFs and give-ups. */
static void run(light_timer_t *t, uint32_t from, uint32_t to, bool on,
                unsigned *offs, unsigned *gave_up)
{
    for (uint32_t now = from; now != to; now += 1000u) {
        const light_timer_action_t a = light_timer_step(t, on, now, LIMIT);
        if (a == LIGHT_TIMER_SEND_OFF) {
            (*offs)++;
        } else if (a == LIGHT_TIMER_GAVE_UP) {
            (*gave_up)++;
        }
    }
}

static void test_off_light_never_acts(void)
{
    light_timer_t t = { 0 };
    unsigned offs = 0, gave = 0;
    run(&t, 0, 2u * LIMIT, false, &offs, &gave);
    assert(offs == 0 && gave == 0);
    assert(light_timer_on_ms(&t, 5000) == 0);
}

static void test_off_sent_at_the_limit(void)
{
    light_timer_t t = { 0 };
    unsigned offs = 0, gave = 0;
    run(&t, 1000, 1000 + LIMIT, true, &offs, &gave);   /* first sight at 1 s */
    assert(offs == 0);                                   /* not before 4 h */
    assert(light_timer_step(&t, true, 1000 + LIMIT, LIMIT) == LIGHT_TIMER_SEND_OFF);
    assert(light_timer_on_ms(&t, 1000 + LIMIT) == LIMIT);
    /* The load obeys: the next status is off and everything resets. */
    assert(light_timer_step(&t, false, 2000 + LIMIT, LIMIT) == LIGHT_TIMER_NONE);
    assert(!t.counting && t.tries == 0);
}

static void test_retries_then_waits_a_full_limit(void)
{
    light_timer_t t = { 0 };
    unsigned offs = 0, gave = 0;
    /* A load that never turns off: 3 OFFs 2 s apart, then a give-up, then
     * nothing until a whole limit has passed again. */
    run(&t, 0, LIMIT + 60000u, true, &offs, &gave);
    assert(offs == LIGHT_TIMER_TRIES && gave == 1);
    offs = gave = 0;
    run(&t, LIMIT + 60000u, 2u * LIMIT, true, &offs, &gave);
    assert(offs == 0 && gave == 0);
    run(&t, 2u * LIMIT, 2u * LIMIT + 60000u, true, &offs, &gave);
    assert(offs == LIGHT_TIMER_TRIES && gave == 1);
}

static void test_off_on_restarts_the_count(void)
{
    light_timer_t t = { 0 };
    unsigned offs = 0, gave = 0;
    run(&t, 0, LIMIT - 60000u, true, &offs, &gave);      /* 3 h 59 m on */
    run(&t, LIMIT - 60000u, LIMIT - 50000u, false, &offs, &gave);   /* off at the wall */
    run(&t, LIMIT - 50000u, 2u * LIMIT - 50000u, true, &offs, &gave);
    assert(offs == 0 && gave == 0);                      /* a fresh 4 h */
    assert(light_timer_step(&t, true, 2u * LIMIT - 50000u, LIMIT) == LIGHT_TIMER_SEND_OFF);
}

static void test_limit_zero_disables(void)
{
    light_timer_t t = { 0 };
    for (uint32_t now = 0; now < 100000u; now += 1000u) {
        assert(light_timer_step(&t, true, now, 0) == LIGHT_TIMER_NONE);
    }
    assert(!t.counting);
}

static void test_clock_wrap(void)
{
    /* Switched on 10 minutes before the 32-bit millisecond counter wraps. */
    light_timer_t t = { 0 };
    unsigned offs = 0, gave = 0;
    const uint32_t start = 0u - 600000u;
    run(&t, start, start + LIMIT, true, &offs, &gave);
    assert(offs == 0);
    assert(light_timer_step(&t, true, start + LIMIT, LIMIT) == LIGHT_TIMER_SEND_OFF);
}

int main(void)
{
    test_off_light_never_acts();
    test_off_sent_at_the_limit();
    test_retries_then_waits_a_full_limit();
    test_off_on_restarts_the_count();
    test_limit_zero_disables();
    test_clock_wrap();
    puts("light_timer: ALL PASS");
    return 0;
}
