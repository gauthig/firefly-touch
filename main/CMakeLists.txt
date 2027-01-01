idf_component_register(
    SRCS "main.c" "twai_tasks.c" "state_manager.c" "bridge_tx.c" "ui/ui.c" "ui/ui_dashboard.c" "ui/ui_sections.c"
         "ui/climate_logic.c" "ui/coach_lights.c" "ui/font_digits_64.c" "ui/font_digits_96.c"
         "ui/ui_plan.c" "ui/ui_tabs.c" "ui/ui_valve_card.c" "ui/valve_tap.c" "ui/update_net.c" "ui/phone_pair.c" "ui/ui_update_net.c"
         "bus_survey_task.c" "dgn_rx.c" "dgn_convert.c"
    INCLUDE_DIRS "." "ui" "${CMAKE_SOURCE_DIR}/panels"
    REQUIRES rvc_protocol board ui_common espnow_link jbd_bms renogy_solar easytouch driver
             bus_survey can_recovery esp_timer firefly_dgn fw_receiver fw_update espnow_auth
)

# PANEL is the root-level cache variable (idf.py -DPANEL=<name>).
target_compile_definitions(${COMPONENT_LIB} PRIVATE PANEL_CONFIG_HEADER="${PANEL}.h")
