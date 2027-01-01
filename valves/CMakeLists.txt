#
# firefly-valves — headless dump-valve relay controller.
#
# A SEPARATE ESP-IDF project from the panel firmware at the repo root:
#   1. It is not a panel. No display, no touch, no button grid, no RV-C
#      source address — none of panels/*.h applies to it.
#   2. It pulls shared components individually rather than pointing at
#      components/ as a whole: that would drag board and ui_common (and
#      therefore LVGL) into a build that has no display at all.
#
# The board is an ESP32-S3 with 16 MB flash and 8 MB PSRAM, like the panels.
#
# espnow_link (and its own rvc_protocol dependency, for the shared
# id-pack/dimmer-cmd types it still references even though this project
# never sends a dimmer command) receives real valve command/position frames
# -- see valve_drive.c.
#
# Build:
#   idf.py -C valves -B valves/build set-target esp32s3
#   idf.py -C valves -B valves/build build
#   idf.py -C valves -B valves/build -p COM20 flash monitor
#
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/espnow_auth"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/espnow_link"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/rvc_protocol"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/valve_control"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/valve_relay"
)

# This coach's key, passwords and addresses (#148): secrets.local.defaults.
include(${CMAKE_CURRENT_SOURCE_DIR}/../tools/firefly_secrets.cmake)
firefly_secrets()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(firefly_valves)
