/*
 * ui_kit -- the colours and small building blocks shared by the redesigned
 * screens (ui_dashboard.c, ui_sections.c, ui_tabs.c).
 */
#pragma once

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"

/* Section colours. */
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
#define C_WARN_TXT 0xfdba74
#define C_ERR      0xef4444
#define C_HEAT     0xfb7185
#define C_PEND     0xffb020
#define C_CARD     0x18213d
#define C_CARD2    0x1f2a4d
#define C_BTN      0x26305a
#define C_DIM      0x8b95b8
#define C_CAP      0xa8b1d0
#define C_NA       0x64748b
#define C_TRACK    0x25304f
#define C_WELL     0x0e1530
#define C_WHITE    0xffffff
#define C_INK      0x0b0b14

static inline lv_obj_t *card(lv_obj_t *parent, uint32_t color)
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

static inline lv_obj_t *card_at(lv_obj_t *parent, uint32_t color, int32_t x, int32_t y,
                                int32_t w, int32_t h)
{
    lv_obj_t *c = card(parent, color);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    return c;
}

static inline lv_obj_t *text(lv_obj_t *parent, const char *t, const lv_font_t *f, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

/* Repaint only what changed: on the 7B any invalidation redraws the whole
 * frame, so a 1 Hz refresh that rewrites equal text is not free. */
static inline void put(lv_obj_t *label, const char *t)
{
    if (strcmp(lv_label_get_text(label), t) != 0) {
        lv_label_set_text(label, t);
    }
}

static inline void ink(lv_obj_t *label, uint32_t color)
{
    const lv_color_t c = lv_color_hex(color);
    if (!lv_color_eq(lv_obj_get_style_text_color(label, 0), c)) {
        lv_obj_set_style_text_color(label, c, 0);
    }
}

static inline void fill(lv_obj_t *obj, uint32_t color)
{
    const lv_color_t c = lv_color_hex(color);
    if (!lv_color_eq(lv_obj_get_style_bg_color(obj, 0), c)) {
        lv_obj_set_style_bg_color(obj, c, 0);
    }
}

static inline void show(lv_obj_t *obj, bool on)
{
    if (on == lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flag(obj, LV_OBJ_FLAG_HIDDEN, !on);
    }
}

/* A rounded status word; its label is the only child. */
static inline lv_obj_t *chip(lv_obj_t *parent)
{
    lv_obj_t *c = card(parent, C_TRACK);
    lv_obj_set_style_radius(c, 14, 0);
    lv_obj_set_style_pad_hor(c, 12, 0);
    lv_obj_set_style_pad_ver(c, 4, 0);
    lv_obj_set_size(c, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    text(c, "", &lv_font_montserrat_16, C_CAP);
    return c;
}

static inline void chip_set(lv_obj_t *c, const char *t, uint32_t bg, uint32_t fg)
{
    lv_obj_t *l = lv_obj_get_child(c, 0);
    put(l, t);
    ink(l, fg);
    fill(c, bg);
}
#define CHIP_OK   0x14532d, 0x86efac
#define CHIP_WARN C_WARN, C_INK
#define CHIP_ERR  C_ERR, C_INK
#define CHIP_GREY 0x334155, 0xe2e8f0
#define CHIP_IDLE C_TRACK, C_CAP

/* A label centred across its parent at y. */
static inline lv_obj_t *mid_text(lv_obj_t *p, const char *t, const lv_font_t *f, uint32_t c, int32_t y)
{
    lv_obj_t *l = text(p, t, f, c);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_y(l, y);
    return l;
}

static inline lv_obj_t *text_at(lv_obj_t *p, const char *t, const lv_font_t *f, uint32_t c,
                         lv_align_t a, int32_t x, int32_t y)
{
    lv_obj_t *l = text(p, t, f, c);
    lv_obj_align(l, a, x, y);
    return l;
}

static inline void border(lv_obj_t *o, uint32_t color, int32_t w)
{
    if (lv_obj_get_style_border_width(o, 0) != w ||
        !lv_color_eq(lv_obj_get_style_border_color(o, 0), lv_color_hex(color))) {
        lv_obj_set_style_border_color(o, lv_color_hex(color), 0);
        lv_obj_set_style_border_width(o, w, 0);
    }
}

/* A horizontal load bar; mark_pct draws the tick where the warning starts. */
static inline lv_obj_t *bar(lv_obj_t *p, int32_t y, int32_t h, int32_t mark_pct)
{
    lv_obj_t *track = card(p, C_WELL);
    lv_obj_set_style_radius(track, h / 2, 0);
    lv_obj_set_style_pad_all(track, 0, 0);
    lv_obj_set_size(track, LV_PCT(100), h);
    lv_obj_set_y(track, y);
    lv_obj_add_flag(track, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_t *f = card(track, C_POWER);
    lv_obj_set_style_radius(f, h / 2, 0);
    lv_obj_set_size(f, 0, LV_PCT(100));
    if (mark_pct > 0) {
        lv_obj_t *m = card(track, C_CAP);
        lv_obj_set_style_radius(m, 0, 0);
        lv_obj_set_size(m, 3, h + 10);
        lv_obj_set_pos(m, LV_PCT(mark_pct), -5);
    }
    return f;
}

static inline void bar_set(lv_obj_t *f, float pct, uint32_t color)
{
    const int32_t w = pct <= 0.0f ? 0 : (pct >= 100.0f ? 100 : (int32_t)(pct + 0.5f));
    if (lv_obj_get_style_width(f, 0) != LV_PCT(w)) {
        lv_obj_set_width(f, LV_PCT(w));
    }
    fill(f, color);
}

/* "5,360 W" */
static inline const char *watts(char *buf, size_t n, float w)
{
    const unsigned v = (unsigned)(fabsf(w) + 0.5f);
    if (v >= 1000u) {
        snprintf(buf, n, "%u,%03u W", v / 1000u, v % 1000u);
    } else {
        snprintf(buf, n, "%u W", v);
    }
    return buf;
}

static inline lv_obj_t *button(lv_obj_t *p, const char *t, const lv_font_t *f, int32_t x, int32_t y,
                        int32_t w, int32_t h, uint32_t bg, lv_event_cb_t cb, uintptr_t id)
{
    lv_obj_t *b = card_at(p, bg, x, y, w, h);
    lv_obj_set_style_radius(b, 12, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)id);
    lv_obj_center(text(b, t, f, C_WHITE));
    return b;
}

/* which: 0 fresh, 1 grey, 2 black. */
#define TANK_WARN_PCT 80
#define TANK_FULL_PCT 89
static inline uint32_t tank_color(uint8_t which, uint8_t pct)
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
