/*
 * ui_tabs -- see ui_tabs.h. Values go through snprintf, never
 * lv_label_set_text_fmt: LVGL's formatter has no %f.
 */
#include "ui_tabs.h"

#include "panel_config.h"

#if PANEL_HAS_TAB_BAR

#include <ctype.h>

#include "ui_kit.h"

LV_FONT_DECLARE(font_digits_64)

#define F16 (&lv_font_montserrat_16)
#define F20 (&lv_font_montserrat_20)
#define F24 (&lv_font_montserrat_24)
#define F28 (&lv_font_montserrat_28)
#define F32 (&lv_font_montserrat_32)
#define F48 (&lv_font_montserrat_48)

#define PAD 12
#define GAP 10
#define BODY_W (480 - 2 * PAD)
#define BODY_H (800 - UI_TABS_HEADER_H - UI_TABS_BAR_H - 2 * PAD)
#define COL2 ((BODY_W - GAP) / 2)
#define COL3 ((BODY_W - 2 * GAP) / 3)
#define TXT 0xdfe4ff

/* ------------------------------------------------------------ tab bar --- */

typedef struct {
    ui_tab_t  kind;
    lv_obj_t *box, *line, *val, *cap;
} tab_t;

static tab_t   s_tab[UI_TABS_MAX];
static uint8_t s_tabs, s_active;
static bool    s_any_on = true;      /* until a light reports, offer OFF only */
static void  (*s_tap)(uint8_t);

static tab_t *tab(ui_tab_t kind)
{
    for (uint8_t i = 0; i < s_tabs; i++) {
        if (s_tab[i].kind == kind) {
            return &s_tab[i];
        }
    }
    return NULL;
}

static void tab_value(ui_tab_t kind, const char *t, uint32_t color)
{
    const tab_t *b = tab(kind);
    if (b != NULL) {
        put(b->val, t);
        ink(b->val, color);
    }
}

/* On the lights screen its tab is the master switch, and says so. */
static void lights_caption(void)
{
    const tab_t *b = tab(UI_TAB_LIGHTS);
    if (b != NULL) {
        const bool here = b == &s_tab[s_active];
        put(b->cap, !here ? "LIGHTS" : (s_any_on ? "TURN ALL OFF" : "TURN ALL ON"));
        border(b->box, C_LIGHTS, here ? 2 : 0);
    }
}

static void tab_cb(lv_event_t *e)
{
    s_tap((uint8_t)(uintptr_t)lv_event_get_user_data(e));
}

void ui_tabs_bar_build(lv_obj_t *scr, const ui_tab_t *kinds, uint8_t count,
                       void (*tap)(uint8_t screen))
{
    static const struct { const char *name; uint32_t color; } k[] = {
        [UI_TAB_LIGHTS]  = { "LIGHTS",  C_LIGHTS },
        [UI_TAB_TANKS]   = { "TANKS",   C_TANKS },
        [UI_TAB_CLIMATE] = { "CLIMATE", 0xc084fc },
        [UI_TAB_POWER]   = { "POWER",   C_POWER },
    };
    s_tap = tap;
    s_tabs = count < UI_TABS_MAX ? count : UI_TABS_MAX;

    lv_obj_t *barbg = card_at(scr, UI_TABS_BAR_BG, 0, 800 - UI_TABS_BAR_H, 480, UI_TABS_BAR_H);
    lv_obj_set_style_radius(barbg, 0, 0);
    lv_obj_set_style_pad_all(barbg, 0, 0);
    const int32_t w = (480 - 8 * (s_tabs + 1)) / s_tabs;
    for (uint8_t i = 0; i < s_tabs; i++) {
        tab_t *b = &s_tab[i];
        b->kind = kinds[i];
        b->box = card_at(barbg, 0x1c2547, 8 + i * (w + 8), 8, w, UI_TABS_BAR_H - 16);
        lv_obj_set_style_radius(b->box, 14, 0);
        lv_obj_set_style_pad_all(b->box, 0, 0);
        lv_obj_set_style_bg_opa(b->box, LV_OPA_60, LV_STATE_PRESSED);
        lv_obj_add_flag(b->box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b->box, tab_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        b->line = card(b->box, k[b->kind].color);
        lv_obj_set_style_radius(b->line, 2, 0);
        lv_obj_set_size(b->line, w - 28, 5);
        lv_obj_align(b->line, LV_ALIGN_TOP_MID, 0, 0);
        b->val = text_at(b->box, "--", F24, C_WHITE, LV_ALIGN_CENTER, 0, -11);
        b->cap = text_at(b->box, k[b->kind].name, F16, k[b->kind].color, LV_ALIGN_CENTER, 0, 18);
    }
}

void ui_tabs_bar_active(uint8_t screen)
{
    if (screen >= s_tabs) {
        return;
    }
    s_active = screen;
    for (uint8_t i = 0; i < s_tabs; i++) {
        fill(s_tab[i].box, i == screen ? C_BTN : 0x1c2547);
        show(s_tab[i].line, i == screen);
    }
    lights_caption();
}

/* ------------------------------------------------------------- lights --- */

void ui_tabs_lights_build(lv_obj_t *pane, const panel_btn_def_t *defs, uint32_t count,
                          lv_obj_t **out, ui_dimmer_send_cb_t send_cb, bool night)
{
    const int32_t rows = (int32_t)(count + 1u) / 2;
    const int32_t h = (BODY_H - (rows - 1) * GAP) / rows;
    for (uint32_t i = 0; i < count; i++) {
        lv_obj_t *b = ui_dimmer_button_create(pane, &defs[i], send_cb, NULL);
        ui_dimmer_button_set_light_tile(b, night);
        lv_obj_set_pos(b, PAD + (int32_t)(i % 2u) * (COL2 + GAP),
                       PAD + (int32_t)(i / 2u) * (h + GAP));
        lv_obj_set_size(b, COL2, h);
        out[i] = b;
    }
}

void ui_tabs_lights_count(bool heard, uint8_t on)
{
    char buf[16];
    if (!heard) {
        snprintf(buf, sizeof(buf), "--");
    } else if (on == 0) {
        snprintf(buf, sizeof(buf), "None on");
    } else {
        snprintf(buf, sizeof(buf), "%u on", (unsigned)on);
    }
    s_any_on = !heard || on > 0;
    tab_value(UI_TAB_LIGHTS, buf, C_WHITE);
    lights_caption();
}

/* -------------------------------------------------------------- tanks --- */

static struct {
    lv_obj_t *pct, *water;
} s_tank[3];

void ui_tabs_tanks_build(lv_obj_t *pane, ui_valve_cb_t valve_cb)
{
    static const struct { const char *name; uint32_t color; } k[3] = {
        { "FRESH", C_FRESH }, { "GREY", C_CAP }, { "BLACK", 0xc98a5b },
    };
    const int32_t valve_h = 146, top_h = BODY_H - valve_h - 18 - 2 * GAP;
    for (int32_t i = 0; i < 3; i++) {
        lv_obj_t *c = card_at(pane, C_CARD, PAD + i * (COL3 + GAP), PAD, COL3, top_h);
        mid_text(c, k[i].name, F20, k[i].color, 0);
        s_tank[i].pct = mid_text(c, "--", F32, C_NA, 30);
        lv_obj_t *glass = card(c, C_WELL);
        lv_obj_set_style_radius(glass, 14, 0);
        lv_obj_set_style_pad_all(glass, 3, 0);
        lv_obj_set_style_border_color(glass, lv_color_hex(0x3b4675), 0);
        lv_obj_set_style_border_width(glass, 3, 0);
        lv_obj_set_size(glass, LV_PCT(100), top_h - 24 - 76);
        lv_obj_align(glass, LV_ALIGN_BOTTOM_MID, 0, 0);
        s_tank[i].water = card(glass, k[i].color);
        lv_obj_set_style_radius(s_tank[i].water, 9, 0);
        lv_obj_set_size(s_tank[i].water, LV_PCT(100), 0);
        lv_obj_align(s_tank[i].water, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    lv_obj_t *l = mid_text(pane, "DUMP VALVES", F16, C_CAP, PAD + top_h + GAP);
    lv_obj_set_style_text_letter_space(l, 1, 0);
    for (int32_t v = 0; v < 2; v++) {
        lv_obj_t *c = card_at(pane, C_CARD, PAD + v * (COL2 + GAP), PAD + BODY_H - valve_h,
                              COL2, valve_h);
        text(c, v == 0 ? "GREY" : "BLACK", F20, C_WHITE);
        ui_valve_card(c, (uint8_t)v, valve_cb, 84);
    }
}

static void tanks_update(const ui_tabs_data_t *d)
{
    char buf[24];
    for (uint8_t i = 0; s_tank[0].pct != NULL && i < 3u; i++) {
        const bool ok = d->tank_valid[i];
        const uint8_t pct = !ok ? 0 : (d->tank_pct[i] > 100u ? 100u : d->tank_pct[i]);
        snprintf(buf, sizeof(buf), "%u%%", (unsigned)d->tank_pct[i]);
        put(s_tank[i].pct, ok ? buf : "--");
        uint32_t c = C_WHITE;
        if (!ok) {
            c = C_NA;
        } else if (i > 0 && pct >= TANK_WARN_PCT) {
            c = pct >= TANK_FULL_PCT ? C_ERR : C_WARN_TXT;
        }
        ink(s_tank[i].pct, c);
        fill(s_tank[i].water, tank_color(i, pct));
        if (lv_obj_get_style_height(s_tank[i].water, 0) != LV_PCT(pct)) {
            lv_obj_set_height(s_tank[i].water, LV_PCT(pct));
        }
    }
    const bool black = d->tank_valid[2] &&
                       (!d->tank_valid[1] || d->tank_pct[2] > d->tank_pct[1]);
    const uint8_t w = black ? 2 : 1;
    if (d->valve_open[0] || d->valve_open[1]) {
        const char *one = d->valve_open[0] ? "Grey OPEN" : "Black OPEN";
        tab_value(UI_TAB_TANKS, d->valve_open[0] && d->valve_open[1] ? "Both OPEN" : one, C_ERR);
    } else if (!d->tank_valid[w]) {
        tab_value(UI_TAB_TANKS, "--", C_WHITE);
    } else {
        const uint8_t p = d->tank_pct[w];
        snprintf(buf, sizeof(buf), "%s %u%%", black ? "Black" : "Grey", (unsigned)p);
        tab_value(UI_TAB_TANKS, buf,
                  p >= TANK_FULL_PCT ? C_ERR : (p >= TANK_WARN_PCT ? C_WARN_TXT : C_WHITE));
    }
}

/* ------------------------------------------------------------ climate --- */

#if PANEL_HAS_THERMOSTAT

static const struct { uint8_t mode; const char *name; uint32_t bg, fg; } k_modes[] = {
    { EASYTOUCH_MODE_COOL,     "COOL", C_FRESH,  C_INK },
    { EASYTOUCH_MODE_HEAT,     "HEAT", C_HEAT,   C_INK },
    { EASYTOUCH_MODE_AQUA_HOT, "AQUA", C_WARN,   C_INK },
    { EASYTOUCH_MODE_FAN,      "FAN",  C_NA,     C_WHITE },
    { EASYTOUCH_MODE_OFF,      "OFF",  0x334155, C_WHITE },
};
#define N_MODES 5u
static const uint8_t k_all[] = { 0, 2, 4 };   /* k_modes[]: COOL, AQUA, OFF */
#define N_ALL 3u
#define ZONE_HOME (CLIMATE_ZONES - 1u)        /* Rear: the bedroom */
#define ROW_H  84
#define OPEN_H 362
#define BTN_H  76

typedef struct {
    lv_obj_t *card, *temp, *state;
} zone_row_t;

static climate_t          s_climate;
static const char        *s_name[CLIMATE_ZONES];
static char               s_home_name[12];
static zone_row_t         s_row[CLIMATE_ZONES];
static uint8_t            s_open = ZONE_HOME;
static lv_obj_t          *s_all[N_ALL];
static struct {
    lv_obj_t *card, *name, *chip, *temp, *note;
    lv_obj_t *set_row, *set_cap, *set_val;
    lv_obj_t *mode[N_MODES];
} s_zone;

static const char *temp_text(char *buf, size_t n, const climate_zone_t *z)
{
    /* 0 is what the thermostat sends when it has no reading. */
    if (z->valid && z->last.inside_f != 0) {
        snprintf(buf, n, "%d°", (int)z->last.inside_f);
    } else {
        snprintf(buf, n, "--");
    }
    return buf;
}

static uint32_t mode_color(const climate_zone_t *z)
{
    for (uint8_t m = 0; z->valid && m < N_MODES; m++) {
        if (k_modes[m].mode == climate_mode(z)) {
            return k_modes[m].bg;
        }
    }
    return C_NA;
}

static void row_paint(const climate_zone_t *z, zone_row_t *u)
{
    char buf[24];
    const uint8_t mode = climate_mode(z);
    uint8_t sp = 0;
    border(u->card, mode_color(z), 8);
    put(u->temp, temp_text(buf, sizeof(buf), z));
    ink(u->temp, z->valid ? C_WHITE : C_DIM);
    if (!z->valid) {
        put(u->state, "NO DATA");
        ink(u->state, C_CAP);
        return;
    }
    const char *name = "AUTO";
    for (uint8_t m = 0; m < N_MODES; m++) {
        if (k_modes[m].mode == mode) {
            name = k_modes[m].name;
        }
    }
    const bool has_sp = climate_setpoint(z, &sp);
    if (has_sp) {
        snprintf(buf, sizeof(buf), "%s %u°", name, (unsigned)sp);
    } else {
        snprintf(buf, sizeof(buf), "%s", name);
    }
    put(u->state, buf);
    ink(u->state, climate_pending(z) ? C_PEND : (has_sp ? mode_color(z) : C_CAP));
}

static void zone_paint(const climate_zone_t *z)
{
    char buf[24];
    const uint8_t mode = climate_mode(z);
    const bool pend = z->valid && climate_pending(z);
    uint8_t sp = 0;
    const bool has_sp = z->valid && climate_setpoint(z, &sp);

    border(s_zone.card, mode_color(z), 8);
    put(s_zone.name, s_name[s_open]);
    for (uint8_t m = 0; m < N_MODES; m++) {
        const bool on = z->valid && k_modes[m].mode == mode;
        lv_obj_t *b = s_zone.mode[m];
        fill(b, on ? k_modes[m].bg : (z->valid ? C_BTN : C_CARD2));
        ink(lv_obj_get_child(b, 0), on ? k_modes[m].fg : (z->valid ? TXT : C_NA));
        /* FAN and OFF are close to the resting grey: outline the live one. */
        border(b, C_CAP, on && m >= 3u ? 2 : 0);
    }
    put(s_zone.temp, temp_text(buf, sizeof(buf), z));
    ink(s_zone.temp, z->valid ? C_WHITE : C_NA);
    show(s_zone.set_row, has_sp);
    show(s_zone.note, !has_sp);

    if (!z->valid) {
        chip_set(s_zone.chip, "NO DATA", CHIP_GREY);
        put(s_zone.note, "Thermostat not heard");
        ink(s_zone.note, C_CAP);
        return;
    }
    ui_zone_state(s_zone.chip, &z->last);
    if (has_sp) {
        put(s_zone.set_cap, pend ? "SENDING" : "SET TO");
        ink(s_zone.set_cap, pend ? C_PEND : C_CAP);
        snprintf(buf, sizeof(buf), "%u°", (unsigned)sp);
        put(s_zone.set_val, buf);
        ink(s_zone.set_val, pend ? C_PEND : C_WHITE);
    } else {
        put(s_zone.note, pend ? "SENDING"
                              : (mode == EASYTOUCH_MODE_AUTO
                                     ? "AUTO was set at\nthe thermostat.\nPick a mode to\nchange it."
                                     : "No set temperature"));
        ink(s_zone.note, pend ? C_PEND : C_CAP);
    }
}

static void climate_paint(void)
{
    char buf[24], t[8];
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        if (i != s_open) {
            row_paint(&s_climate.zone[i], &s_row[i]);
        }
    }
    zone_paint(&s_climate.zone[s_open]);

    const bool any = climate_any_valid(&s_climate);
    for (uint8_t a = 0; a < N_ALL; a++) {
        const uint8_t m = k_all[a];
        const bool on = climate_all_in(&s_climate, k_modes[m].mode);
        fill(s_all[a], on ? k_modes[m].bg : (any ? C_BTN : C_CARD2));
        ink(lv_obj_get_child(s_all[a], 0), on ? k_modes[m].fg : (any ? TXT : C_NA));
    }
    const climate_zone_t *h = &s_climate.zone[ZONE_HOME];
    snprintf(buf, sizeof(buf), "%s %s", s_home_name, temp_text(t, sizeof(t), h));
    tab_value(UI_TAB_CLIMATE, h->valid ? buf : "--", C_WHITE);
}

/* The open zone keeps its place in the list. */
static void open_zone(uint8_t zone)
{
    int32_t y = PAD;
    s_open = zone;
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        show(s_row[i].card, i != zone);
        lv_obj_set_y(i == zone ? s_zone.card : s_row[i].card, y);
        y += (i == zone ? OPEN_H : ROW_H) + GAP;
    }
    climate_paint();
}

void ui_tabs_climate_home(void)
{
    if (s_zone.card != NULL && s_open != ZONE_HOME) {
        open_zone(ZONE_HOME);
    }
}

static void row_cb(lv_event_t *e)
{
    open_zone((uint8_t)(uintptr_t)lv_event_get_user_data(e));
}

static void mode_cb(lv_event_t *e)
{
    climate_pick_mode(&s_climate, s_open, k_modes[(uintptr_t)lv_event_get_user_data(e)].mode,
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
    climate_bump(&s_climate, s_open, lv_event_get_user_data(e) != NULL ? 1 : -1, lv_tick_get());
    climate_paint();
}

static void climate_tick_cb(lv_timer_t *t)
{
    (void)t;
    climate_tick(&s_climate, lv_tick_get());
}

static lv_obj_t *zone_card(lv_obj_t *pane, int32_t h)
{
    lv_obj_t *c = card_at(pane, C_CARD, PAD, 0, BODY_W, h);
    lv_obj_set_style_border_side(c, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(c, 8, 0);
    lv_obj_set_style_pad_left(c, 14, 0);
    return c;
}

void ui_tabs_climate_build(lv_obj_t *pane, const char *const names[CLIMATE_ZONES],
                           climate_send_fn send)
{
    s_climate.send = send;
    for (uint8_t i = 0; i < CLIMATE_ZONES; i++) {
        s_name[i] = names[i] != NULL ? names[i] : "ZONE";
        zone_row_t *u = &s_row[i];
        u->card = zone_card(pane, ROW_H);
        lv_obj_set_style_bg_opa(u->card, LV_OPA_60, LV_STATE_PRESSED);
        lv_obj_add_flag(u->card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(u->card, row_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        text_at(u->card, s_name[i], F20, C_WHITE, LV_ALIGN_LEFT_MID, 0, 0);
        u->temp = text_at(u->card, "--", F32, C_DIM, LV_ALIGN_RIGHT_MID, -138, 0);
        u->state = text_at(u->card, "", F20, C_CAP, LV_ALIGN_RIGHT_MID, -4, 0);
    }
    /* "REAR" reads as "Rear" on the tab. */
    for (size_t i = 0; i + 1u < sizeof(s_home_name) && s_name[ZONE_HOME][i] != '\0'; i++) {
        const int ch = (unsigned char)s_name[ZONE_HOME][i];
        s_home_name[i] = (char)(i == 0 ? toupper(ch) : tolower(ch));
    }

    lv_obj_t *c = s_zone.card = zone_card(pane, OPEN_H);
    const int32_t in = BODY_W - 8 - 14 - 12, bot = OPEN_H - 24;
    s_zone.name = text(c, "", F24, C_WHITE);
    s_zone.chip = chip(c);
    lv_obj_align(s_zone.chip, LV_ALIGN_TOP_RIGHT, 0, 0);
    s_zone.temp = text_at(c, "--", &font_digits_64, C_NA, LV_ALIGN_TOP_LEFT, 0, 62);
    s_zone.note = text_at(c, "", F16, C_CAP, LV_ALIGN_TOP_RIGHT, 0, 52);
    lv_obj_set_size(s_zone.note, 220, 84);
    lv_obj_set_style_text_align(s_zone.note, LV_TEXT_ALIGN_RIGHT, 0);

    lv_obj_t *r = s_zone.set_row = card_at(c, C_CARD, in - 268, 52, 268, 84);
    lv_obj_set_style_pad_all(r, 0, 0);
    s_zone.set_cap = mid_text(r, "SET TO", F16, C_CAP, 8);
    s_zone.set_val = mid_text(r, "--", F32, C_WHITE, 34);
    button(r, LV_SYMBOL_MINUS, F32, 0, 0, 84, 84, 0x33407a, bump_cb, 0);
    button(r, LV_SYMBOL_PLUS, F32, 184, 0, 84, 84, 0x33407a, bump_cb, 1);

    /* COOL HEAT AQUA over FAN OFF. */
    const int32_t w3 = (in - 16) / 3, w2 = (in - 8) / 2;
    for (uint8_t m = 0; m < N_MODES; m++) {
        const bool top = m < 3u;
        s_zone.mode[m] = button(c, k_modes[m].name, F20,
                                top ? m * (w3 + 8) : (m - 3) * (w2 + 8),
                                top ? bot - 2 * BTN_H - 8 : bot - BTN_H, top ? w3 : w2, BTN_H,
                                C_BTN, mode_cb, m);
        lv_obj_set_style_radius(s_zone.mode[m], 14, 0);
    }
    for (uint8_t a = 0; a < N_ALL; a++) {
        char buf[16];
        snprintf(buf, sizeof(buf), "ALL %s", k_modes[k_all[a]].name);
        s_all[a] = button(pane, buf, F20, PAD + a * (COL3 + GAP), PAD + BODY_H - BTN_H, COL3,
                          BTN_H, C_BTN, all_cb, k_all[a]);
        lv_obj_set_style_radius(s_all[a], 14, 0);
    }
    open_zone(ZONE_HOME);
    lv_timer_create(climate_tick_cb, 200, NULL);
}

void ui_tabs_climate_update(const easytouch_status_t *st, bool valid)
{
    if (s_zone.card != NULL) {
        climate_status(&s_climate, st, valid, lv_tick_get());
        climate_paint();
    }
}

#endif /* PANEL_HAS_THERMOSTAT */

/* -------------------------------------------------------------- power --- */

#define SHORE_H 200
#define SOLAR_H 72

static struct {
    lv_obj_t *state, *packs, *arc, *soc, *time_cap, *time, *use, *volts, *amps;
    struct { lv_obj_t *card, *soc, *fill, *track, *off; } pack[UI_POWER_PACKS];
    lv_obj_t *shore, *quiet;
    struct { lv_obj_t *card, *name, *volts, *watts, *amps, *fill; } line[2];
    lv_obj_t *sun, *sun_words;
} s_pw;

void ui_tabs_power_build(lv_obj_t *pane)
{
    const int32_t in = BODY_W - 24, bat_h = BODY_H - SHORE_H - SOLAR_H - 2 * GAP;
    char buf[16];

    lv_obj_t *b = card_at(pane, C_CARD, PAD, PAD, BODY_W, bat_h);
    text(b, "BATTERY", F20, C_POWER);
    s_pw.state = chip(b);
    lv_obj_align(s_pw.state, LV_ALIGN_TOP_RIGHT, 0, 0);
    s_pw.packs = chip(b);
    s_pw.arc = lv_arc_create(b);
    lv_obj_set_size(s_pw.arc, 168, 168);
    lv_obj_set_pos(s_pw.arc, 0, 58);
    lv_arc_set_rotation(s_pw.arc, 270);
    lv_arc_set_bg_angles(s_pw.arc, 0, 360);
    lv_arc_set_range(s_pw.arc, 0, 100);
    lv_obj_remove_style(s_pw.arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_pw.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_pw.arc, 14, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_pw.arc, 14, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_pw.arc, lv_color_hex(C_TRACK), LV_PART_MAIN);
    s_pw.soc = text(s_pw.arc, "--", F48, C_WHITE);
    lv_obj_center(s_pw.soc);
    s_pw.time_cap = text_at(b, "", F16, C_CAP, LV_ALIGN_TOP_LEFT, 194, 70);
    s_pw.time = text_at(b, "--", F32, C_WHITE, LV_ALIGN_TOP_LEFT, 194, 90);
    s_pw.use = text_at(b, "--", F28, C_WHITE, LV_ALIGN_TOP_LEFT, 194, 142);
    s_pw.volts = text_at(b, "", F20, TXT, LV_ALIGN_TOP_LEFT, 194, 184);
    s_pw.amps = text_at(b, "", F20, TXT, LV_ALIGN_TOP_LEFT, 294, 184);
    const int32_t w3 = (in - 16) / 3;
    for (int32_t i = 0; i < UI_POWER_PACKS; i++) {
        lv_obj_t *p = s_pw.pack[i].card =
            card_at(b, C_CARD2, i * (w3 + 8), bat_h - 24 - 58, w3, 58);
        lv_obj_set_style_radius(p, 12, 0);
        lv_obj_set_style_pad_hor(p, 10, 0);
        lv_obj_set_style_pad_ver(p, 8, 0);
        snprintf(buf, sizeof(buf), "PACK %d", (int)i + 1);
        text(p, buf, F16, C_WHITE);
        s_pw.pack[i].soc = text_at(p, "--", F16, C_NA, LV_ALIGN_TOP_RIGHT, 0, 0);
        s_pw.pack[i].fill = bar(p, 27, 12, 0);
        s_pw.pack[i].track = lv_obj_get_parent(s_pw.pack[i].fill);
        s_pw.pack[i].off = text_at(p, "OFFLINE", F16, C_WARN_TXT, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }

    lv_obj_t *s = card_at(pane, C_CARD, PAD, PAD + bat_h + GAP, BODY_W, SHORE_H);
    text(s, "SHORE", F20, C_WHITE);
    s_pw.shore = chip(s);
    lv_obj_align(s_pw.shore, LV_ALIGN_TOP_RIGHT, 0, 0);
    for (int32_t i = 0; i < 2; i++) {
        lv_obj_t *l = s_pw.line[i].card = card_at(s, C_CARD2, 0, 36 + i * 72, in, 66);
        lv_obj_set_style_radius(l, 12, 0);
        lv_obj_set_style_pad_hor(l, 10, 0);
        lv_obj_set_style_pad_ver(l, 6, 0);
        s_pw.line[i].name = text_at(l, "", F20, C_WHITE, LV_ALIGN_TOP_LEFT, 0, 6);
        s_pw.line[i].volts = text_at(l, "", F20, C_WHITE, LV_ALIGN_TOP_RIGHT, -232, 6);
        s_pw.line[i].watts = text_at(l, "", F20, C_WHITE, LV_ALIGN_TOP_RIGHT, -112, 6);
        s_pw.line[i].amps = text_at(l, "", F28, C_WHITE, LV_ALIGN_TOP_RIGHT, 0, 0);
        s_pw.line[i].fill = bar(l, 39, 10, (int32_t)(UI_SHORE_WARN * 100.0f + 0.5f));
    }
    s_pw.quiet = text_at(s, "Unplugged, or the monitor is not heard", F20, C_CAP,
                         LV_ALIGN_CENTER, 0, 14);

    lv_obj_t *so = card_at(pane, C_CARD, PAD, PAD + BODY_H - SOLAR_H, BODY_W, SOLAR_H);
    text_at(so, "SOLAR", F20, C_SOLAR, LV_ALIGN_LEFT_MID, 0, 0);
    s_pw.sun_words = text_at(so, "", F16, C_CAP, LV_ALIGN_LEFT_MID, 88, 0);
    s_pw.sun = text_at(so, "--", F32, C_NA, LV_ALIGN_RIGHT_MID, 0, 0);
}

static void bank_update(const ui_power_data_t *d)
{
    char buf[32], w[24];
    const jbd_bms_bank_t *b = d->bank;
    const bool missing = b != NULL && b->pack_count < d->configured;

    show(s_pw.packs, missing);
    if (b == NULL) {
        chip_set(s_pw.state, "NO BATTERY DATA", CHIP_GREY);
        lv_arc_set_value(s_pw.arc, 0);
        put(s_pw.soc, "--");
        put(s_pw.time_cap, "TIME LEFT");
        put(s_pw.time, "--");
        put(s_pw.use, "");
        put(s_pw.volts, "");
        put(s_pw.amps, "");
        tab_value(UI_TAB_POWER, "--", C_WHITE);
    } else {
        ui_bank_state(s_pw.state, b);
        lv_arc_set_value(s_pw.arc, b->soc_percent);
        lv_obj_set_style_arc_color(s_pw.arc, lv_color_hex(ui_soc_color(b->soc_percent)),
                                   LV_PART_INDICATOR);
        snprintf(buf, sizeof(buf), "%u%%", (unsigned)b->soc_percent);
        put(s_pw.soc, buf);
        ui_bank_time(s_pw.time_cap, s_pw.time, b);
        const bool in = b->current_a > UI_BANK_IDLE_A, out = b->current_a < -UI_BANK_IDLE_A;
        snprintf(buf, sizeof(buf), "%s%s", watts(w, sizeof(w), b->power_w),
                 in ? " in" : (out ? " out" : ""));
        put(s_pw.use, buf);
        ink(s_pw.use, in ? 0x86efac : (out ? C_WARN_TXT : C_WHITE));
        snprintf(buf, sizeof(buf), "%.1f V", (double)b->voltage_v);
        put(s_pw.volts, buf);
        snprintf(buf, sizeof(buf), "%+.0f A", (double)b->current_a);
        put(s_pw.amps, fabsf(b->current_a) < 0.5f ? "0 A" : buf);

        const bool low = b->soc_percent < 20;
        snprintf(buf, sizeof(buf), "%u%%%s", (unsigned)b->soc_percent, low ? " LOW" : "");
        tab_value(UI_TAB_POWER, buf, low ? C_ERR : C_WHITE);
        if (missing) {
            snprintf(buf, sizeof(buf), "%u OF %u PACKS", (unsigned)b->pack_count,
                     (unsigned)d->configured);
            chip_set(s_pw.packs, buf, CHIP_WARN);
            lv_obj_align_to(s_pw.packs, s_pw.state, LV_ALIGN_OUT_LEFT_MID, -8, 0);
        }
    }
    for (int i = 0; i < UI_POWER_PACKS; i++) {
        /* Silent while others answer = really missing; see ui_sections.c. */
        const jbd_bms_status_t *p = d->pack[i];
        const bool gone = p == NULL && b != NULL;
        border(s_pw.pack[i].card, C_WARN, gone ? 2 : 0);
        show(s_pw.pack[i].off, gone);
        show(s_pw.pack[i].track, p != NULL);
        ink(s_pw.pack[i].soc, p != NULL ? C_WHITE : C_NA);
        if (p != NULL) {
            snprintf(buf, sizeof(buf), "%u%%", (unsigned)p->soc_percent);
            bar_set(s_pw.pack[i].fill, p->soc_percent, ui_soc_color(p->soc_percent));
        }
        put(s_pw.pack[i].soc, p != NULL ? buf : "--");
    }
}

static void shore_update(const ui_shore_power_t *s)
{
    char buf[32];
    /* The monitor reports one line on 30 A service, two on 50 A. */
    const bool one = s != NULL && s->line_count < 2;
    const float max = one ? 30.0f : 50.0f;

    ui_shore_state(s_pw.shore, s);
    show(s_pw.quiet, s == NULL);
    show(s_pw.line[0].card, s != NULL);
    show(s_pw.line[1].card, s != NULL && !one);
    for (int i = 0; s != NULL && i < (one ? 1 : 2); i++) {
        const float a = s->amps[i];
        snprintf(buf, sizeof(buf), "LINE %d", i + 1);
        put(s_pw.line[i].name, one ? "30 A" : buf);
        snprintf(buf, sizeof(buf), "%.0f V", (double)s->volts[i]);
        put(s_pw.line[i].volts, buf);
        ink(s_pw.line[i].volts, s->volts[i] < UI_SHORE_LOW_VOLTS ? C_WARN_TXT : C_WHITE);
        put(s_pw.line[i].watts, watts(buf, sizeof(buf), s->watts[i]));
        snprintf(buf, sizeof(buf), "%.0f A", (double)a);
        put(s_pw.line[i].amps, buf);
        bar_set(s_pw.line[i].fill, a / max * 100.0f,
                a > UI_SHORE_HIGH * max ? C_ERR : (a > UI_SHORE_WARN * max ? C_WARN : C_POWER));
    }
}

void ui_tabs_update(const ui_tabs_data_t *d)
{
    char buf[24];
    tanks_update(d);
    if (s_pw.arc == NULL) {
        return;
    }
    bank_update(&d->power);
    shore_update(d->power.shore);
    const ui_solar_status_t *s = d->power.solar;
    put(s_pw.sun, s != NULL ? watts(buf, sizeof(buf), s->pv_watts) : "--");
    ink(s_pw.sun, s == NULL ? C_NA : (s->pv_watts >= 0.5f ? C_SOLAR : C_CAP));
    put(s_pw.sun_words, s != NULL ? ui_solar_words(s) : "No data");
}

#endif /* PANEL_HAS_TAB_BAR */
