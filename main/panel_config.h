/*
 * panel_config — indirection for the build-time panel selection.
 *
 * The root CMakeLists.txt turns `idf.py -DPANEL=<name>` into
 * PANEL_CONFIG_HEADER="<name>.h", resolved against the panels/ include dir.
 */
#pragma once

#ifndef PANEL_CONFIG_HEADER
#error "PANEL_CONFIG_HEADER is not defined — build with idf.py -DPANEL=<name>"
#endif

#include PANEL_CONFIG_HEADER

/*
 * RV-C source address for this panel, in the user/dynamic range.
 * TODO(bench): before deploying, sniff the bus and confirm 0x80+index does
 * not collide with any existing node (factory switches, Firefly gateway,
 * etc.). If it does, change the base here.
 */
#ifndef PANEL_SOURCE_ADDR
#define PANEL_SOURCE_ADDR ((uint8_t)(0x80 + PANEL_INDEX))
#endif

/*
 * PANEL_FW_ROLE: which device this panel is to the services hub's remote
 * updates (#140), one of the FW_ROLE_* in components/fw_update/include/
 * fw_update.h (never renumbered: they are on the wire). 0 = none: the panel
 * takes no remote updates. Only used when its sdkconfig has
 * CONFIG_FIREFLY_ESPNOW_FW_FRAMES=y; a wired panel then turns its radio on for
 * updates only (signed HELLOs and update frames, nothing else).
 */
#ifndef PANEL_FW_ROLE
#define PANEL_FW_ROLE 0
#endif

/*
 * PANEL_HAS_CAN 0 = a wireless panel: no bus, everything goes through the
 * gateway in signed ESP-NOW frames (components/espnow_link). It still takes a
 * PANEL_INDEX from panels/REGISTRY.md, so there is one table for all panels.
 */
#ifndef PANEL_HAS_CAN
#define PANEL_HAS_CAN 1
#endif

/*
 * Screens are numbered from 0 (PANEL_BUTTONS[]). Every panel has at least two:
 * PANEL_BUTTONS_2[] / PANEL_BUTTON_COUNT_2 is screen 1.
 */
/* 1 = a third, fourth, fifth screen (PANEL_BUTTONS_3[] and so on). */
#ifndef PANEL_HAS_SCREEN_3
#define PANEL_HAS_SCREEN_3 0
#endif

#ifndef PANEL_HAS_SCREEN_4
#define PANEL_HAS_SCREEN_4 0
#endif

#if PANEL_HAS_SCREEN_4 && !PANEL_HAS_SCREEN_3
#error "PANEL_HAS_SCREEN_4 requires PANEL_HAS_SCREEN_3 (screens are consecutive)"
#endif

#ifndef PANEL_HAS_SCREEN_5
#define PANEL_HAS_SCREEN_5 0
#endif

#if PANEL_HAS_SCREEN_5 && !PANEL_HAS_SCREEN_4
#error "PANEL_HAS_SCREEN_5 requires PANEL_HAS_SCREEN_4 (screens are consecutive)"
#endif

/*
 * PANEL_HAS_TAB_BAR 1 (#122, the 4.3" panels) = a bar of live tabs along the
 * bottom (main/ui/ui_tabs.c) instead of nav buttons and BACK. Tab i shows
 * screen i: PANEL_BUTTONS[] is the lights, and each later screen is named by
 * what its first entry is -- tank, thermostat or battery bank (which brings
 * shore and solar with it). The lights tab counts every light in the coach
 * (main/ui/coach_lights.c) and, on the lights screen, switches them all.
 *
 * PANEL_NIGHT_LIGHTS 1 = lit buttons stay dark with an amber outline.
 */
#ifndef PANEL_HAS_TAB_BAR
#define PANEL_HAS_TAB_BAR 0
#endif
#ifndef PANEL_NIGHT_LIGHTS
#define PANEL_NIGHT_LIGHTS 0
#endif

/*
 * PANEL_DGN_RX 1 = this wired panel reads battery, shore power, solar,
 * thermostat and valves from the gateway's own DGNs (0FFC0-0FFCF). main/dgn_rx.c.
 */
#ifndef PANEL_DGN_RX
#define PANEL_DGN_RX 0
#endif

#if PANEL_DGN_RX && !PANEL_HAS_CAN
#error "PANEL_DGN_RX reads DGNs off the CAN bus; a non-CAN panel cannot"
#endif

/* PANEL_HAS_THERMOSTAT 1 = a climate screen: shows the gateway's thermostat
 * zones and sends mode and setpoint changes back to it. */
#ifndef PANEL_HAS_THERMOSTAT
#define PANEL_HAS_THERMOSTAT 0
#endif

/*
 * PANEL_HAS_HOME_DASHBOARD 1 (#119, main_cabinet) = screen 0 is a dashboard
 * (main/ui/ui_dashboard.c): tanks, battery, shore, solar and the thermostat
 * zones at a glance, with PANEL_BUTTONS[] as the row of colour tiles along
 * its bottom. Every other screen gets a HOME button in the status bar.
 *
 * PANEL_PLAN_SCREEN_COUNT N = N extra screens drawn from the panel's
 * PANEL_PLAN_RECTS[] / PANEL_PLAN_ITEMS[] / PANEL_PLAN_LIGHTS[] (see
 * panel_def.h and main/ui/ui_plan.c). They come after PANEL_BUTTONS_5's
 * screen, so with all five button screens the first plan screen is 5.
 */
#ifndef PANEL_HAS_HOME_DASHBOARD
#define PANEL_HAS_HOME_DASHBOARD 0
#endif
#ifndef PANEL_PLAN_SCREEN_COUNT
#define PANEL_PLAN_SCREEN_COUNT 0
#endif

#if PANEL_HAS_TAB_BAR + PANEL_HAS_HOME_DASHBOARD != 1
#error "set exactly one of PANEL_HAS_TAB_BAR and PANEL_HAS_HOME_DASHBOARD"
#endif
#if (PANEL_HAS_HOME_DASHBOARD || PANEL_PLAN_SCREEN_COUNT > 0) && !PANEL_HAS_SCREEN_5
#error "the dashboard / plan screens are laid out for a panel with all five button screens"
#endif

/* Screen shown at boot, and returned to when the backlight idles off. */
#ifndef PANEL_DEFAULT_SCREEN
#define PANEL_DEFAULT_SCREEN 0
#endif

/*
 * PANEL_HAS_VALVE_CONTROL 1 = this panel commands the DrainMaster dump
 * valves: it sends the gateway's valve-command DGN 0FFCE and reads 0FFCD
 * (#124). The gateway talks to the valve node (valves/).
 */
#ifndef PANEL_HAS_VALVE_CONTROL
#define PANEL_HAS_VALVE_CONTROL 0
#endif

/*
 * PANEL_HAS_UPDATE_NET 1 (#140 step 5, main_cabinet) = holding the status
 * bar's version number opens the UPDATES card, which turns the services hub's
 * update network on or off (main/ui/ui_update_net.c). Needs the dashboard's
 * status bar, and the radio (CONFIG_FIREFLY_ESPNOW_FW_FRAMES) on hardware.
 */
#ifndef PANEL_HAS_UPDATE_NET
#define PANEL_HAS_UPDATE_NET 0
#endif

#if PANEL_HAS_UPDATE_NET && !PANEL_HAS_HOME_DASHBOARD
#error "PANEL_HAS_UPDATE_NET needs PANEL_HAS_HOME_DASHBOARD (its version label)"
#endif

#if PANEL_HAS_VALVE_CONTROL && !PANEL_DGN_RX
#error "PANEL_HAS_VALVE_CONTROL needs PANEL_DGN_RX (the gateway's valve DGNs)"
#endif

/*
 * Logical (post-rotation) resolution of this panel's display, i.e. what the
 * UI layout code sees from lv_display_get_horizontal/vertical_resolution().
 *
 * The FIRMWARE gets this from board.h and never reads these macros; they let
 * the PC simulator size its window. The default is a 4.3B run in portrait;
 * main_cabinet sets 1024x600 in its own header.
 */
#ifndef PANEL_LOGICAL_W
#define PANEL_LOGICAL_W 480
#define PANEL_LOGICAL_H 800
#endif
