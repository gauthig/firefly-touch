idf_component_register(
    SRCS "valves_main.c" "valve_drive.c"
    INCLUDE_DIRS "."
    REQUIRES valve_control valve_relay driver espnow_link
)
