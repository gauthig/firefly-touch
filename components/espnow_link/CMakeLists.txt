idf_component_register(
    SRCS "espnow_link.c"
    INCLUDE_DIRS "include"
    REQUIRES rvc_protocol espnow_auth esp_wifi esp_event esp_netif esp_timer nvs_flash
)
