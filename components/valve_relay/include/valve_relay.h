/*
 * valve_relay -- getting a dump-valve command across a radio that loses frames
 * (#124). Pure C, host-tested.
 *
 * Gateway side: a command is repeated until the valve node answers with its
 * id, for at most VALVE_RELAY_TRY_MS. A newer command for the same valve
 * replaces the older one at once, so a late OPEN can never undo a CLOSE.
 * Valve node side: the same id within VALVE_RELAY_REPEAT_MS is a repeat, to
 * be answered again but not acted on again.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define VALVE_RELAY_VALVES      2u
#define VALVE_RELAY_GAP_MS    150u    /* between repeats */
#define VALVE_RELAY_TRY_MS   1500u    /* then give up: nobody expects a valve to move later */
#define VALVE_RELAY_FRESH_MS 45000u   /* three missed 15 s reports: the node is gone */
#define VALVE_RELAY_REPEAT_MS 10000

typedef struct {
    uint8_t  valve;    /* 0 grey, 1 black */
    uint8_t  action;   /* 0 close, 1 open */
    uint16_t id;
} valve_relay_cmd_t;

typedef struct {
    bool     pending;
    bool     sent;
    uint8_t  action;
    uint16_t id;
    uint32_t since_ms;
    uint32_t sent_ms;

    bool     fresh;
    uint8_t  position;
    uint32_t heard_ms;
} valve_relay_slot_t;

typedef struct {
    valve_relay_slot_t slot[VALVE_RELAY_VALVES];
    uint16_t next_id;
    uint32_t commands, confirmed, gave_up;
} valve_relay_t;

/* `seed`: a random number, so ids from before a restart are not reused. */
void valve_relay_init(valve_relay_t *r, uint16_t seed);

/* A panel's command. False if it is not a valid one. Repeating the command
 * still on its way keeps its id, so the valve acts once. */
bool valve_relay_submit(valve_relay_t *r, uint8_t valve, uint8_t action, uint32_t now_ms);

/* Call until it returns false: each true fills in one frame to send now. */
bool valve_relay_poll(valve_relay_t *r, uint32_t now_ms, valve_relay_cmd_t *out);

bool valve_relay_pending(const valve_relay_t *r);

/* A status frame from the valve node. True if it is news for the panels: the
 * position changed, or the node is back. */
bool valve_relay_status(valve_relay_t *r, uint8_t valve, uint8_t position, uint16_t cmd_id,
                        uint32_t now_ms);

/* Call at least every few seconds. True if a valve just went silent. */
bool valve_relay_expire(valve_relay_t *r, uint32_t now_ms);

/* ------------------------------------------------------- valve node ---- */

/* Zero-initialise, one per valve. 64-bit milliseconds since boot. */
typedef struct {
    bool     seen;
    uint16_t id;
    int64_t  ms;
} valve_relay_last_t;

bool valve_relay_is_repeat(const valve_relay_last_t *l, uint16_t id, int64_t now_ms);
void valve_relay_note(valve_relay_last_t *l, uint16_t id, int64_t now_ms);
