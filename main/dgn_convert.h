/*
 * dgn_convert -- the gateway's custom DGNs (0FFC0-0FFCF, components/
 * firefly_dgn) turned into the UI's own structs (#98 step B, issue #115).
 *
 * Pure C, no ESP or LVGL dependency, host-tested in main/host_test/. Several
 * DGNs carry pieces of one UI reading -- a pack's live values and its detail,
 * the two shore lines and the pedestal, the two solar frames -- so the
 * converter keeps the latest of each and emits a whole UI struct whenever a
 * piece arrives. dgn_rx.c owns the task and calls the UI.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui.h"

#define DGN_CONV_PACKS 3u

typedef struct {
    struct {
        bool  have_detail;
        float residual_ah;
        float full_ah;
        float temp_min_c;
        float temp_max_c;
    } pack[DGN_CONV_PACKS];

    struct {
        bool  seen;
        float volts, amps, watts, hz;
    } line[2];
    uint8_t pedestal_lines;   /* 0 until the pedestal DGN is seen */
    uint8_t pedestal_error;

    bool  have_solar_a, have_solar_b;
    bool  solar_online;
    uint8_t solar_charge_state, solar_soc;
    float solar_batt_v, solar_pv_v;
    float solar_pv_a, solar_pv_w, solar_ctrl_f, solar_batt_f;

    /* Thermostat: rebuilt zone by zone, the same shape hvac_panel's client
     * produced, so the widget cannot tell the difference. */
    easytouch_status_t hvac;
} dgn_conv_t;

typedef enum {
    DGN_CONV_NONE = 0,
    DGN_CONV_BATTERY,   /* out->battery is valid */
    DGN_CONV_SHORE,     /* out->shore is valid */
    DGN_CONV_SOLAR,     /* out->solar is valid */
    DGN_CONV_HVAC,      /* out->hvac is valid; out->hvac_valid says whether any zone is live */
    DGN_CONV_VALVE,     /* out->valve is valid; position 0 = unknown */
    DGN_CONV_VALVE_LOST, /* the gateway no longer hears the valve node; out->valve.valve only */
} dgn_conv_kind_t;

typedef struct {
    ui_battery_pack_t battery;
    ui_shore_power_t  shore;
    ui_solar_status_t solar;
    easytouch_status_t hvac;
    bool              hvac_valid;
    ui_valve_status_t valve;
} dgn_conv_out_t;

void dgn_conv_init(dgn_conv_t *c);

/* Feeds one frame. Returns what (if anything) is now ready in *out.
 * Frames outside 0FFC0-0FFCF, malformed ones and kinds this panel does not
 * display return DGN_CONV_NONE. */
dgn_conv_kind_t dgn_conv_feed(dgn_conv_t *c, uint32_t dgn, const uint8_t *data, uint8_t dlc,
                              dgn_conv_out_t *out);
