/*
 * Panel: bedroom_remote (on-screen name "BEDROOM") -- an ESP-NOW remote with
 * no RV-C CAN wiring. It talks only to the stool-room gateway, in signed
 * frames (see below); the gateway puts its commands on the bus.
 * Build: idf.py -DPANEL=bedroom_remote build
 *
 * Three screens with a tab bar (#122, main/ui/ui_tabs.c): lights, climate and
 * power (battery, shore, solar). Approved mockup:
 * docs/mockups/remote_panels_redesign.html.
 *
 * Before flashing: the network key in build_bedroom_remote/sdkconfig must be
 * the coach's own (docs/FLASHING.md). CONFIG_FIREFLY_BATTERY_x_MAC here only
 * says which packs exist; nothing on this panel dials them.
 *
 * Naming convention: a panel whose ID ends in _remote has no CAN wiring.
 */
#pragma once

#include "lvgl.h"
#include "panel_def.h"

#define PANEL_NAME  "BEDROOM"
#define PANEL_INDEX 2

/* Per-panel version minor; the major is global in main/firefly_version.h.
 * Bump this ONLY for a fix that touches just this panel, and update
 * docs/FLASHING.md's status table in the same commit. Panels are
 * expected to sit on different minors — that is the design, not drift. */
#define PANEL_VERSION_MINOR 5   /* 1.01: BATHROOM drives both bath lights, 13 and 14 (#93)
                                 * 1.02: signed ESP-NOW frames, bridged by the gateway (#115);
                                 *       thermostat resends until confirmed; ALL-zones mode row
                                 * 2.04: inside-only all lights, NO CONNECTION (#132, #133)
                                 * 2.05: open dump valve shown in the header (#124) */
#define PANEL_HAS_CAN 0
#define PANEL_HAS_SCREEN_2 1
#define PANEL_HAS_SCREEN_3 1
#define PANEL_HAS_TAB_BAR 1
#define PANEL_NIGHT_LIGHTS 1

/*
 * Since #98 step B/C this panel speaks ONLY signed ESP-NOW frames
 * (panels/sdkconfig.bedroom_remote.defaults: FIREFLY_ESPNOW_SIGNED on, both
 * legacy options off). Every command goes out as a signed broadcast and the
 * stool-room gateway acts on it: dimmer commands onto the bus, thermostat
 * changes to its EasyTouch link. Light status, telemetry and thermostat
 * zones come back from the gateway the same way. No peer MAC matters any
 * more; the network key in the local sdkconfig is what makes it work.
 *
 * Thermostat: displays the zones the gateway broadcasts (ESPNOW_TELEM_HVAC)
 * and sends mode/setpoint changes as signed HVAC_CMD frames.
 */
#define PANEL_HAS_THERMOSTAT 1
#define PANEL_WANTS_HVAC_CONTROL 1

/* The light groups are main_cabinet's (PANEL_PLAN_LIGHTS). The bath wall switch
 * TOGGLEs instance 13 AND 14 (CAN capture 2026-10-17, issue #93), each from its
 * own state, so a button must drive both or the pair drifts apart. */
static const panel_btn_def_t PANEL_BUTTONS[] = {
    { .label = "BEDROOM", .label_alt = "ceiling", .type = PANEL_BTN_DIMMER, .instances = {17}, .instance_count = 1 },
    { .label = "ACCENT", .label_alt = "bedroom", .type = PANEL_BTN_DIMMER, .instances = {19}, .instance_count = 1 },
    { .label = "READING", .label_alt = "over the bed", .type = PANEL_BTN_DIMMER, .instances = {18}, .instance_count = 1 },
    { .label = "VANITY", .type = PANEL_BTN_DIMMER, .instances = {20}, .instance_count = 1 },
    { .label = "BATHROOM", .label_alt = "ceiling", .type = PANEL_BTN_DIMMER, .instances = {13, 14}, .instance_count = 2 },
    { .label = "ACCENT", .label_alt = "bathroom", .type = PANEL_BTN_DIMMER, .instances = {16}, .instance_count = 1 },
    { .label = "STEP", .label_alt = "floor light", .type = PANEL_BTN_DIMMER, .instances = {21}, .instance_count = 1 },
    { .label = "MIDSHIP", .type = PANEL_BTN_DIMMER, .instances = {35}, .instance_count = 1 },
    { .label = "CENTER", .label_alt = "spots", .type = PANEL_BTN_DIMMER, .instances = {25}, .instance_count = 1 },
    { .label = "MOTION", .label_alt = "outside", .type = PANEL_BTN_SWITCH, .instances = {46}, .instance_count = 1 },
};

#define PANEL_BUTTON_COUNT (sizeof(PANEL_BUTTONS) / sizeof(PANEL_BUTTONS[0]))

/* Climate: the three EasyTouch zones, with the ALL COOL / AQUA / OFF row. */
static const panel_btn_def_t PANEL_BUTTONS_2[] = {
    { .label = "THERMOSTAT", .type = PANEL_BTN_THERMOSTAT, .instances = {0}, .instance_count = 0 },
};

#define PANEL_BUTTON_COUNT_2 (sizeof(PANEL_BUTTONS_2) / sizeof(PANEL_BUTTONS_2[0]))

/* Power: the battery bank, with shore and solar on the same screen. */
static const panel_btn_def_t PANEL_BUTTONS_3[] = {
    { .label = "BANK", .type = PANEL_BTN_BATTERY_SUMMARY, .instances = {0}, .instance_count = 0 },
};

#define PANEL_BUTTON_COUNT_3 (sizeof(PANEL_BUTTONS_3) / sizeof(PANEL_BUTTONS_3[0]))
