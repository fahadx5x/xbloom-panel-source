set(embed "")
idf_component_register(SRCS "app_main.cpp" "machine_service.cpp" "manual_service.cpp" "panel_services.cpp" "plan_service.cpp" "account_service.cpp" "ui_job.cpp" "ota_service.cpp"
                       PRIV_REQUIRES xbp_core xbp_board xbp_display xbp_touch xbp_diag xbp_ui xbp_text xbp_library xbp_storage
                                     xbp_machine xbp_net xbp_sched xbp_account xbp_ble xbp_ota app_update esp-tls lwip esp_app_format esp_timer log heap esp_http_client
                                     mbedtls nvs_flash esp_hw_support)
