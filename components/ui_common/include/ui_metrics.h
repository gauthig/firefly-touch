/*
 * ui_metrics — pixel sizes and fonts of the shared widgets, in two variants:
 * the 7B's 1024x600, and the 4.3B panels.
 *
 * UI_METRICS_LARGE is set by components/ui_common/CMakeLists.txt when BOARD is
 * "lcd7b", and by sim/CMakeLists.txt and sim/web/build.py for main_cabinet.
 */
#pragma once

#include "lvgl.h"

#if defined(UI_METRICS_LARGE)

/* ===================================================================== *
 *  Waveshare ESP32-S3-Touch-LCD-7B — 1024x600 landscape (main_cabinet)   *
 * ===================================================================== */

/* --- fonts --- */
#define UI_FONT_STATUSBAR         (&lv_font_montserrat_20)
#define UI_FONT_BTN               (&lv_font_montserrat_24)
#define UI_FONT_TANK_PCT          (&lv_font_montserrat_32)

/* Long grid-button labels ("BEDROOM CEILING") wrap rather than clip at the
 * bigger font; harmless for short ones. */
#define UI_BTN_LABEL_WRAP         1

/* --- chrome (main/ui/ui.c) --- */
#define UI_STATUSBAR_H            44
#define UI_STATUSBAR_PAD_HOR      20

/* --- cards (ui_theme.c) --- */
#define UI_CARD_RADIUS            14
#define UI_CARD_PAD              10

/* --- dimmer button (ui_dimmer_button.c) --- */
#define UI_BTN_PAD_ROW           4
#define UI_DIMMER_BAR_W        150
#define UI_DIMMER_BAR_H          7

/* --- tank wave gauge (ui_tank_wave.c) --- */
#define UI_TANK_WAVE_AMP         8
#define UI_TANK_WAVE_STEP        8
#define UI_TANK_WAVE_MAX_PTS    48
#define UI_TANK_WAVE_ANIMATE     0   /* static: full_refresh RGB blinks on per-frame redraws */
#define UI_TANK_GLASS_W        200
#define UI_TANK_GLASS_H        300
#define UI_TANK_GLASS_BORDER     3
#define UI_TANK_GLASS_RADIUS    18
#define UI_TANK_PCT_OFS          8

#else /* -------------------------------------- 4.3B, 480x800 portrait -- */

#define UI_FONT_STATUSBAR         (&lv_font_montserrat_16)
#define UI_FONT_BTN               (&lv_font_montserrat_20)
#define UI_FONT_TANK_PCT          (&lv_font_montserrat_20)

#define UI_BTN_LABEL_WRAP         0

#define UI_STATUSBAR_H           36
#define UI_STATUSBAR_PAD_HOR     14

#define UI_CARD_RADIUS          10
#define UI_CARD_PAD              6

#define UI_BTN_PAD_ROW           2
#define UI_DIMMER_BAR_W         90
#define UI_DIMMER_BAR_H          5

#define UI_TANK_WAVE_AMP         4
#define UI_TANK_WAVE_STEP        6
#define UI_TANK_WAVE_MAX_PTS    32
#define UI_TANK_WAVE_ANIMATE     1
#define UI_TANK_GLASS_W         90
#define UI_TANK_GLASS_H         90
#define UI_TANK_GLASS_BORDER     2
#define UI_TANK_GLASS_RADIUS    12
#define UI_TANK_PCT_OFS          4

#endif /* UI_METRICS_LARGE */
