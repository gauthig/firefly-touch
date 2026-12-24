/*
 * panel_def — types used by the per-panel configuration headers in panels/.
 *
 * A panel header (selected at build time via idf.py -DPANEL=<name>) defines
 * PANEL_NAME, PANEL_INDEX and one array of these structs per screen:
 * PANEL_BUTTONS[], PANEL_BUTTONS_2[], ... On a screen that only shows
 * readings, the first entry's type says which screen it is. The options are in
 * main/panel_config.h; main/ui/ui.c does the rest.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PANEL_BTN_MAX_INSTANCES 4

typedef enum {
    PANEL_BTN_DIMMER,         /* tap = toggle, hold = ramp, shows brightness bar */
    PANEL_BTN_SWITCH,         /* tap = on/off only */
    PANEL_BTN_SCREEN_SWITCH,  /* local only: shows screen instances[0] */
    PANEL_BTN_TANK_LEVEL,     /* read-only tank %, fed by TANK_STATUS, no tap action */
    PANEL_BTN_BATTERY_SUMMARY,/* marks the POWER screen: bank, packs, shore, solar */
    PANEL_BTN_SOLAR,          /* marks the SOLAR screen */
    PANEL_BTN_THERMOSTAT,     /* marks the CLIMATE screen */
    /* Every inside light off, or on if none is lit (main/ui/coach_lights.c).
     * Two types so that a panel can have two such buttons. */
    PANEL_BTN_LIGHT_MASTER,
    PANEL_BTN_LIGHT_SWEEP,
} panel_btn_type_t;

typedef struct {
    const char      *label;                              /* button caption */
    panel_btn_type_t type;
    uint8_t          instances[PANEL_BTN_MAX_INSTANCES]; /* RV-C instance(s) --
                                                              dimmer or tank
                                                              namespace, per type */
    uint8_t          instance_count;                     /* 0 for a non-RVC button */
    /* A light on a tab-bar panel: the smaller second line. Keep it the last
     * field, so a header that leaves it out still gets NULL. */
    const char      *label_alt;
} panel_btn_def_t;

/*
 * Plan screens (#119, main_cabinet): a picture of the coach with the lights
 * placed where they physically are. A plan screen is pure data in the panel
 * header -- a backdrop of plain rectangles and labels, then the tappable
 * items -- and main/ui/ui_plan.c lays it out. Coordinates are pixels inside
 * the content pane (below the status bar).
 *
 * Every item is an ordinary ui_dimmer_button bound to one panel_btn_def_t,
 * so tap-to-toggle, hold-to-ramp, the confirm/resend timer and the
 * status-driven display all behave exactly as on a grid button. Several
 * items can point at the same def: that is how one light with fixtures in
 * three places shows up three times and switches as one.
 */
typedef enum {
    PLAN_SHAPE_CARD = 0,  /* a normal labelled button (outside lights, nav)   */
    PLAN_SHAPE_DOT,       /* round spot fixture, shows the light's number      */
    PLAN_SHAPE_BAR,       /* strip / pair of fixtures, pill-shaped             */
    PLAN_SHAPE_DIAMOND,   /* the stretched hexagonal ceiling fixture           */
} plan_shape_t;

typedef struct {
    uint8_t  screen;      /* which plan screen (0, 1, ...)                    */
    uint8_t  light;       /* index into the panel's PANEL_PLAN_LIGHTS[]       */
    uint8_t  shape;       /* plan_shape_t                                      */
    int16_t  x, y, w, h;  /* bounding box, pane pixels                        */
} panel_plan_item_t;

typedef struct {
    uint8_t     screen;
    int16_t     x, y, w, h;
    uint32_t    fill;        /* 0xRRGGBB                                       */
    uint8_t     fill_opa;    /* 0 = no fill                                    */
    uint32_t    border;      /* 0xRRGGBB                                       */
    uint8_t     border_w;    /* 0 = no border                                  */
    uint8_t     radius;
    const char *text;        /* optional, centred                              */
    uint32_t    text_color;
} panel_plan_rect_t;

#ifdef __cplusplus
}
#endif
