/*
 * sim_stubs — fake RV-C bus for the PC simulator.
 *
 * twai_enqueue_dimmer_cmd() applies simple G6A-like load behavior to a local
 * instance table and immediately echoes a DC_DIMMER_STATUS_3 back through
 * ui_on_status(), exercising the same status-driven UI path the firmware
 * uses (commands never touch widgets directly — the echo does).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "bridge_tx.h"
#include "lvgl.h"
#include "panel_config.h"
#include "renogy_solar_protocol.h"   /* RENOGY_CHARGE_* for the fake sweep */
#include "rvc_protocol.h"
#include "state_manager.h"
#include "twai_tasks.h"
#include "ui.h"

#define RAMP_STEP 6      /* level units per LONG_PRESSED_REPEAT (~100 ms) */
#define RAMP_FLOOR 2     /* sim keeps ramped-down loads dimly on, not off */

static uint8_t s_level[256];
static bool    s_on[256];
static uint8_t s_memory[256];   /* last non-zero level, for ON restore */

/* Fake tank table: main/state_manager.c isn't linked into the sim (see
 * CMakeLists.txt), so this stub backs state_manager_get_tank() -- ui.c's
 * tank-status header readout polls it directly, same as the real firmware
 * polls the real state manager. */
static uint8_t s_tank_pct[256];
static bool    s_tank_valid[256];

bool state_manager_bus_healthy(void)
{
    return getenv("SIM_LOST") == NULL;
}

bool state_manager_get_tank(uint8_t instance, uint8_t *percent)
{
    if (!s_tank_valid[instance]) {
        return false;
    }
    *percent = s_tank_pct[instance];
    return true;
}

int board_backlight_set_percent(uint8_t percent)
{
    printf("[sim] board backlight -> %u%% (on/off only on real hw)\n", percent);
    return 0;
}

bool twai_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd,
                             uint8_t level, uint8_t duration)
{
    (void)duration;
    uint8_t *lvl = &s_level[instance];
    bool *on = &s_on[instance];
    const uint8_t memory = s_memory[instance] ? s_memory[instance] : RVC_LEVEL_MAX;

    switch (cmd) {
    case RVC_DIMMER_CMD_TOGGLE:
        *on = !*on;
        *lvl = *on ? memory : 0;
        break;
    case RVC_DIMMER_CMD_ON_DELAY:
    case RVC_DIMMER_CMD_ON_DURATION:
        *on = true;
        *lvl = memory;
        break;
    case RVC_DIMMER_CMD_OFF:
    case RVC_DIMMER_CMD_MEMORY_OFF:
        *on = false;
        *lvl = 0;
        break;
    case RVC_DIMMER_CMD_SET_LEVEL:
        *lvl = level > RVC_LEVEL_MAX ? RVC_LEVEL_MAX : level;
        *on = *lvl > 0;
        break;
    case RVC_DIMMER_CMD_RAMP_UP: {
        *on = true;
        const int next = *lvl + RAMP_STEP;
        *lvl = (uint8_t)(next > (int)RVC_LEVEL_MAX ? (int)RVC_LEVEL_MAX : next);
        break;
    }
    case RVC_DIMMER_CMD_RAMP_DOWN:
        *lvl = (uint8_t)(*lvl < RAMP_STEP + RAMP_FLOOR ? RAMP_FLOOR
                                                       : *lvl - RAMP_STEP);
        break;
    case RVC_DIMMER_CMD_STOP:
    default:
        break;
    }

    if (*on && *lvl > 0) {
        s_memory[instance] = *lvl;
    }

    printf("[bus] CMD inst=%u cmd=%u -> STATUS level=%u on=%d\n",
           instance, cmd, *lvl, *on);
    ui_on_status(instance, *lvl, *on);
    return true;
}

/* Real firmware picks a backend (CAN vs ESP-NOW) at build time via
 * PANEL_HAS_CAN (main/bridge_tx.c). The simulator has only one fake bus,
 * so both roles drive it directly here — good enough to exercise the UI
 * for a PANEL_HAS_CAN=0 panel, but it never actually goes over ESP-NOW. */
bool bridge_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd,
                               uint8_t level, uint8_t duration)
{
    return twai_enqueue_dimmer_cmd(instance, cmd, level, duration);
}

/* Sweeps fake TANK_STATUS readings so the wave gauges and the header's
 * Grey-Black OK/Warn/FULL readout (+ backlight-critical override) are all
 * visible and testable in the simulator without touching real hardware.
 * Instance numbers match panels/mid_coach.h: 0=fresh, 1=black, 2=gray. */
static void tank_sweep_timer_cb(lv_timer_t *t)
{
    (void)t;
    /* SIM_TANK_START_TICK lets a one-off --shot capture jump straight to an
     * interesting point in the sweep (e.g. a FULL/blink frame) without
     * waiting for it in real time. Unset in normal interactive use. */
    static uint32_t tick;
    static bool inited;
    if (!inited) {
        inited = true;
        const char *start = getenv("SIM_TANK_START_TICK");
        if (start != NULL) {
            tick = (uint32_t)atoi(start);
        }
    }
    tick++;

    /* Fresh: slow gentle sweep, always valid, never affects the header. */
    uint8_t fresh_pct = (uint8_t)((tick / 2) % 100);
    s_tank_pct[0] = fresh_pct;
    s_tank_valid[0] = true;
    ui_on_tank_status(0, fresh_pct, true);

    /* Grey/black: slower ramp 0->95 and back, so the run cycles through
     * OK (<80) -> Warn (>=80) -> FULL (>=89) -> back down. */
    uint32_t phase = (tick / 4) % 190;
    uint8_t gb_pct = (uint8_t)(phase <= 95 ? phase : 190 - phase);
    s_tank_pct[2] = gb_pct;
    s_tank_valid[2] = true;
    ui_on_tank_status(2, gb_pct, true);
    s_tank_pct[1] = gb_pct;
    s_tank_valid[1] = true;
    ui_on_tank_status(1, gb_pct, true);
}

/* Sweeps 3 synthetic battery readings so the combined bank readout, its SOC
 * color bands, the direction-aware ETA caption, the F temperature high/low
 * and the "N of M" pack indicator are all exercisable without real BLE.
 *
 * These go in through ui_on_battery_status(), like the gateway's readings.
 * jbd_bms_combine() then runs for real inside ui.c, which is the point: the
 * sim exercises the actual aggregation, not a stand-in for it.
 *
 * The three packs deliberately differ: pack 0 charges, pack 1 discharges on
 * the opposite phase, and pack 2 drops OFFLINE for part of the cycle --
 * that last one is what exercises the shrinking-bank path and the amber
 * "2 of 3" indicator, which is otherwise only reachable by physically
 * powering down a battery on the bench.
 */
static void battery_sweep_timer_cb(lv_timer_t *t)
{
    (void)t;
    /* SIM_BATTERY_START_TICK jumps the sweep to a chosen point, same trick
     * (and same reason) as SIM_TANK_START_TICK above: a --shot capture only
     * runs ~2 s of real time, which is far too short to reach the offline
     * window naturally. Unset in normal interactive use. */
    static uint32_t tick;
    static bool inited;
    if (!inited) {
        inited = true;
        const char *start = getenv("SIM_BATTERY_START_TICK");
        if (start != NULL) {
            tick = (uint32_t)atoi(start);
        }
    }
    tick++;

    const uint32_t phase0 = (tick / 3) % 200;
    const uint8_t pct0 = (uint8_t)(phase0 <= 100 ? phase0 : 200 - phase0);
    ui_battery_pack_t p0 = {
        .slot             = 0,
        .online           = true,
        .soc_percent      = pct0,
        .voltage_v        = 13.2f,
        .current_a        = pct0 < 100 ? 15.0f : 0.0f,
        .residual_ah      = 300.0f * (float)pct0 / 100.0f,
        .full_capacity_ah = 300.0f,
        .temp_valid       = true,
        .temp_min_c       = 24.5f,
        .temp_max_c       = 25.5f,
    };
    ui_on_battery_status(&p0);

    const uint32_t phase1 = (tick / 3 + 100) % 200;
    const uint8_t pct1 = (uint8_t)(phase1 <= 100 ? phase1 : 200 - phase1);
    ui_battery_pack_t p1 = {
        .slot             = 1,
        .online           = true,
        .soc_percent      = pct1,
        .voltage_v        = 12.6f,
        .current_a        = pct1 > 0 ? -8.0f : 0.0f,
        .residual_ah      = 300.0f * (float)pct1 / 100.0f,
        .full_capacity_ah = 300.0f,
        .temp_valid       = true,
        .temp_min_c       = 21.0f,
        .temp_max_c       = 22.0f,
    };
    ui_on_battery_status(&p1);

    /* Offline for roughly a quarter of the sweep. The gateway keeps
     * reporting a pack it has lost the link to, flagged offline, which
     * is exactly what this reproduces -- the panel must show "2 of 3"
     * rather than simply going quiet. */
    ui_battery_pack_t p2 = {
        .slot             = 2,
        .online           = ((tick / 20) % 4) != 3,
        .soc_percent      = 15,
        .voltage_v        = 12.1f,
        .current_a        = 0.0f,
        .residual_ah      = 45.0f,
        .full_capacity_ah = 300.0f,
        .temp_valid       = true,
        .temp_min_c       = 30.0f,
        .temp_max_c       = 31.5f,
    };
    ui_on_battery_status(&p2);
}

/* Fake shore power. Values drift a little, so a capture looks alive. */
static void shore_power_timer_cb(lv_timer_t *t)
{
    (void)t;
    static uint32_t tick;
    tick++;

    const float wobble = (float)(tick % 7) * 0.5f;
    ui_shore_power_t sp = {
        .line_count   = 2,
        .error_code   = 0,
        .frequency_hz = 60.0f,
        .volts = { 118.0f + wobble * 0.2f, 119.0f - wobble * 0.2f },
        .amps  = { 35.0f - wobble,         27.0f + wobble },
    };
    /* SIM_SHORE=<lines>,<error>,<volts>,<amps> pins line 1 and the fault code. */
    const char *pin = getenv("SIM_SHORE");
    unsigned lines, err;
    if (pin != NULL &&
        sscanf(pin, "%u,%u,%f,%f", &lines, &err, &sp.volts[0], &sp.amps[0]) == 4) {
        sp.line_count = (uint8_t)lines;
        sp.error_code = (uint8_t)err;
    }
    sp.watts[0] = sp.volts[0] * sp.amps[0];
    sp.watts[1] = sp.volts[1] * sp.amps[1];
    ui_on_shore_power(&sp);
}

/*
 * Fake solar readings.
 *
 * Sweeps through a plausible day rather than sitting on one value: PV output
 * rises and falls, and the charging state follows it (boost while there is
 * real current, float once it tails off, off in the dark). That is what
 * exercises the state colouring and the "0 W because it is dark" vs "0 W
 * because it is full" distinction the widget exists to show.
 *
 * SIM_SOLAR_START_TICK=<n> jumps the sweep to a chosen point -- same trick
 * and same reason as SIM_TANK_START_TICK, since a --shot capture only runs
 * about 2 s of real time and would never reach the dark end naturally.
 */
static void solar_sweep_timer_cb(lv_timer_t *t)
{
    (void)t;
    static uint32_t tick = UINT32_MAX;
    if (tick == UINT32_MAX) {
        const char *env = getenv("SIM_SOLAR_START_TICK");
        tick = (env != NULL) ? (uint32_t)atoi(env) : 0;
    }
    tick++;

    /* 0..100..0 over the cycle: a day's arc, compressed. */
    const uint32_t phase = tick % 120u;
    const float frac = (phase < 60u) ? (float)phase / 60.0f
                                     : (float)(120u - phase) / 60.0f;

    ui_solar_status_t sol = {
        .online            = true,
        .battery_soc       = 100,
        .battery_volts     = 13.2f + frac * 1.5f,
        .pv_volts          = frac > 0.02f ? 17.0f + frac * 4.0f : 0.0f,
        .pv_amps           = frac * 5.2f,
        .temp_valid        = true,
        .controller_temp_f = 95.0f + frac * 30.0f,
        .battery_temp_f    = 88.0f + frac * 20.0f,
    };
    sol.pv_watts = sol.pv_volts * sol.pv_amps;

    if (sol.pv_amps > 2.0f) {
        sol.charge_state = RENOGY_CHARGE_BOOST;
    } else if (sol.pv_amps > 0.1f) {
        sol.charge_state = RENOGY_CHARGE_FLOATING;
    } else {
        sol.charge_state = RENOGY_CHARGE_DEACTIVATED;
    }

    ui_on_solar_status(&sol);
}

#if PANEL_HAS_THERMOSTAT
/*
 * Fake thermostat. bridge_enqueue_hvac_change() changes the local table and
 * the sweep reports it back through ui_on_hvac_status(), so a tap shows as
 * pending until the "thermostat" confirms it, as on the coach.
 */
static easytouch_status_t s_hvac;
static bool               s_hvac_init;

static void hvac_ensure_init(void)
{
    if (s_hvac_init) {
        return;
    }
    s_hvac_init = true;
    strcpy(s_hvac.serial, "355003525");
    s_hvac.zone_count = 3;
    s_hvac.present_mask = 0x07;
    /* Front cool, Mid Coach heat-pump, Rear aqua-hot -- one of each family. */
    const struct { uint8_t mode, cool, heat, inside; } z[3] = {
        { EASYTOUCH_MODE_COOL, 74, 68, 78 },
        { EASYTOUCH_MODE_HEAT, 76, 70, 69 },
        { EASYTOUCH_MODE_AQUA_HOT, 78, 66, 64 },
    };
    for (uint8_t i = 0; i < 3; i++) {
        easytouch_zone_t *zz = &s_hvac.zones[i];
        zz->present = true;
        zz->mode = z[i].mode;
        zz->current_mode = EASYTOUCH_CURRENT_IDLE;
        zz->inside_f = (int8_t)z[i].inside;
        zz->cool_sp = z[i].cool;
        zz->heat_sp = z[i].heat;
        zz->cool_fan = EASYTOUCH_FAN_AUTO;
        zz->heat_fan = EASYTOUCH_FAN_AUTO;
        zz->auto_fan = EASYTOUCH_FAN_AUTO;
        zz->fan_only = EASYTOUCH_FAN_LOW;
    }
}

/* Stands in for bridge_tx.c's bridge_enqueue_hvac_change() (which the sim
 * does not compile -- sim_stubs.c owns the bridge_* entry points). */
bool bridge_enqueue_hvac_change(const easytouch_change_t *c)
{
    hvac_ensure_init();
    if (c == NULL || c->zone >= 3) {
        return false;
    }
    if (getenv("SIM_HVAC_SILENT") != NULL) {
        return true;   /* sent, never confirmed: the pending colours */
    }
    easytouch_zone_t *zz = &s_hvac.zones[c->zone];
    if (c->set_mode)    zz->mode = c->mode;
    if (c->set_cool_sp) zz->cool_sp = c->cool_sp;
    if (c->set_heat_sp) zz->heat_sp = c->heat_sp;
    printf("[hvac] change zone %u -> mode %u cool %u heat %u\n",
           c->zone, zz->mode, zz->cool_sp, zz->heat_sp);
    ui_on_hvac_status(&s_hvac, true);
    return true;
}

static void hvac_sweep_timer_cb(lv_timer_t *t)
{
    (void)t;
    hvac_ensure_init();
    static uint32_t tick;
    tick++;

    /* Drift the inside temps a little and toggle the call-for indicators so
     * the "cooling"/"heating" text and colours are visible in a capture. */
    for (uint8_t i = 0; i < 3; i++) {
        easytouch_zone_t *zz = &s_hvac.zones[i];
        zz->inside_f = (int8_t)(64 + ((tick / 4 + i * 5) % 18));
        if (zz->mode == EASYTOUCH_MODE_COOL) {
            zz->current_mode = (zz->inside_f > zz->cool_sp) ? EASYTOUCH_CURRENT_COOLING
                                                           : EASYTOUCH_CURRENT_IDLE;
        } else if (zz->mode == EASYTOUCH_MODE_HEAT || zz->mode == EASYTOUCH_MODE_AQUA_HOT) {
            zz->current_mode = (zz->inside_f < zz->heat_sp) ? EASYTOUCH_CURRENT_HEATING
                                                           : EASYTOUCH_CURRENT_IDLE;
        } else {
            zz->current_mode = EASYTOUCH_CURRENT_IDLE;
        }
    }
    ui_on_hvac_status(&s_hvac, true);
}
#endif /* PANEL_HAS_THERMOSTAT */

/* Stands in for bridge_tx.c's bridge_enqueue_valve_cmd() (the sim does not
 * compile bridge_tx.c). No valve node here -- flip the reported position and
 * echo it straight back through ui_on_valve_status(), the same entry point a
 * real espnow_valve_status_msg_t takes. OPEN / CLOSE are instantaneous here;
 * the
 * two-tap rule (valve_tap.c) is the panel's own and runs for real. */
/* SIM_VALVE_SILENT=1: commands go out and nobody answers -- what a panel
 * sees before the valve node has ever been heard. */
static bool valve_silent(void)
{
    const char *e = getenv("SIM_VALVE_SILENT");
    return e != NULL && e[0] == '1';
}

static uint8_t s_valve_pos[2];

static void valve_resync_timer_cb(lv_timer_t *t)
{
    (void)t;
    for (uint8_t v = 0; v < 2; v++) {
        const ui_valve_status_t vs = { .valve = v, .position = s_valve_pos[v] };
        ui_on_valve_status(&vs);
    }
}

bool bridge_enqueue_valve_cmd(uint8_t valve, uint8_t action)
{
    if (valve >= 2) {
        return false;
    }
    if (valve_silent()) {
        printf("[valve] %s valve %u (no reply)\n", action == 1u ? "OPEN" : "CLOSE", valve);
        return true;
    }
    const ui_valve_status_t vs = {
        .valve = valve,
        .position = (action == 1u /* BRIDGE_VALVE_ACTION_OPEN */) ? 2u /* OPEN */
                                                                  : 1u /* CLOSED */,
    };
    s_valve_pos[valve] = vs.position;
    printf("[valve] %s valve %u\n", vs.position == 2u ? "OPEN" : "CLOSE", valve);
    ui_on_valve_status(&vs);
    return true;
}

/* The gateway repeats the lights every 30 s; the wireless panel relies on it. */
static void light_resync_timer_cb(lv_timer_t *t)
{
    (void)t;
    for (unsigned i = 13; i <= 46; i++) {   /* the coach's light instances */
        ui_on_status((uint8_t)i, s_level[i], s_on[i]);
    }
}

#if PANEL_HAS_UPDATE_NET
/*
 * Pretend services hub (#140 step 5): answers NET_CMD at once and repeats its
 * state every 5 s. SIM_HUB=on starts with the network on, SIM_HUB=none with no
 * hub at all (the card's NOT HEARD state).
 */
static bool s_hub_on;
static uint32_t s_hub_on_ms;

static void hub_state_timer_cb(lv_timer_t *t)
{
    (void)t;
    const uint32_t left_ms = 60u * 60000u - (lv_tick_get() - s_hub_on_ms);
    ui_on_update_net_state(s_hub_on, false, s_hub_on ? (uint16_t)((left_ms + 59999u) / 60000u) : 0u);
}

bool bridge_enqueue_update_net(bool on)
{
    const char *hub = getenv("SIM_HUB");
    printf("[hub] update network %s%s\n", on ? "ON" : "OFF",
           hub != NULL && strcmp(hub, "none") == 0 ? " (no hub)" : "");
    if (hub != NULL && strcmp(hub, "none") == 0) {
        return true;
    }
    s_hub_on = on;
    s_hub_on_ms = lv_tick_get();
    hub_state_timer_cb(NULL);
    return true;
}

/*
 * Pretend pairing (#154): ADD opens a 2-minute window; 3 s later a "phone"
 * asks and the code shows; 8 s after that it is paired. SIM_PAIRED=<n> sets how
 * many are paired at start (default 2); SIM_PAIR_RESULT=failed|timeout|full
 * ends the attempt that way instead; SIM_PAIR_HOLD=1 keeps the code on screen.
 */
static uint8_t  s_pair_state;
static uint8_t  s_pair_count = 2;
static uint16_t s_pair_req;
static uint32_t s_pair_ms;

static void pair_report(void)
{
    const uint32_t d = lv_tick_get() - s_pair_ms;
    const uint8_t secs = (s_pair_state == 1u || s_pair_state == 2u) && d < 120000u
                             ? (uint8_t)((120000u - d + 999u) / 1000u) : 0u;
    ui_on_pair_state(s_pair_state, secs, s_pair_count, 6, s_pair_req,
                     s_pair_state == 2u ? 482915u : 0u);
}

static void pair_timer_cb(lv_timer_t *t)
{
    (void)t;
    const uint32_t d = lv_tick_get() - s_pair_ms;
    const char *res = getenv("SIM_PAIR_RESULT");
    if (s_pair_state == 1u && d >= 3000u) {
        s_pair_state = 2u;
    } else if (s_pair_state == 2u && d >= 11000u && getenv("SIM_PAIR_HOLD") == NULL) {
        if (res != NULL && strcmp(res, "failed") == 0) {
            s_pair_state = 4u;
        } else if (res != NULL && strcmp(res, "timeout") == 0) {
            s_pair_state = 5u;
        } else {
            s_pair_state = 3u;
            s_pair_count++;
        }
    }
    pair_report();
}

bool bridge_enqueue_pair(uint8_t action, uint16_t req)
{
    const char *hub = getenv("SIM_HUB");
    printf("[hub] pairing action %u req %u\n", action, req);
    if (hub != NULL && strcmp(hub, "none") == 0) {
        return true;
    }
    if (req != s_pair_req) {
        s_pair_req = req;
        s_pair_ms = lv_tick_get();
        const char *res = getenv("SIM_PAIR_RESULT");
        if (action == 1u) {
            s_pair_state = (s_pair_count >= 6u || (res != NULL && strcmp(res, "full") == 0)) ? 6u : 1u;
        } else if (action == 2u) {
            s_pair_state = 0u;
        } else if (action == 3u) {
            s_pair_state = 0u;
            s_pair_count = 0u;
        }
    }
    pair_report();
    return true;
}
#endif

/* Called from main_sim to make the screen look alive at startup. */
void sim_seed_demo_state(void)
{
    /* SIM_LOST=1: nothing is heard, so every readout must say so. */
    if (getenv("SIM_LOST") != NULL) {
        return;
    }
    const struct { uint8_t inst, lvl; } seed[] = {
        { 25, 150 }, { 33, 200 }, { 30, 120 }, { 31, 120 },
    };
    for (unsigned i = 0; i < sizeof(seed) / sizeof(seed[0]); i++) {
        s_level[seed[i].inst] = seed[i].lvl;
        s_on[seed[i].inst] = true;
        s_memory[seed[i].inst] = seed[i].lvl;
        ui_on_status(seed[i].inst, seed[i].lvl, true);
    }

    lv_timer_create(light_resync_timer_cb, 30000, NULL);
    lv_timer_create(tank_sweep_timer_cb, 500, NULL);
    lv_timer_create(battery_sweep_timer_cb, 500, NULL);
    lv_timer_create(shore_power_timer_cb, 500, NULL);
    lv_timer_create(solar_sweep_timer_cb, 500, NULL);
#if PANEL_HAS_THERMOSTAT
    lv_timer_create(hvac_sweep_timer_cb, 500, NULL);
    hvac_sweep_timer_cb(NULL);   /* prime it so a --shot has data at t=0 */
#endif
    /* Prime both valves CLOSED so the screen-2 buttons read closed at t=0
     * instead of stale/unknown, matching the valve node's assume-closed
     * boot default. */
    for (uint8_t v = 0; v < 2 && !valve_silent(); v++) {
        /* SIM_VALVE_POS=<0|1|2> pins the grey one: 0 is a close that failed. */
        const char *pin = getenv("SIM_VALVE_POS");
        s_valve_pos[v] = pin != NULL && v == 0 ? (uint8_t)atoi(pin) : 1u /* CLOSED */;
        const ui_valve_status_t vs = { .valve = v, .position = s_valve_pos[v] };
        ui_on_valve_status(&vs);
    }
#if PANEL_HAS_UPDATE_NET
    {
        const char *hub = getenv("SIM_HUB");
        if (hub == NULL || strcmp(hub, "none") != 0) {
            s_hub_on = hub != NULL && strcmp(hub, "on") == 0;
            s_hub_on_ms = lv_tick_get() - 2u * 60000u;   /* as if turned on 2 min ago */
            lv_timer_create(hub_state_timer_cb, 5000, NULL);
            hub_state_timer_cb(NULL);
            const char *paired = getenv("SIM_PAIRED");
            if (paired != NULL) {
                s_pair_count = (uint8_t)atoi(paired);
            }
            lv_timer_create(pair_timer_cb, 1000, NULL);
            pair_report();
        }
    }
#endif
    /* The node repeats its status every 15 s; SIM_VALVE_DIES=1 stops that. */
    if (!valve_silent() && getenv("SIM_VALVE_DIES") == NULL) {
        lv_timer_create(valve_resync_timer_cb, 15000, NULL);
    }
}
