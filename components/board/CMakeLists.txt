# One component, one board compiled.
#
# The board is chosen by BOARD, which the root CMakeLists.txt derives from
# PANEL. Only the SOURCE selection is conditional here -- REQUIRES is a
# constant list -- and that is deliberate:
#
#   ESP-IDF resolves the component dependency graph in an "early expansion"
#   pass that runs this file BEFORE the project's variables exist. Anything
#   conditional on BOARD is therefore evaluated with BOARD unset during that
#   pass. An earlier attempt used two components that each registered empty
#   unless selected; the effect was that every REQUIRES silently evaluated to
#   nothing, and the build failed with "board.h: No such file" while the
#   CMake looked correct. SRCS and INCLUDE_DIRS are read in the real pass,
#   where BOARD is set, so switching sources this way is safe.
if(BOARD STREQUAL "lcd7b")
    set(board_src "board_lcd7b.c")
else()
    set(board_src "board_4_3b.c")
endif()

idf_component_register(
    SRCS "${board_src}"
    INCLUDE_DIRS "include"
    # Constant list on purpose -- see the note above. ch422g is the 4.3B's
    # IO expander; ws_io_expander is the 7B's (a different chip).
    # Whichever board is compiled links only the one it #includes; the other
    # is dead-stripped.
    REQUIRES driver esp_lcd ch422g ws_io_expander
)

# Picks which header include/board.h forwards to. PUBLIC so dependents (main,
# which includes board.h) see it too.
if(BOARD STREQUAL "lcd7b")
    target_compile_definitions(${COMPONENT_LIB} PUBLIC BOARD_LCD7B=1)
endif()

# The climate screen is the deepest object tree in the project and overflows the
# default 8 KiB LVGL task stack while rendering, which the watchdog turns into a
# reboot. Every panel that has one needs a bigger stack.
#
# bedroom_remote (4.3B): in PSRAM, which costs no internal RAM.
if(PANEL STREQUAL "bedroom_remote")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        BOARD_LVGL_TASK_STACK=24576
        BOARD_LVGL_TASK_STACK_PSRAM=1
        BOARD_LVGL_PSRAM_POOL_KB=128)   # with a 64 KiB internal pool, as mid_coach below (#140)
endif()

# mid_coach and bedroom_remote (4.3B): the radio is on for remote updates (#140 step 5) and needs
# internal RAM, so LVGL's internal pool is cut to 64 KiB
# (panels/sdkconfig.mid_coach.defaults) and a 128 KiB pool in PSRAM is added.
if(PANEL STREQUAL "mid_coach")   # bedroom_remote sets its pool above
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        BOARD_LVGL_PSRAM_POOL_KB=128)
endif()

# main_cabinet (7B): plain internal stack -- it has ~125 KiB free internal DRAM, and an internal stack renders faster than
# a PSRAM one.
# It also gets a second LVGL heap pool in PSRAM (#119): the home dashboard +
# floor-plan screens peak at ~205 KiB of LVGL heap (simulator, builtin
# allocator), well past the 128 KiB internal pool, and an exhausted pool hangs
# the renderer rather than failing. The pool size must not exceed
# CONFIG_LV_MEM_POOL_EXPAND_SIZE_KILOBYTES (panels/sdkconfig.main_cabinet.defaults),
# which is what sizes TLSF to accept it.
if(PANEL STREQUAL "main_cabinet")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        BOARD_LVGL_TASK_STACK=24576
        BOARD_LVGL_PSRAM_POOL_KB=192)
endif()
