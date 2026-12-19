/*
 * Host test for main/ui/valve_tap.c: one touch must never open a dump valve.
 *
 *   gcc -Wall -Wextra -Werror -I../ui ../ui/valve_tap.c test_valve_tap.c -o test_valve_tap
 */
#include <assert.h>
#include <stdio.h>

#include "valve_tap.h"

static valve_tap_t at(uint8_t pos)
{
    valve_tap_t v = { 0 };
    valve_tap_update(&v, pos, 0);
    return v;
}

static void test_open_needs_two_taps(void)
{
    /* From closed, and from unknown (no status yet): both take two. */
    for (uint8_t pos = VALVE_TAP_POS_UNKNOWN; pos <= VALVE_TAP_POS_CLOSED; pos++) {
        valve_tap_t v = at(pos);
        assert(valve_tap_open(&v, 1000) == VALVE_TAP_SEND_NONE);
        assert(valve_tap_view(&v) == VALVE_VIEW_ARMED);
        assert(valve_tap_open(&v, 2000) == VALVE_TAP_SEND_OPEN);
        valve_tap_sent(&v, VALVE_TAP_SEND_OPEN, true, 2000);
        assert(valve_tap_view(&v) == VALVE_VIEW_OPENING);
        /* A third tap starts over rather than sending again. */
        assert(valve_tap_open(&v, 3000) == VALVE_TAP_SEND_NONE);
    }
    printf("PASS open needs two taps\n");
}

static void test_bounce_and_window(void)
{
    valve_tap_t v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_open(&v, 1000);
    assert(valve_tap_open(&v, 1000 + VALVE_TAP_MIN_GAP_MS - 1) == VALVE_TAP_SEND_NONE);
    assert(valve_tap_view(&v) == VALVE_VIEW_ARMED);                 /* bounce keeps the arm */
    assert(valve_tap_open(&v, 1000 + VALVE_TAP_MIN_GAP_MS) == VALVE_TAP_SEND_OPEN);

    /* Last instant counts; one later only arms again, even with no update between. */
    v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_open(&v, 1000);
    assert(valve_tap_open(&v, 1000 + VALVE_TAP_ARM_WINDOW_MS) == VALVE_TAP_SEND_OPEN);
    v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_open(&v, 1000);
    assert(valve_tap_open(&v, 1001 + VALVE_TAP_ARM_WINDOW_MS) == VALVE_TAP_SEND_NONE);

    v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_open(&v, 1000);
    valve_tap_update(&v, VALVE_TAP_POS_CLOSED, 1001 + VALVE_TAP_ARM_WINDOW_MS);
    assert(valve_tap_view(&v) == VALVE_VIEW_CLOSED);

    /* Across the 32-bit millisecond wrap. */
    v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_open(&v, 0xFFFFFF00u);
    assert(valve_tap_open(&v, 0x00000200u) == VALVE_TAP_SEND_OPEN);
    printf("PASS bounce and window\n");
}

static void test_arm_dropped(void)
{
    /* Any change of position, including losing the status, cancels the arm. */
    const uint8_t next[] = { VALVE_TAP_POS_UNKNOWN, VALVE_TAP_POS_OPEN };
    for (unsigned i = 0; i < 2; i++) {
        valve_tap_t v = at(VALVE_TAP_POS_CLOSED);
        valve_tap_open(&v, 1000);
        valve_tap_update(&v, next[i], 1500);
        assert(valve_tap_open(&v, 2000) == VALVE_TAP_SEND_NONE);
    }
    valve_tap_t v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_open(&v, 1000);
    assert(valve_tap_close(&v) == VALVE_TAP_SEND_NONE);             /* CLOSE cancels it too */
    assert(valve_tap_open(&v, 2000) == VALVE_TAP_SEND_NONE);
    printf("PASS arm dropped\n");
}

static void test_close_and_repeats(void)
{
    valve_tap_t v = at(VALVE_TAP_POS_OPEN);
    assert(valve_tap_open(&v, 1000) == VALVE_TAP_SEND_NONE);        /* already open */
    assert(valve_tap_view(&v) == VALVE_VIEW_OPEN);
    assert(valve_tap_close(&v) == VALVE_TAP_SEND_CLOSE);            /* one tap */
    v = at(VALVE_TAP_POS_UNKNOWN);
    assert(valve_tap_close(&v) == VALVE_TAP_SEND_CLOSE);
    v = at(VALVE_TAP_POS_CLOSED);
    assert(valve_tap_close(&v) == VALVE_TAP_SEND_NONE);             /* already closed */

    /* Change of mind right after opening, before the sensor has moved. */
    valve_tap_open(&v, 1000);
    valve_tap_sent(&v, valve_tap_open(&v, 2000), true, 2000);
    assert(valve_tap_close(&v) == VALVE_TAP_SEND_CLOSE);
    printf("PASS close and repeats\n");
}

static void test_reply(void)
{
    valve_tap_t v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_sent(&v, VALVE_TAP_SEND_OPEN, true, 1000);
    valve_tap_update(&v, VALVE_TAP_POS_OPEN, 2000);
    assert(valve_tap_view(&v) == VALVE_VIEW_OPEN);

    /* Nobody answers (today's gateway): say so, and keep saying so. */
    v = at(VALVE_TAP_POS_UNKNOWN);
    valve_tap_sent(&v, VALVE_TAP_SEND_OPEN, true, 1000);
    valve_tap_update(&v, VALVE_TAP_POS_UNKNOWN, 1000 + VALVE_TAP_REPLY_MS);
    assert(valve_tap_view(&v) == VALVE_VIEW_OPENING);
    valve_tap_update(&v, VALVE_TAP_POS_UNKNOWN, 1001 + VALVE_TAP_REPLY_MS);
    assert(valve_tap_view(&v) == VALVE_VIEW_NO_REPLY);
    valve_tap_update(&v, VALVE_TAP_POS_CLOSED, 60000);              /* a status clears it */
    assert(valve_tap_view(&v) == VALVE_VIEW_CLOSED);

    v = at(VALVE_TAP_POS_OPEN);                                     /* transmit queue full */
    valve_tap_sent(&v, VALVE_TAP_SEND_CLOSE, false, 1000);
    assert(valve_tap_view(&v) == VALVE_VIEW_NO_REPLY);

    v = at(99);
    assert(valve_tap_view(&v) == VALVE_VIEW_UNKNOWN);
    printf("PASS reply\n");
}

static void test_one_button(void)
{
    /* Closed: OPEN, twice. Then it is a CLOSE button, after a moment. */
    valve_tap_t v = at(VALVE_TAP_POS_CLOSED);
    assert(valve_tap_offers_open(&v));
    assert(valve_tap_press(&v, 1000) == VALVE_TAP_SEND_NONE);
    assert(valve_tap_press(&v, 2000) == VALVE_TAP_SEND_OPEN);
    valve_tap_sent(&v, VALVE_TAP_SEND_OPEN, true, 2000);
    assert(!valve_tap_offers_open(&v));
    assert(valve_tap_press(&v, 2300) == VALVE_TAP_SEND_NONE);       /* stray third tap */
    valve_tap_update(&v, VALVE_TAP_POS_OPEN, 2500);
    assert(valve_tap_press(&v, 2900) == VALVE_TAP_SEND_NONE);       /* even once it reads open */
    assert(valve_tap_press(&v, 3000) == VALVE_TAP_SEND_CLOSE);      /* a deliberate one */
    valve_tap_sent(&v, VALVE_TAP_SEND_CLOSE, true, 3000);
    valve_tap_update(&v, VALVE_TAP_POS_CLOSED, 4000);
    assert(valve_tap_offers_open(&v));

    /* Unknown never offers OPEN, however often it is tapped. */
    v = at(VALVE_TAP_POS_UNKNOWN);
    for (uint32_t t = 1000; t < 5000; t += 500) {
        assert(valve_tap_press(&v, t) == VALVE_TAP_SEND_CLOSE);
    }

    /* An OPEN that never happened leaves the button working. */
    v = at(VALVE_TAP_POS_CLOSED);
    valve_tap_sent(&v, VALVE_TAP_SEND_OPEN, true, 1000);
    valve_tap_update(&v, VALVE_TAP_POS_CLOSED, 1001 + VALVE_TAP_REPLY_MS);
    assert(valve_tap_view(&v) == VALVE_VIEW_NO_REPLY && valve_tap_offers_open(&v));
    printf("PASS one button\n");
}

static void test_seen(void)
{
    const uint32_t stale = 60000;
    valve_seen_t s = { 0 };
    /* Never heard: offline only where there is a link to expect it from. */
    assert(valve_seen_pos(&s, 1000, stale, true) == VALVE_TAP_POS_UNKNOWN);
    assert(valve_seen_pos(&s, 60001, stale, true) == VALVE_TAP_POS_OFFLINE);
    assert(valve_seen_pos(&s, 60001, stale, false) == VALVE_TAP_POS_UNKNOWN);
    assert(!s.not_closed);

    valve_seen_note(&s, VALVE_TAP_POS_CLOSED, 100000);
    assert(valve_seen_pos(&s, 160000, stale, true) == VALVE_TAP_POS_CLOSED && !s.not_closed);
    assert(valve_seen_pos(&s, 160001, stale, true) == VALVE_TAP_POS_OFFLINE && !s.not_closed);

    /* Open, then silent: the alarm stays. A failed close keeps it as well. */
    valve_seen_note(&s, VALVE_TAP_POS_OPEN, 200000);
    assert(valve_seen_pos(&s, 300000, stale, true) == VALVE_TAP_POS_OFFLINE && s.not_closed);
    valve_seen_note(&s, VALVE_TAP_POS_UNKNOWN, 300000);
    assert(valve_seen_pos(&s, 300000, stale, true) == VALVE_TAP_POS_FAULT && s.not_closed);
    valve_seen_note(&s, VALVE_TAP_POS_CLOSED, 400000);
    assert(!s.not_closed);

    /* Across the 32-bit millisecond wrap. */
    valve_seen_note(&s, VALVE_TAP_POS_CLOSED, 0xFFFFFF00u);
    assert(valve_seen_pos(&s, 0x100u, stale, true) == VALVE_TAP_POS_CLOSED);

    /* Neither state offers OPEN; one tap closes. */
    for (uint8_t p = VALVE_TAP_POS_FAULT; p <= VALVE_TAP_POS_OFFLINE; p++) {
        valve_tap_t v = at(p);
        assert(valve_tap_view(&v) == (p == VALVE_TAP_POS_FAULT ? VALVE_VIEW_FAULT
                                                               : VALVE_VIEW_OFFLINE));
        assert(!valve_tap_offers_open(&v));
        assert(valve_tap_press(&v, 5000) == VALVE_TAP_SEND_CLOSE);
    }
    printf("PASS seen\n");
}

int main(void)
{
    test_seen();
    test_open_needs_two_taps();
    test_bounce_and_window();
    test_arm_dropped();
    test_close_and_repeats();
    test_reply();
    test_one_button();
    printf("ALL PASS\n");
    return 0;
}
