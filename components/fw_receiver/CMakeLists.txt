idf_component_register(
    SRCS "fw_receiver.c"
    INCLUDE_DIRS "include"
    REQUIRES fw_update espnow_auth espnow_link app_update esp_timer nvs_flash
)
