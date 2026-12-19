/*
 * valve_tap -- see valve_tap.h.
 */
#include "valve_tap.h"

void valve_seen_note(valve_seen_t *s, uint8_t wire_pos, uint32_t now_ms)
{
    s->seen = true;
    s->lost = false;
    s->pos = wire_pos;
    s->ms = now_ms;
    s->not_closed = wire_pos != VALVE_TAP_POS_CLOSED;
}

uint8_t valve_seen_pos(const valve_seen_t *s, uint32_t now_ms, uint32_t stale_ms)
{
    if (s->lost) {
        return VALVE_TAP_POS_OFFLINE;
    }
    if (!s->seen) {
        return VALVE_TAP_POS_UNKNOWN;
    }
    if (now_ms - s->ms > stale_ms) {
        return VALVE_TAP_POS_OFFLINE;
    }
    return s->pos == VALVE_TAP_POS_CLOSED || s->pos == VALVE_TAP_POS_OPEN ? s->pos
                                                                          : VALVE_TAP_POS_FAULT;
}

static uint8_t target(valve_tap_send_t s)
{
    return s == VALVE_TAP_SEND_OPEN ? VALVE_TAP_POS_OPEN : VALVE_TAP_POS_CLOSED;
}

valve_tap_send_t valve_tap_open(valve_tap_t *v, uint32_t now_ms)
{
    if (v->pos == VALVE_TAP_POS_OPEN && v->waiting != VALVE_TAP_SEND_CLOSE) {
        v->armed = false;
        return VALVE_TAP_SEND_NONE;          /* already there */
    }
    const uint32_t since = now_ms - v->armed_ms;
    if (v->armed && since < VALVE_TAP_MIN_GAP_MS) {
        return VALVE_TAP_SEND_NONE;          /* same touch, still armed */
    }
    if (v->armed && since <= VALVE_TAP_ARM_WINDOW_MS) {
        v->armed = false;
        return VALVE_TAP_SEND_OPEN;
    }
    v->armed = true;
    v->armed_ms = now_ms;
    v->no_reply = false;
    return VALVE_TAP_SEND_NONE;
}

valve_tap_send_t valve_tap_close(valve_tap_t *v)
{
    v->armed = false;
    /* A closed valve is not told to close again -- unless an OPEN is on its
     * way, which the position does not show yet. Unknown always sends: close
     * is the safe direction. */
    if (v->pos == VALVE_TAP_POS_CLOSED && v->waiting != VALVE_TAP_SEND_OPEN) {
        return VALVE_TAP_SEND_NONE;
    }
    return VALVE_TAP_SEND_CLOSE;
}

bool valve_tap_offers_open(const valve_tap_t *v)
{
    return v->pos == VALVE_TAP_POS_CLOSED && v->waiting == VALVE_TAP_SEND_NONE;
}

valve_tap_send_t valve_tap_press(valve_tap_t *v, uint32_t now_ms)
{
    if (valve_tap_offers_open(v)) {
        return valve_tap_open(v, now_ms);
    }
    if (v->last_sent == VALVE_TAP_SEND_OPEN && now_ms - v->sent_ms < VALVE_TAP_SETTLE_MS) {
        return VALVE_TAP_SEND_NONE;
    }
    return valve_tap_close(v);
}

void valve_tap_sent(valve_tap_t *v, valve_tap_send_t what, bool queued, uint32_t now_ms)
{
    if (what == VALVE_TAP_SEND_NONE) {
        return;
    }
    v->waiting = queued ? what : VALVE_TAP_SEND_NONE;
    v->no_reply = !queued;
    v->last_sent = what;
    v->sent_ms = now_ms;
}

void valve_tap_update(valve_tap_t *v, uint8_t pos, uint32_t now_ms)
{
    if (pos > VALVE_TAP_POS_OFFLINE) {
        pos = VALVE_TAP_POS_UNKNOWN;
    }
    if (pos != v->pos) {
        /* The first tap was aimed at a valve that has since changed. */
        v->pos = pos;
        v->armed = false;
        v->no_reply = false;
    }
    if (v->armed && now_ms - v->armed_ms > VALVE_TAP_ARM_WINDOW_MS) {
        v->armed = false;
    }
    if (v->waiting != VALVE_TAP_SEND_NONE) {
        /* An OPEN is confirmed by the sensor leaving closed; a CLOSE sent
         * right behind an OPEN still reads closed, which is also the answer. */
        if (v->pos == target(v->waiting)) {
            v->waiting = VALVE_TAP_SEND_NONE;
        } else if (now_ms - v->sent_ms > VALVE_TAP_REPLY_MS) {
            v->waiting = VALVE_TAP_SEND_NONE;
            v->no_reply = true;
        }
    }
}

valve_view_t valve_tap_view(const valve_tap_t *v)
{
    if (v->armed) {
        return VALVE_VIEW_ARMED;
    }
    if (v->waiting != VALVE_TAP_SEND_NONE) {
        return v->waiting == VALVE_TAP_SEND_OPEN ? VALVE_VIEW_OPENING : VALVE_VIEW_CLOSING;
    }
    if (v->no_reply) {
        return VALVE_VIEW_NO_REPLY;
    }
    switch (v->pos) {
    case VALVE_TAP_POS_CLOSED: return VALVE_VIEW_CLOSED;
    case VALVE_TAP_POS_OPEN:   return VALVE_VIEW_OPEN;
    case VALVE_TAP_POS_FAULT:  return VALVE_VIEW_FAULT;
    case VALVE_TAP_POS_OFFLINE: return VALVE_VIEW_OFFLINE;
    default:                   return VALVE_VIEW_UNKNOWN;
    }
}
