/*
 * ui_plan — plan screens (#119): a picture of the coach with each light
 * drawn where it physically is. Pure layout; everything it shows is data in
 * the panel header (PANEL_PLAN_RECTS / _ITEMS / _LIGHTS, see panel_def.h).
 *
 * Each item is an ordinary ui_dimmer_button, so tap-to-toggle, hold-to-ramp,
 * the confirm/resend timer and the status-driven display are the same code
 * as a grid button -- the plan only changes where it sits and what it looks
 * like. ui.c registers the returned buttons as the screen's button list, so
 * ui_on_status() reaches them like any other.
 */
#include "ui_plan.h"

#include "panel_config.h"

#if PANEL_PLAN_SCREEN_COUNT > 0

#include "ui_dimmer_button.h"
#include "ui_theme.h"

#define PLAN_RECT_COUNT (sizeof(PANEL_PLAN_RECTS) / sizeof(PANEL_PLAN_RECTS[0]))
#define PLAN_ITEM_COUNT (sizeof(PANEL_PLAN_ITEMS) / sizeof(PANEL_PLAN_ITEMS[0]))
#define PLAN_LIGHT_COUNT (sizeof(PANEL_PLAN_LIGHTS) / sizeof(PANEL_PLAN_LIGHTS[0]))

static void build_rect(lv_obj_t *pane, const panel_plan_rect_t *r)
{
    lv_obj_t *o = lv_obj_create(pane);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, r->x, r->y);
    lv_obj_set_size(o, r->w, r->h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(o, r->radius, 0);
    if (r->fill_opa > 0) {
        lv_obj_set_style_bg_color(o, lv_color_hex(r->fill), 0);
        lv_obj_set_style_bg_opa(o, r->fill_opa, 0);
    }
    if (r->border_w > 0) {
        lv_obj_set_style_border_color(o, lv_color_hex(r->border), 0);
        lv_obj_set_style_border_width(o, r->border_w, 0);
    }
    if (r->text != NULL) {
        lv_obj_t *l = lv_label_create(o);
        lv_label_set_text(l, r->text);
        lv_obj_set_style_text_color(l, lv_color_hex(r->text_color), 0);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_center(l);
    }
}

uint32_t ui_plan_build(lv_obj_t *pane, uint8_t screen, lv_obj_t **out,
                       uint32_t max, ui_dimmer_send_cb_t send_cb)
{
    lv_obj_remove_flag(pane, LV_OBJ_FLAG_SCROLLABLE);

    /* Backdrop first, in table order: later rects draw on top. */
    for (uint32_t i = 0; i < PLAN_RECT_COUNT; i++) {
        if (PANEL_PLAN_RECTS[i].screen == screen) {
            build_rect(pane, &PANEL_PLAN_RECTS[i]);
        }
    }

    uint32_t n = 0;
    for (uint32_t i = 0; i < PLAN_ITEM_COUNT && n < max; i++) {
        const panel_plan_item_t *it = &PANEL_PLAN_ITEMS[i];
        if (it->screen != screen || it->light >= PLAN_LIGHT_COUNT) {
            continue;
        }
        lv_obj_t *btn = ui_dimmer_button_create(pane, &PANEL_PLAN_LIGHTS[it->light],
                                                send_cb, NULL);
        lv_obj_set_pos(btn, it->x, it->y);
        lv_obj_set_size(btn, it->w, it->h);
        if (it->shape == PLAN_SHAPE_CARD) {
            lv_obj_set_style_pad_hor(btn, 4, 0);   /* "ALL LIGHTS" on one line */
        } else {
            ui_dimmer_button_set_fixture(btn, it->shape);
        }
        out[n++] = btn;
    }
    return n;
}

uint32_t ui_plan_item_count(void)
{
    return PLAN_ITEM_COUNT;
}

#endif /* PANEL_PLAN_SCREEN_COUNT > 0 */
