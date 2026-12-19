/*
 * ui_plan — plan screens (#119). See ui_plan.c and panel_def.h.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"
#include "ui_dimmer_button.h"

/* Build plan screen `screen` into `pane`: the backdrop, then one button per
 * item, written to out[] (at most `max`). Returns how many were written. */
uint32_t ui_plan_build(lv_obj_t *pane, uint8_t screen, lv_obj_t **out,
                       uint32_t max, ui_dimmer_send_cb_t send_cb);

/* Total items across every plan screen (an upper bound for one screen). */
uint32_t ui_plan_item_count(void);
