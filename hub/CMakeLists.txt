#
# firefly-hub — the services hub (#140): remote firmware updates first, later a
# phone-app link and timers. Keeps that work off the busy gateway.
#
# A SEPARATE ESP-IDF project, like gateway/ and valves/: headless, its own chip
# config, and it pulls shared components individually rather than pointing at
# components/ (which would drag board, ui_common and LVGL into the build).
#
# Hardware: Waveshare ESP32-S3-RS485-CAN, the gateway's board (8 MB octal PSRAM,
# 16 MB flash, native USB-Serial/JTAG). Index 6 / 0x86 in panels/REGISTRY.md;
# on the RV-C bus since #152 (the phone app, #142).
#
# Build:
#   idf.py -C hub -B hub/build set-target esp32s3     # once
#   idf.py -C hub -B hub/build build
#   idf.py -C hub -B hub/build -p COMx flash
#
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/espnow_auth"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/espnow_link"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/fw_update"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/rvc_protocol"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/can_recovery"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/firefly_dgn"
    "${CMAKE_CURRENT_SOURCE_DIR}/../components/phone_link"
)

include(${CMAKE_CURRENT_SOURCE_DIR}/../tools/firefly_version.cmake)
firefly_project_ver(hub
    "${CMAKE_CURRENT_SOURCE_DIR}/main/hub.h" HUB_FW_MAJOR
    "${CMAKE_CURRENT_SOURCE_DIR}/main/hub.h" HUB_FW_MINOR)

# This coach's key, passwords and addresses (#148): secrets.local.defaults.
include(${CMAKE_CURRENT_SOURCE_DIR}/../tools/firefly_secrets.cmake)
firefly_secrets()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(firefly_hub)
