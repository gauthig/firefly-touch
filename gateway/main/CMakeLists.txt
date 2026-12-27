idf_component_register(
    SRCS "gateway_main.c" "gw_can.c" "gw_cargo.c" "gw_publish.c" "gw_valve.c"
    INCLUDE_DIRS "."
    REQUIRES ble_host bus_survey can_recovery rvc_protocol firefly_dgn easytouch espnow_auth espnow_link fw_receiver fw_update hughes_watchdog jbd_bms light_timer renogy_solar valve_relay bt driver esp_timer nvs_flash spi_flash
)
