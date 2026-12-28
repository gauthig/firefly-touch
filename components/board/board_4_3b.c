/*
 * Waveshare ESP32-S3-Touch-LCD-4.3B bring-up.
 *
 * ============================ MERGE POINT ============================
 * The RGB timing block, CH422G sequencing, and GT911 setup below follow
 * Waveshare's published ESP32-S3-Touch-LCD-4.3 demo. When bringing up
 * real hardware, diff this file against the current Waveshare 4.3B demo
 * release and merge any differences — especially:
 *   - esp_lcd_rgb_timing_t values (pclk, porches, pulse widths)
 *   - CH422G EXIO assignments and reset sequencing
 *   - GT911 I2C address selection (0x5D vs 0x14 depends on INT strap
 *     level during reset)
 * =====================================================================
 */
#include "board_4_3b.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/i2c_master.h"
#include "driver/twai.h"
#include "esp_check.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"

#include "ch422g.h"

static const char *TAG = "board_4_3b";

/*
 * LVGL task stack. 8 KiB is fine for lights and readouts. A climate screen has
 * a far deeper object tree and overflows it ("stack overflow in task
 * taskLVGL"), so components/board/CMakeLists.txt gives that panel 24 KiB in
 * PSRAM, which costs no internal RAM.
 */
#ifndef BOARD_LVGL_TASK_STACK
#define BOARD_LVGL_TASK_STACK 8192
#endif

static i2c_master_bus_handle_t s_i2c_bus;
static esp_lcd_panel_handle_t s_lcd_panel;
static esp_lcd_touch_handle_t s_touch;
static lv_display_t *s_lv_display;
static lv_indev_t *s_lv_touch_indev;

/* ---------------------------------------------------------------- I2C -- */

static esp_err_t i2c_bus_init(void)
{
    const i2c_master_bus_config_t cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_I2C_GPIO_SDA,
        .scl_io_num = BOARD_I2C_GPIO_SCL,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&cfg, &s_i2c_bus);
}

/* ------------------------------------------------------------ RGB LCD -- */

static esp_err_t rgb_panel_init(void)
{
    const esp_lcd_rgb_panel_config_t cfg = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        /* Timings from Waveshare's 4.3" demo (ST7262 800x480 panel).
         * MERGE POINT: verify against current Waveshare demo release. */
        .timings = {
            .pclk_hz = 16 * 1000 * 1000,
            .h_res = BOARD_LCD_H_RES,
            .v_res = BOARD_LCD_V_RES,
            .hsync_pulse_width = 4,
            .hsync_back_porch = 8,
            .hsync_front_porch = 8,
            .vsync_pulse_width = 4,
            .vsync_back_porch = 16,
            .vsync_front_porch = 16,
            .flags.pclk_active_neg = true,
        },
        .data_width = 16,
        .bits_per_pixel = 16,
        .num_fbs = 2,
        /* Bounce buffers in internal RAM smooth PSRAM bandwidth spikes. */
        .bounce_buffer_size_px = BOARD_LCD_H_RES * 10,
        .psram_trans_align = 64,
        .hsync_gpio_num = BOARD_LCD_GPIO_HSYNC,
        .vsync_gpio_num = BOARD_LCD_GPIO_VSYNC,
        .de_gpio_num = BOARD_LCD_GPIO_DE,
        .pclk_gpio_num = BOARD_LCD_GPIO_PCLK,
        .disp_gpio_num = -1,   /* DISP is driven via CH422G EXIO2 */
        .data_gpio_nums = {
            BOARD_LCD_GPIO_DATA0,  BOARD_LCD_GPIO_DATA1,  BOARD_LCD_GPIO_DATA2,
            BOARD_LCD_GPIO_DATA3,  BOARD_LCD_GPIO_DATA4,  BOARD_LCD_GPIO_DATA5,
            BOARD_LCD_GPIO_DATA6,  BOARD_LCD_GPIO_DATA7,  BOARD_LCD_GPIO_DATA8,
            BOARD_LCD_GPIO_DATA9,  BOARD_LCD_GPIO_DATA10, BOARD_LCD_GPIO_DATA11,
            BOARD_LCD_GPIO_DATA12, BOARD_LCD_GPIO_DATA13, BOARD_LCD_GPIO_DATA14,
            BOARD_LCD_GPIO_DATA15,
        },
        .flags.fb_in_psram = true,
    };

    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&cfg, &s_lcd_panel), TAG, "new rgb panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_lcd_panel), TAG, "panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_lcd_panel), TAG, "panel init");
    return ESP_OK;
}

/* -------------------------------------------------------------- Touch -- */

static esp_err_t touch_init(void)
{
    /* GT911 reset is wired through the CH422G. Address selection: INT level
     * during reset picks 0x5D vs 0x14; with INT left as input this lands on
     * the default 0x5D.
     * TODO(bench): if the GT911 doesn't ACK at 0x5D, set io_cfg.dev_addr =
     * ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP (0x14). */
    ESP_RETURN_ON_ERROR(ch422g_set_pin(BOARD_EXIO_TP_RST, false), TAG, "tp rst low");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(ch422g_set_pin(BOARD_EXIO_TP_RST, true), TAG, "tp rst high");
    vTaskDelay(pdMS_TO_TICKS(100));

    esp_lcd_panel_io_handle_t io = NULL;
    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
    io_cfg.scl_speed_hz = BOARD_I2C_FREQ_HZ;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(s_i2c_bus, &io_cfg, &io),
                        TAG, "gt911 panel io");

    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = BOARD_LCD_H_RES,
        .y_max = BOARD_LCD_V_RES,
        .rst_gpio_num = GPIO_NUM_NC,   /* handled via CH422G above */
        .int_gpio_num = BOARD_TOUCH_GPIO_INT,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0,
            .mirror_x = 0,
            .mirror_y = 0,
        },
    };
    return esp_lcd_touch_new_i2c_gt911(io, &tp_cfg, &s_touch);
}

/* --------------------------------------------------------- LVGL glue -- */

static esp_err_t lvgl_init(void)
{
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 4;
    port_cfg.task_stack = BOARD_LVGL_TASK_STACK;
    port_cfg.task_affinity = 1;   /* UI on core 1; protocol tasks own core 0 */
#ifdef BOARD_LVGL_TASK_STACK_PSRAM
    /* PSRAM stack: SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY + TASK_CREATE_ALLOW_EXT_MEM
     * are on, and the LVGL task never runs in ISR context, so this is safe. */
    port_cfg.task_stack_caps = MALLOC_CAP_SPIRAM;
#endif
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_cfg), TAG, "lvgl_port_init");

#if defined(BOARD_LVGL_PSRAM_POOL_KB) && BOARD_LVGL_PSRAM_POOL_KB > 0
    /* A second LVGL heap pool in PSRAM, so the internal one can be smaller and
     * the radio has internal RAM (#140 step 5) -- see components/board/
     * CMakeLists.txt. TLSF only accepts it if CONFIG_LV_MEM_POOL_EXPAND_SIZE
     * is at least this big, hence the compile-time check. */
    _Static_assert(LV_MEM_POOL_EXPAND_SIZE >= BOARD_LVGL_PSRAM_POOL_KB * 1024U,
                   "raise CONFIG_LV_MEM_POOL_EXPAND_SIZE_KILOBYTES to the PSRAM pool size");
    {
        const size_t sz = BOARD_LVGL_PSRAM_POOL_KB * 1024U;
        void *pool = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        ESP_RETURN_ON_FALSE(pool != NULL, ESP_ERR_NO_MEM, TAG, "LVGL PSRAM pool");
        lvgl_port_lock(0);
        const lv_mem_pool_t added = lv_mem_add_pool(pool, sz);
        lvgl_port_unlock();
        ESP_RETURN_ON_FALSE(added != NULL, ESP_FAIL, TAG, "lv_mem_add_pool refused");
        ESP_LOGI(TAG, "LVGL heap: +%u KiB pool in PSRAM", (unsigned)BOARD_LVGL_PSRAM_POOL_KB);
    }
#endif

    const lvgl_port_display_cfg_t disp_cfg = {
        .panel_handle = s_lcd_panel,
        .buffer_size = BOARD_LCD_H_RES * BOARD_LCD_V_RES,
        .double_buffer = true,
        .hres = BOARD_LCD_H_RES,
        .vres = BOARD_LCD_V_RES,
        .monochrome = false,
        .rotation = {
            .swap_xy = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = {
            .buff_dma = false,
            .buff_spiram = true,
            .swap_bytes = false,
            /* sw_rotate uses CPU rotation (esp_lvgl_port allocates a
             * dedicated rotation scratch buffer whenever this is set,
             * independent of avoid_tearing/full_refresh) to transpose the
             * 480x800 portrait LVGL frame to the 800x480 physical
             * scan-line layout, per dirty region, at normal partial-render
             * flush time.
             *
             * Do NOT set full_refresh here: in esp_lvgl_port's lvgl9 RGB
             * flush path, full_refresh (and direct_mode) waits on
             * disp_ctx->trans_sem, which is only created when avoid_tearing
             * is true. avoid_tearing can't be combined with sw_rotate on
             * RGB panels (it hands LVGL the physical PSRAM framebuffers,
             * leaving no room for rotation), so full_refresh + sw_rotate
             * together waits on a NULL semaphore and asserts on the very
             * first flush (assert failed: xQueueSemaphoreTake, immediately
             * after "display up" in the boot log — verified on hardware).
             * Partial-render mode (the default when both flags are unset)
             * doesn't touch trans_sem at all, and bb_mode below already
             * covers tear-free output without avoid_tearing's PSRAM
             * double-framebuffer scheme. */
            .sw_rotate = true,
        },
    };
    const lvgl_port_display_rgb_cfg_t rgb_cfg = {
        .flags = {
            .bb_mode = true,
            .avoid_tearing = false,
        },
    };
    s_lv_display = lvgl_port_add_disp_rgb(&disp_cfg, &rgb_cfg);
    ESP_RETURN_ON_FALSE(s_lv_display != NULL, ESP_FAIL, TAG, "add display");

    /* Portrait orientation: 90° CW rotation.
     * LVGL9 automatically applies the inverse transform to touch-indev
     * coordinates when a display is rotated, so no GT911 flag changes
     * are needed.  To flip to 270° CCW instead, change to
     * LV_DISPLAY_ROTATION_270 and reflash. */
    lvgl_port_lock(0);
    lv_display_set_rotation(s_lv_display, LV_DISPLAY_ROTATION_90);
    lvgl_port_unlock();

    const lvgl_port_touch_cfg_t touch_cfg = {
        .disp = s_lv_display,
        .handle = s_touch,
    };
    s_lv_touch_indev = lvgl_port_add_touch(&touch_cfg);
    ESP_RETURN_ON_FALSE(s_lv_touch_indev != NULL, ESP_FAIL, TAG, "add touch");
    return ESP_OK;
}

/* ---------------------------------------------------------------- API -- */

esp_err_t board_display_init(void)
{
    ESP_RETURN_ON_ERROR(i2c_bus_init(), TAG, "i2c");
    ESP_RETURN_ON_ERROR(ch422g_init(s_i2c_bus), TAG, "ch422g");

    /* Panel reset + backlight sequencing (per Waveshare demo). */
    ESP_RETURN_ON_ERROR(ch422g_set_pin(BOARD_EXIO_LCD_RST, false), TAG, "lcd rst low");
    vTaskDelay(pdMS_TO_TICKS(20));
    ESP_RETURN_ON_ERROR(ch422g_set_pin(BOARD_EXIO_LCD_RST, true), TAG, "lcd rst high");
    vTaskDelay(pdMS_TO_TICKS(20));

    ESP_RETURN_ON_ERROR(rgb_panel_init(), TAG, "rgb panel");
    ESP_RETURN_ON_ERROR(touch_init(), TAG, "touch");
    ESP_RETURN_ON_ERROR(lvgl_init(), TAG, "lvgl");

    ESP_RETURN_ON_ERROR(board_backlight_set_percent(100), TAG, "backlight");
    /* Same measurement board_lcd7b.c logs, so every panel's memory footprint
     * is captured the same way at flash time (docs/FLASHING.md's per-device
     * checklist feeds docs/SYSTEM.md's memory-budget tables from this line). */
    ESP_LOGI(TAG, "heap free after display init: internal %u B, PSRAM %u B",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    ESP_LOGI(TAG, "display up: 800x480 RGB565, GT911 touch, LVGL on core 1");
    return ESP_OK;
}

lv_display_t *board_get_display(void)
{
    return s_lv_display;
}

lv_indev_t *board_get_touch_indev(void)
{
    return s_lv_touch_indev;
}

esp_err_t board_backlight_set_percent(uint8_t percent)
{
    /* CH422G EXIO2 is on/off only — see header for the PWM TODO. */
    return ch422g_set_pin(BOARD_EXIO_DISP, percent > 0);
}

esp_err_t board_twai_init(void)
{
    twai_general_config_t g_cfg = TWAI_GENERAL_CONFIG_DEFAULT(
        BOARD_TWAI_TX_GPIO, BOARD_TWAI_RX_GPIO, TWAI_MODE_NORMAL);
    g_cfg.rx_queue_len = 32;
    g_cfg.tx_queue_len = 8;

    /* RV-C runs at 250 kbps. */
    const twai_timing_config_t t_cfg = TWAI_TIMING_CONFIG_250KBITS();
    /* Accept everything: DGN filtering happens in software so the sniffer
     * build can log the whole bus. */
    const twai_filter_config_t f_cfg = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    ESP_RETURN_ON_ERROR(twai_driver_install(&g_cfg, &t_cfg, &f_cfg), TAG, "twai install");
    ESP_RETURN_ON_ERROR(twai_start(), TAG, "twai start");
    ESP_LOGI(TAG, "TWAI up at 250 kbps on TX=%d RX=%d",
             BOARD_TWAI_TX_GPIO, BOARD_TWAI_RX_GPIO);
    return ESP_OK;
}
