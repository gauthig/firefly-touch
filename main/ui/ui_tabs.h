/*
 * ui_tabs -- the 4.3" panels' screens (#122): lights, tanks, climate and
 * power, with a bar of live tabs along the bottom. Laid out from the
 * owner-approved mockup (docs/mockups/remote_panels_redesign.html) for a
 * 480x800 portrait display. ui.c owns the data and its staleness rules; this
 * file lays out and paints.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "climate_logic.h"
#include "panel_def.h"
#include "ui_dimmer_button.h"
#include "ui_sections.h"
#include "ui_valve_card.h"

#define UI_TABS_HEADER_H 44
#define UI_TABS_BAR_H    96
#define UI_TABS_MAX      4u
#define UI_TABS_BG       0x0a0f1e
#define UI_TABS_BAR_BG   0x111830

typedef enum {
    UI_TAB_LIGHTS,
    UI_TAB_TANKS,
    UI_TAB_CLIMATE,
    UI_TAB_POWER,
} ui_tab_t;

/* Tab i is screen i. `tap` gets the screen, also for the one showing. */
void ui_tabs_bar_build(lv_obj_t *scr, const ui_tab_t *kinds, uint8_t count,
                       void (*tap)(uint8_t screen));
void ui_tabs_bar_active(uint8_t screen);

/* Lights: `defs` are ordinary dimmer / switch buttons; label_alt is the
 * second line. The count is every light in the coach (coach_lights.h). */
void ui_tabs_lights_build(lv_obj_t *pane, const panel_btn_def_t *defs, uint32_t count,
                          lv_obj_t **out, ui_dimmer_send_cb_t send_cb, bool night);
void ui_tabs_lights_count(bool heard, uint8_t on);

void ui_tabs_tanks_build(lv_obj_t *pane, ui_valve_cb_t valve_cb);

/* One zone open, the others a line each. ui_tabs_climate_home() goes back to
 * the last zone (Rear), for when the screen is left. */
void ui_tabs_climate_build(lv_obj_t *pane, const char *const names[CLIMATE_ZONES],
                           climate_send_fn send);
void ui_tabs_climate_update(const easytouch_status_t *st, bool valid);
void ui_tabs_climate_home(void);

void ui_tabs_power_build(lv_obj_t *pane);

typedef struct {
    ui_power_data_t power;
    bool            tank_valid[3];    /* fresh, grey, black */
    uint8_t         tank_pct[3];
    bool            valve_open[2];    /* grey, black */
} ui_tabs_data_t;

/* Once a second: the tanks and power screens, and their tabs. */
void ui_tabs_update(const ui_tabs_data_t *d);
