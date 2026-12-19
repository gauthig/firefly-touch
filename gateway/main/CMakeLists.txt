idf_component_register(
    SRCS "gateway_main.c" "gw_can.c" "gw_publish.c"
    INCLUDE_DIRS "."
    REQUIRES ble_host bus_survey can_recovery rvc_protocol firefly_dgn easytouch espnow_auth espnow_link hughes_watchdog jbd_bms renogy_solar bt driver esp_timer nvs_flash spi_flash
)
