/*
 * valve_tap -- what a tap on a dump valve's button does (#121).
 *
 * Pure C (no LVGL, no ESP), host-tested in main/host_test/test_valve_tap.c,
 * because this is the rule that keeps one stray touch from opening a dump
 * valve: OPEN needs two deliberate taps, CLOSE needs one. There is a single
 * button, offering the opposite of what the valve reads. The position shown
 * comes only from status frames, never from the tap.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define VALVE_TAP_ARM_WINDOW_MS 5000u  /* second OPEN tap must land inside this */
#define VALVE_TAP_MIN_GAP_MS     400u  /* ...but not this soon: a bounce is not a decision */
#define VALVE_TAP_SETTLE_MS     1000u  /* after an OPEN the button turns to CLOSE: ignore a stray third tap */
#define VALVE_TAP_REPLY_MS     10000u  /* command sent, position still not there */

/* Same values as fdgn_valve_position_t / espnow_valve_position_t. */
typedef enum {
    VALVE_TAP_POS_UNKNOWN = 0,
    VALVE_TAP_POS_CLOSED  = 1,
    VALVE_TAP_POS_OPEN    = 2,
    /* Not on the wire: worked out by valve_seen_pos(). */
    VALVE_TAP_POS_FAULT   = 3,   /* the valve node answers, and cannot say closed */
    VALVE_TAP_POS_OFFLINE = 4,   /* the valve node has gone silent */
} valve_tap_pos_t;

/* What the valve node last said about one valve. Zero-initialise. */
typedef struct {
    bool     seen;
    bool     lost;         /* the gateway said it no longer hears the valve node */
    bool     not_closed;   /* the alarm: set by anything but closed, cleared only by closed */
    uint8_t  pos;          /* wire value */
    uint32_t ms;
} valve_seen_t;

void valve_seen_note(valve_seen_t *s, uint8_t wire_pos, uint32_t now_ms);

/* A valve_tap_pos_t. Never heard is unknown, not offline: there may be no
 * valve node in this coach yet. */
uint8_t valve_seen_pos(const valve_seen_t *s, uint32_t now_ms, uint32_t stale_ms);

typedef enum {
    VALVE_TAP_SEND_NONE = 0,
    VALVE_TAP_SEND_CLOSE,
    VALVE_TAP_SEND_OPEN,
} valve_tap_send_t;

typedef enum {
    VALVE_VIEW_UNKNOWN = 0,  /* no status from the valve node */
    VALVE_VIEW_CLOSED,
    VALVE_VIEW_OPEN,
    VALVE_VIEW_ARMED,        /* one OPEN tap taken, waiting for the second */
    VALVE_VIEW_OPENING,      /* command sent, position not confirmed yet */
    VALVE_VIEW_CLOSING,
    VALVE_VIEW_NO_REPLY,     /* command sent and never confirmed */
    VALVE_VIEW_FAULT,        /* a close that did not finish */
    VALVE_VIEW_OFFLINE,
} valve_view_t;

/* Zero-initialise: reads unknown, nothing armed. */
typedef struct {
    uint8_t          pos;       /* valve_tap_pos_t */
    bool             armed;
    uint32_t         armed_ms;
    valve_tap_send_t waiting;
    valve_tap_send_t last_sent;
    uint32_t         sent_ms;
    bool             no_reply;
} valve_tap_t;

/* True while the button reads OPEN: only for a valve that reads closed. Unknown
 * offers CLOSE, the safe direction. */
bool valve_tap_offers_open(const valve_tap_t *v);

/* The one button. Returns what to send; call valve_tap_sent() with the
 * outcome. */
valve_tap_send_t valve_tap_press(valve_tap_t *v, uint32_t now_ms);

/* The two halves of it. */
valve_tap_send_t valve_tap_open(valve_tap_t *v, uint32_t now_ms);
valve_tap_send_t valve_tap_close(valve_tap_t *v);
void valve_tap_sent(valve_tap_t *v, valve_tap_send_t what, bool queued, uint32_t now_ms);

/* Feed the position from valve_seen_pos() and run the timeouts. */
void valve_tap_update(valve_tap_t *v, uint8_t pos, uint32_t now_ms);

valve_view_t valve_tap_view(const valve_tap_t *v);
