idf_component_register(SRCS "src/display.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_core esp_lcd lvgl__lvgl
                       PRIV_REQUIRES esp_timer log heap)
