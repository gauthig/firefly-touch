idf_component_register(
    SRCS "hub_main.c" "hub_send.c" "hub_web.c" "hub_ble.c"
    INCLUDE_DIRS "."
    REQUIRES bt espnow_auth espnow_link fw_update app_update driver hal esp_http_server esp_netif esp_timer esp_wifi nvs_flash
)
