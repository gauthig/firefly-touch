#include "ui_dimmer_button.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "ui_battery_summary.h"
#include "ui_metrics.h"
#include "ui_shore_panel.h"
#include "ui_solar_panel.h"
#include "ui_tank_wave.h"
#include "ui_theme.h"
#include "ui_thermostat.h"

static const char *TAG = "ui_dimmer_button";

/* RV-C has no command-ack DGN: the only way to know a DC_DIMMER_COMMAND_2
 * landed is to watch for the DC_DIMMER_STATUS_3 that reflects it. Give the
 * bus this long to produce that echo before assuming the command was lost
 * to arbitration and resending once. */
#define CONFIRM_TIMEOUT_MS  800
#define CONFIRM_MAX_RETRIES 1

/* PANEL_BTN_VALVE OPEN arm-then-fire window, per docs/DRAINMASTER-VALVES.md
 * #8: a first tap arms, a second tap inside this window actually sends it. */
#define VALVE_ARM_WINDOW_MS 5000

/* Mirror espnow_valve_position_t's wire values without pulling in
 * espnow_link as a dependency -- ui_common stays link-agnostic, same as
 * ui_shore_reading_t/ui_solar_reading_t already do for their producers. */
#define VALVE_POS_UNKNOWN 0u
#define VALVE_POS_CLOSED  1u
#define VALVE_POS_OPEN    2u

typedef struct {
    const panel_btn_def_t *def;
    ui_dimmer_send_cb_t    send_cb;
    void                  *user_ctx;

    /* Per-watched-instance state, parallel to def->instances[]. Written
     * only from ui_dimmer_button_update(), i.e. only in response to a real
     * DC_DIMMER_STATUS_3 frame — never optimistically from a local tap. */
    uint8_t levels[PANEL_BTN_MAX_INSTANCES];
    bool    on[PANEL_BTN_MAX_INSTANCES];

    bool ramping;
    bool ramp_up_next;   /* direction for the next hold, alternates */

    /* PANEL_BTN_LOCAL_TOGGLE: the whole state of the button. Nothing on the
     * bus backs it, so unlike on[]/levels[] this IS written by the tap. */
    bool local_on;
    /* PANEL_BTN_LIGHT_MASTER: "is any light on", pushed in from ui.c's
     * sweep of the state manager -- still status-driven, just from a
     * different source than a single instance's STATUS_3. */
    bool master_on;
    /* PANEL_BTN_SCREEN_SWITCH used as a nav-rail entry: whether this is the
     * section currently being shown. */
    bool rail_active;

    /* PANEL_BTN_VALVE: position/staleness come ONLY from real
     * espnow_valve_status_msg_t frames via ui_dimmer_button_update_valve(),
     * same status-driven-UI invariant as on[]/levels[] above. valve_armed
     * and valve_arm_timer are the one piece of local UI-only state, for the
     * OPEN arm-then-fire dance -- not a reflection of the bus/link. */
    uint8_t   valve_position;   /* espnow_valve_position_t */
    bool      valve_stale;
    bool      valve_armed;
    lv_timer_t *valve_arm_timer;

    /* Command confirmation (tap-to-toggle only). */
    lv_timer_t       *confirm_timer;
    rvc_dimmer_cmd_t   pending_cmd;
    bool               pending_target_on;
    uint8_t            retries_left;

    lv_obj_t *btn;
    lv_obj_t *name;
    lv_obj_t *bar;            /* PANEL_BTN_DIMMER only: brightness bar */
    lv_obj_t *tank_wave;      /* PANEL_BTN_TANK_LEVEL only: animated gauge */
    lv_obj_t *battery_summary;/* PANEL_BTN_BATTERY_SUMMARY only: bank readout */
    lv_obj_t *shore_panel;    /* PANEL_BTN_SHORE_POWER only: L1/L2 readout */
    lv_obj_t *solar_panel;    /* PANEL_BTN_SOLAR only: MPPT readout */
    lv_obj_t *thermostat;     /* PANEL_BTN_THERMOSTAT only: EasyTouch zones */

    /* Plan-screen fixture look (#119): 0 = an ordinary card, else
     * 1 + plan_shape_t. Only the colours/shape change; the tap, ramp,
     * confirm and status paths are the same code as a grid button. */
    uint8_t fixture;
    /* Dashboard tile colours (#119), used instead of CARD/CARD_ON. */
    bool       tile;
    lv_color_t tile_bg;
    lv_color_t tile_fg;
    /* 4.3" light tile (#122); NULL state label = not one. */
    bool       night;
    lv_obj_t  *sub, *state;
    /* A light whose state nobody is reporting any more (#133). */
    bool       stale;
} btn_ctx_t;

/* Fixture palette: lit = warm amber, dark = the plan's navy. */
#define FIX_ON_BG      lv_color_hex(0xffd27a)
#define FIX_ON_BORDER  lv_color_hex(0xffb020)
#define FIX_ON_TEXT    lv_color_hex(0x2a1a00)
#define FIX_OFF_BG     lv_color_hex(0x26305a)
#define FIX_OFF_BORDER lv_color_hex(0x55608f)
#define FIX_OFF_TEXT   lv_color_hex(0xc7cee8)

static bool any_on(const btn_ctx_t *ctx)
{
    for (uint8_t i = 0; i < ctx->def->instance_count; i++) {
        if (ctx->on[i]) {
            return true;
        }
    }
    return false;
}

static uint8_t max_level(const btn_ctx_t *ctx)
{
    uint8_t max = 0;
    for (uint8_t i = 0; i < ctx->def->instance_count; i++) {
        if (ctx->levels[i] > max) {
            max = ctx->levels[i];
        }
    }
    return max;
}

/*
 * "Lit" state for the background swap. Most buttons take it from the
 * instance status frames; the three exceptions each have their own source,
 * and all of them are still a reflection of state rather than of the tap
 * that caused it.
 */
static bool visual_on(const btn_ctx_t *ctx)
{
    switch (ctx->def->type) {
    case PANEL_BTN_LOCAL_TOGGLE:
        return ctx->local_on;
    case PANEL_BTN_LIGHT_MASTER:
    case PANEL_BTN_LIGHT_SWEEP:
        return ctx->master_on;
    case PANEL_BTN_SCREEN_SWITCH:
        return ctx->rail_active;
    default:
        return any_on(ctx);
    }
}

/*
 * PANEL_BTN_VALVE has three colors, not two, so it bypasses the shared
 * visual_on()/on-off color logic entirely rather than trying to force a
 * third state through a boolean. Armed takes priority over position: a tap
 * mid-arm-window is asking for confirmation regardless of what the last
 * known position was.
 */
static void refresh_valve_visuals(btn_ctx_t *ctx)
{
    char buf[24];
    lv_color_t bg = UI_COLOR_CARD;
    lv_color_t fg = UI_COLOR_TEXT_DIM;

    if (ctx->valve_armed) {
        snprintf(buf, sizeof(buf), "TAP AGAIN TO OPEN");
        bg = UI_COLOR_WARN;
        fg = UI_COLOR_TEXT_ON_LIT;
    } else if (ctx->valve_stale || ctx->valve_position == VALVE_POS_UNKNOWN) {
        snprintf(buf, sizeof(buf), "%s --", ctx->def->label);
        bg = UI_COLOR_WARN;
        fg = UI_COLOR_TEXT_ON_LIT;
    } else if (ctx->valve_position == VALVE_POS_OPEN) {
        snprintf(buf, sizeof(buf), "%s OPEN", ctx->def->label);
        bg = UI_COLOR_ERR;
        fg = UI_COLOR_TEXT_ON_LIT;
    } else {
        snprintf(buf, sizeof(buf), "%s CLOSED", ctx->def->label);
        bg = UI_COLOR_CARD;
        fg = UI_COLOR_TEXT_DIM;
    }

    lv_label_set_text(ctx->name, buf);
    lv_obj_set_style_bg_color(ctx->btn, bg, LV_PART_MAIN);
    lv_obj_set_style_text_color(ctx->name, fg, 0);
}

typedef struct {
    uint32_t bg, border, name, small, bar;
} light_look_t;

static void refresh_light_tile(btn_ctx_t *ctx)
{
    static const light_look_t off = { 0x18213d, 0x18213d, 0xdfe4ff, 0xa8b1d0, 0 };
    static const light_look_t day = { 0xffd27a, 0xffd27a, 0x2a1a00, 0x5a3d00, 0xb86b00 };
    static const light_look_t night = { 0x3a2a08, 0xffb020, 0xffd27a, 0xffd27a, 0xffb020 };
    /* A switched light outside, so it is not mistaken for one in the room. */
    static const light_look_t outside = { 0x1e1b4b, 0x818cf8, 0xc7d2fe, 0xc7d2fe, 0 };

    const bool on = any_on(ctx) && !ctx->stale;
    const bool dims = ctx->def->type == PANEL_BTN_DIMMER;
    const light_look_t *k = !on ? &off : (!ctx->night ? &day : (dims ? &night : &outside));

    lv_obj_set_style_bg_color(ctx->btn, lv_color_hex(k->bg), LV_PART_MAIN);
    lv_obj_set_style_border_color(ctx->btn, lv_color_hex(k->border), LV_PART_MAIN);
    lv_obj_set_style_text_color(ctx->name, lv_color_hex(k->name), 0);
    lv_obj_set_style_text_color(ctx->sub, lv_color_hex(k->small), 0);
    lv_obj_set_style_text_color(ctx->state, lv_color_hex(k->small), 0);
    if (on && dims) {
        char buf[8];
        const uint8_t lvl = max_level(ctx) > RVC_LEVEL_MAX ? RVC_LEVEL_MAX : max_level(ctx);
        snprintf(buf, sizeof(buf), "%u%%", (lvl + 1u) / 2u);
        lv_label_set_text(ctx->state, buf);
        lv_bar_set_value(ctx->bar, lvl, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(ctx->bar, lv_color_hex(k->bar), LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(ctx->bar, lv_color_hex(k->bar), LV_PART_MAIN);
    } else {
        lv_label_set_text(ctx->state, ctx->stale ? "--" : (on ? "On" : "Off"));
    }
    if (ctx->bar != NULL) {
        lv_obj_set_flag(ctx->bar, LV_OBJ_FLAG_HIDDEN, !on);
    }
}

static void refresh_visuals(btn_ctx_t *ctx)
{
    if (ctx->state != NULL) {
        refresh_light_tile(ctx);
        return;
    }
    if (ctx->def->type == PANEL_BTN_VALVE) {
        refresh_valve_visuals(ctx);
        return;
    }

    const bool on = visual_on(ctx) && !ctx->stale;

    if (ctx->fixture != 0) {
        /* A diamond draws itself (fixture_draw_cb) from these same style
         * values, so setting them is enough for every shape. */
        lv_obj_set_style_bg_color(ctx->btn, on ? FIX_ON_BG : FIX_OFF_BG, LV_PART_MAIN);
        lv_obj_set_style_border_color(ctx->btn, on ? FIX_ON_BORDER : FIX_OFF_BORDER, LV_PART_MAIN);
        lv_obj_set_style_text_color(ctx->name, on ? FIX_ON_TEXT
                                    : (ctx->stale ? FIX_OFF_BORDER : FIX_OFF_TEXT), 0);
        if (ctx->fixture != 1 + PLAN_SHAPE_DIAMOND) {
            lv_obj_set_style_shadow_width(ctx->btn, on ? 14 : 0, LV_PART_MAIN);
        }
        lv_obj_invalidate(ctx->btn);
        return;
    }

    if (ctx->tile) {
        lv_obj_set_style_bg_color(ctx->btn, ctx->tile_bg, LV_PART_MAIN);
        lv_obj_set_style_text_color(ctx->name, ctx->tile_fg, 0);
        return;
    }

    if (ctx->def->type == PANEL_BTN_LOCAL_TOGGLE) {
        /* The caption IS the state readout ("GREY CLOSED" / "GREY OPEN"),
         * so there is no separate indicator to keep in sync.
         *
         * Colored like any other on-state, NOT with the warn color: these
         * buttons actuate nothing yet, so an alarm color would announce a
         * genuinely open dump valve that does not exist. Worth revisiting
         * when they drive real valves -- but only then. */
        lv_label_set_text(ctx->name,
                          (on && ctx->def->label_alt != NULL) ? ctx->def->label_alt
                                                              : ctx->def->label);
    }

    lv_obj_set_style_bg_color(ctx->btn, on ? UI_COLOR_CARD_ON : UI_COLOR_CARD, LV_PART_MAIN);
    lv_obj_set_style_text_color(ctx->name, on ? UI_COLOR_TEXT_ON_LIT : UI_COLOR_TEXT_DIM, 0);

    if (ctx->bar != NULL) {
        if (on) {
            lv_obj_remove_flag(ctx->bar, LV_OBJ_FLAG_HIDDEN);
            lv_bar_set_value(ctx->bar, max_level(ctx), LV_ANIM_OFF);
        } else {
            lv_obj_add_flag(ctx->bar, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void send(btn_ctx_t *ctx, rvc_dimmer_cmd_t cmd)
{
    if (ctx->send_cb != NULL) {
        ctx->send_cb(ctx->def, cmd, ctx->user_ctx);
    }
}

static void confirm_timer_cb(lv_timer_t *t)
{
    btn_ctx_t *ctx = lv_timer_get_user_data(t);
    ctx->confirm_timer = NULL;

    if (any_on(ctx) == ctx->pending_target_on) {
        /* STATUS_3 already confirmed it via ui_dimmer_button_update();
         * the timer just lost the race to being deleted. Nothing to do. */
        return;
    }

    if (ctx->retries_left == 0) {
        ESP_LOGW(TAG, "%s: no STATUS_3 confirming target state, giving up",
                 ctx->def->label);
        return;
    }

    ESP_LOGW(TAG, "%s: no STATUS_3 within %d ms, resending cmd %d",
             ctx->def->label, CONFIRM_TIMEOUT_MS, (int)ctx->pending_cmd);
    ctx->retries_left--;
    send(ctx, ctx->pending_cmd);
    ctx->confirm_timer = lv_timer_create(confirm_timer_cb, CONFIRM_TIMEOUT_MS, ctx);
    lv_timer_set_repeat_count(ctx->confirm_timer, 1);
}

/* PANEL_BTN_VALVE: the arm window expired without a confirming second tap.
 * Nothing was ever sent, so there's nothing to undo -- just revert the
 * caption. */
static void valve_arm_timeout_cb(lv_timer_t *t)
{
    btn_ctx_t *ctx = lv_timer_get_user_data(t);
    ctx->valve_arm_timer = NULL;
    ctx->valve_armed = false;
    refresh_visuals(ctx);
}

static void handle_tap(btn_ctx_t *ctx)
{
    if (ctx->def->type == PANEL_BTN_SCREEN_SWITCH) {
        /* Local UI nav, not an RV-C command -- the receiver (ui.c's
         * panel_send_cb) switches screens and never forwards this to the
         * bus. The command value itself is a don't-care signal. */
        send(ctx, RVC_DIMMER_CMD_TOGGLE);
        return;
    }
    if (ctx->def->type == PANEL_BTN_TANK_LEVEL ||
        ctx->def->type == PANEL_BTN_SHORE_POWER ||
        ctx->def->type == PANEL_BTN_SOLAR ||
        ctx->def->type == PANEL_BTN_THERMOSTAT) {
        /* Read-only from this widget's point of view: the thermostat's own
         * child buttons (mode / -/+) handle their taps and call
         * easytouch_client_submit_change() via ui_thermostat's callback.
         * No command, no confirm timer here. */
        return;
    }
    if (ctx->def->type == PANEL_BTN_LOCAL_TOGGLE) {
        /* Drives nothing yet -- flips its own caption and stops there. No
         * frame is sent, so there is nothing to confirm and no retry. */
        ctx->local_on = !ctx->local_on;
        refresh_visuals(ctx);
        return;
    }
    if (ctx->def->type == PANEL_BTN_VALVE) {
        /* A strict TOGGLE on the SENSED state -- the command sent is always
         * the opposite of what the valve reads, never a repeat of it:
         *   reads CLOSED          -> tap arms ("TAP AGAIN TO OPEN"), a second
         *                            tap inside the window sends OPEN
         *   reads OPEN            -> tap sends CLOSE (single tap)
         *   unknown / stale       -> tap sends CLOSE. CLOSE is the safe
         *                            direction, and without it a CLOSE that
         *                            never reached the sensor (latched
         *                            unknown) could only be undone by opening
         *                            the valve first. OPEN is never sent
         *                            from a state that does not read closed.
         *
         * The arm is dropped by ui_dimmer_button_update_valve() the moment
         * the valve is seen anywhere other than closed, so reaching the
         * confirming branch below means it still reads closed. */
        if (ctx->valve_armed) {
            if (ctx->valve_arm_timer != NULL) {
                lv_timer_delete(ctx->valve_arm_timer);
                ctx->valve_arm_timer = NULL;
            }
            ctx->valve_armed = false;
            if (ctx->valve_position == VALVE_POS_CLOSED && !ctx->valve_stale) {
                send(ctx, RVC_DIMMER_CMD_ON_DELAY);   /* reused to mean "open" */
            }
            refresh_visuals(ctx);
            return;
        }
        if (ctx->valve_position != VALVE_POS_CLOSED || ctx->valve_stale) {
            send(ctx, RVC_DIMMER_CMD_OFF);            /* reused to mean "close" */
            return;
        }
        /* Reads closed: arm the OPEN window rather than sending yet. */
        ctx->valve_armed = true;
        refresh_visuals(ctx);
        if (ctx->valve_arm_timer != NULL) {
            lv_timer_delete(ctx->valve_arm_timer);
        }
        ctx->valve_arm_timer = lv_timer_create(valve_arm_timeout_cb, VALVE_ARM_WINDOW_MS, ctx);
        lv_timer_set_repeat_count(ctx->valve_arm_timer, 1);
        return;
    }
    if (ctx->def->type == PANEL_BTN_LIGHT_MASTER ||
        ctx->def->type == PANEL_BTN_LIGHT_SWEEP) {
        /* Signals the tap; ui.c owns both the direction and what "all off"
         * and "all on" mean, since only it can see the state manager -- and
         * it re-reads that state at tap time rather than trusting this
         * widget's cached copy. MASTER replays the factory group frames;
         * SWEEP walks the grid one instance at a time. Either way the visual
         * state is NOT flipped here; it moves when the resulting STATUS_3
         * frames come back. */
        send(ctx, RVC_DIMMER_CMD_TOGGLE);
        return;
    }
    if (ctx->def->type == PANEL_BTN_BATTERY_SUMMARY) {
        /* Read-only display -- the only "action" a tap has is toggling the
         * per-pack detail popup (MAC/SOC/volts/amps/temp per slot, for
         * telling which physical pack is which), local UI only, never an
         * RV-C/ESP-NOW command. */
        ui_battery_summary_toggle_detail(ctx->battery_summary);
        return;
    }

    /* Use explicit ON/OFF rather than TOGGLE for all button types. TOGGLE
     * is unreliable when a DC_DIMMER_STATUS_3 frame has been missed: the
     * panel's tracked on/off then disagrees with the real load, and TOGGLE
     * fires in the wrong direction. ON/OFF is idempotent.
     *
     * RV-C has no command-ack DGN, so "did it work" can only be answered
     * by watching for the STATUS_3 the G6 broadcasts once the load
     * actually changes. Send once, arm a confirm timer, and resend (once)
     * only if that echo doesn't show up in time. The visual state itself
     * is never touched here — it only ever moves in
     * ui_dimmer_button_update(), driven by a real status frame, per the
     * project's status-driven-UI invariant. */
    const bool currently_on = any_on(ctx);
    const rvc_dimmer_cmd_t cmd = currently_on ? RVC_DIMMER_CMD_OFF
                                              : RVC_DIMMER_CMD_ON_DELAY;
    send(ctx, cmd);

    if (ctx->confirm_timer != NULL) {
        lv_timer_delete(ctx->confirm_timer);
    }
    ctx->pending_cmd = cmd;
    ctx->pending_target_on = !currently_on;
    ctx->retries_left = CONFIRM_MAX_RETRIES;
    ctx->confirm_timer = lv_timer_create(confirm_timer_cb, CONFIRM_TIMEOUT_MS, ctx);
    lv_timer_set_repeat_count(ctx->confirm_timer, 1);
}

/*
 * Which release event this widget acts on.
 *
 * LVGL sends LV_EVENT_SHORT_CLICKED only when a press is released BEFORE
 * the long-press threshold (400 ms by default); a slower press produces
 * LONG_PRESSED and then CLICKED, with no SHORT_CLICKED at all. Widgets that
 * listen solely for SHORT_CLICKED therefore ignore a deliberate finger
 * press outright -- which is exactly how the battery detail popup and the
 * screen-nav buttons came to feel broken on real hardware: a quick tap
 * worked, a considered one did nothing but flash the pressed background.
 *
 * Dimmers and switches must keep SHORT_CLICKED, because for them a long
 * press has its own meaning (hold-to-ramp) and must not also toggle the
 * load. Everything else has no long-press behaviour, so it acts on
 * CLICKED and accepts a press of any duration.
 *
 * Exactly one of the two is handled per widget: a quick tap raises BOTH
 * SHORT_CLICKED and CLICKED, so reacting to both would fire twice -- which
 * on a toggle reads as the popup opening and instantly closing again.
 */
static bool acts_on_click(const btn_ctx_t *ctx)
{
    switch (ctx->def->type) {
    case PANEL_BTN_SCREEN_SWITCH:
    case PANEL_BTN_BATTERY_SUMMARY:
    case PANEL_BTN_SHORE_POWER:
    case PANEL_BTN_SOLAR:
    case PANEL_BTN_THERMOSTAT:
    case PANEL_BTN_TANK_LEVEL:
    case PANEL_BTN_LOCAL_TOGGLE:
    case PANEL_BTN_LIGHT_MASTER:
    case PANEL_BTN_VALVE:
    case PANEL_BTN_LIGHT_SWEEP:
        return true;
    default:
        return false;
    }
}

static void event_cb(lv_event_t *e)
{
    btn_ctx_t *ctx = lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);

    switch (code) {
    case LV_EVENT_SHORT_CLICKED:
        if (!acts_on_click(ctx)) {
            handle_tap(ctx);
        }
        break;

    case LV_EVENT_CLICKED:
        if (acts_on_click(ctx)) {
            handle_tap(ctx);
        }
        break;

    case LV_EVENT_LONG_PRESSED:
        if (ctx->def->type == PANEL_BTN_DIMMER) {
            ctx->ramping = true;
            /* Holds alternate, but never start towards the end the light
             * is already at: that hold would visibly do nothing. */
            if (!any_on(ctx)) {
                ctx->ramp_up_next = true;
            } else if (max_level(ctx) >= RVC_LEVEL_MAX) {
                ctx->ramp_up_next = false;
            }
            send(ctx, ctx->ramp_up_next ? RVC_DIMMER_CMD_RAMP_UP
                                        : RVC_DIMMER_CMD_RAMP_DOWN);
        }
        break;

    case LV_EVENT_LONG_PRESSED_REPEAT:
        /* Keep the ramp alive while held (~every 100 ms; harmless at
         * 250 kbps, and covers controllers that time ramps out). */
        if (ctx->ramping) {
            send(ctx, ctx->ramp_up_next ? RVC_DIMMER_CMD_RAMP_UP
                                        : RVC_DIMMER_CMD_RAMP_DOWN);
        }
        break;

    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
        if (ctx->ramping) {
            ctx->ramping = false;
            ctx->ramp_up_next = !ctx->ramp_up_next;
            send(ctx, RVC_DIMMER_CMD_STOP);
        }
        break;

    case LV_EVENT_DELETE:
        if (ctx->confirm_timer != NULL) {
            lv_timer_delete(ctx->confirm_timer);
        }
        if (ctx->valve_arm_timer != NULL) {
            lv_timer_delete(ctx->valve_arm_timer);
        }
        lv_free(ctx);
        break;

    default:
        break;
    }
}

lv_obj_t *ui_dimmer_button_create(lv_obj_t *parent,
                                  const panel_btn_def_t *def,
                                  ui_dimmer_send_cb_t send_cb,
                                  void *user_ctx)
{
    btn_ctx_t *ctx = lv_malloc(sizeof(btn_ctx_t));
    LV_ASSERT_MALLOC(ctx);
    memset(ctx, 0, sizeof(*ctx));
    ctx->def = def;
    ctx->send_cb = send_cb;
    ctx->user_ctx = user_ctx;
    ctx->ramp_up_next = true;

    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_add_style(btn, &ui_style_card, LV_STATE_DEFAULT);
    lv_obj_add_style(btn, &ui_style_card_pressed, LV_STATE_PRESSED);
    lv_obj_set_user_data(btn, ctx);
    ctx->btn = btn;
    /* Keep LV_OBJ_FLAG_PRESS_LOCK (the LVGL default) so that a small
     * finger drift cannot fire PRESS_LOST before LONG_PRESSED.
     * Without it, the 400 ms long-press timer resets whenever the touch
     * position moves even one pixel, which makes hold-to-ramp unreliable
     * on a capacitive panel. */

    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(btn, UI_BTN_PAD_ROW, 0);

    ctx->name = lv_label_create(btn);
    lv_label_set_text(ctx->name, def->label);
    lv_obj_set_style_text_font(ctx->name, UI_FONT_BTN, 0);

#if UI_BTN_LABEL_WRAP
    /* Large display: the bigger button font makes long load names
     * ("BEDROOM CEILING") overflow a grid cell, so wrap any visible label.
     * Compiled out entirely on the 4.3B / legacy panels (UI_BTN_LABEL_WRAP
     * is 0 there), so their button layout is untouched. The three readout
     * types below hide ctx->name and fill the card with their own widget. */
    if (def->type != PANEL_BTN_BATTERY_SUMMARY &&
        def->type != PANEL_BTN_SHORE_POWER &&
        def->type != PANEL_BTN_SOLAR) {
        lv_obj_set_width(ctx->name, LV_PCT(100));
        lv_label_set_long_mode(ctx->name, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(ctx->name, LV_TEXT_ALIGN_CENTER, 0);
    }
#endif

    if (def->type == PANEL_BTN_LOCAL_TOGGLE || def->type == PANEL_BTN_VALVE) {
        /* These carry the longest labels on any panel ("BLACK CLOSED",
         * "TAP AGAIN TO OPEN"), and they are the only ones whose text
         * CHANGES at runtime, so a caption that fits in one phrasing can
         * overflow in the other. Let them wrap instead of spilling past
         * the button edge.
         *
         * Only these types: labels are otherwise unconstrained and sized to
         * content, and forcing a width on all of them would re-wrap captions
         * on three installed panels for no reason. On main_cabinet's 800 px
         * grid these still fit on one line, so nothing changes there. */
        lv_obj_set_width(ctx->name, LV_PCT(100));
        lv_label_set_long_mode(ctx->name, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_align(ctx->name, LV_TEXT_ALIGN_CENTER, 0);
    }

    if (def->type == PANEL_BTN_DIMMER) {
        ctx->bar = lv_bar_create(btn);
        lv_obj_set_size(ctx->bar, UI_DIMMER_BAR_W, UI_DIMMER_BAR_H);
        lv_bar_set_range(ctx->bar, 0, RVC_LEVEL_MAX);
        lv_obj_set_style_bg_color(ctx->bar, UI_COLOR_OFF, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(ctx->bar, LV_OPA_40, LV_PART_MAIN);
        lv_obj_set_style_bg_color(ctx->bar, UI_COLOR_AMBER, LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(ctx->bar, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_add_flag(ctx->bar, LV_OBJ_FLAG_HIDDEN);
    }

    if (def->type == PANEL_BTN_TANK_LEVEL) {
        ctx->tank_wave = ui_tank_wave_create(btn);
    }

    if (def->type == PANEL_BTN_BATTERY_SUMMARY) {
        /* The bank readout fills the whole card and carries its own labels,
         * so the button's own name label would just steal vertical space. */
        lv_obj_add_flag(ctx->name, LV_OBJ_FLAG_HIDDEN);
        ctx->battery_summary = ui_battery_summary_create(btn);
    }

    if (def->type == PANEL_BTN_SHORE_POWER) {
        lv_obj_add_flag(ctx->name, LV_OBJ_FLAG_HIDDEN);
        /* Transparent: the two Line columns carry their own tile
         * backgrounds, so a card behind them would just be visual noise. */
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_pad_all(btn, 0, 0);
        ctx->shore_panel = ui_shore_panel_create(btn);
    }

    if (def->type == PANEL_BTN_SOLAR) {
        lv_obj_add_flag(ctx->name, LV_OBJ_FLAG_HIDDEN);
        /* Transparent for the same reason as the shore readout: the tiles
         * carry their own backgrounds, so a card behind them is just noise. */
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_pad_all(btn, 0, 0);
        ctx->solar_panel = ui_solar_panel_create(btn);
    }

    if (def->type == PANEL_BTN_THERMOSTAT) {
        lv_obj_add_flag(ctx->name, LV_OBJ_FLAG_HIDDEN);
        /* The zone cards carry their own backgrounds. */
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_pad_all(btn, 0, 0);
        ctx->thermostat = ui_thermostat_create(btn);
    }

    lv_obj_add_event_cb(btn, event_cb, LV_EVENT_ALL, ctx);
    refresh_visuals(ctx);
    return btn;
}

void ui_dimmer_button_update(lv_obj_t *btn, uint8_t instance,
                             uint8_t level, bool on)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    /* Tank/battery widgets never participate in this pathway -- a numeric
     * instance collision with a real dimmer (e.g. both using instance 1)
     * must not cross-contaminate their state. See
     * ui_dimmer_button_update_tank()/_update_battery() for those. */
    if (ctx == NULL || ctx->def->type == PANEL_BTN_TANK_LEVEL ||
        ctx->def->type == PANEL_BTN_BATTERY_SUMMARY ||
        ctx->def->type == PANEL_BTN_SHORE_POWER ||
        ctx->def->type == PANEL_BTN_SOLAR ||
        ctx->def->type == PANEL_BTN_THERMOSTAT ||
        ctx->def->type == PANEL_BTN_LOCAL_TOGGLE ||
        ctx->def->type == PANEL_BTN_LIGHT_MASTER ||
        ctx->def->type == PANEL_BTN_VALVE ||
        ctx->def->type == PANEL_BTN_LIGHT_SWEEP ||
        ctx->def->type == PANEL_BTN_SCREEN_SWITCH) {
        /* None of these track a dimmer instance. SCREEN_SWITCH/VALVE are in
         * the list because they reuse instances[0] as a TARGET SCREEN INDEX
         * or a valve id, respectively -- without this guard, a real dimmer
         * on instance 0 or 1 would light up a nav button or a valve card
         * that has nothing to do with it. */
        return;
    }

    bool hit = false;
    for (uint8_t i = 0; i < ctx->def->instance_count; i++) {
        if (ctx->def->instances[i] == instance) {
            ctx->levels[i] = level;
            ctx->on[i] = on;
            hit = true;
        }
    }
    if (hit) {
        refresh_visuals(ctx);
        if (ctx->confirm_timer != NULL && any_on(ctx) == ctx->pending_target_on) {
            lv_timer_delete(ctx->confirm_timer);
            ctx->confirm_timer = NULL;
        }
    }
}

void ui_dimmer_button_update_tank(lv_obj_t *btn, uint8_t instance,
                                  uint8_t percent, bool valid)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_TANK_LEVEL) {
        return;
    }

    bool hit = false;
    for (uint8_t i = 0; i < ctx->def->instance_count; i++) {
        if (ctx->def->instances[i] == instance) {
            hit = true;
        }
    }
    if (!hit) {
        return;
    }

    ui_tank_wave_set_percent(ctx->tank_wave, percent, valid);
}

void ui_dimmer_button_update_bank(lv_obj_t *btn, const jbd_bms_bank_t *bank,
                                  const ui_battery_pack_info_t *packs,
                                  uint8_t packs_len, uint8_t configured_packs)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_BATTERY_SUMMARY) {
        return;
    }
    /* No instance matching here, unlike the dimmer/tank paths: there is one
     * bank, and it is assembled from BLE slots rather than addressed by an
     * RV-C instance. */
    ui_battery_summary_set_bank(ctx->battery_summary, bank, configured_packs);
    if (packs != NULL) {
        ui_battery_summary_set_packs(ctx->battery_summary, packs, packs_len);
    }
}

void ui_dimmer_button_update_solar(lv_obj_t *btn, const ui_solar_reading_t *r,
                                   bool valid)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_SOLAR) {
        return;
    }
    ui_solar_panel_set(ctx->solar_panel, r, valid);
}

void ui_dimmer_button_update_shore(lv_obj_t *btn, const ui_shore_reading_t *r,
                                   bool valid)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_SHORE_POWER) {
        return;
    }
    ui_shore_panel_set(ctx->shore_panel, r, valid);
}

void ui_dimmer_button_update_thermostat(lv_obj_t *btn,
                                        const easytouch_status_t *st, bool valid)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_THERMOSTAT) {
        return;
    }
    ui_thermostat_set(ctx->thermostat, st, valid);
}

void ui_dimmer_button_thermostat_zone_names(lv_obj_t *btn,
                                            const char *const names[UI_THERMOSTAT_ZONES])
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_THERMOSTAT) {
        return;
    }
    ui_thermostat_set_zone_names(ctx->thermostat, names);
}

void ui_dimmer_button_thermostat_all_row(lv_obj_t *btn)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_THERMOSTAT) {
        return;
    }
    ui_thermostat_enable_all_row(ctx->thermostat);
}

void ui_dimmer_button_update_master(lv_obj_t *btn, bool any_light_on)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || (ctx->def->type != PANEL_BTN_LIGHT_MASTER &&
                        ctx->def->type != PANEL_BTN_LIGHT_SWEEP)) {
        return;
    }
    if (ctx->master_on == any_light_on) {
        return;   /* called once a second -- don't repaint for nothing */
    }
    ctx->master_on = any_light_on;
    refresh_visuals(ctx);
}

void ui_dimmer_button_set_active(lv_obj_t *btn, bool active)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_SCREEN_SWITCH) {
        return;
    }
    if (ctx->rail_active == active) {
        return;
    }
    ctx->rail_active = active;
    refresh_visuals(ctx);
}

void ui_dimmer_button_update_valve(lv_obj_t *btn, uint8_t valve,
                                   uint8_t position, bool stale)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->def->type != PANEL_BTN_VALVE) {
        return;
    }

    bool hit = false;
    for (uint8_t i = 0; i < ctx->def->instance_count; i++) {
        if (ctx->def->instances[i] == valve) {
            hit = true;
        }
    }
    if (!hit) {
        return;
    }

    if (ctx->valve_position == position && ctx->valve_stale == stale) {
        return;   /* called once a second -- don't repaint for nothing */
    }
    ctx->valve_position = position;
    ctx->valve_stale = stale;

    /* The arm only means anything while the valve reads CLOSED. If it is seen
     * open (rocker, or an earlier command landing) or goes stale/unknown in
     * the window, drop the arm: the confirming tap must not fire an OPEN on a
     * valve that is no longer closed, and must not turn into a surprise
     * CLOSE either -- the next tap toggles from whatever it now reads. */
    if (ctx->valve_armed && (position != VALVE_POS_CLOSED || stale)) {
        if (ctx->valve_arm_timer != NULL) {
            lv_timer_delete(ctx->valve_arm_timer);
            ctx->valve_arm_timer = NULL;
        }
        ctx->valve_armed = false;
    }
    refresh_visuals(ctx);
}

/* ------------------------------------------------ plan / dashboard looks -- */

/*
 * The diamond fixture: a stretched hexagon, drawn by hand because LVGL has
 * no polygon object. The button's own background and border are made
 * transparent and this paints both from the style values refresh_visuals()
 * sets, so the fixture still lights and dims with the status frames like
 * any other button.
 */
static void hex_fill(lv_layer_t *layer, const lv_area_t *a, int32_t k, lv_color_t c)
{
    const int32_t x1 = a->x1, x2 = a->x2, y1 = a->y1, y2 = a->y2;
    const int32_t ym = (y1 + y2) / 2;

    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = c;
    rd.bg_opa = LV_OPA_COVER;
    rd.radius = 0;
    lv_area_t mid = { x1 + k, y1, x2 - k, y2 };
    lv_draw_rect(layer, &rd, &mid);

    lv_draw_triangle_dsc_t td;
    lv_draw_triangle_dsc_init(&td);
    td.color = c;
    td.opa = LV_OPA_COVER;
    td.p[0].x = x1;         td.p[0].y = ym;
    td.p[1].x = x1 + k;     td.p[1].y = y1;
    td.p[2].x = x1 + k;     td.p[2].y = y2;
    lv_draw_triangle(layer, &td);
    td.p[0].x = x2;         td.p[0].y = ym;
    td.p[1].x = x2 - k;     td.p[1].y = y1;
    td.p[2].x = x2 - k;     td.p[2].y = y2;
    lv_draw_triangle(layer, &td);
}

static void fixture_draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const int32_t h = lv_area_get_height(&a);
    const int32_t k = h / 2;
    const int32_t bw = 3;

    hex_fill(layer, &a, k, lv_obj_get_style_border_color(obj, LV_PART_MAIN));
    lv_area_t in = { a.x1 + bw + 1, a.y1 + bw, a.x2 - bw - 1, a.y2 - bw };
    hex_fill(layer, &in, (lv_area_get_height(&in)) / 2,
             lv_obj_get_style_bg_color(obj, LV_PART_MAIN));
}

void ui_dimmer_button_set_fixture(lv_obj_t *btn, uint8_t shape)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || shape == PLAN_SHAPE_CARD) {
        return;
    }
    ctx->fixture = (uint8_t)(1 + shape);

    if (ctx->bar != NULL) {
        /* The fixture IS the brightness indicator; a bar won't fit in a dot. */
        lv_obj_delete(ctx->bar);
        ctx->bar = NULL;
    }
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_pad_row(btn, 0, 0);
    lv_obj_set_style_text_font(ctx->name, &lv_font_montserrat_16, 0);
    lv_obj_set_width(ctx->name, LV_SIZE_CONTENT);
    lv_obj_set_style_shadow_color(btn, FIX_ON_BORDER, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(btn, LV_OPA_70, LV_PART_MAIN);
    lv_obj_set_style_shadow_spread(btn, 1, LV_PART_MAIN);
    /* Small targets: give the finger a margin beyond the drawn shape. */
    lv_obj_set_ext_click_area(btn, 10);

    if (shape == PLAN_SHAPE_DIAMOND) {
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(btn, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(btn, 0, LV_PART_MAIN);
        /* Pressed feedback would otherwise paint a rectangle behind it. */
        lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_STATE_PRESSED);
        lv_obj_add_event_cb(btn, fixture_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
        lv_obj_move_foreground(ctx->name);
    } else {
        lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_border_width(btn, 3, LV_PART_MAIN);
    }
    refresh_visuals(ctx);
}

void ui_dimmer_button_set_stale(lv_obj_t *btn, bool stale)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx != NULL && ctx->stale != stale &&
        (ctx->def->type == PANEL_BTN_DIMMER || ctx->def->type == PANEL_BTN_SWITCH)) {
        ctx->stale = stale;
        refresh_visuals(ctx);
    }
}

void ui_dimmer_button_set_light_tile(lv_obj_t *btn, bool night)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || (ctx->def->type != PANEL_BTN_DIMMER &&
                        ctx->def->type != PANEL_BTN_SWITCH)) {
        return;
    }
    ctx->night = night;
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_set_style_pad_hor(btn, 15, 0);
    lv_obj_set_style_pad_row(btn, 3, 0);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_border_width(btn, 3, 0);
    lv_obj_set_style_text_font(ctx->name, &lv_font_montserrat_28, 0);
    ctx->sub = lv_label_create(btn);
    lv_label_set_text(ctx->sub, ctx->def->label_alt != NULL ? ctx->def->label_alt : "");
    lv_obj_set_style_text_font(ctx->sub, &lv_font_montserrat_16, 0);
    lv_obj_set_flag(ctx->sub, LV_OBJ_FLAG_HIDDEN, ctx->def->label_alt == NULL);
    ctx->state = lv_label_create(btn);
    lv_obj_set_style_text_font(ctx->state, &lv_font_montserrat_20, 0);
    if (ctx->bar != NULL) {
        lv_obj_add_flag(ctx->bar, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_set_size(ctx->bar, LV_PCT(100), 8);
        lv_obj_align(ctx->bar, LV_ALIGN_BOTTOM_LEFT, 0, -7);
        lv_obj_set_style_bg_opa(ctx->bar, LV_OPA_20, LV_PART_MAIN);
    }
    refresh_visuals(ctx);
}

void ui_dimmer_button_set_tile_colors(lv_obj_t *btn, lv_color_t bg, lv_color_t fg)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL) {
        return;
    }
    ctx->tile = true;
    ctx->tile_bg = bg;
    ctx->tile_fg = fg;
    refresh_visuals(ctx);
}

void ui_dimmer_button_tank_color(lv_obj_t *btn, lv_color_t base, bool warn_levels,
                                 lv_color_t name_color)
{
    btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    if (ctx == NULL || ctx->tank_wave == NULL) {
        return;
    }
    ui_tank_wave_set_color(ctx->tank_wave, base, warn_levels);
    lv_obj_set_style_text_color(ctx->name, name_color, 0);
}

const panel_btn_def_t *ui_dimmer_button_get_def(lv_obj_t *btn)
{
    const btn_ctx_t *ctx = lv_obj_get_user_data(btn);
    return ctx != NULL ? ctx->def : NULL;
}
