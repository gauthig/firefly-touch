/*
 * lv_conf.h for the browser simulator. Same colours and fonts as the firmware,
 * LVGL's own allocator and string functions (there is no libc here), and the
 * same amount of LVGL memory as the real panel: LV_MEM_SIZE comes from
 * build.py. Running out stops the page rather than hanging it.
 */
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16
#define LV_USE_STDLIB_MALLOC  LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_STRING  LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_BUILTIN
#define LV_ASSERT_HANDLER __builtin_trap();

#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_MONTSERRAT_48 1

#define LV_USE_LOG 0

#endif /* LV_CONF_H */
