/*
 * web_main -- one panel's real UI code, compiled to WebAssembly.
 *
 * The page (page.html) runs one copy of this per panel and plays the part of
 * the coach: commands a panel sends come out through the js_* imports, and the
 * status the coach would answer with comes back in through the web_* exports,
 * which call the same ui_on_*() functions the firmware does.
 */
#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "panel_config.h"
#include "bridge_tx.h"
#include "board.h"
#include "state_manager.h"
#include "ui.h"

#define JS(name) __attribute__((import_module("env"), import_name(#name))) name
#define WEB(name) __attribute__((export_name(#name))) name

void  JS(js_blit)(int32_t x, int32_t y, int32_t w, int32_t h);
void  JS(js_backlight)(int32_t percent);
void  JS(js_dimmer)(int32_t instance, int32_t cmd, int32_t level);
void  JS(js_valve)(int32_t valve, int32_t action);
void  JS(js_hvac)(int32_t zone, int32_t mode, int32_t cool, int32_t heat);   /* -1 = unchanged */
float JS(js_sin)(float x);

#define W PANEL_LOGICAL_W
#define H PANEL_LOGICAL_H

static uint32_t   s_fb[W * H];      /* what LVGL draws, XRGB */
static uint32_t   s_rgba[W * H];    /* what a canvas wants */
static uint32_t   s_ms;
static lv_point_t s_ptr;
static bool       s_down;
static lv_indev_t *s_indev;

float sinf(float x)
{
    return js_sin(x);
}

/* ------------------------------------------------- panel -> coach ------- */

int board_backlight_set_percent(uint8_t percent)
{
    js_backlight(percent);
    return 0;
}

bool bridge_enqueue_dimmer_cmd(uint8_t instance, rvc_dimmer_cmd_t cmd, uint8_t level,
                               uint8_t duration)
{
    (void)duration;
    js_dimmer(instance, cmd, level);
    return true;
}

bool bridge_enqueue_valve_cmd(uint8_t valve, uint8_t action)
{
    js_valve(valve, action);
    return true;
}

bool bridge_enqueue_hvac_change(const easytouch_change_t *c)
{
    js_hvac(c->zone, c->set_mode ? c->mode : -1, c->set_cool_sp ? c->cool_sp : -1,
            c->set_heat_sp ? c->heat_sp : -1);
    return true;
}

/* ------------------------------------------------- coach -> panel ------- */

static struct { bool known, on; uint8_t level; } s_light[256];
static struct { bool valid; uint8_t pct; } s_tank[256];

bool state_manager_bus_healthy(void)
{
    return true;
}

bool state_manager_get_tank(uint8_t instance, uint8_t *percent)
{
    *percent = s_tank[instance].pct;
    return s_tank[instance].valid;
}

void WEB(web_light)(int32_t instance, int32_t level, int32_t on)
{
    const uint8_t i = (uint8_t)instance;
    s_light[i].known = true;
    s_light[i].on = on != 0;
    s_light[i].level = (uint8_t)level;
    ui_on_status(i, (uint8_t)level, on != 0);
}

void WEB(web_tank)(int32_t instance, int32_t percent, int32_t valid)
{
    const uint8_t i = (uint8_t)instance;
    s_tank[i].valid = valid != 0;
    s_tank[i].pct = (uint8_t)percent;
    ui_on_tank_status(i, (uint8_t)percent, valid != 0);
}

void WEB(web_valve)(int32_t valve, int32_t position)
{
    const ui_valve_status_t v = { .valve = (uint8_t)valve, .position = (uint8_t)position };
    ui_on_valve_status(&v);
}

void WEB(web_battery)(int32_t slot, int32_t online, int32_t soc, float volts, float amps,
                      float temp_c)
{
    const ui_battery_pack_t p = {
        .slot = (uint8_t)slot, .online = online != 0, .soc_percent = (uint8_t)soc,
        .voltage_v = volts, .current_a = amps,
        .residual_ah = 3.0f * (float)soc, .full_capacity_ah = 300.0f,
        .temp_valid = true, .temp_min_c = temp_c, .temp_max_c = temp_c + 1.0f,
    };
    ui_on_battery_status(&p);
}

void WEB(web_shore)(int32_t lines, int32_t error, float v1, float a1, float v2, float a2)
{
    const ui_shore_power_t s = {
        .line_count = (uint8_t)lines, .error_code = (uint8_t)error, .frequency_hz = 60.0f,
        .volts = { v1, v2 }, .amps = { a1, a2 }, .watts = { v1 * a1, v2 * a2 },
    };
    ui_on_shore_power(&s);
}

void WEB(web_solar)(int32_t stage, float pv_volts, float pv_amps, float bat_volts)
{
    const ui_solar_status_t s = {
        .online = true, .charge_state = (uint8_t)stage, .battery_soc = 100,
        .battery_volts = bat_volts, .pv_volts = pv_volts, .pv_amps = pv_amps,
        .pv_watts = pv_volts * pv_amps, .temp_valid = true,
        .controller_temp_f = 90.0f + pv_amps * 2.0f, .battery_temp_f = 78.0f,
    };
    ui_on_solar_status(&s);
}

/* One zone at a time; the last one sends all three to the panel. */
void WEB(web_zone)(int32_t zone, int32_t mode, int32_t doing, int32_t inside, int32_t cool,
                   int32_t heat)
{
    static easytouch_status_t st;
    easytouch_zone_t *z = &st.zones[zone];
    z->present = true;
    z->mode = (uint8_t)mode;
    z->current_mode = (uint8_t)doing;
    z->inside_f = (int8_t)inside;
    z->cool_sp = (uint8_t)cool;
    z->heat_sp = (uint8_t)heat;
    z->cool_fan = z->heat_fan = z->auto_fan = EASYTOUCH_FAN_AUTO;
    z->fan_only = EASYTOUCH_FAN_LOW;
    st.zone_count = 3;
    st.present_mask = 0x07;
#if PANEL_HAS_THERMOSTAT
    if (zone == 2) {
        ui_on_hvac_status(&st, true);
    }
#endif
}

/* ------------------------------------------------------- display --------- */

#if PANEL_HAS_UPDATE_NET
/* A pretend services hub (#140 step 5): answers at once, repeats every 5 s. */
static bool s_hub_on;
static uint32_t s_hub_on_ms, s_hub_said_ms;

static void hub_say(void)
{
    const uint32_t left = 60u * 60000u - (s_ms - s_hub_on_ms);
    ui_on_update_net_state(s_hub_on, false, s_hub_on ? (uint16_t)((left + 59999u) / 60000u) : 0u);
    s_hub_said_ms = s_ms;
}

bool bridge_enqueue_update_net(bool on)
{
    s_hub_on = on;
    s_hub_on_ms = s_ms;
    hub_say();
    return true;
}

/* A pretend pairing window (#154): ADD waits 4 s for "the phone", shows a code,
 * and 8 s later the phone is paired; the result stays up 30 s. */
static uint8_t s_pair_state, s_pair_count;
static uint16_t s_pair_req;
static uint32_t s_pair_ms, s_pair_said_ms;

static void pair_say(void)
{
    const uint32_t d = s_ms - s_pair_ms;
    const uint8_t secs = (s_pair_state == 1u || s_pair_state == 2u) && d < 120000u
                             ? (uint8_t)((120000u - d + 999u) / 1000u) : 0u;
    ui_on_pair_state(s_pair_state, secs, s_pair_count, 6, s_pair_req,
                     s_pair_state == 2u ? 482915u : 0u);
    s_pair_said_ms = s_ms;
}

static void pair_tick(void)
{
    const uint32_t d = s_ms - s_pair_ms;
    if (s_pair_state == 1u && d >= 4000u) {
        s_pair_state = 2u;
    } else if (s_pair_state == 2u && d >= 12000u) {
        s_pair_state = 3u;
        s_pair_count++;
    } else if (s_pair_state >= 3u && d >= 42000u) {
        s_pair_state = 0u;
    }
    if (s_ms - s_pair_said_ms >= (s_pair_state != 0u ? 1000u : 5000u)) {
        pair_say();
    }
}

bool bridge_enqueue_pair(uint8_t action, uint16_t req)
{
    if (req != s_pair_req) {
        s_pair_req = req;
        s_pair_ms = s_ms;
        if (action == 1u) {
            s_pair_state = s_pair_count >= 6u ? 6u : 1u;
        } else if (action == 2u) {
            s_pair_state = 0u;
        } else if (action == 3u) {
            s_pair_count = 0u;
            s_pair_state = 0u;
        }
    }
    pair_say();
    return true;
}
#endif


static uint32_t tick_cb(void)
{
    return s_ms;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *a, uint8_t *px)
{
    (void)px;   /* DIRECT mode: it is s_fb */
    for (int32_t y = a->y1; y <= a->y2; y++) {
        for (int32_t x = a->x1; x <= a->x2; x++) {
            const uint32_t c = s_fb[y * W + x];
            s_rgba[y * W + x] = 0xff000000u | (c & 0xff00u) | (c & 0xffu) << 16 |
                                ((c >> 16) & 0xffu);
        }
    }
    js_blit(a->x1, a->y1, lv_area_get_width(a), lv_area_get_height(a));
    lv_display_flush_ready(disp);
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point = s_ptr;
    data->state = s_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

int32_t WEB(web_width)(void)
{
    return W;
}

int32_t WEB(web_height)(void)
{
    return H;
}

uint32_t *WEB(web_pixels)(void)
{
    return s_rgba;
}

void WEB(web_init)(void)
{
    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(d, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush_cb);
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_indev, read_cb);
    ui_init();
}

void WEB(web_frame)(int32_t elapsed_ms)
{
    s_ms += (uint32_t)elapsed_ms;
#if PANEL_HAS_UPDATE_NET
    if (s_ms - s_hub_said_ms >= 5000u) {
        hub_say();
    }
    pair_tick();
#endif
    lv_timer_handler();
}

void WEB(web_pointer)(int32_t x, int32_t y, int32_t down)
{
    s_ptr.x = x;
    s_ptr.y = y;
    s_down = down != 0;
}

/* The browser took the touch for scrolling: forget it without a click. */
void WEB(web_cancel)(void)
{
    s_down = false;
    lv_indev_reset(s_indev, NULL);
}

/* Peak LVGL memory in use, for checking against the real panel's limit. */
int32_t WEB(web_heap_peak)(void)
{
    lv_mem_monitor_t m;
    lv_mem_monitor(&m);
    return (int32_t)m.max_used;
}
