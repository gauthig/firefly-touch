#include "valve_relay.h"

#include <string.h>

void valve_relay_init(valve_relay_t *r, uint16_t seed)
{
    memset(r, 0, sizeof(*r));
    r->next_id = seed;
}

/* 0 is "no command" in a status frame. */
static uint16_t take_id(valve_relay_t *r)
{
    if (++r->next_id == 0) {
        r->next_id = 1;
    }
    return r->next_id;
}

bool valve_relay_submit(valve_relay_t *r, uint8_t valve, uint8_t action, uint32_t now_ms)
{
    if (valve >= VALVE_RELAY_VALVES || action > 1u) {
        return false;
    }
    valve_relay_slot_t *s = &r->slot[valve];
    if (s->pending && s->action == action) {
        return true;
    }
    s->pending = true;
    s->sent = false;
    s->action = action;
    s->id = take_id(r);
    s->since_ms = now_ms;
    r->commands++;
    return true;
}

bool valve_relay_poll(valve_relay_t *r, uint32_t now_ms, valve_relay_cmd_t *out)
{
    for (uint8_t v = 0; v < VALVE_RELAY_VALVES; v++) {
        valve_relay_slot_t *s = &r->slot[v];
        if (!s->pending) {
            continue;
        }
        if (now_ms - s->since_ms >= VALVE_RELAY_TRY_MS) {
            s->pending = false;
            r->gave_up++;
            continue;
        }
        if (s->sent && now_ms - s->sent_ms < VALVE_RELAY_GAP_MS) {
            continue;
        }
        s->sent = true;
        s->sent_ms = now_ms;
        out->valve = v;
        out->action = s->action;
        out->id = s->id;
        return true;
    }
    return false;
}

bool valve_relay_pending(const valve_relay_t *r)
{
    return r->slot[0].pending || r->slot[1].pending;
}

bool valve_relay_status(valve_relay_t *r, uint8_t valve, uint8_t position, uint16_t cmd_id,
                        uint32_t now_ms)
{
    if (valve >= VALVE_RELAY_VALVES) {
        return false;
    }
    valve_relay_slot_t *s = &r->slot[valve];
    if (position > 2u) {
        position = 0;   /* unknown */
    }
    if (s->pending && s->sent && cmd_id == s->id) {
        s->pending = false;
        r->confirmed++;
    }
    const bool news = !s->fresh || s->position != position;
    s->fresh = true;
    s->position = position;
    s->heard_ms = now_ms;
    return news;
}

bool valve_relay_expire(valve_relay_t *r, uint32_t now_ms)
{
    bool lost = false;
    for (uint8_t v = 0; v < VALVE_RELAY_VALVES; v++) {
        valve_relay_slot_t *s = &r->slot[v];
        if (s->fresh && now_ms - s->heard_ms >= VALVE_RELAY_FRESH_MS) {
            s->fresh = false;   /* kept, so a clock wrap cannot bring it back */
            lost = true;
        }
    }
    return lost;
}

bool valve_relay_is_repeat(const valve_relay_last_t *l, uint16_t id, int64_t now_ms)
{
    return l->seen && l->id == id && now_ms - l->ms < VALVE_RELAY_REPEAT_MS;
}

void valve_relay_note(valve_relay_last_t *l, uint16_t id, int64_t now_ms)
{
    l->seen = true;
    l->id = id;
    l->ms = now_ms;
}

bool valve_restart_poll(valve_restart_t *r, uint32_t up_ms, bool hold)
{
    if (r->done) {
        return false;
    }
    if (up_ms >= VALVE_RESTART_WINDOW_MS) {
        r->done = true;
        return false;
    }
    if (hold || up_ms < VALVE_RESTART_FIRST_MS ||
        (r->asked && up_ms - r->sent_ms < VALVE_RESTART_GAP_MS)) {
        return false;
    }
    r->asked = true;
    r->sent_ms = up_ms;
    return true;
}

bool valve_restart_answer(valve_restart_t *r, uint8_t code)
{
    if (r->done || !r->asked) {
        return false;
    }
    if (code == VALVE_RESTART_STARTING) {
        r->starting = true;   /* ask on: JUST_STARTED is the proof */
    } else if (code == VALVE_RESTART_JUST_STARTED) {
        r->done = true;
    }
    return r->done;
}

valve_restart_code_t valve_restart_decide(int64_t up_ms, int64_t quiet_ms, bool driving)
{
    if (up_ms < VALVE_RESTART_MIN_UP_MS) {
        return VALVE_RESTART_JUST_STARTED;
    }
    if (driving || quiet_ms < VALVE_RESTART_QUIET_MS) {
        return VALVE_RESTART_BUSY;
    }
    return VALVE_RESTART_STARTING;
}
