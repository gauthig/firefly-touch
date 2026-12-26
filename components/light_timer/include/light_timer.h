/*
 * light_timer -- turns off a light that has been on longer than a limit (#109,
 * the cargo-bay lights). Pure C, no ESP dependencies, host-tested.
 *
 * Fed from the load's real status, not from our own commands, so a light
 * switched on at the wall or from the Firefly app is counted too. The count
 * starts when the light is first seen on and restarts on every off -> on.
 *
 * Once the limit is reached the caller sends OFF and keeps calling with the
 * status it hears: OFF is tried up to LIGHT_TIMER_TRIES times,
 * LIGHT_TIMER_RETRY_MS apart. If the light is still on after that, the count
 * starts again, so a load that refuses OFF is tried again one limit later
 * instead of every few seconds.
 *
 * Times are uint32_t milliseconds and compared by subtraction, so they stay
 * right across the 49.7-day wrap (#131).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LIGHT_TIMER_TRIES     3u
#define LIGHT_TIMER_RETRY_MS  2000u

typedef enum {
    LIGHT_TIMER_NONE = 0,
    LIGHT_TIMER_SEND_OFF,   /* send one OFF now */
    LIGHT_TIMER_GAVE_UP,    /* OFF did not take; counting again from now */
} light_timer_action_t;

typedef struct {
    bool     counting;
    uint8_t  tries;
    uint32_t on_since_ms;
    uint32_t last_try_ms;
} light_timer_t;

/*
 * Call at least once a second with the light's current status. A limit of 0
 * turns the timer off. Returns what to do now.
 */
light_timer_action_t light_timer_step(light_timer_t *t, bool on, uint32_t now_ms,
                                      uint32_t limit_ms);

/* How long the light has been on, 0 if it is off or not counted. */
uint32_t light_timer_on_ms(const light_timer_t *t, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
