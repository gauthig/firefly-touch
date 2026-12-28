#include "light_timer.h"

#include <string.h>

static void reset(light_timer_t *t)
{
    memset(t, 0, sizeof(*t));
}

light_timer_action_t light_timer_step(light_timer_t *t, bool on, uint32_t now_ms,
                                      uint32_t limit_ms)
{
    if (limit_ms == 0u || !on) {
        reset(t);
        return LIGHT_TIMER_NONE;
    }
    if (!t->counting) {
        t->counting = true;
        t->on_since_ms = now_ms;
        t->tries = 0u;
        return LIGHT_TIMER_NONE;
    }
    if (now_ms - t->on_since_ms < limit_ms) {
        return LIGHT_TIMER_NONE;
    }
    if (t->tries > 0u && now_ms - t->last_try_ms < LIGHT_TIMER_RETRY_MS) {
        return LIGHT_TIMER_NONE;   /* waiting for the status to confirm */
    }
    if (t->tries >= LIGHT_TIMER_TRIES) {
        t->on_since_ms = now_ms;
        t->tries = 0u;
        return LIGHT_TIMER_GAVE_UP;
    }
    t->tries++;
    t->last_try_ms = now_ms;
    return LIGHT_TIMER_SEND_OFF;
}

uint32_t light_timer_on_ms(const light_timer_t *t, uint32_t now_ms)
{
    return t->counting ? now_ms - t->on_since_ms : 0u;
}
