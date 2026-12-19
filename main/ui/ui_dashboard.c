/*
 * ui_dashboard — main_cabinet's home dashboard and tanks screen (#119),
 * laid out from the owner-approved mockup
 * (docs/mockups/main_cabinet_redesign.html).
 *
 * Layout only. ui.c gathers the readings from its own caches -- with the
 * same staleness rules every other readout uses -- and calls
 * ui_dashboard_update() once a second. Values are formatted with snprintf,
 * never lv_label_set_text_fmt: LVGL's formatter has no %f.
 */
#include "ui_dashboard.h"

#include "panel_config.h"

#if PANEL_HAS_HOME_DASHBOARD

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui_theme.h"

/* Section colours, shared by the dashboard cards and the tiles. */
#define C_LIGHTS   0xf59e0b
#define C_OUTSIDE  0x6366f1
#define C_CLIMATE  0xa855f7
#define C_POWER    0x22c55e
#define C_SOLAR    0xfacc15
#define C_TANKS    0x06b6d4
#define C_FRESH    0x38bdf8
#define C_GREY     0x94a3b8
#define C_BLACK    0xa0673f
#define C_WARN     0xf97316
#define C_ERR      0xef4444
#define C_CARD     0x18213d
#define C_CARD2    0x1f2a4d
#define C_DIM      0x8b95b8
#define C_TRACK    0x25304f

#define TANK_WARN_PCT 80
#define TANK_FULL_PCT 89

typedef struct {
    lv_obj_t *fill, *pct;
} mini_tank_t;

typedef struct {
    lv_obj_t *inside, *mode, *set;
} zone_row_t;

static mini_tank_t s_tank[3];
static lv_obj_t   *s_arc, *s_soc, *s_packs;
static lv_obj_t   *s_bank_val, *s_bank_sub, *s_shore_val, *s_solar_val;
static zone_row_t  s_zone[3];
static lv_obj_t   *s_zone_name[3];

/* ------------------------------------------------------------ helpers --- */

static lv_obj_t *card(lv_obj_t *parent, uint32_t color)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_style_bg_color(c, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 16, 0);
    lv_obj_set_style_pad_all(c, 12, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    return c;
}

static lv_obj_t *text(lv_obj_t *parent, const char *t, const lv_font_t *f, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static uint32_t tank_color(uint8_t which, uint8_t pct)
{
    if (which == 0) {
        return C_FRESH;
    }
    if (pct >= TANK_FULL_PCT) {
        return C_ERR;
    }
    if (pct >= TANK_WARN_PCT) {
        return C_WARN;
    }
    return which == 1 ? C_GREY : C_BLACK;
}

static uint32_t tile_color(const char *label, uint32_t *fg)
{
    static const struct { const char *l; uint32_t bg; uint32_t fg; } k[] = {
        { "LIGHTS",  C_LIGHTS,  0x0b0b14 },
        { "OUTSIDE", C_OUTSIDE, 0xffffff },
        { "CLIMATE", C_CLIMATE, 0xffffff },
        { "POWER",   C_POWER,   0x0b0b14 },
        { "SOLAR",   C_SOLAR,   0x0b0b14 },
        { "TANKS",   C_TANKS,   0x0b0b14 },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        if (strcmp(label, k[i].l) == 0) {
            *fg = k[i].fg;
            return k[i].bg;
        }
    }
    *fg = 0xffffff;
    return C_CARD2;
}

static const char *mode_name(uint8_t mode, uint32_t *color)
{
    switch (mode) {
    case 0:  *color = C_DIM;     return "OFF";
    case 1:  *color = 0xe2e8f0;  return "FAN";
    case 2:  *color = C_FRESH;   return "COOL";
    case 4:  *color = C_WARN;    return "AQUA";
    case 7:  *color = 0xfb7185;  return "HEAT";
    case 11: *color = C_POWER;   return "AUTO";
    default: *color = C_DIM;     return "--";
    }
}

static uint8_t mode_setpoint(const easytouch_zone_t *z)
{
    switch (z->mode) {
    case 2:  return z->cool_sp;
    case 4:
    case 7:  return z->heat_sp;
    default: return 0;
    }
}

/* --------------------------------------------------------- dashboard ---- */

void ui_dashboard_build(lv_obj_t *pane, const panel_btn_def_t *defs, uint32_t count,
                        lv_obj_t **out, ui_dimmer_send_cb_t send_cb)
{
    lv_obj_update_layout(pane);
    const int32_t W = lv_obj_get_width(pane);
    const int32_t H = lv_obj_get_height(pane);
    const int32_t pad = 12, tile_h = 96;
    const int32_t top_h = H - tile_h - 3 * pad;
    const int32_t tank_w = 290, clim_w = 290;
    const int32_t pow_w = W - tank_w - clim_w - 4 * pad;

    lv_obj_remove_flag(pane, LV_OBJ_FLAG_SCROLLABLE);

    /* --- tanks card --- */
    lv_obj_t *tc = card(pane, C_CARD);
    lv_obj_set_pos(tc, pad, pad);
    lv_obj_set_size(tc, tank_w, top_h);
    text(tc, "TANKS", &lv_font_montserrat_20, C_TANKS);
    static const char *const names[3] = { "FRESH", "GREY", "BLACK" };
    const int32_t col_w = 68, glass_h = top_h - 24 - 40 - 30;
    for (int i = 0; i < 3; i++) {
        const int32_t x = 10 + i * (col_w + 22);
        lv_obj_t *glass = lv_obj_create(tc);
        lv_obj_remove_style_all(glass);
        lv_obj_set_pos(glass, x, 34);
        lv_obj_set_size(glass, col_w, glass_h);
        lv_obj_set_style_bg_color(glass, lv_color_hex(0x0e1530), 0);
        lv_obj_set_style_bg_opa(glass, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(glass, lv_color_hex(0x3b4675), 0);
        lv_obj_set_style_border_width(glass, 2, 0);
        lv_obj_set_style_radius(glass, 14, 0);
        lv_obj_set_style_clip_corner(glass, true, 0);
        lv_obj_remove_flag(glass, LV_OBJ_FLAG_SCROLLABLE);

        s_tank[i].fill = lv_obj_create(glass);
        lv_obj_remove_style_all(s_tank[i].fill);
        lv_obj_set_width(s_tank[i].fill, LV_PCT(100));
        lv_obj_set_height(s_tank[i].fill, 0);
        lv_obj_align(s_tank[i].fill, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_set_style_bg_opa(s_tank[i].fill, LV_OPA_COVER, 0);

        s_tank[i].pct = text(glass, "--", &lv_font_montserrat_20, 0xffffff);
        lv_obj_align(s_tank[i].pct, LV_ALIGN_TOP_MID, 0, 8);

        lv_obj_t *n = text(tc, names[i], &lv_font_montserrat_16, tank_color((uint8_t)i, 0));
        lv_obj_set_width(n, col_w + 20);
        lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(n, x - 10, 34 + glass_h + 8);
    }

    /* --- power card: SOC ring + bank / shore / solar --- */
    lv_obj_t *pc = card(pane, C_CARD);
    lv_obj_set_pos(pc, tank_w + 2 * pad, pad);
    lv_obj_set_size(pc, pow_w, top_h);

    s_arc = lv_arc_create(pc);
    lv_obj_set_size(s_arc, 180, 180);
    lv_obj_align(s_arc, LV_ALIGN_LEFT_MID, 0, 0);
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_range(s_arc, 0, 100);
    lv_arc_set_value(s_arc, 0);
    lv_obj_remove_style(s_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_arc, 14, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 14, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(C_POWER), LV_PART_INDICATOR);
    s_soc = text(s_arc, "--", &lv_font_montserrat_32, 0xffffff);
    lv_obj_align(s_soc, LV_ALIGN_CENTER, 0, -8);
    s_packs = text(s_arc, "BATTERY", &lv_font_montserrat_14, C_DIM);
    lv_obj_align(s_packs, LV_ALIGN_CENTER, 0, 22);

    const int32_t col_x = 196, sub_w = pow_w - 24 - col_x, sub_h = (top_h - 24 - 2 * 10) / 3;
    static const char *const titles[3] = { "BANK", "SHORE", "SOLAR" };
    lv_obj_t **vals[3] = { &s_bank_val, &s_shore_val, &s_solar_val };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *s = card(pc, C_CARD2);
        lv_obj_set_style_radius(s, 12, 0);
        lv_obj_set_style_pad_all(s, 8, 0);
        lv_obj_set_pos(s, col_x, i * (sub_h + 10));
        lv_obj_set_size(s, sub_w, sub_h);
        text(s, titles[i], &lv_font_montserrat_14, C_DIM);
        *vals[i] = text(s, "--", &lv_font_montserrat_20, i == 2 ? C_SOLAR : 0xffffff);
        lv_obj_align(*vals[i], LV_ALIGN_LEFT_MID, 0, 4);
        if (i == 0) {
            s_bank_sub = text(s, "", &lv_font_montserrat_14, C_POWER);
            lv_obj_align(s_bank_sub, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        }
    }

    /* --- climate card --- */
    lv_obj_t *cc = card(pane, C_CARD);
    lv_obj_set_pos(cc, W - clim_w - pad, pad);
    lv_obj_set_size(cc, clim_w, top_h);
    text(cc, "CLIMATE", &lv_font_montserrat_20, C_CLIMATE);
    const int32_t zh = (top_h - 24 - 34 - 2 * 8) / 3;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *z = card(cc, C_CARD2);
        lv_obj_set_style_radius(z, 12, 0);
        lv_obj_set_style_pad_hor(z, 12, 0);
        lv_obj_set_style_pad_ver(z, 6, 0);
        lv_obj_set_pos(z, 0, 34 + i * (zh + 8));
        lv_obj_set_size(z, clim_w - 24, zh);
        s_zone_name[i] = text(z, "ZONE", &lv_font_montserrat_14, C_DIM);
        s_zone[i].inside = text(z, "--", &lv_font_montserrat_32, 0xffffff);
        lv_obj_align(s_zone[i].inside, LV_ALIGN_BOTTOM_LEFT, 0, 0);
        s_zone[i].mode = text(z, "", &lv_font_montserrat_20, C_DIM);
        lv_obj_align(s_zone[i].mode, LV_ALIGN_TOP_RIGHT, 0, 4);
        s_zone[i].set = text(z, "", &lv_font_montserrat_14, C_DIM);
        lv_obj_align(s_zone[i].set, LV_ALIGN_BOTTOM_RIGHT, 0, -4);
    }

    /* --- tile row --- */
    lv_obj_t *row = lv_obj_create(pane);
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, pad, H - tile_h - pad);
    lv_obj_set_size(row, W - 2 * pad, tile_h);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 10, 0);
    for (uint32_t i = 0; i < count; i++) {
        lv_obj_t *b = ui_dimmer_button_create(row, &defs[i], send_cb, NULL);
        lv_obj_set_height(b, LV_PCT(100));
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, 16, 0);
        if (defs[i].type == PANEL_BTN_SCREEN_SWITCH) {
            uint32_t fg;
            const uint32_t bg = tile_color(defs[i].label, &fg);
            ui_dimmer_button_set_tile_colors(b, lv_color_hex(bg), lv_color_hex(fg));
        }
        out[i] = b;
    }
}

void ui_dashboard_update(const ui_dash_data_t *d)
{
    char buf[48];

    if (s_arc == NULL) {
        return;
    }

    for (int i = 0; i < 3; i++) {
        const uint8_t p = d->tank_valid[i] ? d->tank_pct[i] : 0;
        lv_obj_set_height(s_tank[i].fill, LV_PCT(p));
        lv_obj_set_style_bg_color(s_tank[i].fill, lv_color_hex(tank_color((uint8_t)i, p)), 0);
        if (d->tank_valid[i]) {
            snprintf(buf, sizeof(buf), "%u%%", (unsigned)p);
        } else {
            snprintf(buf, sizeof(buf), "--");
        }
        lv_label_set_text(s_tank[i].pct, buf);
    }

    if (d->bank_valid) {
        const uint32_t c = d->soc >= 50 ? C_POWER : (d->soc >= 20 ? 0xf59e0b : C_ERR);
        lv_arc_set_value(s_arc, d->soc);
        lv_obj_set_style_arc_color(s_arc, lv_color_hex(c), LV_PART_INDICATOR);
        snprintf(buf, sizeof(buf), "%u%%", (unsigned)d->soc);
        lv_label_set_text(s_soc, buf);
        snprintf(buf, sizeof(buf), "BATTERY %u of %u", (unsigned)d->packs,
                 (unsigned)d->packs_configured);
        lv_label_set_text(s_packs, buf);
        snprintf(buf, sizeof(buf), "%.1f V  %+.0f A", (double)d->volts, (double)d->amps);
        lv_label_set_text(s_bank_val, buf);
        if (isinf(d->hours) || d->hours <= 0.0f) {
            snprintf(buf, sizeof(buf), "Idle");
        } else {
            const unsigned mins = (unsigned)(d->hours * 60.0f + 0.5f);
            snprintf(buf, sizeof(buf), "%s %uh %02um",
                     d->amps > 0.0f ? "Full in" : "Left", mins / 60, mins % 60);
        }
        lv_label_set_text(s_bank_sub, buf);
    } else {
        lv_arc_set_value(s_arc, 0);
        lv_label_set_text(s_soc, "--");
        lv_label_set_text(s_packs, "BATTERY");
        lv_label_set_text(s_bank_val, "--");
        lv_label_set_text(s_bank_sub, "");
    }

    if (d->shore_valid && d->shore_lines >= 2) {
        snprintf(buf, sizeof(buf), "%.0f V  %.0f / %.0f A", (double)d->shore_volts,
                 (double)d->shore_amps[0], (double)d->shore_amps[1]);
    } else if (d->shore_valid) {
        snprintf(buf, sizeof(buf), "%.0f V  %.0f A", (double)d->shore_volts,
                 (double)d->shore_amps[0]);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    lv_label_set_text(s_shore_val, buf);

    if (d->solar_valid) {
        snprintf(buf, sizeof(buf), "%.0f W", (double)d->solar_watts);
    } else {
        snprintf(buf, sizeof(buf), "--");
    }
    lv_label_set_text(s_solar_val, buf);

    for (int i = 0; i < 3; i++) {
        lv_label_set_text(s_zone_name[i], d->zone_names != NULL ? d->zone_names[i] : "ZONE");
        const easytouch_zone_t *z = (d->hvac != NULL) ? &d->hvac->zones[i] : NULL;
        if (!d->hvac_valid || z == NULL || !z->present) {
            lv_label_set_text(s_zone[i].inside, "--");
            lv_label_set_text(s_zone[i].mode, "");
            lv_label_set_text(s_zone[i].set, "");
            continue;
        }
        if (z->inside_f != 0) {
            snprintf(buf, sizeof(buf), "%d°", (int)z->inside_f);
        } else {
            snprintf(buf, sizeof(buf), "--");
        }
        lv_label_set_text(s_zone[i].inside, buf);
        uint32_t mc;
        lv_label_set_text(s_zone[i].mode, mode_name(z->mode, &mc));
        lv_obj_set_style_text_color(s_zone[i].mode, lv_color_hex(mc), 0);
        const uint8_t sp = mode_setpoint(z);
        if (sp != 0) {
            snprintf(buf, sizeof(buf), "set %u°", (unsigned)sp);
        } else {
            buf[0] = '\0';
        }
        lv_label_set_text(s_zone[i].set, buf);
    }
}

/* ------------------------------------------------------------- tanks ---- */

static void valve_card(lv_obj_t *col, const char *name)
{
    lv_obj_t *c = card(col, C_CARD2);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_style_radius(c, 14, 0);
    lv_obj_set_style_pad_all(c, 10, 0);
    lv_obj_set_style_opa(c, LV_OPA_60, 0);

    char buf[24];
    snprintf(buf, sizeof(buf), "%s VALVE", name);
    text(c, buf, &lv_font_montserrat_16, 0xffffff);
    lv_obj_t *st = text(c, "--", &lv_font_montserrat_14, C_DIM);
    lv_obj_align(st, LV_ALIGN_TOP_RIGHT, 0, 0);

    static const char *const lbl[2] = { "OPEN", "CLOSE" };
    static const uint32_t bg[2] = { 0x7f1d1d, 0x14532d };
    static const uint32_t fg[2] = { 0xfecaca, 0xbbf7d0 };
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = card(c, bg[i]);
        lv_obj_set_style_radius(b, 22, 0);
        lv_obj_set_size(b, LV_PCT(47), 46);
        lv_obj_align(b, i == 0 ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_BOTTOM_RIGHT, 0, -18);
        lv_obj_t *l = text(b, lbl[i], &lv_font_montserrat_16, fg[i]);
        lv_obj_center(l);
    }
    /* Says why nothing happens. Removed when step E makes these real. */
    lv_obj_t *n = text(c, "NOT CONNECTED YET", &lv_font_montserrat_14, 0xfde68a);
    lv_obj_align(n, LV_ALIGN_BOTTOM_MID, 0, 6);
}

void ui_tanks_build(lv_obj_t *pane, const panel_btn_def_t *defs, uint32_t count,
                    lv_obj_t **out, ui_dimmer_send_cb_t send_cb)
{
    lv_obj_remove_flag(pane, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(pane, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(pane, 14, 0);
    lv_obj_set_style_pad_column(pane, 14, 0);

    for (uint32_t i = 0; i < count; i++) {
        out[i] = NULL;
        if (defs[i].type != PANEL_BTN_TANK_LEVEL) {
            continue;
        }
        const bool grey = strcmp(defs[i].label, "GREY") == 0;
        const bool black = strcmp(defs[i].label, "BLACK") == 0;
        const uint32_t base = grey ? C_GREY : (black ? C_BLACK : C_FRESH);

        lv_obj_t *col = card(pane, C_CARD);
        lv_obj_set_height(col, LV_PCT(100));
        lv_obj_set_flex_grow(col, 1);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 10, 0);

        lv_obj_t *b = ui_dimmer_button_create(col, &defs[i], send_cb, NULL);
        lv_obj_set_size(b, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
        ui_dimmer_button_tank_color(b, lv_color_hex(base), grey || black);
        out[i] = b;

        if (grey || black) {
            valve_card(col, defs[i].label);
        } else {
            lv_obj_t *c = card(col, C_CARD2);
            lv_obj_set_width(c, LV_PCT(100));
            lv_obj_set_flex_grow(c, 1);
            lv_obj_set_style_radius(c, 14, 0);
            text(c, "FRESH WATER", &lv_font_montserrat_14, C_DIM);
            lv_obj_t *l = text(c, "SeeLevel sensor", &lv_font_montserrat_16, 0xffffff);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 6);
        }
    }
}

#endif /* PANEL_HAS_HOME_DASHBOARD */
