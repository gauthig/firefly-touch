# Pure C: the services hub's Bluetooth messages and the app-secret rules (#142, #154).
idf_component_register(
    SRCS "phone_link.c"
    INCLUDE_DIRS "include"
    REQUIRES espnow_auth
)
