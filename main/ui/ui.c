/*
 * ui — panel screen: status bar, 2x4 button grid (optionally two, see
 * PANEL_HAS_SCREEN_2), idle auto-dim. Runs in the LVGL task on core 1.
 *
 * Touch never talks to TWAI (or ESP-NOW) directly: button callbacks post
 * through bridge_enqueue_dimmer_cmd(), which resolves at build time to
 * either the real CAN TX queue or an ESP-NOW frame to the bridge panel
 * (see PANEL_HAS_CAN, main/bridge_tx.c). Visual state is driven only by
 * ui_on_status(), i.e. by DC_DIMMER_STATUS_3 frames — relayed over
 * ESP-NOW on a remote panel, but never spoofed locally either way.
 * Tank-level widgets are driven separately by ui_on_tank_status(), fed by
 * TANK_STATUS frames — a different DGN/namespace, never routed through
 * ui_on_status().
 *
 * Screen 2 (PANEL_HAS_SCREEN_2) is either a tank readout (mid_coach's
 * SeeLevel FRESH/GREY/BLACK gauges, three genuinely separate tanks side by
 * side) or a battery-bank readout (bedroom_remote's single combined
 * JBD-BMS summary — the three packs are wired in parallel, so they are one
 * bank, not three batteries). Both use the same generic
 * build_screen2_row() layout since ui_dimmer_button_create() already
 * dispatches to the right gauge widget by button type, so ui.c stays
 * panel-agnostic rather than hardcoding which panel gets which screen.
 * Whichever screen-2 flavor is showing, idle_timer_cb() switches back to
 * screen 1 once the backlight goes fully idle-off, so a secondary screen
 * is never left showing after the user walks away.
 */
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "sdkconfig.h"
#include "lvgl.h"

#include "board.h"
#include "bridge_tx.h"
#include "firefly_version.h"
#include "panel_config.h"
#include "state_manager.h"
#include "ui_dimmer_button.h"
#include "ui_metrics.h"
#if PANEL_HAS_HOME_DASHBOARD
#include "ui_dashboard.h"
#endif
#if PANEL_HAS_TAB_BAR
#include "coach_lights.h"
#include "ui_tabs.h"
#endif
#if PANEL_HAS_NEW_SCREENS
#include "ui_kit.h"
#include "ui_sections.h"
#include "valve_tap.h"
#endif
#if PANEL_PLAN_SCREEN_COUNT > 0
#include "ui_plan.h"
#endif
#include "ui_theme.h"

#if PANEL_HAS_SCREEN_2
#include "jbd_bms_protocol.h"
#endif

static const char *TAG = "ui";

#if PANEL_HAS_TAB_BAR
#define STATUSBAR_H         UI_TABS_HEADER_H
#else
#define STATUSBAR_H         UI_STATUSBAR_H
#endif
#define IDLE_DIM_TIMEOUT_MS 120000
#define IDLE_OFF_TIMEOUT_MS 300000
#define IDLE_DIM_PERCENT    50

/* Tank status thresholds (percent). "OK" is anything below WARN. */
#define TANK_WARN_PCT  80
#define TANK_FULL_PCT  89 /* i.e. "over 88%" */
#define TANK_STATUS_TIMER_MS 500

#define BATTERY_STATUS_TIMER_MS 1000

/*
 * Battery readings reach this panel as ESP-NOW telemetry broadcasts from the
 * basement BLE proxy — that node sits beside the packs in the bay and holds
 * all three BLE links, so no panel talks to a BMS itself any more.
 *
 * The proxy re-broadcasts once per battery poll interval, so a pack is only
 * called stale after roughly three missed broadcasts. Same 3x rule (and same
 * reason) as jbd_bms_client.c's own health window: tolerate a dropped frame
 * or two before telling the user a pack has gone away.
 */
#define BATTERY_STALE_MS (3 * CONFIG_FIREFLY_BATTERY_POLL_INTERVAL_MS)

/*
 * Shore power (Hughes Power Watchdog, relayed from the basement BLE proxy).
 * Shown in the status bar rather than on a screen of its own: volts and amps
 * per line is a glanceable pair of numbers, and it means any remote panel
 * gets it for free without needing a screen-2 layout.
 *
 * The proxy re-broadcasts every few seconds, so silence longer than this
 * means the proxy is down, out of range, or lost its BLE link -- show "--"
 * rather than a frozen reading that looks live.
 */
#define SHORE_POWER_STALE_MS  20000
#define SHORE_POWER_TIMER_MS  1000

/*
 * Derived from the broadcast interval, never hardcoded -- the same rule the
 * battery window follows above, and for the same reason: a fixed window
 * silently becomes SHORTER than the producer's interval the moment that
 * interval is raised, and every reading then reads as permanently stale
 * between broadcasts.
 */
#define SOLAR_STALE_MS (3 * CONFIG_FIREFLY_SOLAR_BROADCAST_INTERVAL_MS)
#define SOLAR_TIMER_MS 1000

/* The thermostat reading is either the on-panel BLE client's (PANEL_HAS_
 * EASYTOUCH, `valid` from easytouch_client_healthy()) or an ESP-NOW
 * broadcast from hvac_panel (aged out on silence like battery/shore/solar).
 * hvac_status_timer_cb handles both: it repaints from the cache, and treats
 * the reading as stale past 3x the broadcast interval. */
#define HVAC_STATUS_TIMER_MS 1000
#define HVAC_STALE_MS (3 * CONFIG_FIREFLY_HVAC_BROADCAST_INTERVAL_MS)

/* Upper bound on main-grid rows (PANEL_GRID_COLS columns each). */
#define GRID_MAX_ROWS 6

#if PANEL_HAS_NAV_RAIL
/* Width of the persistent section rail. Wide enough for the section names
 * without wrapping, narrow enough to leave the content pane the bulk of the
 * landscape panel. Value in ui_metrics.h (168 on the 800x480 non-B 7",
 * wider on the 1024x600 7B). */
#define NAV_RAIL_W UI_NAV_RAIL_W
#endif

/* How often the master light button re-reads "is any light on" from the
 * state manager. One second matches the other status timers here and is far
 * below the rate at which anyone notices a light change. */
#define MASTER_TIMER_MS 1000

typedef enum {
    BACKLIGHT_NORMAL,
    BACKLIGHT_DIMMED,
    BACKLIGHT_OFF,
} backlight_state_t;

static lv_obj_t *s_buttons[PANEL_BUTTON_COUNT];
static lv_obj_t *s_dim_overlay;

/* The one PANEL_BTN_LIGHT_MASTER widget, if this panel has one. Held
 * directly rather than re-scanned every tick: master_timer_cb runs once a
 * second and there is at most one of these per panel. */
static lv_obj_t *s_master_btn;

/* The one PANEL_BTN_LIGHT_SWEEP widget, if this panel has one. master_timer_cb
 * refreshes its "any light on" display alongside s_master_btn. */
static lv_obj_t *s_lightsweep_btn;

#if PANEL_HAS_NAV_RAIL
static lv_obj_t *s_rail_buttons[PANEL_NAV_RAIL_COUNT];
#endif
static backlight_state_t s_backlight_state;
static bool s_ui_ready;

/* Shore-power cache. Not gated on panel role: the readings arrive as
 * broadcasts that any panel can receive, and a CAN panel can show them just
 * as well as a remote one. Panels without a shore section simply never
 * create the timer that reads this. */
static lv_obj_t       *s_shore_label;
static ui_shore_power_t s_shore;
static bool             s_shore_seen;
static uint32_t         s_shore_last_ms;

/* Solar cache, same shape and same reasoning as the shore-power one above:
 * ui_on_solar_status() only caches, and solar_timer_cb owns the staleness
 * decision, so exactly one place decides what the readout says. */
static ui_solar_status_t s_solar;
static bool              s_solar_seen;
static uint32_t          s_solar_last_ms;

/*
 * Valve cache, two slots (0 = grey, 1 = black) -- same shape and reasoning
 * as shore/solar above. Only a panel with PANEL_HAS_VALVE_CONTROL ever calls
 * ui_on_valve_status() (from main/main.c over ESP-NOW, or main/dgn_rx.c from
 * the gateway's 0FFCD), so this is inert dead state anywhere else, same as the
 * battery cache is on a panel with no battery section.
 */
#define VALVE_COUNT 2
#define VALVE_STALE_MS (3 * CONFIG_FIREFLY_VALVE_RESYNC_INTERVAL_MS)
#define VALVE_TIMER_MS 1000
static uint8_t  s_valve_position[VALVE_COUNT];
static bool     s_valve_seen[VALVE_COUNT];
static uint32_t s_valve_last_ms[VALVE_COUNT];

#if PANEL_HAS_THERMOSTAT
/* Thermostat cache. ui_on_hvac_status() only stores; hvac_status_timer_cb
 * repaints and owns the staleness decision. */
static easytouch_status_t s_hvac;
static bool               s_hvac_valid;
static bool               s_hvac_seen;
static uint32_t           s_hvac_last_ms;
#endif

#if PANEL_HAS_SCREEN_2
static lv_obj_t *s_buttons_2[PANEL_BUTTON_COUNT_2];
static lv_obj_t *s_tank_status_label;
static bool      s_grey_found, s_black_found;
static uint8_t   s_grey_instance, s_black_instance;
static bool      s_tank_critical;
static bool      s_tank_blink_on;
static bool      s_screen2_is_battery;
#endif
#if PANEL_HAS_SCREEN_3
static lv_obj_t *s_buttons_3[PANEL_BUTTON_COUNT_3];
#endif
#if PANEL_HAS_SCREEN_4
static lv_obj_t *s_buttons_4[PANEL_BUTTON_COUNT_4];
#endif
#if PANEL_HAS_SCREEN_5
static lv_obj_t *s_buttons_5[PANEL_BUTTON_COUNT_5];
#endif

#if PANEL_HAS_SCREEN_2
/*
 * Screens as a list rather than a pair of named globals: a panel can now
 * have a main grid plus several read-only screens (bedroom_remote has
 * battery and shore power), and every screen is built up front and kept
 * updated even while hidden, so switching to one never shows stale state.
 */
#define UI_SCREEN_COUNT \
    (1 + PANEL_HAS_SCREEN_2 + PANEL_HAS_SCREEN_3 + PANEL_HAS_SCREEN_4 + PANEL_HAS_SCREEN_5 + \
     PANEL_PLAN_SCREEN_COUNT)

#if PANEL_PLAN_SCREEN_COUNT > 0
/* Plan screens (#119) come after the five button screens. Each gets a
 * button list as long as every plan item put together -- an upper bound,
 * a few dozen pointers. */
#define PLAN_SCREEN_FIRST 5
#define PLAN_ITEMS_MAX (sizeof(PANEL_PLAN_ITEMS) / sizeof(PANEL_PLAN_ITEMS[0]))
static lv_obj_t *s_plan_buttons[PANEL_PLAN_SCREEN_COUNT][PLAN_ITEMS_MAX];
#endif

#if PANEL_HAS_HOME_DASHBOARD
/* Status-bar HOME button, hidden on the dashboard itself. */
static lv_obj_t *s_home_btn;
static lv_obj_t *s_title;
static lv_obj_t *s_version_label;
static const panel_btn_def_t k_home_def = {
    .label = "HOME", .type = PANEL_BTN_SCREEN_SWITCH, .instances = {0}, .instance_count = 1,
};
#endif
#if PANEL_HAS_NEW_SCREENS
static lv_obj_t *s_tank_dot;
/* Last bank the battery timer combined. */
static jbd_bms_bank_t s_dash_bank;
static bool           s_dash_have_bank;
static uint8_t        s_dash_packs_cfg;
#endif

typedef struct {
    lv_obj_t              *root;
    lv_obj_t             **buttons;
    const panel_btn_def_t *defs;
    uint32_t               count;
} ui_screen_t;

static ui_screen_t s_screens[UI_SCREEN_COUNT];
static uint8_t     s_active_screen;

static void show_screen(uint8_t index);
#endif

/* ------------------------------------------------------- backlight ------ */

/*
 * The 4.3B backlight enable (CH422G EXIO2) is on/off only, so intermediate
 * brightness is emulated with a translucent black overlay on the LVGL top
 * layer; percent == 0 drives EXIO2 low for a real hardware off, not just a
 * fully-opaque overlay. When the hardware PWM TODO in board_4_3b.h is
 * resolved, route percent to board_backlight_set_percent() and drop the
 * overlay opacity.
 */
static void apply_backlight(uint8_t percent)
{
    board_backlight_set_percent(percent);
    if (percent >= 100) {
        lv_obj_add_flag(s_dim_overlay, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_dim_overlay, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(s_dim_overlay,
                                (lv_opa_t)(LV_OPA_COVER * (100 - percent) / 100),
                                0);
    }
}

static void dim_overlay_event_cb(lv_event_t *e)
{
    /* Wake touch for the fully-OFF stage only: restore brightness and
     * swallow the press so the button underneath never fires (the screen
     * is dark, the tap can't have been aimed at anything). The overlay is
     * only CLICKABLE while BACKLIGHT_OFF; while merely dimmed it is left
     * non-clickable so a tap falls straight through to the button, and
     * idle_timer_cb brings the backlight back up on its next tick. */
    if (lv_event_get_code(e) == LV_EVENT_PRESSED && s_backlight_state == BACKLIGHT_OFF) {
        s_backlight_state = BACKLIGHT_NORMAL;
        lv_obj_remove_flag(s_dim_overlay, LV_OBJ_FLAG_CLICKABLE);
        apply_backlight(100);
    }
}

static void idle_timer_cb(lv_timer_t *t)
{
    (void)t;

#if PANEL_HAS_SCREEN_2
    /* A critical (>88%) grey/black tank overrides idle dimming entirely:
     * this is a "go empty the tank" alert, the screen must stay readable.
     * Only touch the backlight on the transition (or if some other state
     * left it non-normal) to avoid a CH422G write every tick. */
    if (s_tank_critical) {
        if (s_backlight_state != BACKLIGHT_NORMAL) {
            s_backlight_state = BACKLIGHT_NORMAL;
            lv_obj_remove_flag(s_dim_overlay, LV_OBJ_FLAG_CLICKABLE);
            apply_backlight(100);
        }
        return;
    }
#endif

    uint32_t inactive_ms = lv_display_get_inactive_time(NULL);

    /* Woke from the DIMMED stage: the overlay is left non-clickable while
     * dimmed, so the tap that reset the inactivity timer already passed
     * through to the button and fired it. All that's left here is to bring
     * the backlight back to full. */
    if (s_backlight_state == BACKLIGHT_DIMMED && inactive_ms <= IDLE_DIM_TIMEOUT_MS) {
        s_backlight_state = BACKLIGHT_NORMAL;
        apply_backlight(100);
        return;
    }

    if (s_backlight_state == BACKLIGHT_NORMAL && inactive_ms > IDLE_DIM_TIMEOUT_MS) {
        s_backlight_state = BACKLIGHT_DIMMED;
        apply_backlight(IDLE_DIM_PERCENT);
        /* Overlay deliberately left NON-clickable: buttons stay visible at
         * this stage, so a tap should actuate the load and merely also wake
         * the screen (handled by the branch above on the next tick). */
        ESP_LOGI(TAG, "idle %lu ms -> dimmed", (unsigned long)inactive_ms);
    } else if (s_backlight_state == BACKLIGHT_DIMMED && inactive_ms > IDLE_OFF_TIMEOUT_MS) {
        s_backlight_state = BACKLIGHT_OFF;
        apply_backlight(0);
        /* Screen is now dark -- arm the overlay so the first tap only wakes
         * and can't blind-press whatever button happens to be underneath. */
        lv_obj_add_flag(s_dim_overlay, LV_OBJ_FLAG_CLICKABLE);
        ESP_LOGI(TAG, "idle %lu ms -> backlight off", (unsigned long)inactive_ms);
#if PANEL_HAS_SCREEN_2
        /* Screen actually going dark -- don't leave whichever section the
         * last person opened showing for whoever glances at it next; fall
         * back to this panel's home screen. On a rail panel that is not
         * necessarily screen 0, which is just the button grid. */
        if (s_active_screen != PANEL_DEFAULT_SCREEN) {
            show_screen(PANEL_DEFAULT_SCREEN);
        }
#endif
    }
}

#if PANEL_HAS_SCREEN_2
/* ------------------------------------------------------- tank status ---- */

/*
 * One tank's level. A remote panel has no bus and so no state manager: its
 * readings are the gateway's broadcasts, kept here and dropped on silence.
 */
#if PANEL_HAS_NEW_SCREENS && PANEL_HAS_CAN
static bool tank_level(uint8_t instance, uint8_t *pct)
{
    return state_manager_get_tank(instance, pct);
}
#elif PANEL_HAS_TAB_BAR
#define TANK_SLOTS    3u
#define TANK_STALE_MS 60000
static struct { uint8_t pct; bool valid; uint32_t ms; } s_tank_rx[TANK_SLOTS];

static bool tank_level(uint8_t instance, uint8_t *pct)
{
    if (instance >= TANK_SLOTS || !s_tank_rx[instance].valid ||
        (lv_tick_get() - s_tank_rx[instance].ms) > TANK_STALE_MS) {
        return false;
    }
    *pct = s_tank_rx[instance].pct;
    return true;
}
#endif

#if PANEL_HAS_NEW_SCREENS
static bool valve_seen_open(uint8_t v)
{
    return s_valve_seen[v] && s_valve_position[v] == VALVE_TAP_POS_OPEN &&
           (lv_tick_get() - s_valve_last_ms[v]) <= VALVE_STALE_MS;
}

/*
 * The status bar's one-line alert: an open dump valve first, then whichever of
 * grey / black is fuller, by name and percentage. Either tank alone is enough;
 * one silent sensor must not hide a full tank.
 */
static void tank_status_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_tank_status_label == NULL) {
        return;
    }
    uint8_t grey = 0, black = 0;
    const bool grey_ok = tank_level(s_grey_instance, &grey);
    const bool black_ok = tank_level(s_black_instance, &black);
    const bool use_black = black_ok && (!grey_ok || black > grey);
    const uint8_t pct = use_black ? black : grey;
    const bool any = grey_ok || black_ok;
    const bool open[VALVE_COUNT] = { valve_seen_open(0), valve_seen_open(1) };
    const bool full = any && pct >= TANK_FULL_PCT;

    char buf[40];
    uint32_t color = C_WHITE, dot = C_POWER;
    /* A full tank keeps the screen lit -- but not on a panel that only passes
     * the news on, like the one beside the bed. */
    s_tank_critical = full && s_grey_found;
    s_tank_blink_on = !s_tank_blink_on;
    if (open[0] || open[1]) {
        const char *which = open[0] ? "GREY VALVE" : "BLACK VALVE";
        snprintf(buf, sizeof(buf), "%s OPEN", open[0] && open[1] ? "BOTH VALVES" : which);
        color = dot = C_ERR;
    } else if (!any) {
        snprintf(buf, sizeof(buf), "Tanks --");
        color = dot = C_DIM;
    } else {
        const char *what = "";
        if (pct >= TANK_FULL_PCT) {
            what = ", EMPTY NOW";
            color = dot = C_ERR;
        } else if (pct >= TANK_WARN_PCT) {
            what = ", empty soon";
            color = C_WARN_TXT;
            dot = C_WARN;
        }
        snprintf(buf, sizeof(buf), "%s %u%%%s", use_black ? "Black" : "Grey", (unsigned)pct,
                 what);
    }
    put(s_tank_status_label, buf);
    ink(s_tank_status_label, color);
    fill(s_tank_dot, dot);
    /* The dot blinks while a tank is full; the words stay readable. */
    show(s_tank_dot, !full || s_tank_blink_on);
    lv_obj_align_to(s_tank_dot, s_tank_status_label, LV_ALIGN_OUT_LEFT_MID, -10, 0);
}
#else
static void tank_status_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_tank_status_label == NULL || !s_grey_found || !s_black_found) {
        return;
    }

    uint8_t grey_pct = 0, black_pct = 0;
    bool grey_valid = state_manager_get_tank(s_grey_instance, &grey_pct);
    bool black_valid = state_manager_get_tank(s_black_instance, &black_pct);

    s_tank_blink_on = !s_tank_blink_on;

    if (!grey_valid || !black_valid) {
        s_tank_critical = false;
        lv_label_set_text(s_tank_status_label, "Grey-Black --");
        lv_obj_set_style_text_color(s_tank_status_label, UI_COLOR_TEXT_DIM, 0);
        lv_obj_remove_flag(s_tank_status_label, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    const uint8_t worst = grey_pct > black_pct ? grey_pct : black_pct;

    if (worst >= TANK_FULL_PCT) {
        s_tank_critical = true;
        lv_label_set_text(s_tank_status_label, "Grey-Black FULL");
        lv_obj_set_style_text_color(s_tank_status_label, UI_COLOR_ERR, 0);
        /* Blink by toggling visibility every tick. */
        if (s_tank_blink_on) {
            lv_obj_remove_flag(s_tank_status_label, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_tank_status_label, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (worst >= TANK_WARN_PCT) {
        s_tank_critical = false;
        lv_label_set_text(s_tank_status_label, "Grey-Black Warn");
        lv_obj_set_style_text_color(s_tank_status_label, UI_COLOR_WARN, 0);
        lv_obj_remove_flag(s_tank_status_label, LV_OBJ_FLAG_HIDDEN);
    } else {
        s_tank_critical = false;
        lv_label_set_text(s_tank_status_label, "Grey-Black OK");
        lv_obj_set_style_text_color(s_tank_status_label, UI_COLOR_TEXT, 0);
        lv_obj_remove_flag(s_tank_status_label, LV_OBJ_FLAG_HIDDEN);
    }
}

#endif /* PANEL_HAS_NEW_SCREENS */

/* ----------------------------------------------------- battery status --- */

/*
 * Kconfig MAC per battery slot. On a panel these are DISPLAY LABELS ONLY —
 * they name the rows in the detail popup so a physical pack can be
 * identified during bench troubleshooting. The connection config that
 * actually matters lives on the proxy now.
 *
 * A slot therefore counts as configured if it has a real MAC label *or* if
 * telemetry has ever arrived for it: a panel flashed without the labels
 * degrades to unlabeled-but-live rows rather than showing nothing at all.
 */
static const char *const k_battery_macs[JBD_BMS_MAX_BATTERIES] = {
    CONFIG_FIREFLY_BATTERY_1_MAC,
    CONFIG_FIREFLY_BATTERY_2_MAC,
    CONFIG_FIREFLY_BATTERY_3_MAC,
};

static jbd_bms_status_t s_battery[JBD_BMS_MAX_BATTERIES];
static uint32_t         s_battery_last_ms[JBD_BMS_MAX_BATTERIES];
static bool             s_battery_seen[JBD_BMS_MAX_BATTERIES];
static bool             s_battery_online[JBD_BMS_MAX_BATTERIES];

static bool battery_slot_labeled(uint8_t index)
{
    return strcmp(k_battery_macs[index], "00:00:00:00:00:00") != 0;
}

/* Fresh means: the producer reported this pack as answering, and its
 * broadcast has not aged out. Both have to hold — the proxy keeps
 * broadcasting a slot it has lost the BLE link to, flagged offline, so that
 * a panel can distinguish "pack is gone" from "the whole proxy is gone". */
static bool battery_slot_fresh(uint8_t index)
{
    return s_battery_seen[index] && s_battery_online[index] &&
           (lv_tick_get() - s_battery_last_ms[index]) <= BATTERY_STALE_MS;
}

/*
 * Combines whichever packs are currently fresh into a single bank reading
 * and pushes that, plus the per-pack detail, to the summary widget.
 *
 * The packs are wired in parallel, so this is deliberately one reading, not
 * three: jbd_bms_combine() does the aggregation (pure C, host-tested), and
 * only packs that are actually reporting are handed to it, so a pack
 * dropping off shrinks the bank rather than dragging the averages toward
 * zero.
 */
static void battery_status_timer_cb(lv_timer_t *t)
{
    (void)t;

    jbd_bms_status_t       live[JBD_BMS_MAX_BATTERIES];
    ui_battery_pack_info_t detail[JBD_BMS_MAX_BATTERIES];
    uint8_t live_count = 0;
    uint8_t configured_count = 0;

    memset(detail, 0, sizeof(detail));

    for (uint8_t i = 0; i < JBD_BMS_MAX_BATTERIES; i++) {
        detail[i].configured = battery_slot_labeled(i) || s_battery_seen[i];
        snprintf(detail[i].mac, sizeof(detail[i].mac), "%s",
                 battery_slot_labeled(i) ? k_battery_macs[i] : "--");
        if (!detail[i].configured) {
            continue;
        }
        configured_count++;

        if (battery_slot_fresh(i)) {
            detail[i].online = true;
            detail[i].status = s_battery[i];
            live[live_count++] = s_battery[i];
        }
    }

    jbd_bms_bank_t bank;
    const bool have_bank = jbd_bms_combine(live, live_count, &bank);
#if PANEL_HAS_NEW_SCREENS
    s_dash_bank = bank;
    s_dash_have_bank = have_bank;
    s_dash_packs_cfg = configured_count;
#endif

    /* Sweep every screen, not just screen 2 (issue #57). This used to walk
     * s_buttons_2[] alone, which silently assumed the bank readout lives on
     * screen 2 — true when only bedroom_remote had one. mid_coach puts it on
     * screen 3, and the readout simply never updated: it built fine, showed
     * "--" forever, and nothing logged. The shore and solar timers already
     * sweep s_screens[]; this is the same fix.
     * ui_dimmer_button_update_bank() ignores any button that isn't a
     * PANEL_BTN_BATTERY_SUMMARY, so passing it every button is safe. */
    for (uint8_t sc = 0; sc < UI_SCREEN_COUNT; sc++) {
        for (uint32_t j = 0; j < s_screens[sc].count; j++) {
            if (s_screens[sc].buttons[j] != NULL) {
                ui_dimmer_button_update_bank(s_screens[sc].buttons[j],
                                             have_bank ? &bank : NULL,
                                             detail, JBD_BMS_MAX_BATTERIES,
                                             configured_count);
            }
        }
    }
}
#endif

/* ------------------------------------------------------- shore power ---- */

static void shore_power_timer_cb(lv_timer_t *t)
{
    (void)t;

    const bool stale = !s_shore_seen ||
                       (lv_tick_get() - s_shore_last_ms) > SHORE_POWER_STALE_MS;

#if PANEL_HAS_SCREEN_2
    /* Feed the full Line 1 / Line 2 readout wherever it lives. Staleness is
     * decided once, here, so the status-bar summary and the detail screen
     * can never disagree about whether the data is live. */
    const ui_shore_reading_t reading = {
        .line_count   = s_shore.line_count,
        .error_code   = s_shore.error_code,
        .frequency_hz = s_shore.frequency_hz,
        .volts = { s_shore.volts[0], s_shore.volts[1] },
        .amps  = { s_shore.amps[0],  s_shore.amps[1]  },
        .watts = { s_shore.watts[0], s_shore.watts[1] },
    };
    for (uint8_t s = 0; s < UI_SCREEN_COUNT; s++) {
        for (uint32_t i = 0; i < s_screens[s].count; i++) {
            if (s_screens[s].buttons[i] != NULL) {
                ui_dimmer_button_update_shore(s_screens[s].buttons[i], &reading, !stale);
            }
        }
    }
#endif

    if (s_shore_label == NULL) {
        return;
    }
    if (stale) {
        lv_label_set_text(s_shore_label, "Shore --");
        lv_obj_set_style_text_color(s_shore_label, UI_COLOR_TEXT_DIM, 0);
        return;
    }

    char buf[48];
    if (s_shore.line_count >= 2) {
        snprintf(buf, sizeof(buf), "%.0fV %.0fA  %.0fV %.0fA",
                 (double)s_shore.volts[0], (double)s_shore.amps[0],
                 (double)s_shore.volts[1], (double)s_shore.amps[1]);
    } else {
        snprintf(buf, sizeof(buf), "%.0fV %.0fA",
                 (double)s_shore.volts[0], (double)s_shore.amps[0]);
    }
    lv_label_set_text(s_shore_label, buf);
    /* The Watchdog's own error code is the authoritative "something is
     * wrong with the pedestal" signal -- surface it as color rather than
     * trying to re-derive limits from the raw volts here. */
    lv_obj_set_style_text_color(s_shore_label,
                                s_shore.error_code != 0 ? UI_COLOR_ERR : UI_COLOR_TEXT, 0);
}
/* -------------------------------------------------------------- solar --- */

/*
 * Guarded on PANEL_HAS_SCREEN_2, not on "does this panel have a solar
 * button": the sweep walks s_screens[], which only exists when the panel has
 * secondary screens at all. A lights-only panel has none, and without this
 * the function would fail to compile there rather than simply going unused.
 */
#if PANEL_HAS_SCREEN_2
/*
 * Repaints every PANEL_BTN_SOLAR widget once a second from the cache.
 *
 * Staleness is decided here rather than at receive time so there is exactly
 * one answer to "is this reading live", and so a controller that simply goes
 * quiet ages out to "--" instead of leaving the last good numbers on screen
 * looking current. A frame the proxy explicitly flagged offline counts the
 * same way -- it means the BLE link is down, which is not a reading.
 */
static void solar_timer_cb(lv_timer_t *t)
{
    (void)t;

    const bool stale = !s_solar_seen ||
                       (lv_tick_get() - s_solar_last_ms) > SOLAR_STALE_MS;
    const bool valid = !stale && s_solar.online;

    const ui_solar_reading_t reading = {
        .charge_state      = s_solar.charge_state,
        .battery_volts     = s_solar.battery_volts,
        .pv_volts          = s_solar.pv_volts,
        .pv_amps           = s_solar.pv_amps,
        .pv_watts          = s_solar.pv_watts,
        .temp_valid        = s_solar.temp_valid,
        .controller_temp_f = s_solar.controller_temp_f,
        .battery_temp_f    = s_solar.battery_temp_f,
    };

    for (uint8_t sc = 0; sc < UI_SCREEN_COUNT; sc++) {
        for (uint32_t i = 0; i < s_screens[sc].count; i++) {
            if (s_screens[sc].buttons[i] != NULL) {
                ui_dimmer_button_update_solar(s_screens[sc].buttons[i], &reading, valid);
            }
        }
    }
}

#if PANEL_HAS_THERMOSTAT
/* ui_thermostat builds the Change; bridge_tx routes it -- to the local BLE
 * client on hvac_panel, or over ESP-NOW to hvac_panel on a display-only
 * panel. Either way there is no ack; the next status read/broadcast is the
 * confirmation. */
static void hvac_cmd_forward(const easytouch_change_t *c)
{
    bridge_enqueue_hvac_change(c);
}

/* Repaints every PANEL_BTN_THERMOSTAT widget from the cache, and ages the
 * reading out on silence (a broadcast consumer never gets an explicit
 * invalid; hvac_panel's pump also just stops updating s_hvac_last_ms if the
 * client goes unhealthy). */
static void hvac_status_timer_cb(lv_timer_t *t)
{
    (void)t;
    const bool stale = !s_hvac_seen ||
                       (lv_tick_get() - s_hvac_last_ms) > HVAC_STALE_MS;
    const bool valid = s_hvac_valid && !stale;
#if PANEL_HAS_HOME_DASHBOARD
    ui_climate_update(&s_hvac, valid);
#elif PANEL_HAS_TAB_BAR
    ui_tabs_climate_update(&s_hvac, valid);
#endif
    for (uint8_t sc = 0; sc < UI_SCREEN_COUNT; sc++) {
        for (uint32_t i = 0; i < s_screens[sc].count; i++) {
            if (s_screens[sc].buttons[i] != NULL) {
                ui_dimmer_button_update_thermostat(s_screens[sc].buttons[i],
                                                   &s_hvac, valid);
            }
        }
    }
}
#endif
#endif /* PANEL_HAS_SCREEN_2 */
/* ---------------------------------------------------------- dashboard --- */

#if PANEL_HAS_NEW_SCREENS
/* What the POWER screen shows, with the one staleness rule per source. */
static ui_power_data_t power_data(void)
{
    const uint32_t now = lv_tick_get();
    ui_power_data_t p = {
        .bank = s_dash_have_bank ? &s_dash_bank : NULL,
        .configured = s_dash_packs_cfg,
        .shore = s_shore_seen && (now - s_shore_last_ms) <= SHORE_POWER_STALE_MS
                     ? &s_shore : NULL,
        .solar = s_solar_seen && s_solar.online && (now - s_solar_last_ms) <= SOLAR_STALE_MS
                     ? &s_solar : NULL,
    };
    for (uint8_t i = 0; i < UI_POWER_PACKS; i++) {
        p.pack[i] = battery_slot_fresh(i) ? &s_battery[i] : NULL;
    }
    return p;
}
#endif

#if PANEL_HAS_TAB_BAR
static void tabs_timer_cb(lv_timer_t *t)
{
    (void)t;
    static const uint8_t tank_instance[3] = { 0, 2, 1 };   /* fresh, grey, black */
    ui_tabs_data_t d = { .power = power_data() };
    for (uint8_t i = 0; i < 3u; i++) {
        d.tank_valid[i] = tank_level(tank_instance[i], &d.tank_pct[i]);
    }
    for (uint8_t v = 0; v < VALVE_COUNT; v++) {
        d.valve_open[v] = valve_seen_open(v);
    }
    ui_tabs_update(&d);
    ui_tabs_lights_count(coach_lights_heard(), coach_lights_on());
}
#endif

#if PANEL_HAS_HOME_DASHBOARD
/*
 * Feeds the home dashboard once a second from the same caches, and with the
 * same staleness rules, as the full-size readouts -- so the dashboard can
 * never claim a reading the POWER / SOLAR / CLIMATE screens call stale.
 */
static void dashboard_timer_cb(lv_timer_t *t)
{
    (void)t;
    static const char *const zone_names[3] = {
        CONFIG_FIREFLY_EASYTOUCH_ZONE0_NAME,
        CONFIG_FIREFLY_EASYTOUCH_ZONE1_NAME,
        CONFIG_FIREFLY_EASYTOUCH_ZONE2_NAME,
    };
    static const uint8_t tank_instance[3] = { 0, 2, 1 };   /* fresh, grey, black */

    ui_dash_data_t d;
    memset(&d, 0, sizeof(d));

    for (int i = 0; i < 3; i++) {
        d.tank_valid[i] = state_manager_get_tank(tank_instance[i], &d.tank_pct[i]);
    }

    d.bank_valid = s_dash_have_bank;
    if (s_dash_have_bank) {
        d.soc = s_dash_bank.soc_percent;
        d.volts = s_dash_bank.voltage_v;
        d.amps = s_dash_bank.current_a;
        d.hours = s_dash_bank.hours;
        d.packs = s_dash_bank.pack_count;
    }
    d.packs_configured = s_dash_packs_cfg;

    const ui_power_data_t p = power_data();
    d.shore_valid = p.shore != NULL;
    if (d.shore_valid) {
        d.shore_lines = s_shore.line_count;
        d.shore_volts = s_shore.volts[0];
        d.shore_amps[0] = s_shore.amps[0];
        d.shore_amps[1] = s_shore.amps[1];
    }

    d.solar_valid = p.solar != NULL;
    d.solar_watts = s_solar.pv_watts;

#if PANEL_HAS_THERMOSTAT
    d.hvac_valid = s_hvac_valid && s_hvac_seen &&
                   (lv_tick_get() - s_hvac_last_ms) <= HVAC_STALE_MS;
    d.hvac = &s_hvac;
#endif
    d.zone_names = zone_names;

    ui_dashboard_update(&d);

    ui_power_update(&p);
    ui_solar_update(p.solar);
}
#endif

/* -------------------------------------------------------------- valve --- */

#if PANEL_HAS_SCREEN_2
/*
 * Repaints every PANEL_BTN_VALVE widget once a second from the cache, same
 * staleness-decided-once shape as solar_timer_cb() above. Unlike shore/
 * solar/battery, this cache is unicast rather than a broadcast any panel
 * could receive -- but the sweep itself doesn't need to know that; it's
 * simply a no-op sweep on a panel with no PANEL_BTN_VALVE widgets, since
 * ui_dimmer_button_update_valve() no-ops for any other button type.
 */
static void valve_status_timer_cb(lv_timer_t *t)
{
    (void)t;

    for (uint8_t v = 0; v < VALVE_COUNT; v++) {
        const bool stale = !s_valve_seen[v] ||
                           (lv_tick_get() - s_valve_last_ms[v]) > VALVE_STALE_MS;

        for (uint8_t sc = 0; sc < UI_SCREEN_COUNT; sc++) {
            for (uint32_t i = 0; i < s_screens[sc].count; i++) {
                if (s_screens[sc].buttons[i] != NULL) {
                    ui_dimmer_button_update_valve(s_screens[sc].buttons[i], v,
                                                  s_valve_position[v], stale);
                }
            }
        }
#if PANEL_HAS_NEW_SCREENS
        ui_valve_card_update(v, stale ? 0u : s_valve_position[v]);
#endif
    }
}
#endif /* PANEL_HAS_SCREEN_2 */

/* --------------------------------------------------------- screen nav --- */

#if PANEL_HAS_SCREEN_2
#if PANEL_HAS_TAB_BAR
static uint32_t s_tab_ms;   /* last screen change or all-lights tap */
#endif

static void show_screen(uint8_t index)
{
    if (index >= UI_SCREEN_COUNT) {
        return;
    }
    for (uint8_t i = 0; i < UI_SCREEN_COUNT; i++) {
        if (s_screens[i].root == NULL) {
            continue;
        }
        if (i == index) {
            lv_obj_remove_flag(s_screens[i].root, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_screens[i].root, LV_OBJ_FLAG_HIDDEN);
        }
    }
    s_active_screen = index;
#if PANEL_HAS_TAB_BAR
    s_tab_ms = lv_tick_get();
    ui_tabs_bar_active(index);
#if PANEL_HAS_THERMOSTAT
    ui_tabs_climate_home();
#endif
#endif

#if PANEL_HAS_HOME_DASHBOARD
    if (s_home_btn != NULL) {
        const char *name = PANEL_NAME;
        uint32_t color = C_WHITE;
        for (uint32_t i = 0; index != 0 && i < PANEL_BUTTON_COUNT; i++) {
            if (PANEL_BUTTONS[i].type == PANEL_BTN_SCREEN_SWITCH &&
                PANEL_BUTTONS[i].instances[0] == index) {
                name = PANEL_BUTTONS[i].label;
                color = ui_dashboard_title_color(name);
            }
        }
        put(s_title, name);
        ink(s_title, color);
        show(s_version_label, index == 0);
        if (index == 0) {
            lv_obj_add_flag(s_home_btn, LV_OBJ_FLAG_HIDDEN);
            lv_obj_align(s_title, LV_ALIGN_LEFT_MID, 0, 0);
        } else {
            lv_obj_remove_flag(s_home_btn, LV_OBJ_FLAG_HIDDEN);
            lv_obj_align_to(s_title, s_home_btn, LV_ALIGN_OUT_RIGHT_MID, 16, 0);
        }
    }
#endif

#if PANEL_HAS_NAV_RAIL
    /* Light the rail entry pointing at whatever is now showing. Compared by
     * target screen rather than by rail position so the rail can list its
     * sections in any order. */
    for (uint32_t i = 0; i < PANEL_NAV_RAIL_COUNT; i++) {
        if (s_rail_buttons[i] == NULL) {
            continue;
        }
        const panel_btn_def_t *def = &PANEL_NAV_RAIL[i];
        const uint8_t target = (def->instance_count > 0) ? def->instances[0] : 0;
        ui_dimmer_button_set_active(s_rail_buttons[i], target == index);
    }
#endif
}
#endif

/* --------------------------------------------------- light master ------- */

/*
 * RV-C has no single all-lights command, but the coach's factory LIGHT
 * MASTER rocker does have a real mechanism, captured on the bus 2026-08-28:
 * group addressing. It sends one DC_DIMMER_COMMAND_2 per group to instance
 * 0xFF, across the groups in PANEL_MASTER_GROUPS. master_apply() below
 * replays exactly that, so the panel's MASTER and the coach's own rocker are
 * the same action.
 *
 * The button's DISPLAYED state is still derived locally — "is any light on",
 * from the state manager — which is why the guard below stays even though
 * actuation no longer reads that table.
 */

/* The PANEL_HAS_LIGHT_MASTER / PANEL_HAS_CAN consistency check lives in
 * main/panel_config.h with the other panel-shape guards. */

static void master_any_on_cb(uint8_t instance, uint8_t level, bool on, void *ctx)
{
    (void)instance;
    (void)level;
    if (on) {
        *(bool *)ctx = true;
    }
}

static bool master_any_light_on(void)
{
#if PANEL_HAS_TAB_BAR
    /* Until a light has reported, off is the answer that can do no harm. */
    (void)master_any_on_cb;
    return !coach_lights_heard() || coach_lights_on() > 0;
#else
    bool any = false;
    state_manager_for_each_known(master_any_on_cb, &any);
    return any;
#endif
}

/*
 * Drive every light exactly the way the coach's own LIGHT MASTER rocker
 * does: one DC_DIMMER_COMMAND_2 per group, addressed to instance 0xFF.
 *
 * OFF is MEMORY_OFF (command 0x06) at level 0 — off, but each load REMEMBERS
 * its level. ON is SET_LEVEL with RVC_LEVEL_RESTORE (251), which brings back
 * whatever each load remembered. That pairing is why a master-on restores the
 * lights that were lit at the brightness they had, and leaves the rest off.
 *
 * ⚠️ This replaced a synthesised master (state-manager sweep for off, a fixed
 * 100 % PANEL_MASTER_ON[] scene for on) once the rocker was finally sniffed —
 * see docs/instance_map.yaml -> light_master. The old version was NOT
 * equivalent: its ON lit loads that had been off and overrode remembered
 * brightness, and its OFF could only reach instances the panel had seen
 * report on, so a load quiet since boot stayed lit.
 *
 * Deliberately NOT belt-and-braces with the old sweep on top: the rocker is
 * the reference behaviour, so replaying it is correct by construction, while
 * also sweeping would switch off loads outside these groups — something the
 * factory master does not do.
 */
static void master_apply(bool turn_on)
{
    static const uint8_t k_groups[] = PANEL_MASTER_GROUPS;

    const rvc_dimmer_cmd_t cmd = turn_on ? RVC_DIMMER_CMD_SET_LEVEL
                                         : RVC_DIMMER_CMD_MEMORY_OFF;
    const uint8_t level = turn_on ? RVC_LEVEL_RESTORE : 0u;

    for (uint32_t i = 0; i < sizeof(k_groups) / sizeof(k_groups[0]); i++) {
        ESP_LOGI(TAG, "master %s: group 0x%02X", turn_on ? "on" : "off",
                 (unsigned)k_groups[i]);
        bridge_enqueue_dimmer_group_cmd(k_groups[i], cmd, level);
    }
}

#if PANEL_HAS_LIGHT_SWEEP
/*
 * Sequential all-lights sweep (PANEL_BTN_LIGHT_SWEEP). Where master_apply()
 * replays the factory rocker's group frames in one shot, this walks every
 * DIMMER/SWITCH instance on the main grid and sends each an explicit ON or
 * OFF, one every SWEEP_STEP_MS, so the G6's dimmer engine is never asked to
 * act on a dozen loads in the same tick. A fresh tap while a sweep is
 * running restarts it in whatever direction the state now calls for.
 */
#define SWEEP_STEP_MS 100

#if PANEL_PLAN_SCREEN_COUNT > 0
#define SWEEP_DEFS_MAX (PANEL_BUTTON_COUNT + \
                        sizeof(PANEL_PLAN_LIGHTS) / sizeof(PANEL_PLAN_LIGHTS[0]))
#else
#define SWEEP_DEFS_MAX PANEL_BUTTON_COUNT
#endif
#if PANEL_HAS_TAB_BAR
#define SWEEP_RECHECK_MS 1500
static uint8_t   s_sweep_list[COACH_LIGHTS_MAX_INSTANCES];
static bool      s_sweep_again;   /* a second pass is still owed */
#else
static uint8_t   s_sweep_list[SWEEP_DEFS_MAX * PANEL_BTN_MAX_INSTANCES];
#endif
static uint16_t  s_sweep_len;
static uint16_t  s_sweep_idx;
static bool      s_sweep_on;
static lv_timer_t *s_sweep_timer;

static void light_sweep_step_cb(lv_timer_t *t)
{
    (void)t;
#if PANEL_HAS_TAB_BAR
    /* 0 = a light someone has worked by hand since; see sweep_release(). */
    while (s_sweep_idx < s_sweep_len &&
           (s_sweep_list[s_sweep_idx] == 0u ||
            (!s_sweep_again && coach_lights_is_on(s_sweep_list[s_sweep_idx]) == s_sweep_on))) {
        s_sweep_idx++;
    }
    /* Nothing acknowledges a command, and a remote panel's go by radio. Give
     * the loads a moment, then repeat only the ones that did not follow. */
    if (s_sweep_idx >= s_sweep_len && s_sweep_again) {
        s_sweep_again = false;
        s_sweep_idx = 0;
        lv_timer_set_period(s_sweep_timer, SWEEP_RECHECK_MS);
        return;
    }
    lv_timer_set_period(s_sweep_timer, SWEEP_STEP_MS);
#endif
    if (s_sweep_idx >= s_sweep_len) {
        lv_timer_delete(s_sweep_timer);
        s_sweep_timer = NULL;
        return;
    }
    const rvc_dimmer_cmd_t cmd = s_sweep_on ? RVC_DIMMER_CMD_ON_DELAY
                                            : RVC_DIMMER_CMD_OFF;
    bridge_enqueue_dimmer_cmd(s_sweep_list[s_sweep_idx++], cmd,
                              RVC_LEVEL_MAX, RVC_FIELD_NA);
}

#if PANEL_HAS_TAB_BAR
/* A light switched by hand during the sweep keeps what the hand chose. */
static void sweep_release(const panel_btn_def_t *def)
{
    for (uint16_t i = 0; s_sweep_timer != NULL && i < s_sweep_len; i++) {
        for (uint8_t j = 0; j < def->instance_count; j++) {
            if (s_sweep_list[i] == def->instances[j]) {
                s_sweep_list[i] = 0;
            }
        }
    }
}
#endif

static void light_sweep_start(bool turn_on)
{
    /* Rebuild the instance list every time: it is tiny and this keeps the
     * grid layout the single source of truth for what "all lights" means. */
#if PANEL_HAS_TAB_BAR
    /* Every light in the coach, not just the ones on this panel. */
    s_sweep_len = coach_lights_list(s_sweep_list);
    s_sweep_again = true;
#else
    s_sweep_len = 0;
    for (uint32_t i = 0; i < PANEL_BUTTON_COUNT; i++) {
        const panel_btn_def_t *d = &PANEL_BUTTONS[i];
        if (d->type != PANEL_BTN_DIMMER && d->type != PANEL_BTN_SWITCH) {
            continue;
        }
        for (uint8_t j = 0; j < d->instance_count &&
                            s_sweep_len < sizeof(s_sweep_list); j++) {
            s_sweep_list[s_sweep_len++] = d->instances[j];
        }
    }
#if PANEL_PLAN_SCREEN_COUNT > 0
    /* The plan screens' lights are this panel's lights too (#119). */
    for (uint32_t i = 0; i < sizeof(PANEL_PLAN_LIGHTS) / sizeof(PANEL_PLAN_LIGHTS[0]); i++) {
        const panel_btn_def_t *d = &PANEL_PLAN_LIGHTS[i];
        if (d->type != PANEL_BTN_DIMMER && d->type != PANEL_BTN_SWITCH) {
            continue;
        }
        for (uint8_t j = 0; j < d->instance_count &&
                            s_sweep_len < sizeof(s_sweep_list); j++) {
            s_sweep_list[s_sweep_len++] = d->instances[j];
        }
    }
#endif
#endif /* PANEL_HAS_TAB_BAR */

    s_sweep_on = turn_on;
    s_sweep_idx = 0;
    if (s_sweep_timer != NULL) {
        lv_timer_delete(s_sweep_timer);   /* re-tap: restart cleanly */
    }
    ESP_LOGI(TAG, "light sweep %s: %u loads @ %u ms",
             turn_on ? "on" : "off", (unsigned)s_sweep_len, SWEEP_STEP_MS);
    s_sweep_timer = lv_timer_create(light_sweep_step_cb, SWEEP_STEP_MS, NULL);
}
#endif /* PANEL_HAS_LIGHT_SWEEP */

static void master_timer_cb(lv_timer_t *t)
{
    (void)t;
    const bool any_on = master_any_light_on();
    if (s_master_btn != NULL) {
        ui_dimmer_button_update_master(s_master_btn, any_on);
    }
    if (s_lightsweep_btn != NULL) {
        ui_dimmer_button_update_master(s_lightsweep_btn, any_on);
    }
}

/* ------------------------------------------------------- commands ------- */

static void panel_send_cb(const panel_btn_def_t *def, rvc_dimmer_cmd_t cmd,
                          void *user_ctx)
{
    (void)user_ctx;

    if (def->type == PANEL_BTN_SCREEN_SWITCH) {
#if PANEL_HAS_SCREEN_2
        /* instances[0] names the target screen. A button that declares no
         * instance keeps the original two-screen toggle, which is what lets
         * mid_coach's TANK LEVELS/BACK pair stay exactly as it was. */
        if (def->instance_count > 0) {
            show_screen(def->instances[0]);
        } else {
            show_screen(s_active_screen == 0 ? 1 : 0);
        }
#endif
        return;
    }
    if (def->type == PANEL_BTN_LIGHT_MASTER) {
        /* Direction is decided HERE, from a fresh read of the state manager
         * -- not from the widget's cached state, which the 1 Hz timer only
         * refreshes after the fact. Without this, a tap in the first second
         * after boot (before that timer has ever run) saw master_on == false
         * and turned everything ON while lights were already on. */
        master_apply(!master_any_light_on());
        return;
    }
#if PANEL_HAS_LIGHT_SWEEP
    if (def->type == PANEL_BTN_LIGHT_SWEEP) {
        /* Same fresh-read rationale as MASTER above; the sweep itself is
         * spaced out over the following second-ish. */
        light_sweep_start(!master_any_light_on());
        return;
    }
#endif
    if (def->type == PANEL_BTN_TANK_LEVEL || def->type == PANEL_BTN_SHORE_POWER ||
        def->type == PANEL_BTN_LOCAL_TOGGLE || def->type == PANEL_BTN_SPACER) {
        /* Read-only, or local-only (the gravity/macerator selector drives
         * nothing yet) — never reaches the bus or the ESP-NOW link. */
        return;
    }
#if PANEL_HAS_VALVE_CONTROL
    if (def->type == PANEL_BTN_VALVE) {
        /* ui_dimmer_button.c reuses ON_DELAY/OFF to mean open/close -- see
         * its handle_tap() -- so this is the one place that translates back
         * to a real valve action before it leaves the panel. instances[0]
         * is the valve id, not an RV-C instance. */
        const uint8_t action = (cmd == RVC_DIMMER_CMD_ON_DELAY)
            ? BRIDGE_VALVE_ACTION_OPEN : BRIDGE_VALVE_ACTION_CLOSE;
        if (def->instance_count > 0) {
            bridge_enqueue_valve_cmd(def->instances[0], action);
        }
        return;
    }
#endif

    /* ON/OFF/TOGGLE carry an explicit desired level of 100 % rather than
     * 0xFF "no change" — this matches the proven-working frame from
     * rvc-proxy/CoachProxy ([inst FF C8 cmd FF 00 FF FF]) observed to
     * actuate loads instantly on real coaches. Ramp/stop commands keep
     * level = NA; the ramp itself defines the level trajectory. */
    uint8_t level = RVC_FIELD_NA;
    if (cmd == RVC_DIMMER_CMD_ON_DELAY || cmd == RVC_DIMMER_CMD_OFF ||
        cmd == RVC_DIMMER_CMD_TOGGLE) {
        level = RVC_LEVEL_MAX;
    }

#if PANEL_HAS_TAB_BAR
    sweep_release(def);
#endif
    for (uint8_t i = 0; i < def->instance_count; i++) {
        bridge_enqueue_dimmer_cmd(def->instances[i], cmd,
                                  level, RVC_FIELD_NA);
    }
}

/* ------------------------------------------------------- screen build --- */

/*
 * Populates one 2x4 button grid into `parent` (already sized/positioned by
 * the caller) from `buttons`/`count`, filling `out_buttons` in the same
 * order. A PANEL_BTN_SPACER entry gets no widget (out_buttons[i] = NULL,
 * cell stays visually empty) but still consumes its grid slot, so it's how
 * a panel positions a button (e.g. a screen-switch "back" button) at a
 * specific cell like the bottom-right one instead of wherever sequential
 * fill would put it.
 */
static void build_button_grid(lv_obj_t *parent, const panel_btn_def_t *buttons,
                              uint32_t count, lv_obj_t **out_buttons)
{
    /* Column count is per-panel (PANEL_GRID_COLS): two suits the portrait
     * 4.3" panels, a wide landscape one fits more across. Built at runtime
     * rather than as a literal so the count can vary; static for the same
     * reason row_dsc is. */
    static int32_t col_dsc[PANEL_GRID_COLS + 1];
    for (uint32_t c = 0; c < PANEL_GRID_COLS; c++) {
        col_dsc[c] = LV_GRID_FR(1);
    }
    col_dsc[PANEL_GRID_COLS] = LV_GRID_TEMPLATE_LAST;

    /* Row count follows the button count instead of being fixed at 4, so a
     * panel can carry more than 8 entries (bedroom_remote needs 10 once the
     * battery/shore-power nav buttons are split apart). LVGL keeps the
     * pointer, so this must outlive the object -- safe as a static because
     * build_button_grid() is only ever used for the main grid, once. */
    static int32_t row_dsc[GRID_MAX_ROWS + 1];
    uint32_t rows = (count + PANEL_GRID_COLS - 1u) / PANEL_GRID_COLS;
    if (rows < 1u) {
        rows = 1u;
    }
    if (rows > GRID_MAX_ROWS) {
        rows = GRID_MAX_ROWS;
    }
    for (uint32_t r = 0; r < rows; r++) {
        row_dsc[r] = LV_GRID_FR(1);
    }
    row_dsc[rows] = LV_GRID_TEMPLATE_LAST;

    lv_obj_set_grid_dsc_array(parent, col_dsc, row_dsc);
    lv_obj_set_style_pad_all(parent, UI_GRID_PAD, 0);
    lv_obj_set_style_pad_column(parent, UI_GRID_PAD, 0);
    lv_obj_set_style_pad_row(parent, UI_GRID_PAD, 0);

    for (uint32_t i = 0; i < count; i++) {
        if (buttons[i].type == PANEL_BTN_SPACER) {
            out_buttons[i] = NULL;
            continue;
        }
        lv_obj_t *btn = ui_dimmer_button_create(parent, &buttons[i],
                                                panel_send_cb, NULL);
        lv_obj_set_grid_cell(btn,
                             LV_GRID_ALIGN_STRETCH, i % PANEL_GRID_COLS, 1,
                             LV_GRID_ALIGN_STRETCH, i / PANEL_GRID_COLS, 1);
        if (buttons[i].type == PANEL_BTN_LIGHT_MASTER) {
            s_master_btn = btn;
        }
        if (buttons[i].type == PANEL_BTN_LIGHT_SWEEP) {
            s_lightsweep_btn = btn;
        }
        out_buttons[i] = btn;
    }
}

#if PANEL_HAS_TAB_BAR
/* A tab was tapped. The lights tab on its own screen is the master: any light
 * on in the coach turns them all off, none on turns them all on. */
#define TAB_MASTER_GAP_MS 700   /* a double tap must not also throw the lights */

static void tab_tapped(uint8_t screen)
{
    if (screen != s_active_screen) {
        show_screen(screen);
        return;
    }
    if (screen != 0 || (lv_tick_get() - s_tab_ms) < TAB_MASTER_GAP_MS) {
        return;
    }
    s_tab_ms = lv_tick_get();
    light_sweep_start(!master_any_light_on());
}
#endif

#if PANEL_HAS_SCREEN_2 && !PANEL_HAS_NAV_RAIL && !PANEL_HAS_NEW_SCREENS
/*
 * Screen 2 is a row of read-only gauges -- tank levels (mid_coach) or
 * battery status (bedroom_remote), see the file header note. Both
 * PANEL_BTN_TANK_LEVEL and PANEL_BTN_BATTERY_STATUS entries are laid out
 * identically as a centered horizontal row (ui_dimmer_button_create()
 * already dispatches to the right gauge widget by button type), and the
 * one PANEL_BTN_SCREEN_SWITCH entry ("BACK") is a small button pinned to
 * the bottom center, rather than an equal-sized grid cell like screen 1's
 * buttons. PANEL_BTN_SPACER entries, if any, are skipped -- the row layout
 * doesn't need manual gap positioning.
 */
/* Height of the solar strip when it shares a portrait screen with another
 * full-width readout. */
#define SOLAR_STRIP_H 200

static void build_screen2_row(lv_obj_t *parent, const panel_btn_def_t *buttons,
                              uint32_t count, lv_obj_t **out_buttons)
{
    /* The tank gauges are tall thin columns that look right in a 75%-height
     * row, but the battery bank readout is one full-width card with four
     * stacked sections -- at 75% it leaves an obvious dead band above the
     * BACK button. Give it the extra height instead of padding the widget
     * out internally. */
    uint32_t summary_n = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (buttons[i].type == PANEL_BTN_BATTERY_SUMMARY ||
            buttons[i].type == PANEL_BTN_SHORE_POWER ||
            buttons[i].type == PANEL_BTN_SOLAR ||
            buttons[i].type == PANEL_BTN_THERMOSTAT) {
            summary_n++;
        }
    }
    const bool has_summary = summary_n > 0;

    /*
     * Tappable controls sharing a secondary screen with read-only widgets
     * (the dump valves and gravity/macerator selector on mid_coach's tank
     * screen) get their own row BENEATH them. They cannot join the gauge
     * row: six items across a 480 px portrait screen would squash the
     * gauges to nothing.
     *
     * ⚠️ Gated on there being any, so this is inert for every screen on the
     * installed panels — the tank, battery and shore screens all have
     * action_n == 0 and take the exact path they always have. That is the
     * point: build_screen2_row() lays out three flashed panels, so a change
     * here has to be provably a no-op for them.
     */
    uint32_t action_n = 0;
    for (uint32_t i = 0; i < count; i++) {
        switch (buttons[i].type) {
        case PANEL_BTN_TANK_LEVEL:
        case PANEL_BTN_BATTERY_SUMMARY:
        case PANEL_BTN_SHORE_POWER:
        case PANEL_BTN_SOLAR:
        case PANEL_BTN_THERMOSTAT:
        case PANEL_BTN_SPACER:
        case PANEL_BTN_SCREEN_SWITCH:
            break;
        default:
            action_n++;
            break;
        }
    }

    /*
     * Two full-width readouts on one portrait screen stack, they don't sit
     * side by side: the battery bank alone needs a 210 px SOC arc and the
     * screen is 480 px wide, so sharing a row would squeeze both into
     * uselessness. This is what puts SOLAR under the bank on
     * bedroom_remote's battery screen.
     *
     * Single-readout screens keep the row flow they have always had, so the
     * shore-power and tank screens on the installed panels are untouched.
     */
    const bool stack = summary_n > 1;

    int32_t row_h = LV_PCT(75);
    if (has_summary) {
        row_h = LV_PCT(89);
    } else if (action_n > 0) {
        row_h = LV_PCT(64);   /* leave room for the action row below */
    }

    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_add_style(row, &ui_style_screen, 0);
    lv_obj_set_size(row, LV_PCT(100), row_h);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, stack ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    /* Sits between the read-only row and the pinned BACK button. */
    lv_obj_t *actions = NULL;
    if (action_n > 0) {
        actions = lv_obj_create(parent);
        lv_obj_add_style(actions, &ui_style_screen, 0);
        lv_obj_set_size(actions, LV_PCT(100), LV_PCT(18));
        lv_obj_align(actions, LV_ALIGN_BOTTOM_MID, 0, -58);
        lv_obj_remove_flag(actions, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_EVENLY,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(actions, 6, 0);
    }

    for (uint32_t i = 0; i < count; i++) {
        if (buttons[i].type == PANEL_BTN_SPACER) {
            out_buttons[i] = NULL;
            continue;
        }
        if (buttons[i].type == PANEL_BTN_SCREEN_SWITCH) {
            lv_obj_t *btn = ui_dimmer_button_create(parent, &buttons[i],
                                                    panel_send_cb, NULL);
            lv_obj_set_size(btn, 130, 44);
            lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -8);
            out_buttons[i] = btn;
            continue;
        }
        /* Action buttons go in their own row when there is one; with
         * action_n == 0 `actions` is NULL and everything lands in `row`
         * exactly as before. */
        const bool is_readonly = (buttons[i].type == PANEL_BTN_TANK_LEVEL ||
                                  buttons[i].type == PANEL_BTN_BATTERY_SUMMARY ||
                                  buttons[i].type == PANEL_BTN_SHORE_POWER ||
                                  buttons[i].type == PANEL_BTN_SOLAR ||
                                  buttons[i].type == PANEL_BTN_THERMOSTAT);
        if (actions != NULL && !is_readonly) {
            lv_obj_t *abtn = ui_dimmer_button_create(actions, &buttons[i],
                                                     panel_send_cb, NULL);
            lv_obj_set_height(abtn, LV_PCT(100));
            lv_obj_set_flex_grow(abtn, 1);
            out_buttons[i] = abtn;
            continue;
        }

        lv_obj_t *btn = ui_dimmer_button_create(row, &buttons[i],
                                                panel_send_cb, NULL);
        if (buttons[i].type == PANEL_BTN_SOLAR && stack) {
            /* Fixed height, so whatever it is stacked with keeps the rest.
             * The solar tiles are a caption/value/unit stack roughly 70 px
             * tall plus a header; more than this is wasted on it and comes
             * straight out of the battery bank, which has no slack to give
             * (arc 210 + grid 200 + strip 30). */
            lv_obj_set_size(btn, LV_PCT(100), SOLAR_STRIP_H);
        } else if (buttons[i].type == PANEL_BTN_BATTERY_SUMMARY ||
                   buttons[i].type == PANEL_BTN_SHORE_POWER ||
                   buttons[i].type == PANEL_BTN_SOLAR ||
                   buttons[i].type == PANEL_BTN_THERMOSTAT) {
            /* One combined readout owning the full area, rather than
             * sharing the row -- unlike the tank gauges, which really are
             * three separate things side by side. When stacked, height is
             * whatever the fixed-size sibling left over. */
            lv_obj_set_width(btn, LV_PCT(100));
            if (stack) {
                lv_obj_set_flex_grow(btn, 1);
            } else {
                lv_obj_set_height(btn, LV_PCT(100));
            }
        } else {
            lv_obj_set_size(btn, 140, LV_PCT(100));
        }
        out_buttons[i] = btn;
    }
}
#endif

#if PANEL_HAS_NAV_RAIL || PANEL_HAS_HOME_DASHBOARD
/*
 * Content pane for a side-nav panel's sections.
 *
 * Deliberately separate from build_screen2_row() rather than a generalisation
 * of it: that function lays out the screens on three panels already flashed
 * and installed, and there is nothing to gain from putting them at risk to
 * share a few lines. The two differ in real ways anyway — a rail panel has
 * no BACK button to pin, and its sections mix read-only gauges with action
 * buttons.
 *
 * Layout is derived from the button types, not declared: read-only widgets
 * (tanks, battery bank, shore power) take a top row; anything tappable takes
 * a row beneath it. A section with no tappable entries gives the whole pane
 * to the readouts.
 */
static void build_content_pane(lv_obj_t *parent, const panel_btn_def_t *buttons,
                               uint32_t count, lv_obj_t **out_buttons)
{
    uint32_t readonly_n = 0, action_n = 0;
    for (uint32_t i = 0; i < count; i++) {
        switch (buttons[i].type) {
        case PANEL_BTN_TANK_LEVEL:
        case PANEL_BTN_BATTERY_SUMMARY:
        case PANEL_BTN_SHORE_POWER:
        case PANEL_BTN_SOLAR:
            readonly_n++;
            break;
        case PANEL_BTN_SPACER:
            break;
        default:
            action_n++;
            break;
        }
    }

    lv_obj_t *top = NULL;
    if (readonly_n > 0) {
        top = lv_obj_create(parent);
        lv_obj_add_style(top, &ui_style_screen, 0);
        lv_obj_set_size(top, LV_PCT(100), action_n > 0 ? LV_PCT(68) : LV_PCT(100));
        lv_obj_align(top, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(top, LV_FLEX_ALIGN_SPACE_EVENLY,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(top, UI_CONTENT_PAD_COL, 0);
    }

    lv_obj_t *bottom = NULL;
    if (action_n > 0) {
        bottom = lv_obj_create(parent);
        lv_obj_add_style(bottom, &ui_style_screen, 0);
        lv_obj_set_size(bottom, LV_PCT(100),
                        readonly_n > 0 ? LV_PCT(30) : LV_PCT(100));
        lv_obj_align(bottom, LV_ALIGN_BOTTOM_MID, 0, UI_CONTENT_BOTTOM_OFS);
        lv_obj_remove_flag(bottom, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bottom, LV_FLEX_ALIGN_SPACE_EVENLY,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(bottom, UI_CONTENT_PAD_COL, 0);
    }

    for (uint32_t i = 0; i < count; i++) {
        const panel_btn_def_t *def = &buttons[i];
        if (def->type == PANEL_BTN_SPACER) {
            out_buttons[i] = NULL;
            continue;
        }

        const bool readonly = (def->type == PANEL_BTN_TANK_LEVEL ||
                               def->type == PANEL_BTN_BATTERY_SUMMARY ||
                               def->type == PANEL_BTN_SHORE_POWER ||
                               def->type == PANEL_BTN_SOLAR);
        lv_obj_t *btn = ui_dimmer_button_create(readonly ? top : bottom, def,
                                                panel_send_cb, NULL);

        if (def->type == PANEL_BTN_TANK_LEVEL) {
            /* Fixed size, centred in the row, rather than stretched to fill
             * it: ui_tank_wave's glass is a fixed size, so a full-height
             * card just puts a small gauge in a tall empty box. Tile and
             * glass both scale together via ui_metrics.h. */
            lv_obj_set_size(btn, UI_TANK_TILE_W, UI_TANK_TILE_H);
        } else {
            /* Everything else shares the row evenly. */
            lv_obj_set_height(btn, LV_PCT(100));
            lv_obj_set_flex_grow(btn, 1);
        }

        if (def->type == PANEL_BTN_LIGHT_MASTER) {
            s_master_btn = btn;
        }
        if (def->type == PANEL_BTN_LIGHT_SWEEP) {
            s_lightsweep_btn = btn;
        }
        out_buttons[i] = btn;
    }
}

#endif /* PANEL_HAS_NAV_RAIL || PANEL_HAS_HOME_DASHBOARD */

#if PANEL_HAS_NAV_RAIL
/*
 * The persistent section rail. Its entries are ordinary
 * PANEL_BTN_SCREEN_SWITCH buttons, so tapping one runs through the same
 * panel_send_cb -> show_screen() path as any other nav button; the only
 * thing special about them is that show_screen() lights the one matching
 * the visible section.
 */
static void build_nav_rail(lv_obj_t *parent, int32_t avail_h)
{
    lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(parent, UI_NAV_RAIL_PAD, 0);
    lv_obj_set_style_pad_row(parent, UI_NAV_RAIL_GAP, 0);

    /* UI_NAV_RAIL_BTN_H is the design size, used as-is when the entries fit.
     * A panel that lists enough sections to overflow the rail (5 entries at
     * the 7B's 118 px run ~100 px past its 556 px rail) shrinks them to fill
     * exactly instead of clipping the bottom ones off-screen. */
    int32_t inner = avail_h - 2 * UI_NAV_RAIL_PAD
                    - (int32_t)(PANEL_NAV_RAIL_COUNT - 1) * UI_NAV_RAIL_GAP;
    int32_t btn_h = inner / (int32_t)PANEL_NAV_RAIL_COUNT;
    if (btn_h > UI_NAV_RAIL_BTN_H || btn_h <= 0) {
        btn_h = UI_NAV_RAIL_BTN_H;
    }

    for (uint32_t i = 0; i < PANEL_NAV_RAIL_COUNT; i++) {
        lv_obj_t *btn = ui_dimmer_button_create(parent, &PANEL_NAV_RAIL[i],
                                                panel_send_cb, NULL);
        lv_obj_set_width(btn, LV_PCT(100));
        lv_obj_set_height(btn, btn_h);
        s_rail_buttons[i] = btn;
    }
}
#endif /* PANEL_HAS_NAV_RAIL */

/*
 * Every screen's button definitions in one place, so the "does this panel
 * have X?" scans below don't have to know which screen X happens to live on.
 * That mattered as soon as a panel put its tanks somewhere other than screen
 * 2: the grey/black status readout used to scan PANEL_BUTTONS_2 only.
 */
typedef struct {
    const panel_btn_def_t *defs;
    uint32_t               count;
} screen_defs_t;

static const screen_defs_t k_screen_defs[] = {
    { PANEL_BUTTONS, PANEL_BUTTON_COUNT },
#if PANEL_HAS_SCREEN_2
    { PANEL_BUTTONS_2, PANEL_BUTTON_COUNT_2 },
#endif
#if PANEL_HAS_SCREEN_3
    { PANEL_BUTTONS_3, PANEL_BUTTON_COUNT_3 },
#endif
#if PANEL_HAS_SCREEN_4
    { PANEL_BUTTONS_4, PANEL_BUTTON_COUNT_4 },
#endif
#if PANEL_HAS_SCREEN_5
    { PANEL_BUTTONS_5, PANEL_BUTTON_COUNT_5 },
#endif
};

#define SCREEN_DEFS_COUNT (sizeof(k_screen_defs) / sizeof(k_screen_defs[0]))

static bool panel_has_button_type(panel_btn_type_t type)
{
    for (uint32_t s = 0; s < SCREEN_DEFS_COUNT; s++) {
        for (uint32_t i = 0; i < k_screen_defs[s].count; i++) {
            if (k_screen_defs[s].defs[i].type == type) {
                return true;
            }
        }
    }
    return false;
}

/*
 * One screen-sized container. On a side-nav panel the sections sit to the
 * right of the rail instead of filling the width; everywhere else this is
 * the full-width pane the other panels have always used.
 */
static lv_obj_t *make_screen_pane(lv_obj_t *scr, int32_t logical_h)
{
    lv_obj_t *pane = lv_obj_create(scr);
    lv_obj_add_style(pane, &ui_style_screen, 0);
    lv_obj_remove_flag(pane, LV_OBJ_FLAG_SCROLLABLE);
#if PANEL_HAS_NAV_RAIL
    const int32_t logical_w = (int32_t)lv_display_get_horizontal_resolution(NULL);
    lv_obj_set_size(pane, logical_w - NAV_RAIL_W, logical_h - STATUSBAR_H);
    lv_obj_set_pos(pane, NAV_RAIL_W, STATUSBAR_H);
#else
    lv_obj_set_size(pane, LV_PCT(100), logical_h - STATUSBAR_H);
    lv_obj_align(pane, LV_ALIGN_BOTTOM_MID, 0, 0);
#endif
#if PANEL_HAS_TAB_BAR
    lv_obj_set_style_bg_color(pane, lv_color_hex(UI_TABS_BG), 0);
    lv_obj_set_height(pane, logical_h - STATUSBAR_H - UI_TABS_BAR_H);
    lv_obj_align(pane, LV_ALIGN_TOP_MID, 0, STATUSBAR_H);
#endif
    return pane;
}

#if PANEL_HAS_HOME_DASHBOARD
/* The solar strip on POWER opens the SOLAR screen, wherever that is. */
static void open_solar(void)
{
    for (uint32_t s = 0; s < SCREEN_DEFS_COUNT; s++) {
        for (uint32_t i = 0; i < k_screen_defs[s].count; i++) {
            if (k_screen_defs[s].defs[i].type == PANEL_BTN_SOLAR) {
                show_screen((uint8_t)s);
                return;
            }
        }
    }
}
#endif

#if PANEL_HAS_SCREEN_2
/* One secondary screen's layout: the rail / dashboard panels' content pane
 * (or, on the dashboard panel, the coloured tanks screen), else the 4.3B
 * panels' row layout. */
static void build_section(lv_obj_t *pane, const panel_btn_def_t *defs, uint32_t count,
                          lv_obj_t **out)
{
#if PANEL_HAS_NEW_SCREENS && PANEL_HAS_THERMOSTAT
    static const char *const names[CLIMATE_ZONES] = {
        CONFIG_FIREFLY_EASYTOUCH_ZONE0_NAME,
        CONFIG_FIREFLY_EASYTOUCH_ZONE1_NAME,
        CONFIG_FIREFLY_EASYTOUCH_ZONE2_NAME,
    };
#endif
#if PANEL_HAS_TAB_BAR
    (void)count;
    (void)out;      /* read-only screens: nothing for the button sweeps */
    switch (defs[0].type) {
    case PANEL_BTN_TANK_LEVEL:
#if PANEL_HAS_VALVE_CONTROL
        ui_tabs_tanks_build(pane, bridge_enqueue_valve_cmd);
#else
        ui_tabs_tanks_build(pane, NULL);
#endif
        break;
#if PANEL_HAS_THERMOSTAT
    case PANEL_BTN_THERMOSTAT:
        ui_tabs_climate_build(pane, names, hvac_cmd_forward);
        break;
#endif
    default:
        ui_tabs_power_build(pane);
        break;
    }
#else
#if PANEL_HAS_HOME_DASHBOARD
    for (uint32_t i = 0; i < count; i++) {
        if (defs[i].type == PANEL_BTN_TANK_LEVEL) {
            ui_tanks_build(pane, defs, count, out, panel_send_cb,
#if PANEL_HAS_VALVE_CONTROL
                           bridge_enqueue_valve_cmd
#else
                           NULL
#endif
                           );
            return;
        }
        if (defs[i].type == PANEL_BTN_BATTERY_SUMMARY) {
            ui_power_build(pane, open_solar);   /* with shore and solar */
            return;
        }
        if (defs[i].type == PANEL_BTN_SOLAR) {
            ui_solar_build(pane);
            return;
        }
#if PANEL_HAS_THERMOSTAT
        if (defs[i].type == PANEL_BTN_THERMOSTAT) {
            ui_climate_build(pane, names, hvac_cmd_forward);
            return;
        }
#endif
    }
#endif
#if PANEL_HAS_NAV_RAIL || PANEL_HAS_HOME_DASHBOARD
    build_content_pane(pane, defs, count, out);
#else
    build_screen2_row(pane, defs, count, out);
#endif
#endif /* PANEL_HAS_TAB_BAR */
}
#endif

static void build_screen(void)
{
    ui_theme_init();

    lv_obj_t *scr = lv_screen_active();
    lv_obj_add_style(scr, &ui_style_screen, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* --- status bar --- */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_add_style(bar, &ui_style_statusbar, 0);
    lv_obj_set_size(bar, LV_PCT(100), STATUSBAR_H);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, PANEL_NAME);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);
#if PANEL_HAS_HOME_DASHBOARD
    s_title = title;
    lv_obj_set_style_text_font(title, &lv_font_montserrat_24, 0);
    s_home_btn = ui_dimmer_button_create(bar, &k_home_def, panel_send_cb, NULL);
    lv_obj_set_size(s_home_btn, 120, STATUSBAR_H - 6);
    lv_obj_align(s_home_btn, LV_ALIGN_LEFT_MID, -6, 0);
    ui_dimmer_button_set_tile_colors(s_home_btn, lv_color_hex(0x26305a), lv_color_hex(0xffffff));
    lv_obj_add_flag(s_home_btn, LV_OBJ_FLAG_HIDDEN);
#endif

    /* Firmware version, centred between the panel name and whatever readout
     * the right side carries. It is here so a version can be read off an
     * installed panel without a serial cable -- which is the whole point of
     * docs/FLASHING.md's "last validated vs recommended" table. Dim, because
     * it is reference information, not status.
     *
     * snprintf into a buffer rather than lv_label_set_text_fmt(): LVGL's
     * built-in formatter is not a full printf (see the %f trap in CLAUDE.md),
     * and this needs a zero-padded %02u. */
    {
        char ver[FIREFLY_VERSION_BUF_LEN];
        snprintf(ver, sizeof(ver), FIREFLY_VERSION_FMT, FIREFLY_VERSION_ARGS);
        lv_obj_t *version = lv_label_create(bar);
        lv_label_set_text(version, ver);
        lv_obj_set_style_text_color(version, UI_COLOR_TEXT_DIM, 0);
        lv_obj_align(version, LV_ALIGN_CENTER, 0, 0);
#if PANEL_HAS_HOME_DASHBOARD
        s_version_label = version;
#elif PANEL_HAS_TAB_BAR
        lv_obj_set_style_bg_color(bar, lv_color_hex(UI_TABS_BAR_BG), 0);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(title, lv_color_hex(C_WHITE), 0);
        lv_obj_set_style_text_font(version, &lv_font_montserrat_14, 0);
        lv_obj_align_to(version, title, LV_ALIGN_OUT_RIGHT_MID, 10, 1);
#endif
    }

    /* The right side of the status bar holds either the grey/black tank
     * readout or a compact shore-power summary -- tanks win, because a full
     * black tank is the one thing here that needs chasing down. Decided by
     * what the panel actually carries rather than by PANEL_HAS_CAN: a CAN
     * panel can have a shore-power section too (main_cabinet does), and
     * gating on the role left its readout permanently blank. */
    const bool wants_tank_header = PANEL_HAS_TAB_BAR ||
                                   panel_has_button_type(PANEL_BTN_TANK_LEVEL);
    if (!wants_tank_header && panel_has_button_type(PANEL_BTN_SHORE_POWER)) {
        s_shore_label = lv_label_create(bar);
        lv_label_set_text(s_shore_label, "Shore --");
        lv_obj_set_style_text_color(s_shore_label, UI_COLOR_TEXT_DIM, 0);
        lv_obj_align(s_shore_label, LV_ALIGN_RIGHT_MID, 0, 0);
    }

#if PANEL_HAS_SCREEN_2
    /* Find the GREY/BLACK tank buttons by label rather than hardcoding
     * instance numbers here -- keeps ui.c panel-agnostic, consistent with
     * the rest of this file. If a panel with screen 2 has no such buttons
     * (not the case today), the header simply shows nothing. */
    for (uint32_t s = 0; s < SCREEN_DEFS_COUNT; s++) {
        for (uint32_t i = 0; i < k_screen_defs[s].count; i++) {
            const panel_btn_def_t *def = &k_screen_defs[s].defs[i];
            if (def->type != PANEL_BTN_TANK_LEVEL || def->instance_count == 0) {
                continue;
            }
            if (strcmp(def->label, "GREY") == 0) {
                s_grey_instance = def->instances[0];
                s_grey_found = true;
            } else if (strcmp(def->label, "BLACK") == 0) {
                s_black_instance = def->instances[0];
                s_black_found = true;
            }
        }
    }
#if PANEL_HAS_TAB_BAR
    if (!s_grey_found) {
        /* No tank screen here, but the header still warns about them. */
        s_grey_instance = 2;
        s_black_instance = 1;
    }
#endif
    if (PANEL_HAS_TAB_BAR || (s_grey_found && s_black_found)) {
        s_tank_status_label = lv_label_create(bar);
        lv_label_set_text(s_tank_status_label, "Grey-Black --");
        lv_obj_set_style_text_color(s_tank_status_label, UI_COLOR_TEXT_DIM, 0);
        lv_obj_align(s_tank_status_label, LV_ALIGN_RIGHT_MID, 0, 0);
#if PANEL_HAS_NEW_SCREENS
        s_tank_dot = card(bar, C_DIM);
        lv_obj_set_style_radius(s_tank_dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_size(s_tank_dot, 10, 10);
#endif
    }

    s_screen2_is_battery = panel_has_button_type(PANEL_BTN_BATTERY_SUMMARY);
#endif

    /* Use logical height (post-rotation) so the grid fills correctly in
     * both landscape (480 px) and portrait (800 px) orientations. */
    int32_t logical_h = (int32_t)lv_display_get_vertical_resolution(NULL);

#if PANEL_HAS_NAV_RAIL
    /* --- persistent section rail, left of every pane --- */
    lv_obj_t *rail = lv_obj_create(scr);
    lv_obj_add_style(rail, &ui_style_screen, 0);
    lv_obj_set_size(rail, NAV_RAIL_W, logical_h - STATUSBAR_H);
    lv_obj_set_pos(rail, 0, STATUSBAR_H);
    lv_obj_remove_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
    build_nav_rail(rail, logical_h - STATUSBAR_H);
#endif

    /* --- screen 1 (always present) --- */
    lv_obj_t *grid1 = make_screen_pane(scr, logical_h);
#if PANEL_HAS_HOME_DASHBOARD
    (void)build_button_grid;   /* the dashboard lays out PANEL_BUTTONS itself */
    ui_dashboard_build(grid1, PANEL_BUTTONS, PANEL_BUTTON_COUNT, s_buttons, panel_send_cb);
    for (uint32_t i = 0; i < PANEL_BUTTON_COUNT; i++) {
        if (PANEL_BUTTONS[i].type == PANEL_BTN_LIGHT_MASTER) {
            s_master_btn = s_buttons[i];
        }
    }
#elif PANEL_HAS_TAB_BAR
    (void)build_button_grid;
    ui_tabs_lights_build(grid1, PANEL_BUTTONS, PANEL_BUTTON_COUNT, s_buttons, panel_send_cb,
                         PANEL_NIGHT_LIGHTS);
#else
    build_button_grid(grid1, PANEL_BUTTONS, PANEL_BUTTON_COUNT, s_buttons);
#endif

#if PANEL_HAS_SCREEN_2
    /* --- secondary screens ---
     * All built now, not lazily on first switch, so status updates keep
     * every screen's widgets correct even while hidden — a button must
     * never show stale state just because you weren't looking at it. */
    s_screens[0] = (ui_screen_t){ grid1, s_buttons, PANEL_BUTTONS, PANEL_BUTTON_COUNT };

    lv_obj_t *grid2 = make_screen_pane(scr, logical_h);
    lv_obj_add_flag(grid2, LV_OBJ_FLAG_HIDDEN);
    build_section(grid2, PANEL_BUTTONS_2, PANEL_BUTTON_COUNT_2, s_buttons_2);
    s_screens[1] = (ui_screen_t){ grid2, s_buttons_2, PANEL_BUTTONS_2,
                                  PANEL_BUTTON_COUNT_2 };

#if PANEL_HAS_SCREEN_3
    lv_obj_t *grid3 = make_screen_pane(scr, logical_h);
    lv_obj_add_flag(grid3, LV_OBJ_FLAG_HIDDEN);
    build_section(grid3, PANEL_BUTTONS_3, PANEL_BUTTON_COUNT_3, s_buttons_3);
    s_screens[2] = (ui_screen_t){ grid3, s_buttons_3, PANEL_BUTTONS_3,
                                  PANEL_BUTTON_COUNT_3 };

#if PANEL_HAS_SCREEN_4
    lv_obj_t *grid4 = make_screen_pane(scr, logical_h);
    lv_obj_add_flag(grid4, LV_OBJ_FLAG_HIDDEN);
    build_section(grid4, PANEL_BUTTONS_4, PANEL_BUTTON_COUNT_4, s_buttons_4);
    s_screens[3] = (ui_screen_t){ grid4, s_buttons_4, PANEL_BUTTONS_4,
                                  PANEL_BUTTON_COUNT_4 };

#if PANEL_HAS_SCREEN_5
    lv_obj_t *grid5 = make_screen_pane(scr, logical_h);
    lv_obj_add_flag(grid5, LV_OBJ_FLAG_HIDDEN);
    build_section(grid5, PANEL_BUTTONS_5, PANEL_BUTTON_COUNT_5, s_buttons_5);
    s_screens[4] = (ui_screen_t){ grid5, s_buttons_5, PANEL_BUTTONS_5,
                                  PANEL_BUTTON_COUNT_5 };

#if PANEL_PLAN_SCREEN_COUNT > 0
    for (uint8_t p = 0; p < PANEL_PLAN_SCREEN_COUNT; p++) {
        lv_obj_t *pane = make_screen_pane(scr, logical_h);
        lv_obj_add_flag(pane, LV_OBJ_FLAG_HIDDEN);
        const uint32_t n = ui_plan_build(pane, p, s_plan_buttons[p], PLAN_ITEMS_MAX,
                                         panel_send_cb);
        for (uint32_t i = 0; i < n; i++) {
            const panel_btn_def_t *d = ui_dimmer_button_get_def(s_plan_buttons[p][i]);
            if (d != NULL && d->type == PANEL_BTN_LIGHT_SWEEP) {
                s_lightsweep_btn = s_plan_buttons[p][i];
            }
        }
        /* defs = NULL: the sweeps only ever walk buttons[]. */
        s_screens[PLAN_SCREEN_FIRST + p] = (ui_screen_t){ pane, s_plan_buttons[p], NULL, n };
    }
#endif
#endif
#endif
#endif
#endif

#if PANEL_HAS_TAB_BAR
    ui_tab_t kinds[SCREEN_DEFS_COUNT] = { UI_TAB_LIGHTS };
    for (uint32_t s = 1; s < SCREEN_DEFS_COUNT; s++) {
        const panel_btn_type_t t = k_screen_defs[s].defs[0].type;
        kinds[s] = t == PANEL_BTN_TANK_LEVEL ? UI_TAB_TANKS
                   : t == PANEL_BTN_THERMOSTAT ? UI_TAB_CLIMATE : UI_TAB_POWER;
    }
    ui_tabs_bar_build(scr, kinds, SCREEN_DEFS_COUNT, tab_tapped);
#endif

    /* --- idle-dim overlay (top layer, above everything) --- */
    s_dim_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_dim_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_dim_overlay, lv_color_black(), 0);
    lv_obj_set_style_border_width(s_dim_overlay, 0, 0);
    lv_obj_set_style_radius(s_dim_overlay, 0, 0);
    lv_obj_set_style_pad_all(s_dim_overlay, 0, 0);
    lv_obj_remove_flag(s_dim_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_dim_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_dim_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_dim_overlay, dim_overlay_event_cb, LV_EVENT_PRESSED, NULL);

    lv_timer_create(idle_timer_cb, 1000, NULL);

    /* Every optional timer is created from what the panel actually carries.
     * The shore timer in particular used to be gated on !PANEL_HAS_CAN,
     * which meant a CAN panel with a shore-power section would render the
     * widget once and never update it again. */
    if (s_shore_label != NULL || panel_has_button_type(PANEL_BTN_SHORE_POWER)) {
        lv_timer_create(shore_power_timer_cb, SHORE_POWER_TIMER_MS, NULL);
    }
#if PANEL_HAS_SCREEN_2
    /* Created from what the panel actually carries, like every other
     * optional timer -- and only under PANEL_HAS_SCREEN_2, since
     * solar_timer_cb sweeps s_screens[], which only exists then. */
    if (panel_has_button_type(PANEL_BTN_SOLAR)) {
        lv_timer_create(solar_timer_cb, SOLAR_TIMER_MS, NULL);
    }
    if (panel_has_button_type(PANEL_BTN_VALVE) ||
        (PANEL_HAS_NEW_SCREENS && PANEL_HAS_VALVE_CONTROL)) {
        lv_timer_create(valve_status_timer_cb, VALVE_TIMER_MS, NULL);
    }
#endif
    if (s_master_btn != NULL || s_lightsweep_btn != NULL) {
        lv_timer_create(master_timer_cb, MASTER_TIMER_MS, NULL);
        master_timer_cb(NULL);   /* prime it; don't show "off" for a second */
    }
#if PANEL_HAS_SCREEN_2
    if (s_tank_status_label != NULL) {
        lv_timer_create(tank_status_timer_cb, TANK_STATUS_TIMER_MS, NULL);
    }
    if (s_screen2_is_battery) {
        lv_timer_create(battery_status_timer_cb, BATTERY_STATUS_TIMER_MS, NULL);
    }
#if PANEL_HAS_THERMOSTAT
    if (panel_has_button_type(PANEL_BTN_THERMOSTAT)) {
        ui_thermostat_set_cmd_cb(hvac_cmd_forward);
        const char *const zone_names[UI_THERMOSTAT_ZONES] = {
            CONFIG_FIREFLY_EASYTOUCH_ZONE0_NAME,
            CONFIG_FIREFLY_EASYTOUCH_ZONE1_NAME,
            CONFIG_FIREFLY_EASYTOUCH_ZONE2_NAME,
        };
        for (uint8_t sc = 0; sc < UI_SCREEN_COUNT; sc++) {
            for (uint32_t i = 0; i < s_screens[sc].count; i++) {
                if (s_screens[sc].buttons[i] != NULL) {
                    ui_dimmer_button_thermostat_zone_names(s_screens[sc].buttons[i],
                                                           zone_names);
#if PANEL_THERMOSTAT_ALL_ZONES
                    ui_dimmer_button_thermostat_all_row(s_screens[sc].buttons[i]);
#endif
                }
            }
        }
        lv_timer_create(hvac_status_timer_cb, HVAC_STATUS_TIMER_MS, NULL);
    }
#endif

#if PANEL_HAS_HOME_DASHBOARD
    lv_timer_create(dashboard_timer_cb, 1000, NULL);
    dashboard_timer_cb(NULL);
#elif PANEL_HAS_TAB_BAR
    lv_timer_create(tabs_timer_cb, 1000, NULL);
    tabs_timer_cb(NULL);
#endif

    /* Land on this panel's home section rather than assuming screen 0. */
    show_screen(PANEL_DEFAULT_SCREEN);
#endif
}

/* ------------------------------------------------------------- API ------ */

void ui_init(void)
{
    lvgl_port_lock(0);
    build_screen();
    lvgl_port_unlock();
    s_ui_ready = true;
#if PANEL_HAS_SCREEN_2
    ESP_LOGI(TAG, "UI ready: %s (%u buttons, +%u on screen 2)", PANEL_NAME,
             (unsigned)PANEL_BUTTON_COUNT, (unsigned)PANEL_BUTTON_COUNT_2);
#else
    ESP_LOGI(TAG, "UI ready: %s (%u buttons)", PANEL_NAME,
             (unsigned)PANEL_BUTTON_COUNT);
#endif
}

void ui_on_status(uint8_t instance, uint8_t level, bool on)
{
#if PANEL_HAS_TAB_BAR
    coach_lights_note(instance, on);   /* even before the screen is up */
#endif
    if (!s_ui_ready) {
        return;
    }
    lvgl_port_lock(0);
#if PANEL_HAS_SCREEN_2
    for (uint8_t s = 0; s < UI_SCREEN_COUNT; s++) {
        for (uint32_t i = 0; i < s_screens[s].count; i++) {
            if (s_screens[s].buttons[i] != NULL) {
                ui_dimmer_button_update(s_screens[s].buttons[i], instance, level, on);
            }
        }
    }
#else
    for (uint32_t i = 0; i < PANEL_BUTTON_COUNT; i++) {
        if (s_buttons[i] != NULL) {
            ui_dimmer_button_update(s_buttons[i], instance, level, on);
        }
    }
#endif
#if PANEL_HAS_TAB_BAR
    ui_tabs_lights_count(coach_lights_heard(), coach_lights_on());
#endif
    lvgl_port_unlock();
}

void ui_on_shore_power(const ui_shore_power_t *sp)
{
    if (!s_ui_ready || sp == NULL) {
        return;
    }
    /* Only the cached values and timestamp are touched here; the label is
     * repainted by shore_power_timer_cb, which also owns the staleness
     * decision. One place decides what the readout says. */
    lvgl_port_lock(0);
    s_shore = *sp;
    s_shore_seen = true;
    s_shore_last_ms = lv_tick_get();
    lvgl_port_unlock();
}

void ui_on_battery_status(const ui_battery_pack_t *pack)
{
#if PANEL_HAS_SCREEN_2
    if (!s_ui_ready || pack == NULL || pack->slot >= JBD_BMS_MAX_BATTERIES) {
        return;
    }
    /* Cache only; battery_status_timer_cb owns the staleness decision and
     * the repaint, so there is exactly one place that decides what the bank
     * readout says — same split as shore power above. */
    lvgl_port_lock(0);
    const uint8_t i = pack->slot;
    s_battery[i] = (jbd_bms_status_t){
        .voltage_v        = pack->voltage_v,
        .current_a        = pack->current_a,
        .residual_ah      = pack->residual_ah,
        .full_capacity_ah = pack->full_capacity_ah,
        .soc_percent      = pack->soc_percent,
        /* The wire carries this pack's min/max rather than every probe;
         * that is all the popup and the bank's high/low strip show, and
         * jbd_bms_combine() only ever takes the extremes anyway. */
        .temp_count       = pack->temp_valid ? 2u : 0u,
        .temp_c           = { pack->temp_min_c, pack->temp_max_c },
    };
    s_battery_online[i] = pack->online;
    s_battery_seen[i] = true;
    s_battery_last_ms[i] = lv_tick_get();
    lvgl_port_unlock();
#else
    (void)pack;
#endif
}

void ui_on_solar_status(const ui_solar_status_t *solar)
{
    if (!s_ui_ready || solar == NULL) {
        return;
    }
    /* Cache only. solar_timer_cb owns the staleness decision and the
     * repaint, mirroring ui_on_shore_power() -- so exactly one place decides
     * what the readout says. */
    lvgl_port_lock(0);
    s_solar = *solar;
    s_solar_seen = true;
    s_solar_last_ms = lv_tick_get();
    lvgl_port_unlock();
}

void ui_on_valve_status(const ui_valve_status_t *vs)
{
    if (!s_ui_ready || vs == NULL || vs->valve >= VALVE_COUNT) {
        return;
    }
    /* Cache only. valve_status_timer_cb owns the staleness decision and the
     * repaint, same split as every other readout above -- and, same as
     * every dimmer button, the widget's visual state moves ONLY here, never
     * from the tap that requested it. */
    lvgl_port_lock(0);
    s_valve_position[vs->valve] = vs->position;
    s_valve_seen[vs->valve] = true;
    s_valve_last_ms[vs->valve] = lv_tick_get();
    lvgl_port_unlock();
}

void ui_on_hvac_status(const easytouch_status_t *st, bool valid)
{
#if PANEL_HAS_THERMOSTAT
    if (!s_ui_ready) {
        return;
    }
    /* Cache only; hvac_status_timer_cb repaints and owns staleness. On
     * hvac_panel `valid` is the client's own verdict; on a display-only
     * panel main.c always passes true and the timer ages it on silence. */
    lvgl_port_lock(0);
    if (valid && st != NULL) {
        s_hvac = *st;
        s_hvac_valid = true;
        s_hvac_seen = true;
        s_hvac_last_ms = lv_tick_get();
    } else {
        s_hvac_valid = false;
    }
    lvgl_port_unlock();
#else
    (void)st;
    (void)valid;
#endif
}

void ui_on_tank_status(uint8_t instance, uint8_t percent, bool valid)
{
    if (!s_ui_ready) {
        return;
    }
    lvgl_port_lock(0);
#if PANEL_HAS_SCREEN_2
    for (uint8_t s = 0; s < UI_SCREEN_COUNT; s++) {
        for (uint32_t i = 0; i < s_screens[s].count; i++) {
            if (s_screens[s].buttons[i] != NULL) {
                ui_dimmer_button_update_tank(s_screens[s].buttons[i], instance,
                                             percent, valid);
            }
        }
    }
#else
    for (uint32_t i = 0; i < PANEL_BUTTON_COUNT; i++) {
        if (s_buttons[i] != NULL) {
            ui_dimmer_button_update_tank(s_buttons[i], instance, percent, valid);
        }
    }
#endif
#if PANEL_HAS_TAB_BAR && !PANEL_HAS_CAN
    if (instance < TANK_SLOTS) {
        s_tank_rx[instance].pct = percent;
        s_tank_rx[instance].valid = valid;
        s_tank_rx[instance].ms = lv_tick_get();
    }
#endif
    lvgl_port_unlock();
}
