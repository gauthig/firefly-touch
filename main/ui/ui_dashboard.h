/*
 * ui_dashboard — main_cabinet's home dashboard and coloured tanks screen
 * (#119). ui.c owns the data (its caches and staleness rules); this file only
 * lays things out and paints what ui.c hands it once a second.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "easytouch_protocol.h"
#include "panel_def.h"
#include "ui_dimmer_button.h"
#include "ui_valve_card.h"

typedef struct {
    /* fresh, grey, black */
    bool    tank_valid[3];
    uint8_t tank_pct[3];

    bool    bank_valid;
    uint8_t soc;
    float   volts;
    float   amps;
    float   hours;          /* INFINITY when idle */
    uint8_t packs;
    uint8_t packs_configured;

    bool    shore_valid;
    uint8_t shore_lines;
    float   shore_volts;
    float   shore_amps[2];

    bool    solar_valid;
    float   solar_watts;

    bool                      hvac_valid;
    const easytouch_status_t *hvac;
    const char *const        *zone_names;   /* 3 entries */
} ui_dash_data_t;

/* Screen 0. `defs` are the tiles (PANEL_BUTTONS); their widgets go to out[]. */
void ui_dashboard_build(lv_obj_t *pane, const panel_btn_def_t *defs, uint32_t count,
                        lv_obj_t **out, ui_dimmer_send_cb_t send_cb);
void ui_dashboard_update(const ui_dash_data_t *d);

/* The status-bar title colour for a section, by its tile's label. */
uint32_t ui_dashboard_title_color(const char *label);

/* The tanks screen: one column per PANEL_BTN_TANK_LEVEL def, the gauge in
 * that tank's colour, and under GREY / BLACK its dump-valve card
 * (ui_valve_card.h). */
void ui_tanks_build(lv_obj_t *pane, const panel_btn_def_t *defs, uint32_t count,
                    lv_obj_t **out, ui_dimmer_send_cb_t send_cb, ui_valve_cb_t valve_cb);
