/*
 *   gcc -Wall -Wextra -Werror -I../include ../can_recovery.c test_can_recovery.c -o test_can_recovery
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#include "can_recovery.h"

/* Polls once a second until told to recover; returns the seconds waited. */
static uint32_t wait_for_recover(can_recovery_t *r, uint32_t *now)
{
    for (uint32_t s = 0; s < 1000; s++, *now += 1000) {
        if (can_recovery_step(r, CAN_LINK_BUS_OFF, *now) == CAN_DO_RECOVER) {
            return s;
        }
    }
    assert(!"never retried");
    return 0;
}

static void test_schedule(uint32_t start)
{
    can_recovery_t r = { 0 };
    uint32_t now = start;
    static const uint32_t want[] = { 1, 2, 5, 10, 30, 60, 60, 60 };
    for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        const uint32_t waited = wait_for_recover(&r, &now);
        assert(waited == want[i]);
        /* The controller recovers, is started, and fails again at once. */
        now += 1000;
        assert(can_recovery_step(&r, CAN_LINK_RECOVERING, now) == CAN_DO_NOTHING);
        assert(can_recovery_step(&r, CAN_LINK_STOPPED, now) == CAN_DO_START);
        assert(can_recovery_step(&r, CAN_LINK_RUNNING, now) == CAN_DO_NOTHING);
    }
    /* It never gives up. */
    for (int i = 0; i < 2000; i++) {
        const uint32_t waited = wait_for_recover(&r, &now);
        assert(waited <= 60);
    }
}

int main(void)
{
    test_schedule(0);
    test_schedule(0xFFFFF000u);      /* across the millisecond wrap */

    /* Running, however quiet the bus, asks for nothing. */
    can_recovery_t r = { 0 };
    for (uint32_t t = 0; t < 3600000u; t += 1000) {
        assert(can_recovery_step(&r, CAN_LINK_RUNNING, t) == CAN_DO_NOTHING);
    }

    /* A start the driver refused is asked for again. */
    assert(can_recovery_step(&r, CAN_LINK_STOPPED, 1000) == CAN_DO_START);
    assert(can_recovery_step(&r, CAN_LINK_STOPPED, 2000) == CAN_DO_START);

    /* The wait is short again only after a steady minute. */
    uint32_t now = 10000;
    r = (can_recovery_t){ 0 };
    const uint32_t first = wait_for_recover(&r, &now);
    const uint32_t second = wait_for_recover(&r, &now);
    assert(first == 1 && second == 2);
    can_recovery_step(&r, CAN_LINK_RUNNING, now);
    can_recovery_step(&r, CAN_LINK_RUNNING, now + CAN_RECOVERY_STEADY_MS - 1);
    assert(r.tries == 2);
    can_recovery_step(&r, CAN_LINK_RUNNING, now + CAN_RECOVERY_STEADY_MS);
    assert(r.tries == 0);

    printf("can_recovery: ALL PASS\n");
    return 0;
}
