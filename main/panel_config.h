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
 * PANEL_HAS_CAN 0 = this panel has no CAN wiring at all; it relays
 * commands/status to/from a PANEL_IS_BRIDGE panel over ESP-NOW instead
 * (components/espnow_link). Real (CAN-connected) panels default to 1.
 * PANEL_INDEX is still allocated from panels/REGISTRY.md even for a
 * PANEL_HAS_CAN=0 panel — it doubles as the ESP-NOW peer identity, keeping
 * one allocation table for every panel regardless of role.
 */
#ifndef PANEL_HAS_CAN
#define PANEL_HAS_CAN 1
#endif

/*
 * PANEL_IS_BRIDGE 1 = this panel also runs the ESP-NOW side, forwarding
 * remote-panel commands onto its own CAN bus and mirroring real status
 * back out. Only meaningful (and only ever needed) on a PANEL_HAS_CAN=1
 * panel; v1 supports exactly one bridge per remote panel.
 */
#ifndef PANEL_IS_BRIDGE
#define PANEL_IS_BRIDGE 0
#endif

#if PANEL_IS_BRIDGE && !PANEL_HAS_CAN
#error "PANEL_IS_BRIDGE requires PANEL_HAS_CAN (a bridge relays to a real CAN bus)"
#endif

/*
 * PANEL_HAS_SCREEN_2 1 = this panel defines a second button grid
 * (PANEL_BUTTONS_2[] / PANEL_BUTTON_COUNT_2) alongside its normal
 * PANEL_BUTTONS[], and should have exactly one PANEL_BTN_SCREEN_SWITCH
 * button somewhere in each grid to flip between them. See main/ui/ui.c.
 */
#ifndef PANEL_HAS_SCREEN_2
#define PANEL_HAS_SCREEN_2 0
#endif

/*
 * PANEL_HAS_SCREEN_3 1 = a third screen (PANEL_BUTTONS_3[] /
 * PANEL_BUTTON_COUNT_3). Requires PANEL_HAS_SCREEN_2 — screens are numbered
 * consecutively, and ui.c walks them as a list.
 *
 * With more than two screens, a PANEL_BTN_SCREEN_SWITCH button must say
 * WHICH screen it targets, via instances[0] (0 = the main button grid). A
 * button with instance_count == 0 keeps the original toggle-between-0-and-1
 * behaviour, so a two-screen panel needs no changes.
 */
#ifndef PANEL_HAS_SCREEN_3
#define PANEL_HAS_SCREEN_3 0
#endif

#if PANEL_HAS_SCREEN_3 && !PANEL_HAS_SCREEN_2
#error "PANEL_HAS_SCREEN_3 requires PANEL_HAS_SCREEN_2 (screens are consecutive)"
#endif

/*
 * PANEL_HAS_SCREEN_4 1 = a fourth screen (PANEL_BUTTONS_4[] /
 * PANEL_BUTTON_COUNT_4). Same consecutive-numbering rule as screen 3.
 *
 * Added for main_cabinet's SOLAR section. The alternative was squeezing the
 * solar readout into its POWER section beside the battery bank and shore
 * power, which the simulator showed is genuinely out of room -- the bank's
 * SOC arc alone is 210 px wide and the pane is under 700. A side-nav panel
 * pays nothing for another section: the rail already navigates by target
 * screen rather than by position.
 */
#ifndef PANEL_HAS_SCREEN_4
#define PANEL_HAS_SCREEN_4 0
#endif

#if PANEL_HAS_SCREEN_4 && !PANEL_HAS_SCREEN_3
#error "PANEL_HAS_SCREEN_4 requires PANEL_HAS_SCREEN_3 (screens are consecutive)"
#endif

/*
 * PANEL_HAS_SCREEN_5 1 = a fifth screen (PANEL_BUTTONS_5[] /
 * PANEL_BUTTON_COUNT_5). Same consecutive-numbering rule as screens 3 and 4.
 *
 * Added for hvac_panel, which uses screen 0 as a launcher menu and needs
 * four detail screens beneath it (Thermostat / Power / Batteries / Tanks).
 */
#ifndef PANEL_HAS_SCREEN_5
#define PANEL_HAS_SCREEN_5 0
#endif

#if PANEL_HAS_SCREEN_5 && !PANEL_HAS_SCREEN_4
#error "PANEL_HAS_SCREEN_5 requires PANEL_HAS_SCREEN_4 (screens are consecutive)"
#endif

/*
 * PANEL_HAS_LIGHT_MASTER 1 = this panel carries a PANEL_BTN_LIGHT_MASTER
 * button. Declared rather than inferred: the preprocessor cannot look inside
 * PANEL_BUTTONS[] to see whether one is there, and the guard below needs to
 * know at compile time.
 *
 * (This replaced an older trick of testing for PANEL_MASTER_ON_COUNT, which
 * worked only while the master needed a declared scene list. It no longer
 * does — see PANEL_MASTER_GROUPS below.)
 */
#ifndef PANEL_HAS_LIGHT_MASTER
#define PANEL_HAS_LIGHT_MASTER 0
#endif

#if PANEL_HAS_LIGHT_MASTER && !PANEL_HAS_CAN
#error "PANEL_BTN_LIGHT_MASTER needs a CAN bus: its displayed state reads the \
local state manager, which only a PANEL_HAS_CAN panel populates, and its \
group-addressed frames have no room in the ESP-NOW command format."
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

#if PANEL_HAS_TAB_BAR && !PANEL_HAS_SCREEN_2
#error "PANEL_HAS_TAB_BAR needs at least two screens to switch between"
#endif

/*
 * PANEL_HAS_LIGHT_SWEEP 1 = this panel carries a PANEL_BTN_LIGHT_SWEEP
 * button (the sequential all-lights sweep). Declared for the same reason as
 * PANEL_HAS_LIGHT_MASTER above -- the preprocessor cannot see inside
 * PANEL_BUTTONS[].
 */
#ifndef PANEL_HAS_LIGHT_SWEEP
#define PANEL_HAS_LIGHT_SWEEP 0
#endif

#if PANEL_HAS_LIGHT_SWEEP && !PANEL_HAS_CAN && !PANEL_HAS_TAB_BAR
#error "PANEL_BTN_LIGHT_SWEEP needs a CAN bus: its displayed state reads the \
local state manager, and it sends per-instance DC_DIMMER_COMMAND_2 frames \
straight onto the bus."
#endif

/*
 * The RV-C groups a PANEL_BTN_LIGHT_MASTER button drives.
 *
 * Bus-confirmed 2026-08-28: this coach's factory LIGHT MASTER rocker sends
 * one DC_DIMMER_COMMAND_2 per group across exactly these six, addressed to
 * instance 0xFF. Replaying them is what makes our master behave identically
 * to the coach's own switch — including restoring each load's remembered
 * level rather than forcing a scene. Full capture in
 * docs/instance_map.yaml -> light_master.
 *
 * This is a property of the COACH, not of any one panel, so it lives here
 * rather than in an individual panel header — but a panel may override it if
 * a different rig ever needs to.
 *
 * ⚠️ The list is known to be what this rocker sends, which is the behaviour
 * being matched. A load in some other group is not covered by these frames,
 * and is not covered by the factory master either.
 */
#ifndef PANEL_MASTER_GROUPS
#define PANEL_MASTER_GROUPS { 0x84, 0x85, 0x86, 0x87, 0x88, 0x89 }
#endif

/*
 * PANEL_WANTS_TELEMETRY 1 = this CAN-connected panel also listens to the
 * ESP-NOW broadcast channel, in the receive-only TELEMETRY role (no unicast
 * peer, no keys, nothing actuable).
 *
 * Needed because some readings exist ONLY as broadcasts: the battery packs
 * and the Hughes Power Watchdog are on BLE links held by the basement
 * proxy, and no amount of CAN wiring reaches them. A remote panel gets this
 * for free as part of PANEL_HAS_CAN=0; a CAN panel that wants a battery or
 * shore-power section has to ask.
 */
/*
 * PANEL_DGN_RX 1 = this CAN panel reads battery, shore power and solar from
 * the gateway's custom DGNs (0FFC0-0FFCF, epic #98) instead of from ESP-NOW
 * telemetry. main/dgn_rx.c + dgn_convert.c; the readings land on the same
 * ui_on_*() entry points, so the screens are unchanged.
 */
/*
 * PANEL_THERMOSTAT_ALL_ZONES 1 = the thermostat screen gets an ALL COOL /
 * ALL AQUA / ALL OFF row (#106). Mode only; each zone keeps its setpoints.
 */
#ifndef PANEL_THERMOSTAT_ALL_ZONES
#define PANEL_THERMOSTAT_ALL_ZONES 0
#endif

#if PANEL_THERMOSTAT_ALL_ZONES && !PANEL_HAS_THERMOSTAT
#error "PANEL_THERMOSTAT_ALL_ZONES needs a thermostat screen (PANEL_HAS_THERMOSTAT)"
#endif

#ifndef PANEL_DGN_RX
#define PANEL_DGN_RX 0
#endif

#if PANEL_DGN_RX && !PANEL_HAS_CAN
#error "PANEL_DGN_RX reads DGNs off the CAN bus; a non-CAN panel cannot"
#endif

#ifndef PANEL_WANTS_TELEMETRY
#define PANEL_WANTS_TELEMETRY 0
#endif

#if PANEL_WANTS_TELEMETRY && !PANEL_HAS_CAN
#error "PANEL_WANTS_TELEMETRY is for CAN panels; a remote panel already receives telemetry"
#endif

/*
 * PANEL_ESPNOW_TELEMETRY_ONLY 1 = this NON-CAN panel takes the peerless
 * ESPNOW_ROLE_TELEMETRY (broadcast receive only), not the ESPNOW_ROLE_REMOTE
 * a plain PANEL_HAS_CAN=0 panel takes. It sends no commands and has no
 * unicast peer, so FIREFLY_ESPNOW_PEER_MAC / PMK / LMK are not consulted.
 *
 * hvac_panel needs this: it displays only broadcast telemetry (shore /
 * battery / tanks) plus its own local BLE thermostat, and mid_coach's v1
 * "one remote per bridge" peer slot is already taken by bedroom_remote.
 */
#ifndef PANEL_ESPNOW_TELEMETRY_ONLY
#define PANEL_ESPNOW_TELEMETRY_ONLY 0
#endif

#if PANEL_ESPNOW_TELEMETRY_ONLY && PANEL_HAS_CAN
#error "PANEL_ESPNOW_TELEMETRY_ONLY is for non-CAN panels; a CAN panel uses PANEL_WANTS_TELEMETRY"
#endif

/*
 * Thermostat (Micro-Air EasyTouch) capability flags. Declared rather than
 * inferred for the same reason as PANEL_HAS_LIGHT_MASTER -- the preprocessor
 * cannot see inside PANEL_BUTTONS*[], and main.c / ui.c need them at compile
 * time.
 *
 *   PANEL_HAS_THERMOSTAT   carries a PANEL_BTN_THERMOSTAT widget + the
 *                          ui_on_hvac_status() display path.
 *   PANEL_HAS_EASYTOUCH    additionally runs the EasyTouch BLE client
 *                          locally (components/easytouch, ble_host). Implies
 *                          PANEL_HAS_THERMOSTAT.
 *   PANEL_HVAC_BRIDGE      additionally accepts ESPNOW_FRAME_HVAC_CMD from
 *                          other panels and feeds them to its local client.
 *                          Requires PANEL_HAS_EASYTOUCH. (hvac_panel)
 *   PANEL_WANTS_HVAC_CONTROL  a display-only thermostat panel that sends its
 *                          mode/setpoint changes to the bridge over ESP-NOW
 *                          (needs FIREFLY_ESPNOW_HVAC_PEER_MAC). Requires
 *                          PANEL_HAS_THERMOSTAT and NOT PANEL_HAS_EASYTOUCH.
 */
#ifndef PANEL_HAS_EASYTOUCH
#define PANEL_HAS_EASYTOUCH 0
#endif

#ifndef PANEL_HAS_THERMOSTAT
#define PANEL_HAS_THERMOSTAT PANEL_HAS_EASYTOUCH
#endif

#if PANEL_HAS_EASYTOUCH && !PANEL_HAS_THERMOSTAT
#error "PANEL_HAS_EASYTOUCH implies PANEL_HAS_THERMOSTAT -- do not set it to 0"
#endif

#if PANEL_HAS_THERMOSTAT && !PANEL_HAS_SCREEN_2
#error "PANEL_HAS_THERMOSTAT needs a secondary screen to host the widget"
#endif

#ifndef PANEL_HVAC_BRIDGE
#define PANEL_HVAC_BRIDGE 0
#endif

#if PANEL_HVAC_BRIDGE && !PANEL_HAS_EASYTOUCH
#error "PANEL_HVAC_BRIDGE feeds the local EasyTouch client -- needs PANEL_HAS_EASYTOUCH"
#endif

#ifndef PANEL_WANTS_HVAC_CONTROL
#define PANEL_WANTS_HVAC_CONTROL 0
#endif

#if PANEL_WANTS_HVAC_CONTROL && (!PANEL_HAS_THERMOSTAT || PANEL_HAS_EASYTOUCH)
#error "PANEL_WANTS_HVAC_CONTROL is for a display-only thermostat panel (has THERMOSTAT, no EASYTOUCH)"
#endif

/*
 * PANEL_HAS_NAV_RAIL 1 = this panel shows a PERSISTENT side rail listing its
 * sections, with the selected one filling the rest of the screen, instead of
 * the whole-screen swap the other panels use. The panel header then defines
 * PANEL_NAV_RAIL[]/PANEL_NAV_RAIL_COUNT — plain panel_btn_def_t entries of
 * type PANEL_BTN_SCREEN_SWITCH, reusing the existing convention that
 * instances[0] names the target screen.
 *
 * Rail order is independent of screen index, so a panel can list its
 * sections in whatever order reads best while keeping its button grid on
 * screen 0 (where build_button_grid() handles it).
 *
 * This wants a landscape display; a portrait panel has no width to spare.
 */
#ifndef PANEL_HAS_NAV_RAIL
#define PANEL_HAS_NAV_RAIL 0
#endif

#if PANEL_HAS_NAV_RAIL && !PANEL_HAS_SCREEN_2
#error "PANEL_HAS_NAV_RAIL needs at least two screens to navigate between"
#endif

/*
 * PANEL_HAS_HOME_DASHBOARD 1 (#119, main_cabinet) = screen 0 is a dashboard
 * (main/ui/ui_dashboard.c): tanks, battery, shore, solar and the thermostat
 * zones at a glance, with PANEL_BUTTONS[] as the row of colour tiles along
 * its bottom. Every other screen gets a HOME button in the status bar. It
 * replaces the nav rail, so the two are exclusive.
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

#if PANEL_HAS_TAB_BAR && (PANEL_HAS_HOME_DASHBOARD || PANEL_HAS_NAV_RAIL)
#error "PANEL_HAS_TAB_BAR, PANEL_HAS_HOME_DASHBOARD and PANEL_HAS_NAV_RAIL each own the navigation; set only one"
#endif
#if PANEL_HAS_TAB_BAR
#undef PANEL_HAS_LIGHT_SWEEP
#define PANEL_HAS_LIGHT_SWEEP 1   /* the lights tab */
#endif
/* The redesigned screens (ui_kit.h) and the one-line tank alert. */
#define PANEL_HAS_NEW_SCREENS (PANEL_HAS_HOME_DASHBOARD || PANEL_HAS_TAB_BAR)

#if PANEL_HAS_HOME_DASHBOARD && PANEL_HAS_NAV_RAIL
#error "PANEL_HAS_HOME_DASHBOARD replaces the nav rail; set only one"
#endif
#if (PANEL_HAS_HOME_DASHBOARD || PANEL_PLAN_SCREEN_COUNT > 0) && !PANEL_HAS_SCREEN_5
#error "the dashboard / plan screens are laid out for a panel with all five button screens"
#endif

/*
 * Screen shown at boot, and returned to when the backlight idles off. 0 is
 * the main button grid. A rail panel typically wants a different one — the
 * grid is just one section among several, not the home screen.
 */
#ifndef PANEL_DEFAULT_SCREEN
#define PANEL_DEFAULT_SCREEN 0
#endif

/*
 * Columns in the main button grid. Two suits a portrait 4.3" panel; a wide
 * landscape panel fits more across and would otherwise stretch each button
 * into a letterbox.
 */
#ifndef PANEL_GRID_COLS
#define PANEL_GRID_COLS 2
#endif

/*
 * PANEL_HAS_VALVE_CONTROL 1 = this panel commands the DrainMaster dump
 * valves. A bridge panel (mid_coach) reaches the valve node (valves/) over
 * its own second ESP-NOW peer; a CAN-only panel (main_cabinet, #121) sends
 * the gateway's valve-command DGN 0FFCE and reads 0FFCD. Declared rather than inferred, same reason as PANEL_HAS_LIGHT_MASTER
 * -- the preprocessor cannot look inside PANEL_BUTTONS[] to see whether one
 * is there, and main.c's peer setup needs to know at compile time.
 *
 * The gateway does not act on 0FFCE until epic #98 step E, so on a CAN-only
 * panel the commands go out and nothing answers -- the tanks screen says so.
 */
#ifndef PANEL_HAS_VALVE_CONTROL
#define PANEL_HAS_VALVE_CONTROL 0
#endif

#if PANEL_HAS_VALVE_CONTROL && !PANEL_IS_BRIDGE && !PANEL_DGN_RX
#error "PANEL_HAS_VALVE_CONTROL needs PANEL_IS_BRIDGE (ESP-NOW valve peer) or PANEL_DGN_RX (the gateway's valve DGNs)"
#endif

/*
 * Logical (post-rotation) resolution of this panel's display, i.e. what the
 * UI layout code sees from lv_display_get_horizontal/vertical_resolution().
 *
 * The FIRMWARE gets this from board.h (BOARD_LCD_H/V_RES plus any rotation)
 * and never reads these macros; they exist so the PC simulator can size its
 * window to the panel it is previewing. The defaults reproduce exactly what
 * sim/main_sim.c computed before this existed:
 *   - nav-rail panels are landscape 7" boards, used unrotated: 800x480
 *   - everyone else is a 4.3B run rotated 90 deg to portrait: 480x800
 * A panel on a different-sized display overrides them in its own header
 * (main_cabinet: 1024x600 on the Waveshare 7B).
 */
#if !defined(PANEL_LOGICAL_W) || !defined(PANEL_LOGICAL_H)
#  if PANEL_HAS_NAV_RAIL
#    define PANEL_LOGICAL_W 800
#    define PANEL_LOGICAL_H 480
#  else
#    define PANEL_LOGICAL_W 480
#    define PANEL_LOGICAL_H 800
#  endif
#endif

/*
 * No panel runs a BLE client any more. The three JBD/Xiaoxiang battery
 * packs sit in the basement bay next to the headless proxy (proxy/), which
 * holds their BLE links and broadcasts the readings over ESP-NOW; a panel
 * just displays what arrives. The old PANEL_HAS_BLE_BATTERY switch is gone
 * rather than left as an unused option, since nothing selects it and the
 * radio-planning tradeoff behind the move is not one to re-litigate per
 * panel.
 */
