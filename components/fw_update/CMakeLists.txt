# Pure C: the rules for remote firmware updates through the services hub (#140).
idf_component_register(
    SRCS "fw_update.c"
    INCLUDE_DIRS "include"
    REQUIRES espnow_auth
)
