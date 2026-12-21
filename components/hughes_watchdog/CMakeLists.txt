idf_component_register(
    SRCS "hughes_wd_protocol.c" "hughes_wd_client.c"
    INCLUDE_DIRS "include"
    REQUIRES ble_host bt esp_timer
)
