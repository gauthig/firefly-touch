/*
 * ui_valve_card -- see ui_valve_card.h.
 */
#include "ui_valve_card.h"

#include "panel_config.h"

#if PANEL_HAS_HOME_DASHBOARD || PANEL_HAS_TAB_BAR

#include "bridge_tx.h"
#include "ui_kit.h"
#include "valve_tap.h"

typedef struct {
    lv_obj_t   *card, *chip, *btn, *lbl;
    valve_tap_t tap;
} valve_ui_t;

static valve_ui_t    s_valve[2];   /* 0 grey, 1 black */
static ui_valve_cb_t s_cb;

/* The chip says what the valve is, the button what a touch would do. A closed
 * valve is the normal state, so nothing about it is highlighted; red is kept
 * for a valve that IS open, amber for the moment between the two taps. */
static void valve_refresh(valve_ui_t *v)
{
    static const struct {
        const char *chip;
        uint32_t bg, fg, outline;        /* outline 0 = none */
    } k[] = {
        [VALVE_VIEW_UNKNOWN]  = { "NO STATUS",  0x334155, 0xe2e8f0, 0 },
        [VALVE_VIEW_CLOSED]   = { "CLOSED",     0x14532d, 0x86efac, 0 },
        [VALVE_VIEW_OPEN]     = { "OPEN",       C_ERR,    C_INK,    C_ERR },
        [VALVE_VIEW_ARMED]    = { "CLOSED",     0x14532d, 0x86efac, 0 },
        [VALVE_VIEW_OPENING]  = { "OPENING...", 0x3a2a08, C_PEND,   0 },
        [VALVE_VIEW_CLOSING]  = { "CLOSING...", 0x3a2a08, C_PEND,   0 },
        [VALVE_VIEW_NO_REPLY] = { "NO REPLY",   0x334155, 0xe2e8f0, 0 },
        [VALVE_VIEW_FAULT]    = { "NOT CLOSED", C_ERR,    C_INK,    C_ERR },
        [VALVE_VIEW_OFFLINE]  = { "OFFLINE",    0x334155, C_WARN_TXT, 0 },
    };
    const valve_view_t w = valve_tap_view(&v->tap);

    chip_set(v->chip, k[w].chip, k[w].bg, k[w].fg);
    const int32_t ow = k[w].outline != 0 ? 3 : 0;
    if (lv_obj_get_style_outline_width(v->card, 0) != ow) {
        lv_obj_set_style_outline_width(v->card, ow, 0);
        lv_obj_set_style_outline_color(v->card, lv_color_hex(k[w].outline), 0);
    }
    if (w == VALVE_VIEW_ARMED) {
        put(v->lbl, "TAP AGAIN\nTO OPEN");
        fill(v->btn, C_PEND);
        ink(v->lbl, C_INK);
    } else if (valve_tap_offers_open(&v->tap)) {
        put(v->lbl, "OPEN");
        fill(v->btn, 0x33407a);
        ink(v->lbl, C_WHITE);
    } else {
        const bool open = w == VALVE_VIEW_OPEN || w == VALVE_VIEW_FAULT;
        put(v->lbl, "CLOSE");
        fill(v->btn, open ? C_POWER : 0x33407a);
        ink(v->lbl, open ? C_INK : C_WHITE);
    }
}

static void valve_btn_cb(lv_event_t *e)
{
    const uint8_t id = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    valve_ui_t *v = &s_valve[id];
    const uint32_t now = lv_tick_get();
    const valve_tap_send_t what = valve_tap_press(&v->tap, now);
    if (what != VALVE_TAP_SEND_NONE) {
        const uint8_t act = what == VALVE_TAP_SEND_OPEN ? BRIDGE_VALVE_ACTION_OPEN
                                                        : BRIDGE_VALVE_ACTION_CLOSE;
        valve_tap_sent(&v->tap, what, s_cb(id, act), now);
    }
    valve_refresh(v);
}

void ui_valve_card_update(uint8_t valve, uint8_t position)
{
    if (valve < 2u && s_valve[valve].card != NULL) {
        valve_tap_update(&s_valve[valve].tap, position, lv_tick_get());
        valve_refresh(&s_valve[valve]);
    }
}

void ui_valve_card(lv_obj_t *c, uint8_t valve, ui_valve_cb_t cb, int32_t btn_h)
{
    valve_ui_t *v = &s_valve[valve];
    v->card = c;
    s_cb = cb;

    v->chip = chip(c);
    lv_obj_align(v->chip, LV_ALIGN_TOP_RIGHT, 0, -3);

    v->btn = card(c, C_TRACK);
    lv_obj_set_style_radius(v->btn, 14, 0);
    lv_obj_set_style_pad_all(v->btn, 0, 0);
    lv_obj_set_size(v->btn, LV_PCT(100), btn_h);
    lv_obj_align(v->btn, LV_ALIGN_BOTTOM_MID, 0, 0);
    v->lbl = text(v->btn, "", &lv_font_montserrat_20, C_DIM);
    lv_obj_set_style_text_align(v->lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(v->lbl);
    if (cb != NULL) {
        lv_obj_set_style_bg_opa(v->btn, LV_OPA_60, LV_STATE_PRESSED);
        lv_obj_add_flag(v->btn, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(v->btn, valve_btn_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)valve);
    }
    valve_refresh(v);
}

#endif /* PANEL_HAS_HOME_DASHBOARD || PANEL_HAS_TAB_BAR */
