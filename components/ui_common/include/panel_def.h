/*
 * panel_def — types used by the per-panel configuration headers in panels/.
 *
 * A panel header (selected at build time via idf.py -DPANEL=<name>) defines
 * PANEL_NAME, PANEL_INDEX and a PANEL_BUTTONS[] array of these structs laid
 * out in reading order for a PANEL_GRID_COLS-wide grid (2 by default).
 *
 * A panel that sets PANEL_HAS_SCREEN_2 1 (main/panel_config.h) additionally
 * defines PANEL_BUTTONS_2[]/PANEL_BUTTON_COUNT_2, and optionally a third
 * screen. One PANEL_BTN_SCREEN_SWITCH button per grid flips between them —
 * or, on a panel with PANEL_HAS_NAV_RAIL, a persistent side rail does the
 * navigating instead. See main/ui/ui.c.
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
    /*
     * Local UI nav only, never sent to the bus. instances[0] is reused as
     * the TARGET SCREEN INDEX (0 = the main button grid), the same way
     * PANEL_BTN_BATTERY_SUMMARY-era buttons reused it as a non-RV-C index.
     * instance_count == 0 keeps the original two-screen behaviour: toggle
     * between screen 0 and screen 1. That is what lets a panel with only
     * one secondary screen stay unchanged. Also the entry type used by
     * PANEL_NAV_RAIL[] on a side-nav panel.
     */
    PANEL_BTN_SCREEN_SWITCH,
    PANEL_BTN_TANK_LEVEL,     /* read-only tank %, fed by TANK_STATUS, no tap action */
    PANEL_BTN_BATTERY_SUMMARY,/* read-only combined readout for the whole battery
                                  bank, fed by jbd_bms_combine() over every
                                  configured pack. Takes no instances -- the packs
                                  are BLE slots, not RV-C instances. Tap toggles a
                                  per-pack detail popup. */
    PANEL_BTN_SHORE_POWER,    /* read-only shore-power readout (Hughes Power Watchdog,
                                  relayed from the basement proxy): Line 1 / Line 2
                                  volts, amps, frequency and watts. Takes no instances */
    /*
     * Read-only Renogy MPPT solar readout, relayed from the basement proxy
     * the same way shore power is: PV watts/volts/amps, battery volts, and
     * controller/battery temperature in F. Takes no instances -- the
     * controller is a BLE peer, not an RV-C node.
     */
    PANEL_BTN_SOLAR,
    /*
     * Micro-Air EasyTouch RV thermostat control (hvac_panel only). Fed by
     * the on-panel BLE client (components/easytouch), not a broadcast and
     * not an RV-C instance -- takes no instances. Renders one card per zone
     * (inside temp, mode, fan, setpoint +/-) and a mode-cycle control;
     * commands go straight to easytouch_client_submit_change(). Its visual
     * state is driven only by the parsed thermostat status, never the tap.
     */
    PANEL_BTN_THERMOSTAT,
    /*
     * Purely local two-state button: shows `label` when off and `label_alt`
     * when on, and sends NOTHING to the bus. Used for controls whose real
     * actuation isn't built yet (the grey/black dump valves and the
     * gravity/macerator selector on main_cabinet), so the panel can carry
     * the control surface before the plumbing exists. State is in memory
     * only and resets on reboot -- correct for a button that drives nothing.
     */
    PANEL_BTN_LOCAL_TOGGLE,
    /*
     * All-lights master. Takes no instances: it reads "is any light on?"
     * from the state manager and sweeps every instance currently reporting
     * on when switched off. Turning ON uses the panel header's
     * PANEL_MASTER_ON[] list, because RV-C has no all-on command and the
     * G6's own LIGHT MASTER DGN has never been captured (see
     * docs/instance_map.yaml). No dimming or ramp -- tap only.
     */
    PANEL_BTN_LIGHT_MASTER,
    /*
     * A DrainMaster dump valve, actuated over ESP-NOW (components/espnow_link)
     * by the valve node (valves/). instances[0] = valve id, 0 = grey, 1 =
     * black -- reusing the instances[] slot the same way PANEL_BTN_TANK_LEVEL
     * does, even though it isn't an RV-C instance.
     *
     * CLOSE is a single tap. OPEN is arm-then-fire: a first tap arms a 5 s
     * window (caption changes to prompt a second tap), which is what a real
     * valve control needs and PANEL_BTN_LOCAL_TOGGLE never had to consider,
     * since that type sends nothing at all. Position (closed/open/unknown)
     * and the red-while-open background are driven ONLY by real
     * espnow_valve_status_msg_t frames, same status-driven-UI invariant as
     * every dimmer button -- never by the tap itself.
     */
    PANEL_BTN_VALVE,
    /*
     * All-lights SEQUENTIAL sweep. Like PANEL_BTN_LIGHT_MASTER it takes no
     * instances and shows "is any light on?", tap only, no ramp. Unlike the
     * master (which replays the factory rocker's six group frames at once,
     * restoring each load's remembered level), this walks every DIMMER/SWITCH
     * instance on the panel's main grid and sends it an explicit ON/OFF one
     * at a time, 100 ms apart -- a literal all-on/all-off that also lights
     * loads that were off. ui.c owns the walk and the spacing.
     */
    PANEL_BTN_LIGHT_SWEEP,
    PANEL_BTN_SPACER,         /* empty grid cell -- no widget, just holds the layout */
} panel_btn_type_t;

typedef struct {
    const char      *label;                              /* button caption */
    panel_btn_type_t type;
    uint8_t          instances[PANEL_BTN_MAX_INSTANCES]; /* RV-C instance(s) --
                                                              dimmer or tank
                                                              namespace, per type */
    uint8_t          instance_count;                     /* 0 for a non-RVC button */
    /*
     * PANEL_BTN_LOCAL_TOGGLE: the caption shown in the on state. A light on a
     * tab-bar panel (PANEL_HAS_TAB_BAR): the smaller second line.
     * Deliberately the LAST field so every existing positional initializer
     * in every panels/ header keeps compiling and zero-fills it to NULL.
     */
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
