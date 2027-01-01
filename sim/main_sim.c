/*
 * main_sim — LVGL PC simulator entry point.
 *
 * Default: opens an SDL window rendering the selected panel with the real UI
 * code; mouse = touch (click, click-and-hold to ramp).
 *
 * WINDOW SIZE MATCHES THE PANEL'S LOGICAL RESOLUTION, WHICH IS NOT ALWAYS
 * ITS PHYSICAL ONE:
 *
 *   - 4.3B panels are physically 800x480 but run rotated 90 degrees
 *     (board_4_3b.c sets sw_rotate + ROTATION_90), so all layout code sees
 *     480x800 portrait. build_screen() sizes itself off
 *     lv_display_get_vertical_resolution() for exactly this reason.
 *   - The Waveshare 7B (main_cabinet) runs unrotated, so its logical
 *     resolution IS 1024x600 landscape.
 *
 * Previewing the wrong one shows a screen the hardware never displays, which
 * is worse than useless for judging a layout. The window is sized from
 * PANEL_LOGICAL_W/H (panel header, else the portrait default in
 * panel_config.h); matching the logical geometry means no rotation is
 * needed on the sim side either way.
 *
 * `--shot <file.bmp> [section:<LABEL>,<LABEL>,...]`: headless. Taps the named
 * buttons in order, lets real time run briefly so the timers fire, saves one
 * BMP and exits. A step "@<ms>" waits that long.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL2/SDL.h>

#include "lvgl.h"
#include "panel_config.h"
#include "ui.h"

/* Logical geometry of the panel being previewed -- see the file header.
 * PANEL_LOGICAL_W/H comes from the panel header or panel_config.h's
 * portrait default. main_cabinet (Waveshare 7B) is 1024x600. */
#define SIM_W PANEL_LOGICAL_W
#define SIM_H PANEL_LOGICAL_H

void sim_seed_demo_state(void);

static uint32_t tick_cb(void)
{
    return SDL_GetTicks();
}

/* ------------------------------------------------ headless screenshot -- */

/*
 * Headless rendering target. Deliberately a FULL-size XRGB8888 framebuffer
 * that LVGL draws straight into, rather than lv_snapshot_take() on the
 * active screen: a snapshot only walks one object tree, so it silently
 * misses everything on lv_layer_top() -- the idle-dim overlay, for one. Rendering the display for real and reading
 * back its framebuffer captures exactly what the panel would show.
 */
#define HEADLESS_W SIM_W
#define HEADLESS_H SIM_H
/* Up to 1024*600*4 = ~2.4 MB of static BSS for the 7B; trivial on a PC. */
static uint8_t s_headless_fb[HEADLESS_W * HEADLESS_H * 4];

static void headless_flush_cb(lv_display_t *disp, const lv_area_t *area,
                              uint8_t *px_map)
{
    (void)area;
    (void)px_map;   /* px_map IS s_headless_fb in RENDER_MODE_FULL */
    lv_display_flush_ready(disp);
}

/* `data` is XRGB8888, top row first; BMP rows are bottom-up. */
static int write_bmp24(const char *path, const uint8_t *data,
                       uint32_t w, uint32_t h, uint32_t stride)
{
    const uint32_t row = (w * 3 + 3) & ~3u;
    const uint32_t data_size = row * h;
    const uint32_t file_size = 54 + data_size;

    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return -1;
    }

    uint8_t hdr[54] = { 'B', 'M' };
    memcpy(&hdr[2], &file_size, 4);
    hdr[10] = 54;                       /* pixel data offset */
    hdr[14] = 40;                       /* BITMAPINFOHEADER */
    memcpy(&hdr[18], &w, 4);
    memcpy(&hdr[22], &h, 4);
    hdr[26] = 1;                        /* planes */
    hdr[28] = 24;                       /* bpp */
    memcpy(&hdr[34], &data_size, 4);
    fwrite(hdr, 1, sizeof(hdr), f);

    /* XRGB8888 in memory is B,G,R,X -- the same channel order BMP wants. */
    for (int32_t y = (int32_t)h - 1; y >= 0; y--) {
        const uint8_t *src = data + (uint32_t)y * stride;
        uint8_t pad[4] = { 0 };
        for (uint32_t x = 0; x < w; x++) {
            fwrite(&src[x * 4], 1, 3, f);
        }
        fwrite(pad, 1, row - w * 3, f);
    }
    fclose(f);
    return 0;
}

/*
 * Scripted pointer input device.
 *
 * Sending LV_EVENT_SHORT_CLICKED straight to a widget (which this harness
 * used to do) exercises the handler but NOT LVGL's input plumbing -- no
 * hit-testing, no indev state machine, no press/release lifecycle. A whole
 * class of bug lives in exactly that gap: a battery detail popup
 * opened once and then refused to reopen on real hardware, while scripted
 * events toggled it perfectly. Driving a real indev reproduces it.
 */
static lv_point_t s_ptr;
static bool       s_ptr_pressed;

static void scripted_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point = s_ptr;
    data->state = s_ptr_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void pump(int iterations)
{
    for (int i = 0; i < iterations; i++) {
        lv_timer_handler();
        SDL_Delay(20);
    }
}

/*
 * A real press-and-release at (x, y). Default hold is well under LVGL's
 * 400 ms long-press threshold, so it registers as a short click.
 *
 * SIM_TAP_HOLD_MS overrides the hold time -- set it above 400 to emulate a
 * deliberate finger press, which is a genuinely different code path:
 * LV_EVENT_SHORT_CLICKED is NOT sent once a press crosses the long-press
 * threshold, only LV_EVENT_CLICKED. Any widget that listens solely for
 * SHORT_CLICKED silently ignores a slow tap.
 */
static int s_next_hold_ms = -1;   /* one step's "hold<ms>:" prefix */

static void tap_at(int32_t x, int32_t y)
{
    static int default_hold_ms = -1;
    if (default_hold_ms < 0) {
        const char *env = getenv("SIM_TAP_HOLD_MS");
        default_hold_ms = (env != NULL) ? atoi(env) : 80;
    }
    const int hold_ms = s_next_hold_ms >= 0 ? s_next_hold_ms : default_hold_ms;
    s_next_hold_ms = -1;

    s_ptr.x = x;
    s_ptr.y = y;
    s_ptr_pressed = true;
    pump((hold_ms / 20) + 1);
    s_ptr_pressed = false;
    pump(6);
}

/* Recursively finds the widget whose direct child label matches `text`;
 * "~text" matches any label containing it. */
static lv_obj_t *find_button_labeled(lv_obj_t *obj, const char *text)
{
    const bool part = text[0] == '~';
    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *child = lv_obj_get_child(obj, i);
        /* Clickable parents only: main_cabinet's dashboard has card titles
         * ("TANKS", "CLIMATE") that read the same as its tiles. */
        if (lv_obj_check_type(child, &lv_label_class) &&
            (part ? strstr(lv_label_get_text(child), text + 1) != NULL
                  : strcmp(lv_label_get_text(child), text) == 0) &&
            lv_obj_has_flag(obj, LV_OBJ_FLAG_CLICKABLE)) {
            return obj;
        }
        lv_obj_t *found = find_button_labeled(child, text);
        if (found != NULL) {
            return found;
        }
    }
    return NULL;
}

/* Taps the centre of the widget carrying `text`, through the real indev. */
static bool click_button_labeled(lv_obj_t *root, const char *text)
{
    lv_obj_t *target = find_button_labeled(root, text);
    if (target == NULL) {
        return false;
    }
    lv_obj_update_layout(target);
    lv_area_t a;
    lv_obj_get_coords(target, &a);
    tap_at((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2);
    return true;
}

static int run_screenshot(const char *path, const char *section)
{
    lv_display_t *disp = lv_display_create(HEADLESS_W, HEADLESS_H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(disp, s_headless_fb, NULL, sizeof(s_headless_fb),
                           LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, headless_flush_cb);

    /* Real input device, so scripted taps go through hit-testing and the
     * indev state machine exactly as a finger would. */
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, scripted_read_cb);
    lv_indev_set_display(indev, disp);

    ui_init();
    sim_seed_demo_state();

    if (section != NULL) {
        /* Comma-separated for a SEQUENCE of taps: reaching a control inside
         * a section means opening that section first, since a hidden widget
         * cannot be hit-tested. e.g. "TANKS,GREY CLOSED". A step "@<ms>"
         * lets that much real time pass, for controls with a time rule:
         * "TANKS,@1500,OPEN,@600,TAP AGAIN\nTO OPEN". */
        char buf[1024];
        snprintf(buf, sizeof(buf), "%s", section);
        for (char *label = strtok(buf, ","); label != NULL;
             label = strtok(NULL, ",")) {
            /* Symbol glyphs don't survive a Windows command line. */
            if (strcmp(label, "+") == 0) {
                label = LV_SYMBOL_PLUS;
            }
            /* "hold<ms>:LABEL" presses that long, e.g. hold2500:~v2. */
            if (strncmp(label, "hold", 4) == 0 && strchr(label, ':') != NULL) {
                s_next_hold_ms = atoi(label + 4);
                label = strchr(label, ':') + 1;
            }
            if (label[0] == '@') {
                for (int ms = atoi(label + 1); ms > 0; ms -= 20) {
                    lv_timer_handler();
                    SDL_Delay(20);
                }
                continue;
            }
            lv_timer_handler();   /* let the previous tap's screen appear */
            /* Popups on the top layer first (only visible ones can be hit). */
            lv_obj_t *top = lv_layer_top();
            lv_obj_t *hit = find_button_labeled(top, label);
            if (hit != NULL && lv_obj_is_visible(hit) && click_button_labeled(top, label)) {
                continue;
            }
            if (!click_button_labeled(lv_screen_active(), label)) {
                fprintf(stderr, "[sim] no button labeled \"%s\" on this panel\n",
                        label);
            }
        }
    }

    /* Run real time forward so the tank/battery-status timers (500 ms /
     * 1000 ms) and the wave-gauge animation timer (100 ms) all get to fire
     * at least once, with margin -- 40 * 50 ms = ~2 s. */
    for (int i = 0; i < 40; i++) {
        lv_timer_handler();
        SDL_Delay(50);
    }
    lv_refr_now(disp);

    const int rc = write_bmp24(path, s_headless_fb, HEADLESS_W, HEADLESS_H,
                               HEADLESS_W * 4);
    if (rc != 0) {
        fprintf(stderr, "could not write %s\n", path);
        return 1;
    }
    printf("[sim] wrote %s\n", path);
    return 0;
}

/* -------------------------------------------------------- interactive -- */

static int run_window(void)
{
    lv_display_t *disp = lv_sdl_window_create(SIM_W, SIM_H);
    lv_sdl_window_set_title(disp, "firefly-touch simulator");
    lv_sdl_mouse_create();

    ui_init();
    sim_seed_demo_state();

    printf("[sim] click = tap/toggle, click-and-hold = ramp, close window to exit\n");
    while (lv_display_get_next(NULL) != NULL) {   /* window close deletes the display */
        const uint32_t wait = lv_timer_handler();
        SDL_Delay(wait > 10 ? 10 : (wait < 1 ? 1 : wait));
    }
    return 0;
}

int main(int argc, char **argv)
{
    SDL_SetMainReady();
    lv_init();
    lv_tick_set_cb(tick_cb);

    if (argc >= 3 && strcmp(argv[1], "--shot") == 0) {
        const char *section = NULL;
        if (argc >= 4 && strncmp(argv[3], "section:", 8) == 0) {
            section = argv[3] + 8;
        }
        return run_screenshot(argv[2], section);
    }
    return run_window();
}
