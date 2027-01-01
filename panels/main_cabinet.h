/*
 * Panel: main_cabinet (on-screen name "MAIN CABINET") — the coach's main
 * cabinet touchscreen.
 * Build: idf.py -B build_main_cabinet -DPANEL=main_cabinet build
 *
 * On a Waveshare ESP32-S3-Touch-LCD-7B (1024x600), not the 4.3B the other
 * panels use. The root CMakeLists.txt maps PANEL -> BOARD, so nothing here
 * selects it; CAN is on other pins there (components/board/board_lcd7b.h).
 *
 * HOME DASHBOARD + PLAN SCREENS (#119):
 *
 *   HOME    -> screen 0   dashboard: tanks, battery, shore, solar, zones, and
 *                         the colour tiles below (PANEL_DEFAULT_SCREEN)
 *   POWER   -> screen 1   battery bank + shore power
 *   TANKS   -> screen 2   coloured gauges + dump-valve cards
 *   SOLAR   -> screen 3   Renogy MPPT readout
 *   CLIMATE -> screen 4   the three thermostat zones
 *   LIGHTS  -> screen 5   inside: floor plan of the 44W (plan screen 0)
 *   OUTSIDE -> screen 6   outside lights around a top view (plan screen 1)
 *
 * Every screen but HOME carries a HOME button in the status bar.
 *
 * Instances come from docs/instance_map.yaml. Loads it lists as `switch`
 * (cargo, both awnings, the hitch pair) are PANEL_BTN_SWITCH here rather
 * than dimmers — ramping a relay-driven load does nothing useful.
 */
#pragma once

#include "lvgl.h"
#include "panel_def.h"

#define PANEL_NAME  "MAIN CABINET"
#define PANEL_INDEX 3

/* Per-panel version minor; the major is global in main/firefly_version.h.
 * Bump this ONLY for a fix that touches just this panel, and update
 * docs/FLASHING.md's status table in the same commit. Panels are
 * expected to sit on different minors — that is the design, not drift. */
#define PANEL_VERSION_MINOR 13  /* 2.13: pairing card says the code appears once the phone starts pairing (#154); 1.03: live dump-valve buttons on CAN (#121)
                                 * 2.04: inside-only all lights, NO CONNECTION, CAN recovery (#132-#134)
                                 * 2.05: a silent valve controller reads offline at once (#124)
                                 * 2.06: retired code removed (#124); light screens
                                 *       turned to match where it hangs (#136)
                                 * 2.07: internal RAM and LVGL use logged once a minute (#140)
                                 * 2.08: takes remote updates through the services hub; LVGL and radio
                                 *       memory to PSRAM (#140 step 5)
                                 * 2.09: first wireless update; 2.10 was a rollback test image
                                 * 2.11: UPDATE NETWORK -- hold the version number (#140 step 5)
                                 * 2.12: SERVICES HUB card -- pair phones and laptops (#154) */

#define PANEL_FW_ROLE FW_ROLE_MAIN_CABINET   /* remote updates through the services hub (#140) */
#define PANEL_HAS_UPDATE_NET 1   /* hold the version number: the hub's update network (#140 step 5) */

/* Hardwired to the RV-C bus (source address 0x83 = 0x80 + 3). */

/* Battery, shore, solar, thermostat and valves arrive as the gateway's custom
 * DGNs on the bus (main/dgn_rx.c). Its radio is on for remote updates only. */
#define PANEL_DGN_RX 1

#define PANEL_HAS_SCREEN_3 1
#define PANEL_HAS_SCREEN_4 1
#define PANEL_HAS_SCREEN_5 1
#define PANEL_HAS_HOME_DASHBOARD 1
/* GREY / BLACK dump valves: 0FFCE commands out, 0FFCD positions in. */
#define PANEL_HAS_VALVE_CONTROL 1
#define PANEL_PLAN_SCREEN_COUNT  2   /* inside floor plan, outside */

/* The CLIMATE screen; changes go out as 0FFCA (main/bridge_tx.c). */
#define PANEL_HAS_THERMOSTAT 1

#define PANEL_DEFAULT_SCREEN 0   /* boot into (and idle back to) the dashboard */

/* Waveshare ESP32-S3-Touch-LCD-7B, run in its native landscape orientation
 * (no rotation), so logical == physical. Drives the simulator window size; the
 * firmware reads BOARD_LCD_H/V_RES from board_lcd7b.h. */
#define PANEL_LOGICAL_W 1024
#define PANEL_LOGICAL_H 600

/*
 * Screen 0 -- HOME. The dashboard's readouts are drawn by main/ui/
 * ui_dashboard.c; these are the tiles along its bottom. MASTER turns
 * every inside light off, or on if none is (main/ui/coach_lights.c); the rest
 * are nav tiles, instances[0] = target screen. ui_dashboard.c colours them by label.
 */
static const panel_btn_def_t PANEL_BUTTONS[] = {
    { .label = "MASTER", .type = PANEL_BTN_LIGHT_MASTER, .instances = {0}, .instance_count = 0 },
    { .label = "LIGHTS", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {5}, .instance_count = 1 },
    { .label = "OUTSIDE", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {6}, .instance_count = 1 },
    { .label = "CLIMATE", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {4}, .instance_count = 1 },
    { .label = "POWER", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {1}, .instance_count = 1 },
    { .label = "SOLAR", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {3}, .instance_count = 1 },
    { .label = "TANKS", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {2}, .instance_count = 1 },
};

#define PANEL_BUTTON_COUNT (sizeof(PANEL_BUTTONS) / sizeof(PANEL_BUTTONS[0]))

/*
 * Screen 1 — POWER. The battery bank (combined across the three parallel
 * packs) beside the Hughes Power Watchdog's Line 1 / Line 2 readout. Neither
 * takes an RV-C instance.
 */
static const panel_btn_def_t PANEL_BUTTONS_2[] = {
    { .label = "BANK", .type = PANEL_BTN_BATTERY_SUMMARY, .instances = {0}, .instance_count = 0 },
};

#define PANEL_BUTTON_COUNT_2 (sizeof(PANEL_BUTTONS_2) / sizeof(PANEL_BUTTONS_2[0]))

/*
 * Screen 2 — TANKS. The three SeeLevel gauges, each in its own colour, laid
 * out by main/ui/ui_dashboard.c (ui_tanks_build). GREY and BLACK get a
 * dump-valve card (#121): OPEN takes two taps, CLOSE one, sent to the gateway
 * as 0FFCE with the position read back from 0FFCD.
 *
 * Tank instances are bus-confirmed: 0 = fresh, 1 = black, 2 = grey. The
 * GREY/BLACK labels are load-bearing — ui.c finds them by name for the
 * tank warning in the status bar.
 */
static const panel_btn_def_t PANEL_BUTTONS_3[] = {
    { .label = "FRESH", .type = PANEL_BTN_TANK_LEVEL, .instances = {0}, .instance_count = 1 },
    { .label = "GREY", .type = PANEL_BTN_TANK_LEVEL, .instances = {2}, .instance_count = 1 },
    { .label = "BLACK", .type = PANEL_BTN_TANK_LEVEL, .instances = {1}, .instance_count = 1 },
};

#define PANEL_BUTTON_COUNT_3 (sizeof(PANEL_BUTTONS_3) / sizeof(PANEL_BUTTONS_3[0]))

/*
 * Screen 3 — SOLAR. The Renogy MPPT charge controller: PV watts/volts/amps,
 * battery volts, and controller/battery temperature in F, with the charging
 * state (mppt / boost / float) in the header.
 *
 * Takes no instances: the controller is not an RV-C node.
 */
static const panel_btn_def_t PANEL_BUTTONS_4[] = {
    { .label = "SOLAR", .type = PANEL_BTN_SOLAR, .instances = {0}, .instance_count = 0 },
};

#define PANEL_BUTTON_COUNT_4 (sizeof(PANEL_BUTTONS_4) / sizeof(PANEL_BUTTONS_4[0]))

/*
 * Screen index 4 (PANEL_BUTTONS_5, the 5th screen) — CLIMATE. The three
 * EasyTouch zones, from the gateway's HVAC DGNs; changes go out as 0FFCA.
 * The status bar's HOME button is the navigation. (PANEL_BUTTONS_N lays out
 * screen N-1.)
 */
static const panel_btn_def_t PANEL_BUTTONS_5[] = {
    { .label = "THERMOSTAT", .type = PANEL_BTN_THERMOSTAT, .instances = {0}, .instance_count = 0 },
};

#define PANEL_BUTTON_COUNT_5 (sizeof(PANEL_BUTTONS_5) / sizeof(PANEL_BUTTONS_5[0]))

/*
 * Plan screens (#119) -- screen 5 = plan 0 (inside), screen 6 = plan 1
 * (outside). Geometry is the owner-approved mockup
 * (docs/mockups/main_cabinet_redesign.html) converted to pane pixels, then turned
 * half round (#136): the panel is above the door on the passenger side, so
 * the front cab is on the LEFT and the passenger side on TOP, as the coach
 * lies in front of someone reading it.
 *
 * PANEL_PLAN_LIGHTS: the inside lights are labelled by number -- the label
 * is what shows on each fixture -- with the full name beside each. Owner-
 * confirmed on the coach 2026-12-19: the ceiling diamond pair needs 26 AND 27
 * (26 alone is dim), and 27 also lights the counter accent. Side Ceiling is two lights:
 * theater seats 30, sofa 31. Rear Bath Ceiling is 13 and 14 together, as
 * the wall switch drives them; Bathroom Accent (16) sits on the driver-side wall.
 */
static const panel_btn_def_t PANEL_PLAN_LIGHTS[] = {
    { .label = "1", .type = PANEL_BTN_DIMMER, .instances = {24}, .instance_count = 1 },   /* Entry -- bar across the cab */
    { .label = "2", .type = PANEL_BTN_DIMMER, .instances = {25}, .instance_count = 1 },   /* Center Spots -- 4 spots, one switch */
    { .label = "3", .type = PANEL_BTN_DIMMER, .instances = {26, 27}, .instance_count = 2 },   /* Ceiling -- the two stretched diamonds */
    { .label = "4", .type = PANEL_BTN_DIMMER, .instances = {30}, .instance_count = 1 },   /* Side Ceiling, theater seats */
    { .label = "5", .type = PANEL_BTN_DIMMER, .instances = {31}, .instance_count = 1 },   /* Side Ceiling, sofa */
    { .label = "6", .type = PANEL_BTN_DIMMER, .instances = {32}, .instance_count = 1 },   /* Theater Seating Lights */
    { .label = "7", .type = PANEL_BTN_DIMMER, .instances = {33}, .instance_count = 1 },   /* Dinette */
    { .label = "8", .type = PANEL_BTN_DIMMER, .instances = {34}, .instance_count = 1 },   /* Sink / Counter */
    { .label = "9", .type = PANEL_BTN_DIMMER, .instances = {35}, .instance_count = 1 },   /* Midship / Hall */
    { .label = "10", .type = PANEL_BTN_DIMMER, .instances = {22}, .instance_count = 1 },   /* Stool Room */
    { .label = "11", .type = PANEL_BTN_DIMMER, .instances = {17}, .instance_count = 1 },   /* Bedroom Ceiling -- 8 spots, one switch */
    { .label = "12", .type = PANEL_BTN_DIMMER, .instances = {18}, .instance_count = 1 },   /* Bed Reading Lights */
    { .label = "13", .type = PANEL_BTN_DIMMER, .instances = {19}, .instance_count = 1 },   /* Bedroom Accent -- vanity edge */
    { .label = "14", .type = PANEL_BTN_DIMMER, .instances = {20}, .instance_count = 1 },   /* Bedroom Vanity */
    { .label = "15", .type = PANEL_BTN_DIMMER, .instances = {21}, .instance_count = 1 },   /* Courtesy -- step light */
    { .label = "16", .type = PANEL_BTN_DIMMER, .instances = {13, 14}, .instance_count = 2 },   /* Rear Bath Ceiling */
    { .label = "18", .type = PANEL_BTN_DIMMER, .instances = {16}, .instance_count = 1 },   /* Bathroom Accent */
    { .label = "AWNING DRIVER", .type = PANEL_BTN_SWITCH, .instances = {38}, .instance_count = 1 },
    { .label = "AWNING PASS.", .type = PANEL_BTN_SWITCH, .instances = {39}, .instance_count = 1 },
    { .label = "PORCH", .type = PANEL_BTN_DIMMER, .instances = {42}, .instance_count = 1 },
    { .label = "UNDER SLIDE", .type = PANEL_BTN_DIMMER, .instances = {37}, .instance_count = 1 },
    { .label = "CARGO BAYS", .type = PANEL_BTN_SWITCH, .instances = {43}, .instance_count = 1 },
    { .label = "HITCH / PATIO", .type = PANEL_BTN_SWITCH, .instances = {44, 45}, .instance_count = 2 },
    { .label = "MOTION", .type = PANEL_BTN_SWITCH, .instances = {46}, .instance_count = 1 },
    { .label = "OUTSIDE", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {6}, .instance_count = 1 },   /* nav to the outside screen */
    { .label = "INSIDE", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {5}, .instance_count = 1 },   /* nav to the inside screen */
    { .label = "ALL LIGHTS", .type = PANEL_BTN_LIGHT_SWEEP, .instances = {0}, .instance_count = 0 },   /* sequential all on/off */
};

static const panel_plan_item_t PANEL_PLAN_ITEMS[] = {
    { .screen = 0, .light =  0, .shape = PLAN_SHAPE_BAR, .x = 68, .y = 184, .w = 14, .h = 156 },   /* 1 */
    { .screen = 0, .light =  1, .shape = PLAN_SHAPE_DOT, .x = 137, .y = 245, .w = 34, .h = 34 },   /* 2 */
    { .screen = 0, .light =  1, .shape = PLAN_SHAPE_DOT, .x = 291, .y = 309, .w = 34, .h = 34 },   /* 2 */
    { .screen = 0, .light =  1, .shape = PLAN_SHAPE_DOT, .x = 291, .y = 180, .w = 34, .h = 34 },   /* 2 */
    { .screen = 0, .light =  1, .shape = PLAN_SHAPE_DOT, .x = 444, .y = 245, .w = 34, .h = 34 },   /* 2 */
    { .screen = 0, .light =  2, .shape = PLAN_SHAPE_DIAMOND, .x = 173, .y = 231, .w = 137, .h = 62 },   /* 3 */
    { .screen = 0, .light =  2, .shape = PLAN_SHAPE_DIAMOND, .x = 306, .y = 231, .w = 137, .h = 62 },   /* 3 */
    { .screen = 0, .light =  3, .shape = PLAN_SHAPE_BAR, .x = 161, .y = 358, .w = 133, .h = 21 },   /* 4 */
    { .screen = 0, .light =  4, .shape = PLAN_SHAPE_BAR, .x = 177, .y = 143, .w = 133, .h = 21 },   /* 5 */
    { .screen = 0, .light =  5, .shape = PLAN_SHAPE_BAR, .x = 151, .y = 486, .w = 154, .h = 17 },   /* 6 */
    { .screen = 0, .light =  6, .shape = PLAN_SHAPE_DOT, .x = 343, .y = 440, .w = 34, .h = 34 },   /* 7 */
    { .screen = 0, .light =  7, .shape = PLAN_SHAPE_DOT, .x = 401, .y = 77, .w = 34, .h = 34 },   /* 8 */
    { .screen = 0, .light =  8, .shape = PLAN_SHAPE_DOT, .x = 519, .y = 305, .w = 34, .h = 34 },   /* 9 */
    { .screen = 0, .light =  9, .shape = PLAN_SHAPE_DOT, .x = 519, .y = 118, .w = 34, .h = 34 },   /* 10 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 780, .y = 371, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 698, .y = 371, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 616, .y = 371, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 780, .y = 118, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 698, .y = 118, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 616, .y = 118, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 815, .y = 245, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 10, .shape = PLAN_SHAPE_DOT, .x = 581, .y = 245, .w = 34, .h = 34 },   /* 11 */
    { .screen = 0, .light = 11, .shape = PLAN_SHAPE_DOT, .x = 769, .y = 39, .w = 34, .h = 34 },   /* 12 */
    { .screen = 0, .light = 11, .shape = PLAN_SHAPE_DOT, .x = 626, .y = 39, .w = 34, .h = 34 },   /* 12 */
    { .screen = 0, .light = 12, .shape = PLAN_SHAPE_BAR, .x = 588, .y = 428, .w = 250, .h = 19 },   /* 13 */
    { .screen = 0, .light = 13, .shape = PLAN_SHAPE_DOT, .x = 595, .y = 456, .w = 34, .h = 34 },   /* 14 */
    { .screen = 0, .light = 14, .shape = PLAN_SHAPE_DOT, .x = 829, .y = 309, .w = 34, .h = 34 },   /* 15 */
    { .screen = 0, .light = 15, .shape = PLAN_SHAPE_DOT, .x = 908, .y = 245, .w = 34, .h = 34 },   /* 16 */
    { .screen = 0, .light = 16, .shape = PLAN_SHAPE_DOT, .x = 908, .y = 371, .w = 34, .h = 34 },   /* 18 */
    { .screen = 0, .light = 24, .shape = PLAN_SHAPE_CARD, .x = 862, .y = 425, .w = 150, .h = 42 },   /* OUTSIDE */
    { .screen = 0, .light = 26, .shape = PLAN_SHAPE_CARD, .x = 862, .y = 471, .w = 150, .h = 42 },   /* ALL LIGHTS */
    { .screen = 1, .light = 17, .shape = PLAN_SHAPE_CARD, .x = 434, .y = 413, .w = 200, .h = 78 },   /* AWNING DRIVER */
    { .screen = 1, .light = 18, .shape = PLAN_SHAPE_CARD, .x = 454, .y = 73, .w = 200, .h = 78 },   /* AWNING PASS. */
    { .screen = 1, .light = 19, .shape = PLAN_SHAPE_CARD, .x = 30, .y = 73, .w = 200, .h = 78 },   /* PORCH */
    { .screen = 1, .light = 20, .shape = PLAN_SHAPE_CARD, .x = 244, .y = 73, .w = 200, .h = 78 },   /* UNDER SLIDE */
    { .screen = 1, .light = 21, .shape = PLAN_SHAPE_CARD, .x = 674, .y = 73, .w = 200, .h = 78 },   /* CARGO BAYS */
    { .screen = 1, .light = 22, .shape = PLAN_SHAPE_CARD, .x = 814, .y = 274, .w = 200, .h = 78 },   /* HITCH / PATIO */
    { .screen = 1, .light = 23, .shape = PLAN_SHAPE_CARD, .x = 814, .y = 171, .w = 200, .h = 78 },   /* MOTION */
    { .screen = 1, .light = 25, .shape = PLAN_SHAPE_CARD, .x = 862, .y = 425, .w = 150, .h = 42 },   /* INSIDE */
};

static const panel_plan_rect_t PANEL_PLAN_RECTS[] = {
    { .screen = 0, .x = 141, .y = 426, .w = 707, .h = 80, .fill = 0x161f3f, .fill_opa = 255, .border = 0x3b4675, .border_w = 2, .radius = 6, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 582, .y = 17, .w = 266, .h = 80, .fill = 0x161f3f, .fill_opa = 255, .border = 0x3b4675, .border_w = 2, .radius = 6, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 162, .y = 17, .w = 328, .h = 80, .fill = 0x161f3f, .fill_opa = 255, .border = 0x3b4675, .border_w = 2, .radius = 6, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 20, .y = 101, .w = 201, .h = 322, .fill = 0x121a33, .fill_opa = 255, .border = 0x3b4675, .border_w = 3, .radius = 100, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 121, .y = 97, .w = 881, .h = 329, .fill = 0x121a33, .fill_opa = 255, .border = 0x3b4675, .border_w = 3, .radius = 0, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 851, .y = 103, .w = 147, .h = 318, .fill = 0xec4899, .fill_opa = 23, .border = 0x000000, .border_w = 0, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 585, .y = 103, .w = 260, .h = 318, .fill = 0xa855f7, .fill_opa = 23, .border = 0x000000, .border_w = 0, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 847, .y = 101, .w = 2, .h = 322, .fill = 0x3b4675, .fill_opa = 255, .border = 0x000000, .border_w = 0, .radius = 0, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 493, .y = 103, .w = 86, .h = 318, .fill = 0x94a3b8, .fill_opa = 23, .border = 0x000000, .border_w = 0, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 581, .y = 101, .w = 2, .h = 322, .fill = 0x3b4675, .fill_opa = 255, .border = 0x000000, .border_w = 0, .radius = 0, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 349, .y = 103, .w = 137, .h = 318, .fill = 0x22c55e, .fill_opa = 23, .border = 0x000000, .border_w = 0, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 489, .y = 101, .w = 2, .h = 322, .fill = 0x3b4675, .fill_opa = 255, .border = 0x000000, .border_w = 0, .radius = 0, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 119, .y = 103, .w = 224, .h = 318, .fill = 0xf59e0b, .fill_opa = 23, .border = 0x000000, .border_w = 0, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 345, .y = 101, .w = 2, .h = 322, .fill = 0x3b4675, .fill_opa = 255, .border = 0x000000, .border_w = 0, .radius = 0, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 493, .y = 103, .w = 86, .h = 126, .fill = 0x06b6d4, .fill_opa = 46, .border = 0x06b6d4, .border_w = 2, .radius = 6, .text = "STOOL RM", .text_color = 0x06b6d4 },
    { .screen = 0, .x = 658, .y = 28, .w = 113, .h = 190, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 658, .y = 75, .w = 113, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "KING BED", .text_color = 0x55639a },
    { .screen = 0, .x = 584, .y = 447, .w = 258, .h = 52, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = "VANITY", .text_color = 0x55639a },
    { .screen = 0, .x = 151, .y = 392, .w = 154, .h = 107, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = "THEATER SEATS", .text_color = 0x55639a },
    { .screen = 0, .x = 318, .y = 392, .w = 84, .h = 107, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 318, .y = 393, .w = 84, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "DINETTE", .text_color = 0x55639a },
    { .screen = 0, .x = 408, .y = 392, .w = 66, .h = 107, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = "FRIDGE", .text_color = 0x55639a },
    { .screen = 0, .x = 172, .y = 24, .w = 143, .h = 111, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = "SOFA", .text_color = 0x55639a },
    { .screen = 0, .x = 356, .y = 24, .w = 123, .h = 111, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 356, .y = 25, .w = 123, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "GALLEY", .text_color = 0x55639a },
    { .screen = 0, .x = 45, .y = 187, .w = 61, .h = 149, .fill = 0x1d2850, .fill_opa = 255, .border = 0x2f3a66, .border_w = 1, .radius = 8, .text = NULL, .text_color = 0x55639a },
    { .screen = 0, .x = 848, .y = 516, .w = 154, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "REAR BATH", .text_color = 0xec4899 },
    { .screen = 0, .x = 582, .y = 516, .w = 266, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "BEDROOM", .text_color = 0xa855f7 },
    { .screen = 0, .x = 490, .y = 516, .w = 92, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "HALL", .text_color = 0x94a3b8 },
    { .screen = 0, .x = 347, .y = 516, .w = 143, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "KITCHEN", .text_color = 0x22c55e },
    { .screen = 0, .x = 116, .y = 516, .w = 230, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "LIVING", .text_color = 0xf59e0b },
    { .screen = 0, .x = 45, .y = 157, .w = 61, .h = 20, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "CAB", .text_color = 0x55639a },
    { .screen = 1, .x = 174, .y = 205, .w = 88, .h = 143, .fill = 0x141c36, .fill_opa = 255, .border = 0x3b4675, .border_w = 3, .radius = 70, .text = NULL, .text_color = 0x55639a },
    { .screen = 1, .x = 234, .y = 194, .w = 560, .h = 164, .fill = 0x141c36, .fill_opa = 255, .border = 0x3b4675, .border_w = 3, .radius = 26, .text = "ASPIRE 44W  -  top view", .text_color = 0x3b4675 },
    { .screen = 1, .x = 692, .y = 324, .w = 90, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "REAR >", .text_color = 0x55639a },
    { .screen = 1, .x = 242, .y = 324, .w = 96, .h = 24, .fill = 0x000000, .fill_opa = 0, .border = 0x000000, .border_w = 0, .radius = 0, .text = "< FRONT", .text_color = 0x55639a },
};
