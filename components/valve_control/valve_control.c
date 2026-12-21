#include "valve_control.h"

bool valve_mask_is_safe(uint8_t mask)
{
    if ((mask & (VALVE_RELAY_GY_W_HI | VALVE_RELAY_GY_W_LO)) ==
        (VALVE_RELAY_GY_W_HI | VALVE_RELAY_GY_W_LO)) {
        return false;
    }
    if ((mask & (VALVE_RELAY_GY_R_HI | VALVE_RELAY_GY_R_LO)) ==
        (VALVE_RELAY_GY_R_HI | VALVE_RELAY_GY_R_LO)) {
        return false;
    }
    if ((mask & (VALVE_RELAY_BK_W_HI | VALVE_RELAY_BK_W_LO)) ==
        (VALVE_RELAY_BK_W_HI | VALVE_RELAY_BK_W_LO)) {
        return false;
    }
    if ((mask & (VALVE_RELAY_BK_R_HI | VALVE_RELAY_BK_R_LO)) ==
        (VALVE_RELAY_BK_R_HI | VALVE_RELAY_BK_R_LO)) {
        return false;
    }
    return true;
}

uint8_t valve_drive_mask(valve_id_t valve, valve_action_t action)
{
    const bool open = (action == VALVE_ACTION_OPEN);

    if (valve == VALVE_GREY) {
        /* OPEN: WHITE +12V, RED gnd. CLOSE: WHITE gnd, RED +12V. */
        return open ? (VALVE_RELAY_GY_W_HI | VALVE_RELAY_GY_R_LO)
                     : (VALVE_RELAY_GY_W_LO | VALVE_RELAY_GY_R_HI);
    }
    return open ? (VALVE_RELAY_BK_W_HI | VALVE_RELAY_BK_R_LO)
                 : (VALVE_RELAY_BK_W_LO | VALVE_RELAY_BK_R_HI);
}

valve_step_result_t valve_decide_step(valve_action_t action, uint32_t elapsed_ms,
                                      bool di_closed)
{
    if (action == VALVE_ACTION_CLOSE) {
        if (di_closed) {
            return VALVE_STEP_RELEASE_CLOSED;
        }
        if (elapsed_ms >= VALVE_DRIVE_CEILING_MS) {
            return VALVE_STEP_RELEASE_UNKNOWN;
        }
        return VALVE_STEP_CONTINUE;
    }

    /* OPEN: never sensor-confirmed, just timed. */
    if (elapsed_ms >= VALVE_DRIVE_NOMINAL_MS) {
        return VALVE_STEP_RELEASE_OPEN;
    }
    return VALVE_STEP_CONTINUE;
}

void valve_lockout_note(valve_lockout_t *l, valve_action_t action, int64_t now_ms)
{
    l->driven = true;
    l->last = action;
    l->ended_ms = now_ms;
}

bool valve_lockout_allows(const valve_lockout_t *l, valve_action_t action, int64_t now_ms)
{
    if (!l->driven || (action == VALVE_ACTION_CLOSE && l->last == VALVE_ACTION_OPEN)) {
        return true;
    }
    return now_ms - l->ended_ms >= (int64_t)VALVE_REDRIVE_LOCKOUT_MS;
}
