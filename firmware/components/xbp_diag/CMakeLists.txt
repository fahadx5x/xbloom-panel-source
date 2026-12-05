idf_component_register(SRCS "src/diag.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_display
                       PRIV_REQUIRES xbp_core xbp_board xbp_touch xbp_ui xbp_storage xbp_library xbp_ble xbp_net esp_driver_uart esp_timer log heap esp_rom)
