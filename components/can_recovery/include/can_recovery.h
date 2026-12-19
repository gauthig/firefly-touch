/*
 * can_recovery -- when to restart a CAN controller that has gone bus-off
 * (#134). Pure C, host-tested; shared by the panels and the gateway, which
 * poll it about once a second and carry out what it says.
 *
 * A retry only reconnects the controller. It sends nothing, so it is safe to
 * go on for ever: after 1, 2, 5, 10 and 30 s, then every minute. A quiet bus
 * (the G6 switched off) is not a fault and never gets here: the controller
 * stays RUNNING.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* The four driver states, without the driver's header. */
typedef enum {
    CAN_LINK_RUNNING = 0,
    CAN_LINK_BUS_OFF,
    CAN_LINK_RECOVERING,   /* waiting for the bus to go quiet; may last as long as the fault */
    CAN_LINK_STOPPED,      /* recovered, not started yet */
} can_link_state_t;

typedef enum {
    CAN_DO_NOTHING = 0,
    CAN_DO_RECOVER,        /* leave bus-off */
    CAN_DO_START,
} can_recovery_action_t;

/* Up this long before the next fault starts again at the shortest wait. */
#define CAN_RECOVERY_STEADY_MS 60000u

/* Zero-initialise. */
typedef struct {
    bool     down;         /* bus-off seen, waiting for due_ms */
    bool     up;
    uint8_t  tries;
    uint32_t since_ms;     /* down: when the wait began; up: when it came up */
} can_recovery_t;

can_recovery_action_t can_recovery_step(can_recovery_t *r, can_link_state_t state,
                                        uint32_t now_ms);
