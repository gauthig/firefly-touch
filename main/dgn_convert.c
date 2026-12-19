/*
 * dgn_convert -- see dgn_convert.h.
 */
#include "dgn_convert.h"

#include <math.h>
#include <string.h>

#include "firefly_dgn.h"

/* The codec reports "not available" as NAN; the UI structs carry plain
 * numbers and an online/valid flag, so a missing value becomes 0. */
static float num(float v)
{
    return isfinite(v) ? v : 0.0f;
}

void dgn_conv_init(dgn_conv_t *c)
{
    memset(c, 0, sizeof(*c));
}

static dgn_conv_kind_t emit_shore(const dgn_conv_t *c, dgn_conv_out_t *out)
{
    ui_shore_power_t sp = { 0 };
    uint8_t lines = c->pedestal_lines;
    if (lines == 0) {
        lines = c->line[1].seen ? 2u : 1u;   /* no pedestal yet: what we have seen */
    }
    sp.line_count = lines > 2 ? 2u : lines;
    sp.error_code = c->pedestal_error;
    sp.frequency_hz = c->line[0].seen ? num(c->line[0].hz) : num(c->line[1].hz);
    for (int i = 0; i < 2; i++) {
        if (c->line[i].seen) {
            sp.volts[i] = num(c->line[i].volts);
            sp.amps[i] = num(c->line[i].amps);
            sp.watts[i] = num(c->line[i].watts);
        }
    }
    out->shore = sp;
    return DGN_CONV_SHORE;
}

static dgn_conv_kind_t emit_solar(const dgn_conv_t *c, dgn_conv_out_t *out)
{
    const ui_solar_status_t s = {
        .online = c->solar_online,
        .charge_state = c->solar_charge_state,
        .battery_soc = c->solar_soc,
        .battery_volts = c->solar_batt_v,
        .pv_volts = c->solar_pv_v,
        .pv_amps = c->solar_pv_a,
        .pv_watts = c->solar_pv_w,
        /* Same rule as the ESP-NOW path: temperatures only mean something
         * with a live controller, and only once SOLAR_B has supplied them. */
        .temp_valid = c->solar_online && c->have_solar_b,
        .controller_temp_f = c->solar_ctrl_f,
        .battery_temp_f = c->solar_batt_f,
    };
    out->solar = s;
    return DGN_CONV_SOLAR;
}

static dgn_conv_kind_t emit_hvac(dgn_conv_t *c, dgn_conv_out_t *out)
{
    easytouch_status_t *s = &c->hvac;
    uint8_t mask = 0, n = 0;
    bool active = false;
    for (uint8_t i = 0; i < EASYTOUCH_MAX_ZONES; i++) {
        if (s->zones[i].present) {
            mask |= (uint8_t)(1u << i);
            n++;
            active |= s->zones[i].current_mode != EASYTOUCH_CURRENT_IDLE;
        }
    }
    s->present_mask = mask;
    s->zone_count = n;
    s->system_active = active;
    out->hvac = *s;
    out->hvac_valid = n > 0;
    return DGN_CONV_HVAC;
}

dgn_conv_kind_t dgn_conv_feed(dgn_conv_t *c, uint32_t dgn, const uint8_t *data, uint8_t dlc,
                              dgn_conv_out_t *out)
{
    if (c == NULL || data == NULL || out == NULL || !fdgn_is_ours(dgn)) {
        return DGN_CONV_NONE;
    }

    if (dgn == FDGN_BATT_PACK1 || dgn == FDGN_BATT_PACK2 || dgn == FDGN_BATT_PACK3) {
        fdgn_batt_pack_t p;
        if (!fdgn_decode_batt_pack(data, dlc, &p) || p.pack < 1 || p.pack > DGN_CONV_PACKS ||
            fdgn_pack_dgn(p.pack) != dgn) {
            return DGN_CONV_NONE;
        }
        const uint8_t i = (uint8_t)(p.pack - 1u);
        const bool online = p.online && isfinite(p.volts);
        const ui_battery_pack_t b = {
            .slot = i,
            .online = online,
            .soc_percent = (p.soc_pct == FDGN_U8_NA) ? 0u : p.soc_pct,
            .voltage_v = num(p.volts),
            .current_a = num(p.amps),
            .residual_ah = c->pack[i].have_detail ? c->pack[i].residual_ah : 0.0f,
            .full_capacity_ah = c->pack[i].have_detail ? c->pack[i].full_ah : 0.0f,
            .temp_valid = online && p.temps_valid && c->pack[i].have_detail,
            .temp_min_c = c->pack[i].temp_min_c,
            .temp_max_c = c->pack[i].temp_max_c,
        };
        out->battery = b;
        return DGN_CONV_BATTERY;
    }

    switch (dgn) {
    case FDGN_HVAC_STATUS: {
        fdgn_hvac_status_t h;
        if (!fdgn_decode_hvac_status(data, dlc, &h) || h.zone >= EASYTOUCH_MAX_ZONES) {
            return DGN_CONV_NONE;
        }
        easytouch_zone_t *z = &c->hvac.zones[h.zone];
        /* A zone the gateway has not read recently is shown as missing, so
         * the widget greys it rather than offering controls on stale data. */
        z->present = h.present && h.fresh;
        z->mode = h.mode;
        z->current_mode = h.current_mode;
        z->inside_f = (h.inside_f == FDGN_S8_NA) ? 0 : h.inside_f;
        z->cool_sp = h.cool_sp_f;
        z->heat_sp = h.heat_sp_f;
        /* The selected mode's fan, until HVAC_EXTRAS supplies all four. */
        switch (h.mode) {
        case EASYTOUCH_MODE_COOL:     z->cool_fan = h.fan; break;
        case EASYTOUCH_MODE_HEAT:
        case EASYTOUCH_MODE_AQUA_HOT: z->heat_fan = h.fan; break;
        case EASYTOUCH_MODE_AUTO:     z->auto_fan = h.fan; break;
        case EASYTOUCH_MODE_FAN:      z->fan_only = h.fan; break;
        default: break;
        }
        return emit_hvac(c, out);
    }

    case FDGN_HVAC_EXTRAS: {
        fdgn_hvac_extras_t x;
        if (!fdgn_decode_hvac_extras(data, dlc, &x) || x.zone >= EASYTOUCH_MAX_ZONES) {
            return DGN_CONV_NONE;
        }
        easytouch_zone_t *z = &c->hvac.zones[x.zone];
        z->auto_heat_sp = x.auto_heat_sp_f;
        z->auto_cool_sp = x.auto_cool_sp_f;
        z->fan_only = x.fan_only;
        z->cool_fan = x.cool_fan;
        z->heat_fan = x.heat_fan;
        z->auto_fan = x.auto_fan;
        return DGN_CONV_NONE;   /* the next status frame carries it */
    }

    case FDGN_PACK_DETAIL: {
        fdgn_pack_detail_t d;
        if (!fdgn_decode_pack_detail(data, dlc, &d) || d.pack < 1 || d.pack > DGN_CONV_PACKS) {
            return DGN_CONV_NONE;
        }
        const uint8_t i = (uint8_t)(d.pack - 1u);
        c->pack[i].have_detail = true;
        c->pack[i].residual_ah = num(d.residual_ah);
        c->pack[i].full_ah = num(d.full_ah);
        c->pack[i].temp_min_c = num(d.temp_min_c);
        c->pack[i].temp_max_c = num(d.temp_max_c);
        return DGN_CONV_NONE;   /* the next pack frame carries it to the UI */
    }

    case FDGN_SHORE_LINE: {
        fdgn_shore_line_t l;
        if (!fdgn_decode_shore_line(data, dlc, &l) || l.line > 1) {
            return DGN_CONV_NONE;
        }
        c->line[l.line].seen = true;
        c->line[l.line].volts = l.volts;
        c->line[l.line].amps = l.amps;
        c->line[l.line].watts = l.watts;
        c->line[l.line].hz = l.hz;
        return emit_shore(c, out);
    }

    case FDGN_SHORE_PEDESTAL: {
        fdgn_shore_pedestal_t p;
        if (!fdgn_decode_shore_pedestal(data, dlc, &p) || p.line_count < 1 || p.line_count > 2) {
            return DGN_CONV_NONE;
        }
        c->pedestal_lines = p.line_count;
        c->pedestal_error = p.error_code;
        if (p.line_count == 1) {
            c->line[1].seen = false;   /* a 30 A pedestal: drop any stale L2 */
        }
        return DGN_CONV_NONE;   /* the next line frame carries it */
    }

    case FDGN_SOLAR_A: {
        fdgn_solar_a_t a;
        if (!fdgn_decode_solar_a(data, dlc, &a)) {
            return DGN_CONV_NONE;
        }
        c->have_solar_a = true;
        c->solar_online = a.online && isfinite(a.battery_volts);
        c->solar_charge_state = (a.charge_state == FDGN_U8_NA) ? 0u : a.charge_state;
        c->solar_soc = (a.battery_soc_pct == FDGN_U8_NA) ? 0u : a.battery_soc_pct;
        c->solar_batt_v = num(a.battery_volts);
        c->solar_pv_v = num(a.pv_volts);
        if (!c->solar_online) {
            c->have_solar_b = false;   /* B's numbers belong to the last live reading */
            c->solar_pv_a = c->solar_pv_w = 0.0f;
        }
        return emit_solar(c, out);
    }

    case FDGN_SOLAR_B: {
        fdgn_solar_b_t b;
        if (!fdgn_decode_solar_b(data, dlc, &b) || !c->have_solar_a) {
            return DGN_CONV_NONE;   /* B alone cannot say whether the controller is up */
        }
        c->have_solar_b = isfinite(b.pv_watts);
        c->solar_pv_a = num(b.pv_amps);
        c->solar_pv_w = num(b.pv_watts);
        c->solar_ctrl_f = num(b.controller_temp_f);
        c->solar_batt_f = num(b.battery_temp_f);
        return emit_solar(c, out);
    }

    case FDGN_VALVE_STATUS: {
        fdgn_valve_status_t v;
        if (!fdgn_decode_valve_status(data, dlc, &v)) {
            return DGN_CONV_NONE;
        }
        /* The gateway has lost the valve node. That is no news: the panel's
         * last reading ages out and it shows the node as offline. */
        if (!v.node_fresh) {
            return DGN_CONV_NONE;
        }
        out->valve.valve = v.valve;
        out->valve.position = v.position;
        return DGN_CONV_VALVE;
    }

    default:
        return DGN_CONV_NONE;   /* bank, heartbeat, commands: not shown here */
    }
}
