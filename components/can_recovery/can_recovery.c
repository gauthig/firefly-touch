/*
 * can_recovery -- see can_recovery.h. Unsigned differences throughout, so the
 * 32-bit millisecond wrap does not matter.
 */
#include "can_recovery.h"

static const uint32_t k_wait_ms[] = { 1000, 2000, 5000, 10000, 30000, 60000 };
#define N_WAITS (sizeof(k_wait_ms) / sizeof(k_wait_ms[0]))

can_recovery_action_t can_recovery_step(can_recovery_t *r, can_link_state_t state,
                                        uint32_t now_ms)
{
    if (state == CAN_LINK_RUNNING) {
        r->down = false;
        if (!r->up) {
            r->up = true;
            r->since_ms = now_ms;
        } else if (r->tries > 0 && now_ms - r->since_ms >= CAN_RECOVERY_STEADY_MS) {
            r->tries = 0;
        }
        return CAN_DO_NOTHING;
    }
    r->up = false;

    if (state == CAN_LINK_STOPPED) {
        r->down = false;
        return CAN_DO_START;
    }
    if (state == CAN_LINK_RECOVERING) {
        r->down = false;
        return CAN_DO_NOTHING;
    }

    if (!r->down) {
        r->down = true;
        r->since_ms = now_ms;
        return CAN_DO_NOTHING;
    }
    if (now_ms - r->since_ms < k_wait_ms[r->tries]) {
        return CAN_DO_NOTHING;
    }
    if (r->tries + 1u < N_WAITS) {
        r->tries++;
    }
    r->since_ms = now_ms;
    return CAN_DO_RECOVER;
}
