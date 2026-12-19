/*
 * Panel: mid_coach (on-screen name "MID COACH") -- replaces Entegra SW2-E8
 * (p/n 0291135 / 75570).
 * Build: idf.py -DPANEL=mid_coach build
 *
 * Three screens with a tab bar (#122, main/ui/ui_tabs.c): lights, tanks with
 * the dump valves, and power (battery, shore, solar). Approved mockup:
 * docs/mockups/remote_panels_redesign.html.
 *
 * Tank instances (0 = fresh, 1 = black, 2 = grey) are bus-confirmed; see
 * docs/instance_map.yaml -> tank_dgn.
 */
#pragma once

#include "lvgl.h"
#include "panel_def.h"

#define PANEL_NAME  "MID COACH"
#define PANEL_INDEX 0

/* Per-panel version minor; the major is global in main/firefly_version.h.
 * Bump this ONLY for a fix that touches just this panel, and update
 * docs/FLASHING.md's status table in the same commit. Panels are
 * expected to sit on different minors — that is the design, not drift. */
#define PANEL_VERSION_MINOR 5   /* 1.01: GREY/BLACK valve controls driven by the valve node's sensors (#64)
                                 * 1.02: valve tap is a strict toggle on the sensed state
                                 * 1.03: battery/shore/solar from the gateway's DGNs on CAN (#115)
                                 * 1.04: tab bar, all-coach light master, new tanks and power screens (#122)
                                 * 2.05: inside-only all lights, offline states, CAN recovery (#131-#134) */

/* Was the ESP-NOW bridge between the bus and the remote panels. Since #98
 * step B/C the GATEWAY bridges lights and thermostat with signed frames, and
 * bedroom_remote no longer sends or accepts the legacy frames this bridge
 * speaks, so the dimmer relay here is idle. The role stays for one reason:
 * the valve node's legacy encrypted link hangs off it until step E moves the
 * valves to the gateway, at which point this panel drops ESP-NOW entirely. */
#define PANEL_IS_BRIDGE 1

/* Battery, shore power and solar come from the gateway's custom DGNs on CAN
 * (main/dgn_rx.c), not from ESP-NOW telemetry. */
#define PANEL_DGN_RX 1

/* Commands the DrainMaster valve node (valves/) over a second ESP-NOW peer.
 * See main/panel_config.h and components/espnow_link. */
#define PANEL_HAS_VALVE_CONTROL 1

#define PANEL_HAS_TAB_BAR 1
#define PANEL_HAS_SCREEN_2 1
#define PANEL_HAS_SCREEN_3 1

/* The light groups are main_cabinet's (PANEL_PLAN_LIGHTS), so one light is
 * the same button on every panel. */
static const panel_btn_def_t PANEL_BUTTONS[] = {
    { .label = "CENTER", .label_alt = "spots", .type = PANEL_BTN_DIMMER, .instances = {25}, .instance_count = 1 },
    { .label = "CEILING", .label_alt = "living room", .type = PANEL_BTN_DIMMER, .instances = {26}, .instance_count = 1 },
    { .label = "THEATER", .label_alt = "ceiling", .type = PANEL_BTN_DIMMER, .instances = {30}, .instance_count = 1 },
    { .label = "SOFA", .label_alt = "ceiling", .type = PANEL_BTN_DIMMER, .instances = {31}, .instance_count = 1 },
    { .label = "SEATS", .label_alt = "theater", .type = PANEL_BTN_DIMMER, .instances = {32}, .instance_count = 1 },
    { .label = "DINETTE", .type = PANEL_BTN_DIMMER, .instances = {33}, .instance_count = 1 },
    { .label = "SINK", .label_alt = "and counter", .type = PANEL_BTN_DIMMER, .instances = {34, 27}, .instance_count = 2 },
    { .label = "MIDSHIP", .type = PANEL_BTN_DIMMER, .instances = {35}, .instance_count = 1 },
};

#define PANEL_BUTTON_COUNT (sizeof(PANEL_BUTTONS) / sizeof(PANEL_BUTTONS[0]))

/* Tanks. main.c broadcasts the tanks listed HERE, and the header alert finds
 * GREY and BLACK by label. The dump-valve cards come with the screen; they
 * drive the real valves through the valve node (docs/DRAINMASTER-VALVES.md). */
static const panel_btn_def_t PANEL_BUTTONS_2[] = {
    { .label = "FRESH", .type = PANEL_BTN_TANK_LEVEL, .instances = {0}, .instance_count = 1 },
    { .label = "GREY", .type = PANEL_BTN_TANK_LEVEL, .instances = {2}, .instance_count = 1 },
    { .label = "BLACK", .type = PANEL_BTN_TANK_LEVEL, .instances = {1}, .instance_count = 1 },
};

#define PANEL_BUTTON_COUNT_2 (sizeof(PANEL_BUTTONS_2) / sizeof(PANEL_BUTTONS_2[0]))

/* Power: the battery bank, with shore and solar on the same screen. */
static const panel_btn_def_t PANEL_BUTTONS_3[] = {
    { .label = "BANK", .type = PANEL_BTN_BATTERY_SUMMARY, .instances = {0}, .instance_count = 0 },
};

#define PANEL_BUTTON_COUNT_3 (sizeof(PANEL_BUTTONS_3) / sizeof(PANEL_BUTTONS_3[0]))
