/*
 * ui_update_net -- see ui_update_net.h.
 */
#include "ui_update_net.h"

#include "panel_config.h"

#if PANEL_HAS_UPDATE_NET

#include <stdio.h>

#include "bridge_tx.h"
#include "ui_kit.h"
#include "update_net.h"

#define TICK_MS         100u
#define OPEN_HOLD_MS   2000u    /* on the version number */
#define ON_HOLD_MS     1000u    /* on HOLD TO TURN ON */
#define CARD_IDLE_MS  60000u    /* untouched this long: the card closes */

#define C_UPD      0x38bdf8    /* the mockup's --upd */
#define C_UPD_INK  0x04263a
#define C_CHIP_BG  0x0c4a6e
#define C_CHIP_TXT 0xbae6fd
#define C_OFF_TXT  0xfecaca
#define C_OFF_EDGE 0x7f1d1d
#define C_DEAD     0x5b6485

static unet_t s_u;

static lv_obj_t *s_version;
static lv_obj_t *s_chip;        /* UPDATES ON: over the version, every screen */
static lv_obj_t *s_offchip;     /* UPDATES OFF / --: beside the version, home only */
static lv_obj_t *s_back;        /* dims the screen and takes stray taps */
static lv_obj_t *s_state;       /* the box with the big word */
static lv_obj_t *s_big;
static lv_obj_t *s_side;
static lv_obj_t *s_act;
static lv_obj_t *s_act_fill;
static lv_obj_t *s_act_txt;
static lv_obj_t *s_info;

static bool     s_ver_held;
static uint32_t s_ver_ms;
static bool     s_act_held;
static uint32_t s_act_ms;
static bool     s_act_fired;
static bool     s_press_on;     /* this press began while the button said TURN OFF */
static uint32_t s_touch_ms;

static bool card_open(void)
{
    return s_back != NULL && !lv_obj_has_flag(s_back, LV_OBJ_FLAG_HIDDEN);
}

static void card_show(bool on)
{
    show(s_back, on);
    s_touch_ms = lv_tick_get();
    s_act_held = false;
}

static void version_event(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s_ver_held = true;
        s_ver_ms = lv_tick_get();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_ver_held = false;
    }
}

static void chip_event(lv_event_t *e)
{
    (void)e;
    card_show(true);
}

static void close_event(lv_event_t *e)
{
    (void)e;
    card_show(false);
}

static void back_event(lv_event_t *e)
{
    (void)e;
    s_touch_ms = lv_tick_get();
}

static void act_event(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    const uint32_t now = lv_tick_get();
    s_touch_ms = now;
    const unet_view_t v = unet_view(&s_u, now);
    if (code == LV_EVENT_PRESSED) {
        s_act_held = v == UNET_VIEW_OFF;
        s_press_on = v == UNET_VIEW_ON;
        s_act_ms = now;
        s_act_fired = false;
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_act_held = false;
    } else if (code == LV_EVENT_CLICKED && s_press_on && v == UNET_VIEW_ON) {
        /* Off is one tap -- but only a tap that began on TURN OFF: the hold that
         * turned the network on ends in a click too, on the same button. */
        s_press_on = false;
        unet_request(&s_u, false, now);
    }
}

static lv_obj_t *label_in(lv_obj_t *p, const char *t, const lv_font_t *f, uint32_t c,
                          int32_t x, int32_t y)
{
    lv_obj_t *l = text(p, t, f, c);
    lv_obj_set_pos(l, x, y);
    return l;
}

static void paint(uint32_t now)
{
    const unet_view_t v = unet_view(&s_u, now);
    char buf[48];

    /* The chip: only what the hub says, on every screen. */
    if (v == UNET_VIEW_ON) {
        snprintf(buf, sizeof(buf), LV_SYMBOL_WIFI "  UPDATES ON  %u min", (unsigned)unet_minutes(&s_u, now));
        put(lv_obj_get_child(s_chip, 0), buf);
    }
    show(s_chip, v == UNET_VIEW_ON);

    /* Off: a dim reminder beside the version that this is where it turns on. */
    const bool ver_shown = !lv_obj_has_flag(s_version, LV_OBJ_FLAG_HIDDEN);
    if (v == UNET_VIEW_OFF) {
        chip_set(s_offchip, "UPDATES OFF", CHIP_IDLE);
    } else if (v == UNET_VIEW_NOT_HEARD) {
        chip_set(s_offchip, "UPDATES --", CHIP_IDLE);
    } else if (v == UNET_VIEW_ASKING) {
        chip_set(s_offchip, "UPDATES ...", C_TRACK, C_PEND);
    }
    show(s_offchip, ver_shown && v != UNET_VIEW_ON);

    if (!card_open()) {
        return;
    }
    switch (v) {
    case UNET_VIEW_ON:
        snprintf(buf, sizeof(buf), "ON  -  %u min left", (unsigned)unet_minutes(&s_u, now));
        put(s_big, buf);
        ink(s_big, C_UPD);
        put(s_side, "services hub\nheard");
        border(s_state, C_UPD, 3);
        put(s_act_txt, "TURN OFF");
        ink(s_act_txt, C_OFF_TXT);
        fill(s_act, C_CARD2);
        border(s_act, C_OFF_EDGE, 2);
        put(s_info, "On the laptop: join the update network, then\npython tools\\remote_flash.py <device>");
        break;
    case UNET_VIEW_ASKING:
        put(s_big, "asking the hub...");
        ink(s_big, C_PEND);
        border(s_state, C_UPD, 0);
        put(s_act_txt, s_u.want_on ? "HOLD TO TURN ON" : "TURN OFF");
        ink(s_act_txt, C_DEAD);
        fill(s_act, C_CARD2);
        border(s_act, C_OFF_EDGE, 0);
        break;
    case UNET_VIEW_OFF:
        put(s_big, "OFF");
        ink(s_big, C_CAP);
        put(s_side, "services hub\nheard");
        border(s_state, C_UPD, 0);
        put(s_act_txt, "HOLD TO TURN ON");
        ink(s_act_txt, C_UPD_INK);
        fill(s_act, s_act_held ? 0x0e5a80 : C_UPD);
        border(s_act, C_OFF_EDGE, 0);
        put(s_info, "Then join the update network on the laptop and run\n"
                    "remote_flash.py. It turns itself off after 60 min,\n"
                    "or 15 min after the last upload.");
        break;
    case UNET_VIEW_NOT_HEARD:
    default:
        put(s_big, "--");
        ink(s_big, C_DEAD);
        put(s_side, "services hub\nNOT HEARD");
        border(s_state, C_UPD, 0);
        put(s_act_txt, "HOLD TO TURN ON");
        ink(s_act_txt, C_DEAD);
        fill(s_act, C_CARD2);
        border(s_act, C_OFF_EDGE, 0);
        put(s_info, "The hub hasn't been heard for a minute. Check it has power;\n"
                    "power-cycling it also turns the network on for 30 min.");
        break;
    }
    ink(lv_obj_get_child(s_state, 2), v == UNET_VIEW_NOT_HEARD ? C_WARN_TXT : C_CAP);

    /* The hold's progress bar. */
    int32_t pct = 0;
    if (s_act_held && v == UNET_VIEW_OFF) {
        const uint32_t held = now - s_act_ms;
        pct = held >= ON_HOLD_MS ? 100 : (int32_t)(held * 100u / ON_HOLD_MS);
    }
    if (lv_obj_get_style_width(s_act_fill, 0) != LV_PCT(pct)) {
        lv_obj_set_width(s_act_fill, LV_PCT(pct));
    }
}

static void tick(lv_timer_t *t)
{
    (void)t;
    const uint32_t now = lv_tick_get();

    if (s_ver_held && now - s_ver_ms >= OPEN_HOLD_MS) {
        s_ver_held = false;
        card_show(true);
    }
    if (s_act_held && !s_act_fired && now - s_act_ms >= ON_HOLD_MS &&
        unet_view(&s_u, now) == UNET_VIEW_OFF) {
        s_act_fired = true;
        s_act_held = false;
        unet_request(&s_u, true, now);
    }
    switch (unet_poll(&s_u, now)) {
    case UNET_SEND_ON:  bridge_enqueue_update_net(true);  break;
    case UNET_SEND_OFF: bridge_enqueue_update_net(false); break;
    default: break;
    }
    if (card_open() && now - s_touch_ms >= CARD_IDLE_MS) {
        card_show(false);
    }
    paint(now);
}

void ui_update_net_note(bool on, bool busy, uint16_t minutes)
{
    unet_note_state(&s_u, on, busy, minutes, lv_tick_get());
}

void ui_update_net_build(lv_obj_t *bar, lv_obj_t *version_label)
{
    /* The version number opens the card after a 2 s press. */
    s_version = version_label;
    lv_obj_add_flag(s_version, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_version, 24);
    lv_obj_add_event_cb(s_version, version_event, LV_EVENT_ALL, NULL);

    /* Beside the version while the network is off; holding it works too. */
    s_offchip = chip(bar);
    lv_obj_update_layout(bar);   /* the version's place, before aligning to it */
    lv_obj_align_to(s_offchip, s_version, LV_ALIGN_OUT_RIGHT_MID, 14, 0);
    lv_obj_add_flag(s_offchip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_offchip, 12);
    lv_obj_add_event_cb(s_offchip, version_event, LV_EVENT_ALL, NULL);
    chip_set(s_offchip, "UPDATES --", CHIP_IDLE);

    /* The chip, drawn over the version while the network is on. */
    s_chip = chip(bar);
    lv_obj_align(s_chip, LV_ALIGN_CENTER, 0, 0);
    fill(s_chip, C_CHIP_BG);
    ink(lv_obj_get_child(s_chip, 0), C_CHIP_TXT);
    lv_obj_add_flag(s_chip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_chip, chip_event, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_chip, LV_OBJ_FLAG_HIDDEN);

    /* The card, over a dimmed screen. */
    s_back = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_back);
    lv_obj_set_size(s_back, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_back, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_back, LV_OPA_60, 0);
    lv_obj_add_flag(s_back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_back, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_back, back_event, LV_EVENT_PRESSED, NULL);

    lv_obj_t *c = card(s_back, C_CARD);
    lv_obj_set_size(c, 600, 460);
    lv_obj_center(c);
    lv_obj_set_style_radius(c, 22, 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);   /* a tap on the card is not a tap behind it */

    label_in(c, "UPDATES", &lv_font_montserrat_28, C_UPD, 30, 30);
    lv_obj_t *x = button(c, LV_SYMBOL_CLOSE, &lv_font_montserrat_24, 514, 20, 56, 56, C_CARD2,
                         close_event, 0);
    (void)x;

    s_state = card_at(c, C_CARD2, 30, 96, 540, 110);
    lv_obj_set_style_pad_all(s_state, 0, 0);
    label_in(s_state, "UPDATE NETWORK", &lv_font_montserrat_16, C_CAP, 20, 16);   /* child 0 */
    s_big = label_in(s_state, "--", &lv_font_montserrat_32, C_DEAD, 20, 46);      /* child 1 */
    s_side = text(s_state, "services hub\n", &lv_font_montserrat_16, C_CAP);      /* child 2 */
    lv_obj_set_style_text_align(s_side, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(s_side, LV_ALIGN_RIGHT_MID, -20, 0);

    s_act = card_at(c, C_UPD, 30, 226, 540, 92);
    lv_obj_set_style_radius(s_act, 18, 0);
    lv_obj_set_style_pad_all(s_act, 0, 0);
    lv_obj_add_flag(s_act, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_act, act_event, LV_EVENT_ALL, NULL);
    s_act_fill = card(s_act, C_WHITE);
    lv_obj_set_style_bg_opa(s_act_fill, LV_OPA_20, 0);
    lv_obj_set_style_radius(s_act_fill, 0, 0);
    lv_obj_set_style_pad_all(s_act_fill, 0, 0);
    lv_obj_set_size(s_act_fill, 0, LV_PCT(100));
    s_act_txt = text(s_act, "HOLD TO TURN ON", &lv_font_montserrat_24, C_UPD_INK);
    lv_obj_center(s_act_txt);

    s_info = label_in(c, "", &lv_font_montserrat_16, C_CAP, 30, 340);
    lv_obj_set_width(s_info, 540);

    lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    lv_timer_create(tick, TICK_MS, NULL);
}

#endif /* PANEL_HAS_UPDATE_NET */
