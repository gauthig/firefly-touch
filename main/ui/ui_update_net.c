/*
 * ui_update_net -- see ui_update_net.h. Layout: docs/mockups/main_cabinet_phones.html
 * (A at rest, B pairing, C result).
 */
#include "ui_update_net.h"

#include "panel_config.h"

#if PANEL_HAS_UPDATE_NET

#include <stdio.h>

#include "bridge_tx.h"
#include "phone_pair.h"
#include "ui_kit.h"
#include "update_net.h"

#define TICK_MS         100u
#define OPEN_HOLD_MS   2000u    /* on the version number */
#define ON_HOLD_MS     1000u    /* on HOLD TO TURN ON */
#define FORGET_HOLD_MS 2000u    /* on HOLD: FORGET ALL */
#define CARD_IDLE_MS  60000u    /* untouched this long: the card closes (never while pairing) */

#define C_UPD      0x38bdf8    /* the mockup's --upd */
#define C_UPD_INK  0x04263a
#define C_CHIP_BG  0x0c4a6e
#define C_CHIP_TXT 0xbae6fd
#define C_OFF_TXT  0xfecaca
#define C_OFF_EDGE 0x7f1d1d
#define C_FGT      0x991b1b
#define C_FGT_HELD 0x7f1d1d
#define C_DEAD     0x5b6485
#define C_ON_TXT   0x86efac

#define CARD_W 620
#define CARD_H 530
#define IN_X    30
#define IN_W   560

static unet_t s_u;
static pp_t   s_p;

static lv_obj_t *s_version;
static lv_obj_t *s_chip;        /* UPDATES ON: over the version, every screen */
static lv_obj_t *s_offchip;     /* UPDATES OFF / --: beside the version, home only */
static lv_obj_t *s_back;        /* dims the screen and takes stray taps */

/* Update network row. */
static lv_obj_t *s_net_val;
static lv_obj_t *s_act;
static lv_obj_t *s_act_fill;
static lv_obj_t *s_act_txt;

/* Phones row (A). */
static lv_obj_t *s_ph;
static lv_obj_t *s_ph_val;
static lv_obj_t *s_add;
static lv_obj_t *s_fgt;
static lv_obj_t *s_fgt_fill;
static lv_obj_t *s_fgt_txt;
static lv_obj_t *s_note;

/* Pairing panel (B, C). */
static lv_obj_t *s_pr;
static lv_obj_t *s_pr_lbl;
static lv_obj_t *s_pr_val;
static lv_obj_t *s_pr_lbl2;
static lv_obj_t *s_pr_code;
static lv_obj_t *s_one;         /* CANCEL or DONE, full width */
static lv_obj_t *s_one_txt;
static lv_obj_t *s_again;       /* TRY AGAIN, beside DONE after a failure */
static lv_obj_t *s_done2;

static bool     s_ver_held;
static uint32_t s_ver_ms;
static bool     s_act_held;
static uint32_t s_act_ms;
static bool     s_act_fired;
static bool     s_press_on;     /* this press began while the button said TURN OFF */
static bool     s_fgt_held;
static uint32_t s_fgt_ms;
static uint32_t s_touch_ms;

static bool card_open(void)
{
    return s_back != NULL && !lv_obj_has_flag(s_back, LV_OBJ_FLAG_HIDDEN);
}

static bool is_result(pp_view_t v)
{
    return v == PP_VIEW_PAIRED || v == PP_VIEW_FAILED || v == PP_VIEW_TIMED_OUT || v == PP_VIEW_FULL;
}

static void card_show(bool on)
{
    /* Closing on a result is DONE. Closing while pairing leaves the window to
     * run on the hub; a code arriving opens the card again. */
    if (!on && is_result(pp_view(&s_p, lv_tick_get()))) {
        pp_done(&s_p);
    }
    show(s_back, on);
    s_touch_ms = lv_tick_get();
    s_act_held = false;
    s_fgt_held = false;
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

static void add_event(lv_event_t *e)
{
    (void)e;
    const uint32_t now = lv_tick_get();
    s_touch_ms = now;
    if (pp_view(&s_p, now) == PP_VIEW_ROW) {
        pp_add(&s_p, now);
    }
}

static void fgt_event(lv_event_t *e)
{
    const lv_event_code_t code = lv_event_get_code(e);
    const uint32_t now = lv_tick_get();
    s_touch_ms = now;
    if (code == LV_EVENT_PRESSED) {
        s_fgt_held = pp_view(&s_p, now) == PP_VIEW_ROW && s_p.count > 0u;
        s_fgt_ms = now;
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_fgt_held = false;
    }
}

static void one_event(lv_event_t *e)
{
    (void)e;
    const uint32_t now = lv_tick_get();
    s_touch_ms = now;
    if (is_result(pp_view(&s_p, now))) {
        pp_done(&s_p);
    } else {
        pp_cancel(&s_p, now);
    }
}

static void again_event(lv_event_t *e)
{
    (void)e;
    s_touch_ms = lv_tick_get();
    pp_add(&s_p, s_touch_ms);
}

static lv_obj_t *label_in(lv_obj_t *p, const char *t, const lv_font_t *f, uint32_t c,
                          int32_t x, int32_t y)
{
    lv_obj_t *l = text(p, t, f, c);
    lv_obj_set_pos(l, x, y);
    return l;
}

/* A hold button with a progress fill, like HOLD TO TURN ON. */
static lv_obj_t *hold_button(lv_obj_t *p, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t bg,
                             lv_event_cb_t cb, lv_obj_t **fill_out, lv_obj_t **txt_out,
                             const char *t, uint32_t t_color)
{
    lv_obj_t *b = card_at(p, bg, x, y, w, h);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, cb, LV_EVENT_ALL, NULL);
    lv_obj_t *f = card(b, C_WHITE);
    lv_obj_set_style_bg_opa(f, LV_OPA_20, 0);
    lv_obj_set_style_radius(f, 0, 0);
    lv_obj_set_style_pad_all(f, 0, 0);
    lv_obj_set_size(f, 0, LV_PCT(100));
    lv_obj_t *l = text(b, t, &lv_font_montserrat_20, t_color);
    lv_obj_center(l);
    *fill_out = f;
    *txt_out = l;
    return b;
}

static void fill_pct(lv_obj_t *f, bool held, uint32_t since, uint32_t need, uint32_t now)
{
    int32_t pct = 0;
    if (held) {
        const uint32_t d = now - since;
        pct = d >= need ? 100 : (int32_t)(d * 100u / need);
    }
    if (lv_obj_get_style_width(f, 0) != LV_PCT(pct)) {
        lv_obj_set_width(f, LV_PCT(pct));
    }
}

static void paint_net(unet_view_t v, uint32_t now)
{
    char buf[48];
    switch (v) {
    case UNET_VIEW_ON:
        snprintf(buf, sizeof(buf), "ON  -  %u min left", (unsigned)unet_minutes(&s_u, now));
        put(s_net_val, buf);
        ink(s_net_val, C_UPD);
        put(s_act_txt, "TURN OFF");
        ink(s_act_txt, C_OFF_TXT);
        fill(s_act, C_CARD);
        border(s_act, C_OFF_EDGE, 2);
        break;
    case UNET_VIEW_ASKING:
        put(s_net_val, "asking the hub...");
        ink(s_net_val, C_PEND);
        put(s_act_txt, s_u.want_on ? "HOLD TO TURN ON" : "TURN OFF");
        ink(s_act_txt, C_DEAD);
        fill(s_act, C_CARD);
        border(s_act, C_OFF_EDGE, 0);
        break;
    case UNET_VIEW_OFF:
        put(s_net_val, "OFF");
        ink(s_net_val, C_WHITE);
        put(s_act_txt, "HOLD TO TURN ON");
        ink(s_act_txt, C_UPD_INK);
        fill(s_act, s_act_held ? 0x0e5a80 : C_UPD);
        border(s_act, C_OFF_EDGE, 0);
        break;
    case UNET_VIEW_NOT_HEARD:
    default:
        put(s_net_val, "hub NOT HEARD");
        ink(s_net_val, C_WARN_TXT);
        put(s_act_txt, "HOLD TO TURN ON");
        ink(s_act_txt, C_DEAD);
        fill(s_act, C_CARD);
        border(s_act, C_OFF_EDGE, 0);
        break;
    }
    fill_pct(s_act_fill, s_act_held && v == UNET_VIEW_OFF, s_act_ms, ON_HOLD_MS, now);
}

static void paint_row(pp_view_t v, unet_view_t nv, uint32_t now)
{
    char buf[32];
    if (v == PP_VIEW_NOT_HEARD) {
        put(s_ph_val, "--");
        ink(s_ph_val, C_DEAD);
    } else {
        snprintf(buf, sizeof(buf), "%u paired", (unsigned)s_p.count);
        put(s_ph_val, buf);
        ink(s_ph_val, C_WHITE);
    }
    const bool can_add = v == PP_VIEW_ROW;
    fill(s_add, can_add ? C_UPD : C_CARD);
    ink(lv_obj_get_child(s_add, 0), can_add ? C_UPD_INK : C_DEAD);
    const bool can_fgt = v == PP_VIEW_ROW && s_p.count > 0u;
    fill(s_fgt, can_fgt ? (s_fgt_held ? C_FGT_HELD : C_FGT) : C_CARD);
    ink(s_fgt_txt, can_fgt ? C_OFF_TXT : C_DEAD);
    fill_pct(s_fgt_fill, s_fgt_held && can_fgt, s_fgt_ms, FORGET_HOLD_MS, now);
    if (v == PP_VIEW_NOT_HEARD) {
        put(s_note, "The hub hasn't been heard for a minute. Check it has power;\n"
                    "power-cycling it also turns the update network on for 30 min.");
    } else if (nv == UNET_VIEW_ON) {
        put(s_note, "Update network: on the laptop, join it and run\n"
                    "python tools\\remote_flash.py <device>.");
    } else {
        put(s_note, "Update network: join it on the laptop and run remote_flash.py;\n"
                    "it turns itself off after 60 min. ADD pairs a phone or laptop.");
    }
}

static void paint_pairing(pp_view_t v)
{
    char buf[64];
    const unsigned secs = s_p.secs;
    put(s_one_txt, is_result(v) ? "DONE" : "CANCEL");
    const bool bad = v == PP_VIEW_FAILED || v == PP_VIEW_TIMED_OUT || v == PP_VIEW_FULL;
    ink(s_pr_lbl, bad ? C_WARN_TXT : C_UPD);
    border(s_pr, bad ? C_WARN : C_UPD, 2);
    show(s_pr_code, v == PP_VIEW_CODE);
    show(s_pr_lbl2, v == PP_VIEW_CODE || v == PP_VIEW_PAIRED);
    switch (v) {
    case PP_VIEW_ASKING:
        put(s_pr_lbl, "PAIRING");
        put(s_pr_val, "asking the hub...");
        ink(s_pr_val, C_PEND);
        break;
    case PP_VIEW_WAITING:
    case PP_VIEW_CODE:
        snprintf(buf, sizeof(buf), "PAIRING  -  %u:%02u LEFT", secs / 60u, secs % 60u);
        put(s_pr_lbl, buf);
        put(s_pr_val, v == PP_VIEW_WAITING
                          ? "Pick firefly-hub in the phone's Bluetooth list\n(or in the Firefly app)"
                          : "Pick firefly-hub in the phone's Bluetooth list");
        ink(s_pr_val, C_WHITE);
        put(s_pr_lbl2, "WHEN ASKED, TYPE");
        snprintf(buf, sizeof(buf), "%03u %03u", (unsigned)(s_p.code / 1000u) % 1000u,
                 (unsigned)(s_p.code % 1000u));
        put(s_pr_code, buf);
        break;
    case PP_VIEW_PAIRED:
        put(s_pr_lbl, "PAIRED");
        snprintf(buf, sizeof(buf), "%u paired", (unsigned)s_p.count);
        put(s_pr_val, buf);
        ink(s_pr_val, C_ON_TXT);
        put(s_pr_lbl2, "Now open the Firefly app on the phone within 10 minutes;\n"
                       "it finishes by itself.");
        break;
    case PP_VIEW_FULL:
        put(s_pr_lbl, "CAN'T ADD");
        snprintf(buf, sizeof(buf), "All %u places are taken.\nHOLD: FORGET ALL first.", (unsigned)s_p.max);
        put(s_pr_val, buf);
        ink(s_pr_val, C_WARN_TXT);
        break;
    case PP_VIEW_TIMED_OUT:
        put(s_pr_lbl, "TIMED OUT");
        put(s_pr_val, "No phone finished pairing in 2 minutes.");
        ink(s_pr_val, C_WARN_TXT);
        break;
    case PP_VIEW_FAILED:
    default:
        put(s_pr_lbl, "PAIRING FAILED");
        put(s_pr_val, s_p.gave_up ? "The hub did not answer." : "Wrong code, or the phone gave up.");
        ink(s_pr_val, C_WARN_TXT);
        break;
    }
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
    paint_net(v, now);
    const pp_view_t pv = pp_view(&s_p, now);
    const bool row = pv == PP_VIEW_ROW || pv == PP_VIEW_NOT_HEARD;
    const bool failed = pv == PP_VIEW_FAILED || pv == PP_VIEW_TIMED_OUT;
    show(s_ph, row);
    show(s_note, row);
    show(s_pr, !row);
    show(s_one, !row && !failed);
    show(s_again, failed);
    show(s_done2, failed);
    if (row) {
        paint_row(pv, v, now);
    } else {
        paint_pairing(pv);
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
    if (s_fgt_held && now - s_fgt_ms >= FORGET_HOLD_MS) {
        s_fgt_held = false;
        pp_forget(&s_p, now);
    }
    switch (unet_poll(&s_u, now)) {
    case UNET_SEND_ON:  bridge_enqueue_update_net(true);  break;
    case UNET_SEND_OFF: bridge_enqueue_update_net(false); break;
    default: break;
    }
    uint16_t req = 0;
    const uint8_t act = pp_poll(&s_p, now, &req);
    if (act != 0u) {
        bridge_enqueue_pair(act, req);
    }
    /* A pairing under way keeps the card open: the code must stay readable. */
    const pp_view_t pv = pp_view(&s_p, now);
    const bool pairing = pv == PP_VIEW_ASKING || pv == PP_VIEW_WAITING || pv == PP_VIEW_CODE;
    if (card_open() && !pairing && now - s_touch_ms >= CARD_IDLE_MS) {
        card_show(false);
    }
    if (!card_open() && pv == PP_VIEW_CODE) {
        card_show(true);   /* closed by hand while waiting, and now a phone asks */
    }
    paint(now);
}

void ui_update_net_note(bool on, bool busy, uint16_t minutes)
{
    unet_note_state(&s_u, on, busy, minutes, lv_tick_get());
}

void ui_update_net_pair_note(uint8_t state, uint8_t secs, uint8_t count, uint8_t max, uint16_t req,
                             uint32_t code)
{
    pp_note_state(&s_p, state, secs, count, max, req, code, lv_tick_get());
}

void ui_update_net_build(lv_obj_t *bar, lv_obj_t *version_label, uint32_t seed)
{
    pp_init(&s_p, seed);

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
    lv_obj_set_size(c, CARD_W, CARD_H);
    lv_obj_center(c);
    lv_obj_set_style_radius(c, 22, 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);   /* a tap on the card is not a tap behind it */
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);

    label_in(c, "SERVICES HUB", &lv_font_montserrat_28, C_UPD, IN_X, 28);
    button(c, LV_SYMBOL_CLOSE, &lv_font_montserrat_24, CARD_W - 86, 18, 56, 56, C_CARD2, close_event, 0);

    /* UPDATE NETWORK row. */
    lv_obj_t *net = card_at(c, C_CARD2, IN_X, 90, IN_W, 100);
    lv_obj_set_style_pad_all(net, 0, 0);
    label_in(net, "UPDATE NETWORK", &lv_font_montserrat_16, C_CAP, 20, 16);
    s_net_val = label_in(net, "--", &lv_font_montserrat_28, C_DEAD, 20, 46);
    s_act = hold_button(net, IN_W - 20 - 250, 16, 250, 68, C_UPD, act_event, &s_act_fill, &s_act_txt,
                        "HOLD TO TURN ON", C_UPD_INK);

    /* PHONES AND LAPTOPS row (A). */
    s_ph = card_at(c, C_CARD2, IN_X, 206, IN_W, 100);
    lv_obj_set_style_pad_all(s_ph, 0, 0);
    label_in(s_ph, "PHONES AND LAPTOPS", &lv_font_montserrat_16, C_CAP, 20, 16);
    s_ph_val = label_in(s_ph, "--", &lv_font_montserrat_28, C_DEAD, 20, 46);
    s_add = button(s_ph, "ADD", &lv_font_montserrat_20, IN_W - 20 - 200 - 12 - 96, 16, 96, 68, C_UPD,
                   add_event, 0);
    lv_obj_set_style_radius(s_add, 14, 0);
    s_fgt = hold_button(s_ph, IN_W - 20 - 200, 16, 200, 68, C_FGT, fgt_event, &s_fgt_fill, &s_fgt_txt,
                        "HOLD: FORGET ALL", C_OFF_TXT);
    lv_obj_set_style_text_font(s_fgt_txt, &lv_font_montserrat_16, 0);
    s_note = label_in(c, "", &lv_font_montserrat_16, C_CAP, IN_X, 326);
    lv_obj_set_width(s_note, IN_W);

    /* Pairing panel (B, C), in the phones row's place. */
    s_pr = card_at(c, C_CARD2, IN_X, 206, IN_W, 206);
    lv_obj_set_style_pad_all(s_pr, 0, 0);
    border(s_pr, C_UPD, 2);
    s_pr_lbl = label_in(s_pr, "PAIRING", &lv_font_montserrat_16, C_UPD, 20, 16);
    s_pr_val = label_in(s_pr, "", &lv_font_montserrat_20, C_WHITE, 20, 44);
    lv_obj_set_width(s_pr_val, IN_W - 40);
    s_pr_lbl2 = label_in(s_pr, "WHEN ASKED, TYPE", &lv_font_montserrat_16, C_CAP, 20, 100);
    s_pr_code = label_in(s_pr, "--- ---", &lv_font_montserrat_48, C_PEND, 20, 128);

    s_one = button(c, "CANCEL", &lv_font_montserrat_24, IN_X, 432, IN_W, 68, C_BTN, one_event, 0);
    s_one_txt = lv_obj_get_child(s_one, 0);
    s_again = button(c, "TRY AGAIN", &lv_font_montserrat_24, IN_X, 432, (IN_W - 12) / 2, 68, C_UPD,
                     again_event, 0);
    ink(lv_obj_get_child(s_again, 0), C_UPD_INK);
    s_done2 = button(c, "DONE", &lv_font_montserrat_24, IN_X + (IN_W + 12) / 2, 432, (IN_W - 12) / 2, 68,
                     C_BTN, one_event, 0);

    show(s_pr, false);
    show(s_one, false);
    show(s_again, false);
    show(s_done2, false);
    lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    lv_timer_create(tick, TICK_MS, NULL);
}

#endif /* PANEL_HAS_UPDATE_NET */
