/*
 * ui_valve_card -- one dump valve's status word and its OPEN / CLOSE button, for
 * main_cabinet (#121) and mid_coach (#122). The tap rules are valve_tap.h:
 * OPEN takes two taps, CLOSE one.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

/* valve 0 grey / 1 black, a BRIDGE_VALVE_ACTION_*; returns whether it was
 * queued. */
typedef bool (*ui_valve_cb_t)(uint8_t valve, uint8_t action);

/* Fills `card`, which already carries its title, with the status word and one
 * button btn_h high that offers the opposite of it. Until a position is heard
 * the button is CLOSE, the safe direction. cb NULL draws a dead button. */
void ui_valve_card(lv_obj_t *card, uint8_t valve, ui_valve_cb_t cb, int32_t btn_h);

/* Once a second: the sensed position, 0 = unknown (also when stale). */
void ui_valve_card_update(uint8_t valve, uint8_t position);
