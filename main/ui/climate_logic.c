#include "climate_logic.h"

#include <stddef.h>

typedef enum { SP_NONE, SP_COOL, SP_HEAT } sp_field_t;

static sp_field_t sp_field(uint8_t mode)
{
    switch (mode) {
    case EASYTOUCH_MODE_COOL:     return SP_COOL;
    case EASYTOUCH_MODE_HEAT:
    case EASYTOUCH_MODE_AQUA_HOT: return SP_HEAT;
    default:                      return SP_NONE;
    }
}

static uint8_t reported_sp(const climate_zone_t *z, sp_field_t f)
{
    return f == SP_COOL ? z->last.cool_sp : z->last.heat_sp;
}

uint8_t climate_mode(const climate_zone_t *z)
{
    return z->mode_pending ? z->mode : z->last.mode;
}

bool climate_setpoint(const climate_zone_t *z, uint8_t *f)
{
    const sp_field_t field = sp_field(climate_mode(z));
    if (field == SP_NONE) {
        return false;
    }
    *f = z->sp_pending ? z->sp : reported_sp(z, field);
    return true;
}

bool climate_pending(const climate_zone_t *z)
{
    return z->mode_pending || z->sp_pending;
}

static void send_mode(climate_t *c, uint8_t zone, uint32_t now)
{
    climate_zone_t *z = &c->zone[zone];
    const easytouch_change_t ch = { .zone = zone, .set_mode = true, .mode = z->mode };
    z->mode_sent_ms = now;
    c->send(&ch);
}

static void send_sp(climate_t *c, uint8_t zone, uint32_t now)
{
    climate_zone_t *z = &c->zone[zone];
    easytouch_change_t ch = { .zone = zone };
    if (sp_field(climate_mode(z)) == SP_COOL) {
        ch.set_cool_sp = true;
        ch.cool_sp = z->sp;
    } else {
        ch.set_heat_sp = true;
        ch.heat_sp = z->sp;
    }
    z->sp_sent = true;
    z->sp_sent_ms = now;
    c->send(&ch);
}

void climate_status(climate_t *c, const easytouch_status_t *st, bool valid, uint32_t now)
{
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        climate_zone_t *z = &c->zone[i];
        z->valid = valid && st != NULL && st->zones[i].present;
        if (z->valid) {
            z->last = st->zones[i];
        }
        if (z->mode_pending && ((z->valid && z->last.mode == z->mode) ||
                                now - z->mode_ms > CLIMATE_PENDING_MS)) {
            z->mode_pending = false;
        }
        if (z->sp_pending) {
            const sp_field_t f = sp_field(climate_mode(z));
            /* A set point still inside its debounce has not been sent, so a
             * status that happens to match it confirms nothing. */
            if (f == SP_NONE || now - z->sp_ms > CLIMATE_PENDING_MS ||
                (z->valid && z->sp_sent && reported_sp(z, f) == z->sp)) {
                z->sp_pending = false;
            }
        }
    }
}

void climate_pick_mode(climate_t *c, uint8_t zone, uint8_t mode, uint32_t now)
{
    if (zone >= CLIMATE_ZONES || !c->zone[zone].valid) {
        return;
    }
    climate_zone_t *z = &c->zone[zone];
    z->mode_pending = true;
    z->mode = mode;
    z->mode_ms = now;
    /* The new mode may use the other set point, so drop an unsent one. */
    z->sp_pending = false;
    send_mode(c, zone, now);
}

void climate_pick_mode_all(climate_t *c, uint8_t mode, uint32_t now)
{
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        climate_pick_mode(c, i, mode, now);
    }
}

void climate_bump(climate_t *c, uint8_t zone, int delta, uint32_t now)
{
    uint8_t cur;
    if (zone >= CLIMATE_ZONES || !c->zone[zone].valid ||
        !climate_setpoint(&c->zone[zone], &cur)) {
        return;
    }
    climate_zone_t *z = &c->zone[zone];
    int v = (int)cur + delta;
    if (v < CLIMATE_SP_MIN_F) v = CLIMATE_SP_MIN_F;
    if (v > CLIMATE_SP_MAX_F) v = CLIMATE_SP_MAX_F;
    z->sp = (uint8_t)v;
    z->sp_pending = true;
    z->sp_sent = false;
    z->sp_ms = now;
}

void climate_tick(climate_t *c, uint32_t now)
{
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        const climate_zone_t *z = &c->zone[i];
        if (z->mode_pending && now - z->mode_ms <= CLIMATE_PENDING_MS &&
            now - z->mode_sent_ms >= CLIMATE_RESEND_MS) {
            send_mode(c, i, now);
        }
        if (z->sp_pending && now - z->sp_ms <= CLIMATE_PENDING_MS &&
            (z->sp_sent ? now - z->sp_sent_ms >= CLIMATE_RESEND_MS
                        : now - z->sp_ms >= CLIMATE_DEBOUNCE_MS)) {
            send_sp(c, i, now);
        }
    }
}

bool climate_any_valid(const climate_t *c)
{
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        if (c->zone[i].valid) {
            return true;
        }
    }
    return false;
}

bool climate_all_in(const climate_t *c, uint8_t mode)
{
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        if (c->zone[i].valid && climate_mode(&c->zone[i]) != mode) {
            return false;
        }
    }
    return climate_any_valid(c);
}
