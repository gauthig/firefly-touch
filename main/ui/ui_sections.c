/*
 * ui_sections -- see ui_sections.h. Values go through snprintf, never
 * lv_label_set_text_fmt: LVGL's formatter has no %f.
 */
#include "ui_sections.h"

#include "panel_config.h"

#if PANEL_HAS_HOME_DASHBOARD || PANEL_HAS_TAB_BAR

#include <math.h>
#include <stdio.h>

#include "renogy_solar_protocol.h"
#include "ui_kit.h"

/* ----------------------------------- shared with the 4.3" screens --- */

uint32_t ui_soc_color(uint8_t soc)
{
    return soc >= 50 ? C_POWER : (soc >= 20 ? C_WARN : C_ERR);
}

void ui_bank_state(lv_obj_t *c, const jbd_bms_bank_t *b)
{
    if (b->current_a > UI_BANK_IDLE_A) {
        chip_set(c, "CHARGING", CHIP_OK);
    } else if (b->soc_percent < 20) {
        chip_set(c, "LOW BATTERY", CHIP_ERR);
    } else {
        chip_set(c, b->current_a < -UI_BANK_IDLE_A ? "DISCHARGING" : "IDLE", CHIP_GREY);
    }
}

void ui_bank_time(lv_obj_t *cap, lv_obj_t *time, const jbd_bms_bank_t *b)
{
    char buf[32];
    put(cap, b->current_a > UI_BANK_IDLE_A ? "FULL IN" : "TIME LEFT");
    if (!(b->hours >= 0.0f && b->hours < 1000.0f)) {   /* idle is INFINITY */
        snprintf(buf, sizeof(buf), "--");
    } else if (b->hours >= 100.0f) {
        snprintf(buf, sizeof(buf), "%.0f h", (double)b->hours);
    } else {
        const unsigned m = (unsigned)(b->hours * 60.0f + 0.5f);
        snprintf(buf, sizeof(buf), "%uh %02um", m / 60u, m % 60u);
    }
    put(time, buf);
}

void ui_shore_state(lv_obj_t *c, const ui_shore_power_t *s)
{
    char buf[32];
    if (s == NULL) {
        chip_set(c, "NO SHORE DATA", CHIP_GREY);
        return;
    }

    /* The monitor reports one line on 30 A service, two on 50 A. */
    const bool one = s->line_count < 2;
    const float max = one ? 30.0f : 50.0f;
    const float top = one ? s->amps[0] : fmaxf(s->amps[0], s->amps[1]);
    const float low = one ? s->volts[0] : fminf(s->volts[0], s->volts[1]);
    if (s->error_code != 0) {
        /* 1-9 are E1-E9, 11 and 12 are F1 and F2. */
        const unsigned e = s->error_code;
        snprintf(buf, sizeof(buf), "PEDESTAL FAULT %c%u", e > 10u ? 'F' : 'E',
                 e > 10u ? e - 10u : e);
        chip_set(c, buf, CHIP_ERR);
    } else if (top > UI_SHORE_HIGH * max) {
        chip_set(c, "NEAR LIMIT", CHIP_ERR);
    } else if (low < UI_SHORE_LOW_VOLTS) {
        chip_set(c, "LOW VOLTS", CHIP_WARN);
    } else if (top > UI_SHORE_WARN * max) {
        chip_set(c, "HIGH LOAD", CHIP_WARN);
    } else {
        chip_set(c, "POWER GOOD", CHIP_OK);
    }
}

typedef struct {
    const char *words, *stage;
} solar_words_t;

static const solar_words_t *solar_words(uint8_t charge_state)
{
    static const solar_words_t k[] = {
        [RENOGY_CHARGE_DEACTIVATED] = { "Not charging", "Off" },
        [RENOGY_CHARGE_ACTIVATED]   = { "Not charging", "Standby" },
        [RENOGY_CHARGE_MPPT]        = { "Charging at full power", "MPPT" },
        [RENOGY_CHARGE_EQUALIZING]  = { "Balancing the batteries", "Equalize" },
        [RENOGY_CHARGE_BOOST]       = { "Topping off", "Boost" },
        [RENOGY_CHARGE_FLOATING]    = { "Battery full, holding", "Float" },
        [RENOGY_CHARGE_CURRENT_LIM] = { "At its current limit", "Current limit" },
    };
    return &k[charge_state < sizeof(k) / sizeof(k[0]) ? charge_state : 0];
}

const char *ui_solar_words(const ui_solar_status_t *s)
{
    /* In the dark the controller can sit in MPPT making nothing. */
    return s->pv_watts >= 0.5f || s->charge_state == RENOGY_CHARGE_FLOATING
               ? solar_words(s->charge_state)->words : "Not charging";
}

const char *ui_solar_stage(const ui_solar_status_t *s)
{
    return solar_words(s->charge_state)->stage;
}

#if PANEL_HAS_THERMOSTAT
/* What the thermostat says it is doing, which is not the same as its mode. */
void ui_zone_state(lv_obj_t *c, const easytouch_zone_t *z)
{
    if (z->current_mode == EASYTOUCH_CURRENT_COOLING) {
        chip_set(c, "COOLING", C_FRESH, C_INK);
        return;
    }
    if (z->current_mode == EASYTOUCH_CURRENT_HEATING) {
        chip_set(c, "HEATING", z->mode == EASYTOUCH_MODE_AQUA_HOT ? C_WARN : C_HEAT, C_INK);
        return;
    }
    const char *t = "IDLE";
    if (z->mode == EASYTOUCH_MODE_OFF) {
        t = "OFF";
    } else if (z->mode == EASYTOUCH_MODE_FAN) {
        t = "FAN ON";
    } else if (z->mode == EASYTOUCH_MODE_AUTO) {
        t = "AUTO";
    }
    chip_set(c, t, CHIP_IDLE);
}

#endif

#if PANEL_HAS_HOME_DASHBOARD

LV_FONT_DECLARE(font_digits_96)

#define F16 (&lv_font_montserrat_16)
#define F20 (&lv_font_montserrat_20)
#define F24 (&lv_font_montserrat_24)
#define F28 (&lv_font_montserrat_28)
#define F32 (&lv_font_montserrat_32)
#define F48 (&lv_font_montserrat_48)

/* ------------------------------------------------------------ climate --- */

#if PANEL_HAS_THERMOSTAT

static const struct { uint8_t mode; const char *name; uint32_t bg, fg; } k_modes[] = {
    { EASYTOUCH_MODE_COOL,     "COOL", C_FRESH,  C_INK },
    { EASYTOUCH_MODE_HEAT,     "HEAT", C_HEAT,   C_INK },
    { EASYTOUCH_MODE_AQUA_HOT, "AQUA", C_WARN,   C_INK },
    { EASYTOUCH_MODE_FAN,      "FAN",  0xe2e8f0, C_INK },
    { EASYTOUCH_MODE_OFF,      "OFF",  C_NA,     C_WHITE },
};
#define N_MODES 5u
static const uint8_t k_all[] = { 0, 2, 4 };   /* k_modes[]: COOL, AQUA, OFF */
#define N_ALL 3u

typedef struct {
    lv_obj_t *card, *chip, *temp, *note, *fan;
    lv_obj_t *set_row, *set_cap, *set_val;
    lv_obj_t *mode[N_MODES];
} zone_ui_t;

static climate_t s_climate;
static zone_ui_t s_zone[CLIMATE_ZONES];
static lv_obj_t *s_all[N_ALL];

static void zone_paint(const climate_zone_t *z, zone_ui_t *u)
{
    char buf[32];
    const uint8_t mode = climate_mode(z);
    const bool pend = z->valid && climate_pending(z);

    uint32_t mc = z->valid && mode == EASYTOUCH_MODE_AUTO ? C_POWER : 0x334155;
    for (uint8_t m = 0; m < N_MODES; m++) {
        const bool on = z->valid && k_modes[m].mode == mode;
        if (on) {
            mc = k_modes[m].bg;
        }
        fill(u->mode[m], on ? k_modes[m].bg : C_BTN);
        ink(lv_obj_get_child(u->mode[m], 0),
            on ? k_modes[m].fg : (z->valid ? 0xc7cee8 : C_NA));
    }
    border(u->card, mc, 6);

    /* 0 is what the thermostat sends when it has no reading. */
    if (z->valid && z->last.inside_f != 0) {
        snprintf(buf, sizeof(buf), "%d°", (int)z->last.inside_f);
        put(u->temp, buf);
    } else {
        put(u->temp, "--");
    }
    ink(u->temp, z->valid ? C_WHITE : C_NA);

    uint8_t sp = 0;
    const bool has_sp = z->valid && climate_setpoint(z, &sp);
    show(u->set_row, has_sp);
    show(u->fan, has_sp);
    show(u->note, !has_sp);

    if (!z->valid) {
        chip_set(u->chip, "NO DATA", CHIP_GREY);
        put(u->note, "Thermostat not heard");
        ink(u->note, C_CAP);
        return;
    }
    ui_zone_state(u->chip, &z->last);
    if (has_sp) {
        put(u->set_cap, pend ? "SENDING" : "SET TO");
        ink(u->set_cap, pend ? C_PEND : C_CAP);
        snprintf(buf, sizeof(buf), "%u°", (unsigned)sp);
        put(u->set_val, buf);
        ink(u->set_val, pend ? C_PEND : C_WHITE);
        snprintf(buf, sizeof(buf), "Fan speed: %s",
                 easytouch_fan_str(mode == EASYTOUCH_MODE_COOL ? z->last.cool_fan
                                                               : z->last.heat_fan));
        put(u->fan, buf);
        return;
    }
    if (pend) {
        put(u->note, "SENDING");
    } else if (mode == EASYTOUCH_MODE_AUTO) {
        put(u->note, "AUTO was set at the thermostat.\nPick a mode to change it.");
    } else {
        put(u->note, "No set temperature");
    }
    ink(u->note, pend ? C_PEND : C_CAP);
}

static void climate_paint(void)
{
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        zone_paint(&s_climate.zone[i], &s_zone[i]);
    }
    const bool any = climate_any_valid(&s_climate);
    for (uint8_t a = 0; a < N_ALL; a++) {
        const uint8_t m = k_all[a];
        const bool on = climate_all_in(&s_climate, k_modes[m].mode);
        /* OFF's own grey is too dark to read as text on the button. */
        const uint32_t c = k_modes[m].mode == EASYTOUCH_MODE_OFF ? 0xe2e8f0 : k_modes[m].bg;
        fill(s_all[a], on ? k_modes[m].bg : C_BTN);
        ink(lv_obj_get_child(s_all[a], 0), !any ? C_NA : (on ? k_modes[m].fg : c));
        border(s_all[a], k_modes[m].bg, any ? 2 : 0);
    }
}

static void mode_cb(lv_event_t *e)
{
    const uintptr_t id = (uintptr_t)lv_event_get_user_data(e);
    climate_pick_mode(&s_climate, (uint8_t)(id / N_MODES), k_modes[id % N_MODES].mode,
                      lv_tick_get());
    climate_paint();
}

static void all_cb(lv_event_t *e)
{
    climate_pick_mode_all(&s_climate, k_modes[(uintptr_t)lv_event_get_user_data(e)].mode,
                          lv_tick_get());
    climate_paint();
}

static void bump_cb(lv_event_t *e)
{
    const uintptr_t id = (uintptr_t)lv_event_get_user_data(e);
    climate_bump(&s_climate, (uint8_t)(id / 2u), (id % 2u) != 0u ? 1 : -1, lv_tick_get());
    climate_paint();
}

static void climate_tick_cb(lv_timer_t *t)
{
    (void)t;
    climate_tick(&s_climate, lv_tick_get());
}

void ui_climate_build(lv_obj_t *pane, const char *const names[CLIMATE_ZONES],
                      climate_send_fn send)
{
    lv_obj_update_layout(pane);
    const int32_t W = lv_obj_get_width(pane), H = lv_obj_get_height(pane);
    const int32_t gap = 12, all_h = 60, cw = (W - 4 * gap) / 3, ch = H - all_h - 3 * gap;
    const int32_t in = cw - 28;                        /* inside the card's padding */

    s_climate.send = send;
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        zone_ui_t *u = &s_zone[i];
        lv_obj_t *c = u->card = card_at(pane, C_CARD, gap + i * (cw + gap), gap, cw, ch);
        lv_obj_set_style_border_side(c, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(c, 6, 0);
        lv_obj_set_style_pad_all(c, 14, 0);
        lv_obj_set_style_pad_top(c, 10, 0);

        text(c, names[i] != NULL ? names[i] : "ZONE", F20, C_WHITE);
        u->chip = chip(c);
        lv_obj_align(u->chip, LV_ALIGN_TOP_RIGHT, 0, -2);
        u->temp = mid_text(c, "--", &font_digits_96, C_NA, 46);
        lv_obj_set_style_text_letter_space(u->temp, -2, 0);
        mid_text(c, "INSIDE", F16, C_CAP, 128);

        u->set_row = card_at(c, C_CARD, 0, 166, in, 60);
        lv_obj_set_style_pad_all(u->set_row, 0, 0);
        u->set_cap = mid_text(u->set_row, "SET TO", F16, C_CAP, 0);
        u->set_val = mid_text(u->set_row, "--", F32, C_WHITE, 24);
        button(u->set_row, LV_SYMBOL_MINUS, F24, 0, 0, 76, 60, 0x33407a, bump_cb, i * 2u);
        button(u->set_row, LV_SYMBOL_PLUS, F24, in - 76, 0, 76, 60, 0x33407a, bump_cb,
               i * 2u + 1u);
        u->fan = mid_text(c, "", F16, C_CAP, 240);
        u->note = mid_text(c, "", F16, C_CAP, 186);

        /* COOL HEAT AQUA over FAN OFF, two rows of 64 px. */
        const int32_t bot = ch - 6 - 10 - 14, g = 8;
        const int32_t w3 = (in - 2 * g) / 3, w2 = (in - g) / 2;
        for (uint8_t m = 0; m < N_MODES; m++) {
            const bool top = m < 3;
            u->mode[m] = button(c, k_modes[m].name, F20,
                                top ? m * (w3 + g) : (m - 3) * (w2 + g),
                                top ? bot - 2 * 64 - g : bot - 64, top ? w3 : w2, 64, C_BTN,
                                mode_cb, i * N_MODES + m);
        }
    }
    for (uint8_t a = 0; a < N_ALL; a++) {
        char buf[16];
        snprintf(buf, sizeof(buf), "ALL %s", k_modes[k_all[a]].name);
        s_all[a] = button(pane, buf, F20, gap + a * (cw + gap), H - all_h - gap, cw, all_h,
                          C_BTN, all_cb, k_all[a]);
        lv_obj_set_style_radius(s_all[a], 14, 0);
    }
    climate_paint();
    lv_timer_create(climate_tick_cb, 200, NULL);
}

void ui_climate_update(const easytouch_status_t *st, bool valid)
{
    if (s_all[0] != NULL) {
        climate_status(&s_climate, st, valid, lv_tick_get());
        climate_paint();
    }
}

#endif /* PANEL_HAS_THERMOSTAT */

/* -------------------------------------------------------------- power --- */

typedef struct {
    lv_obj_t *card, *temp, *soc, *fill, *track, *volts, *amps, *off;
} pack_ui_t;

typedef struct {
    lv_obj_t *card, *amps, *fill, *volts, *watts, *of;
} line_ui_t;

static struct {
    lv_obj_t *state, *packs;
    lv_obj_t *arc, *soc, *time_cap, *time, *use_cap, *use;
    lv_obj_t *volts, *amps, *temp;
    pack_ui_t pack[UI_POWER_PACKS];
    lv_obj_t *shore;
    line_ui_t line[2];
    lv_obj_t *total_cap, *total, *hz, *quiet;
    lv_obj_t *solar;
    void    (*open_solar)(void);
} s_pw;

static void solar_cb(lv_event_t *e)
{
    (void)e;
    s_pw.open_solar();
}

static lv_obj_t *stat_box(lv_obj_t *p, const char *cap, int32_t x, int32_t y, int32_t w)
{
    lv_obj_t *b = card_at(p, C_CARD2, x, y, w, 72);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_pad_ver(b, 9, 0);
    text(b, cap, F16, C_CAP);
    return text_at(b, "--", F24, C_WHITE, LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

static void battery_card(lv_obj_t *b, int32_t in, int32_t inner_h)
{
    text(b, "BATTERY", F24, C_POWER);
    s_pw.state = chip(b);
    lv_obj_align(s_pw.state, LV_ALIGN_TOP_RIGHT, 0, 0);
    s_pw.packs = chip(b);

    s_pw.arc = lv_arc_create(b);
    lv_obj_set_size(s_pw.arc, 190, 190);
    lv_obj_set_pos(s_pw.arc, 0, 46);
    lv_arc_set_rotation(s_pw.arc, 270);
    lv_arc_set_bg_angles(s_pw.arc, 0, 360);
    lv_arc_set_range(s_pw.arc, 0, 100);
    lv_obj_remove_style(s_pw.arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_pw.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_pw.arc, 16, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_pw.arc, 16, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_pw.arc, lv_color_hex(C_TRACK), LV_PART_MAIN);
    s_pw.soc = text(s_pw.arc, "--", F48, C_WHITE);
    lv_obj_center(s_pw.soc);
    s_pw.time_cap = text_at(b, "", F16, C_CAP, LV_ALIGN_TOP_LEFT, 216, 62);
    s_pw.time = text_at(b, "--", F48, C_WHITE, LV_ALIGN_TOP_LEFT, 216, 82);
    s_pw.use_cap = text_at(b, "", F16, C_CAP, LV_ALIGN_TOP_LEFT, 216, 152);
    s_pw.use = text_at(b, "--", F32, C_WHITE, LV_ALIGN_TOP_LEFT, 216, 174);

    const int32_t w3 = (in - 2 * 10) / 3, pack_y = 340;
    s_pw.volts = stat_box(b, "VOLTS", 0, 256, w3);
    s_pw.amps = stat_box(b, "AMPS", w3 + 10, 256, w3);
    s_pw.temp = stat_box(b, "TEMP", 2 * (w3 + 10), 256, w3);
    for (int i = 0; i < UI_POWER_PACKS; i++) {
        pack_ui_t *u = &s_pw.pack[i];
        char buf[16];
        snprintf(buf, sizeof(buf), "PACK %d", i + 1);
        lv_obj_t *p = u->card = card_at(b, C_CARD2, i * (w3 + 10), pack_y, w3, inner_h - pack_y);
        lv_obj_set_style_radius(p, 12, 0);
        text(p, buf, F16, C_WHITE);
        u->temp = text_at(p, "", F16, C_CAP, LV_ALIGN_TOP_RIGHT, 0, 0);
        u->soc = text_at(p, "--", F28, C_NA, LV_ALIGN_TOP_LEFT, 0, 32);
        u->fill = bar(p, 78, 10, 0);
        u->track = lv_obj_get_parent(u->fill);
        u->volts = text_at(p, "", F16, C_WHITE, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        u->amps = text_at(p, "", F16, C_WHITE, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
        u->off = text_at(p, "OFFLINE", F16, C_WARN_TXT, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }
}

static void shore_card(lv_obj_t *s, int32_t in, int32_t inner_h)
{
    text(s, "SHORE POWER", F24, C_WHITE);
    s_pw.shore = chip(s);
    lv_obj_align(s_pw.shore, LV_ALIGN_TOP_RIGHT, 0, 0);
    const int32_t lh = (inner_h - 44 - 34 - 12) / 2;
    for (int i = 0; i < 2; i++) {
        line_ui_t *u = &s_pw.line[i];
        char buf[16];
        snprintf(buf, sizeof(buf), "LINE %d", i + 1);
        lv_obj_t *l = u->card = card_at(s, C_CARD2, 0, 44 + i * (lh + 12), in, lh);
        lv_obj_set_style_radius(l, 12, 0);
        text_at(l, buf, F20, C_WHITE, LV_ALIGN_TOP_LEFT, 0, 8);
        u->amps = text_at(l, "--", F32, C_WHITE, LV_ALIGN_TOP_RIGHT, 0, 0);
        u->fill = bar(l, (lh - 24) / 2 - 4, 20, (int32_t)(UI_SHORE_WARN * 100.0f + 0.5f));
        u->volts = text_at(l, "", F20, C_WHITE, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        u->watts = text_at(l, "", F20, C_WHITE, LV_ALIGN_BOTTOM_MID, 0, 0);
        u->of = text_at(l, "", F16, C_CAP, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    }
    s_pw.total_cap = text_at(s, "TOTAL FROM PEDESTAL", F16, C_CAP, LV_ALIGN_BOTTOM_LEFT, 0, -2);
    s_pw.total = text_at(s, "", F20, C_WHITE, LV_ALIGN_BOTTOM_RIGHT, -110, 0);
    s_pw.hz = text_at(s, "", F20, C_WHITE, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    s_pw.quiet = text_at(s, "Unplugged, or the monitor is not heard", F20, C_CAP,
                         LV_ALIGN_BOTTOM_LEFT, 0, 0);
}

void ui_power_build(lv_obj_t *pane, void (*open_solar)(void))
{
    lv_obj_update_layout(pane);
    const int32_t W = lv_obj_get_width(pane), H = lv_obj_get_height(pane), gap = 12, pad = 14;
    const int32_t cw = (W - 3 * gap) / 2, ch = H - 2 * gap, in = cw - 2 * pad;
    const int32_t solar_h = 104, sh = ch - solar_h - gap, rx = 2 * gap + cw;

    lv_obj_t *b = card_at(pane, C_CARD, gap, gap, cw, ch);
    lv_obj_set_style_pad_all(b, pad, 0);
    battery_card(b, in, ch - 2 * pad);

    lv_obj_t *s = card_at(pane, C_CARD, rx, gap, cw, sh);
    lv_obj_set_style_pad_all(s, pad, 0);
    shore_card(s, in, sh - 2 * pad);

    lv_obj_t *so = card_at(pane, C_CARD, rx, 2 * gap + sh, cw, solar_h);
    lv_obj_set_style_pad_all(so, pad, 0);
    text_at(so, "SOLAR", F24, C_SOLAR, LV_ALIGN_LEFT_MID, 0, 0);
    text_at(so, LV_SYMBOL_RIGHT, F24, C_CAP, LV_ALIGN_RIGHT_MID, 0, 0);
    s_pw.solar = text_at(so, "--", F48, C_NA, LV_ALIGN_RIGHT_MID, -36, 0);
    if (open_solar != NULL) {
        s_pw.open_solar = open_solar;
        lv_obj_add_flag(so, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(so, solar_cb, LV_EVENT_CLICKED, NULL);
    }
}

static void bank_lost(void)
{
    chip_set(s_pw.state, "NO BATTERY DATA", CHIP_GREY);
    lv_arc_set_value(s_pw.arc, 0);
    put(s_pw.soc, "--");
    put(s_pw.time_cap, "TIME LEFT");
    put(s_pw.time, "--");
    put(s_pw.use_cap, "USING");
    put(s_pw.use, "--");
    ink(s_pw.use, C_WHITE);
    put(s_pw.volts, "--");
    put(s_pw.amps, "--");
    put(s_pw.temp, "--");
}

static void bank_paint(const jbd_bms_bank_t *b)
{
    char buf[32];
    const bool in = b->current_a > UI_BANK_IDLE_A;

    ui_bank_state(s_pw.state, b);
    lv_arc_set_value(s_pw.arc, b->soc_percent);
    lv_obj_set_style_arc_color(s_pw.arc, lv_color_hex(ui_soc_color(b->soc_percent)),
                               LV_PART_INDICATOR);
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)b->soc_percent);
    put(s_pw.soc, buf);

    ui_bank_time(s_pw.time_cap, s_pw.time, b);
    put(s_pw.use_cap, in ? "CHARGING AT" : "USING");
    put(s_pw.use, watts(buf, sizeof(buf), b->power_w));
    ink(s_pw.use, in ? 0x86efac : C_WHITE);

    snprintf(buf, sizeof(buf), "%.1f V", (double)b->voltage_v);
    put(s_pw.volts, buf);
    snprintf(buf, sizeof(buf), "%+.0f A", (double)b->current_a);
    put(s_pw.amps, fabsf(b->current_a) < 0.5f ? "0 A" : buf);
    if (b->temp_valid) {
        const int lo = (int)lroundf(jbd_bms_c_to_f(b->temp_min_c));
        const int hi = (int)lroundf(jbd_bms_c_to_f(b->temp_max_c));
        if (lo == hi) {
            snprintf(buf, sizeof(buf), "%d°", lo);
        } else {
            snprintf(buf, sizeof(buf), "%d-%d°", lo, hi);
        }
        put(s_pw.temp, buf);
    } else {
        put(s_pw.temp, "--");
    }
}

/* `bank`: some pack is heard, so a silent one really is missing. With none
 * heard the link is down, and that says nothing about a single pack. */
static void pack_paint(pack_ui_t *u, const jbd_bms_status_t *p, bool bank)
{
    char buf[32];

    border(u->card, C_WARN, p == NULL && bank ? 2 : 0);
    show(u->off, p == NULL && bank);
    show(u->track, p != NULL);
    ink(u->soc, p == NULL ? C_NA : C_WHITE);
    if (p == NULL) {
        put(u->soc, "--");
        put(u->temp, "");
        put(u->volts, "");
        put(u->amps, "");
        return;
    }
    snprintf(buf, sizeof(buf), "%u%%", (unsigned)p->soc_percent);
    put(u->soc, buf);
    bar_set(u->fill, p->soc_percent, ui_soc_color(p->soc_percent));
    snprintf(buf, sizeof(buf), "%.1f V", (double)p->voltage_v);
    put(u->volts, buf);
    snprintf(buf, sizeof(buf), "%+.0f A", (double)p->current_a);
    put(u->amps, fabsf(p->current_a) < 0.5f ? "0 A" : buf);
    if (p->temp_count > 0) {
        float hot = p->temp_c[0];
        for (uint8_t t = 1; t < p->temp_count && t < JBD_BMS_MAX_TEMPS; t++) {
            hot = fmaxf(hot, p->temp_c[t]);
        }
        snprintf(buf, sizeof(buf), "%d°", (int)lroundf(jbd_bms_c_to_f(hot)));
        put(u->temp, buf);
    } else {
        put(u->temp, "");
    }
}

static void line_paint(line_ui_t *u, const ui_shore_power_t *s, int i, float max)
{
    char buf[32];

    if (s == NULL) {
        put(u->amps, "--");
        ink(u->amps, C_NA);
        bar_set(u->fill, 0.0f, C_POWER);
        put(u->volts, "");
        put(u->watts, "");
        put(u->of, "");
        return;
    }
    const float a = s->amps[i];
    uint32_t c = C_POWER;
    if (a > UI_SHORE_HIGH * max) {
        c = C_ERR;
    } else if (a > UI_SHORE_WARN * max) {
        c = C_WARN;
    }
    snprintf(buf, sizeof(buf), "%.0f A", (double)a);
    put(u->amps, buf);
    ink(u->amps, C_WHITE);
    bar_set(u->fill, a / max * 100.0f, c);
    snprintf(buf, sizeof(buf), "%.0f V", (double)s->volts[i]);
    put(u->volts, buf);
    ink(u->volts, s->volts[i] < UI_SHORE_LOW_VOLTS ? C_WARN_TXT : C_WHITE);
    put(u->watts, watts(buf, sizeof(buf), s->watts[i]));
    snprintf(buf, sizeof(buf), "of %.0f A", (double)max);
    put(u->of, buf);
}

static void shore_paint(const ui_shore_power_t *s)
{
    char buf[32];
    /* The monitor reports one line on 30 A service, two on 50 A. */
    const bool one = s != NULL && s->line_count < 2;
    const float max = one ? 30.0f : 50.0f;

    show(s_pw.line[1].card, !one);
    line_paint(&s_pw.line[0], s, 0, max);
    line_paint(&s_pw.line[1], one ? NULL : s, 1, max);
    show(s_pw.quiet, s == NULL);
    show(s_pw.total_cap, s != NULL);
    show(s_pw.total, s != NULL);
    show(s_pw.hz, s != NULL);
    ui_shore_state(s_pw.shore, s);
    if (s == NULL) {
        return;
    }
    put(s_pw.total, watts(buf, sizeof(buf), s->watts[0] + (one ? 0.0f : s->watts[1])));
    snprintf(buf, sizeof(buf), "%.1f Hz", (double)s->frequency_hz);
    put(s_pw.hz, buf);
}

void ui_power_update(const ui_power_data_t *d)
{
    char buf[32];
    if (s_pw.arc == NULL) {
        return;
    }

    if (d->bank != NULL) {
        bank_paint(d->bank);
    } else {
        bank_lost();
    }
    const bool missing = d->bank != NULL && d->bank->pack_count < d->configured;
    if (missing) {
        snprintf(buf, sizeof(buf), "%u OF %u PACKS", (unsigned)d->bank->pack_count,
                 (unsigned)d->configured);
        chip_set(s_pw.packs, buf, CHIP_WARN);
    }
    show(s_pw.packs, missing);
    lv_obj_align_to(s_pw.packs, s_pw.state, LV_ALIGN_OUT_LEFT_MID, -8, 0);
    for (int i = 0; i < UI_POWER_PACKS; i++) {
        pack_paint(&s_pw.pack[i], d->pack[i], d->bank != NULL);
    }

    shore_paint(d->shore);

    put(s_pw.solar, d->solar != NULL ? watts(buf, sizeof(buf), d->solar->pv_watts) : "--");
    ink(s_pw.solar, d->solar == NULL ? C_NA : (d->solar->pv_watts >= 0.5f ? C_SOLAR : C_CAP));
}

/* -------------------------------------------------------------- solar --- */

static struct {
    lv_obj_t *watts, *words, *stage, *arrow[2];
    lv_obj_t *pv_v, *pv_a, *ctl, *bat_v, *bat_t;
} s_so;

static lv_obj_t *big_stat(lv_obj_t *p, const char *cap, int32_t x)
{
    text_at(p, cap, F16, C_CAP, LV_ALIGN_TOP_LEFT, x, 96);
    return text_at(p, "--", F48, C_NA, LV_ALIGN_TOP_LEFT, x, 120);
}

void ui_solar_build(lv_obj_t *pane)
{
    lv_obj_update_layout(pane);
    const int32_t W = lv_obj_get_width(pane), H = lv_obj_get_height(pane), gap = 12;
    const int32_t top_h = 244, y = 2 * gap + top_h, h = H - y - gap;

    lv_obj_t *t = card_at(pane, C_CARD, gap, gap, W - 2 * gap, top_h);
    s_so.watts = text_at(t, "--", &font_digits_96, C_NA, LV_ALIGN_LEFT_MID, 24, 0);
    s_so.words = text_at(t, "", F28, C_WHITE, LV_ALIGN_LEFT_MID, 478, -16);
    s_so.stage = text_at(t, "", F16, C_CAP, LV_ALIGN_LEFT_MID, 478, 24);

    /* panels > controller > battery */
    const int32_t side = 392, aw = 36, mw = W - 2 * gap - 2 * side - 2 * aw;
    lv_obj_t *pv = card_at(pane, C_CARD, gap, y, side, h);
    lv_obj_t *ct = card_at(pane, C_CARD, gap + side + aw, y, mw, h);
    lv_obj_t *ba = card_at(pane, C_CARD, W - gap - side, y, side, h);
    lv_obj_set_style_pad_all(pv, 20, 0);
    lv_obj_set_style_pad_all(ba, 20, 0);
    text(pv, "PANELS", F24, C_SOLAR);
    s_so.pv_v = big_stat(pv, "VOLTS", 0);
    s_so.pv_a = big_stat(pv, "AMPS", side / 2 - 10);
    text(ba, "BATTERY", F24, C_POWER);
    s_so.bat_v = big_stat(ba, "VOLTS", 0);
    s_so.bat_t = big_stat(ba, "TEMP", side / 2 - 10);
    lv_obj_set_style_pad_hor(ct, 0, 0);
    mid_text(ct, "CONTROLLER", F16, C_WHITE, 12);
    s_so.ctl = mid_text(ct, "--", F32, C_NA, 138);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *a = s_so.arrow[i] = text(pane, LV_SYMBOL_RIGHT, F24, C_NA);
        lv_obj_set_width(a, aw);
        lv_obj_set_style_text_align(a, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(a, i == 0 ? gap + side : W - gap - side - aw, y + h / 2 - 14);
    }
}

static void stat_put(lv_obj_t *l, bool ok, const char *fmt, float v)
{
    char buf[16];
    snprintf(buf, sizeof(buf), fmt, (double)v);
    put(l, ok ? buf : "--");
    ink(l, ok ? C_WHITE : C_NA);
}

void ui_solar_update(const ui_solar_status_t *s)
{
    static const ui_solar_status_t none = { 0 };
    char buf[40];
    if (s_so.watts == NULL) {
        return;
    }
    const bool ok = s != NULL;
    const ui_solar_status_t *v = ok ? s : &none;
    const bool on = v->pv_watts >= 0.5f;

    /* No comma here: its tail would hang below the headline number. */
    snprintf(buf, sizeof(buf), "%.0f W", (double)v->pv_watts);
    put(s_so.watts, ok ? buf : "--");
    ink(s_so.watts, !ok ? C_NA : (on ? C_SOLAR : C_CAP));
    for (int i = 0; i < 2; i++) {
        ink(s_so.arrow[i], on ? C_SOLAR : 0x3b4675);
    }
    if (ok) {
        put(s_so.words, ui_solar_words(v));
        snprintf(buf, sizeof(buf), "Charger stage: %s", ui_solar_stage(v));
        put(s_so.stage, buf);
    } else {
        put(s_so.words, "No data from the solar controller");
        put(s_so.stage, "");
    }

    const bool temps = ok && v->temp_valid;
    stat_put(s_so.pv_v, ok, "%.1f", v->pv_volts);
    stat_put(s_so.pv_a, ok, "%.1f", v->pv_amps);
    stat_put(s_so.bat_v, ok, "%.1f", v->battery_volts);
    stat_put(s_so.bat_t, temps, "%.0f°", v->battery_temp_f);
    stat_put(s_so.ctl, temps, "%.0f°", v->controller_temp_f);
}

#endif /* PANEL_HAS_HOME_DASHBOARD */
#endif /* PANEL_HAS_HOME_DASHBOARD || PANEL_HAS_TAB_BAR */
