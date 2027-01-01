/*
 * ui_update_net -- main_cabinet's UPDATE NETWORK card (#140 step 5, mockup
 * docs/mockups/main_cabinet_update_network.html).
 *
 * Holding the status bar's version number for 2 s opens a card that turns the
 * services hub's update network on (a 1 s hold) or off (a tap). While the hub
 * says the network is on, a chip with the minutes left covers the version on
 * every screen, and tapping it opens the card. While it is off, a dim
 * UPDATES OFF chip beside the version (home screen) says where to press; it
 * takes the same 2 s hold (owner's request). The rules are update_net.h.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

/* Call once, after the status bar exists and before anything else goes on
 * lv_layer_top() (the idle-dim overlay must stay above the card). */
void ui_update_net_build(lv_obj_t *bar, lv_obj_t *version_label);

/* Caller holds the LVGL lock. */
void ui_update_net_note(bool on, bool busy, uint16_t minutes);
