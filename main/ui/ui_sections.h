/*
 * ui_sections -- main_cabinet's CLIMATE, POWER and SOLAR screens (#121),
 * laid out from the owner-approved mockup
 * (docs/mockups/main_cabinet_redesign.html). Like ui_dashboard: ui.c owns the
 * data and its staleness rules; this file lays out and paints. The rules the
 * 4.3" panels' screens share (ui_tabs.c, #122) live here too, so two panels
 * never call the same reading by different names.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "climate_logic.h"
#include "easytouch_protocol.h"
#include "jbd_bms_protocol.h"
#include "ui.h"

#define UI_POWER_PACKS 3

typedef struct {
    const jbd_bms_bank_t    *bank;                   /* NULL = no pack heard */
    uint8_t                  configured;             /* packs the coach has */
    const jbd_bms_status_t  *pack[UI_POWER_PACKS];   /* NULL = not heard */
    const ui_shore_power_t  *shore;                  /* NULL = not heard */
    const ui_solar_status_t *solar;                  /* NULL = not heard */
} ui_power_data_t;

/* ---- shared with ui_tabs.c ---- */
#define UI_BANK_IDLE_A     0.05f    /* as jbd_bms_estimate_hours() */
#define UI_SHORE_WARN      0.8f     /* of the breaker */
#define UI_SHORE_HIGH      0.9f
#define UI_SHORE_LOW_VOLTS 108.0f

uint32_t    ui_soc_color(uint8_t soc);
void        ui_bank_state(lv_obj_t *chip, const jbd_bms_bank_t *b);
void        ui_bank_time(lv_obj_t *cap, lv_obj_t *time, const jbd_bms_bank_t *b);
void        ui_shore_state(lv_obj_t *chip, const ui_shore_power_t *s);   /* NULL = not heard */
void        ui_zone_state(lv_obj_t *chip, const easytouch_zone_t *z);
const char *ui_solar_words(const ui_solar_status_t *s);
const char *ui_solar_stage(const ui_solar_status_t *s);

/* ---- main_cabinet ---- */
void ui_climate_build(lv_obj_t *pane, const char *const names[CLIMATE_ZONES],
                      climate_send_fn send);
void ui_climate_update(const easytouch_status_t *st, bool valid);

/* open_solar: the solar strip on POWER was tapped. */
void ui_power_build(lv_obj_t *pane, void (*open_solar)(void));
void ui_power_update(const ui_power_data_t *d);

void ui_solar_build(lv_obj_t *pane);
void ui_solar_update(const ui_solar_status_t *s);    /* NULL = not heard */
