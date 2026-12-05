idf_component_register(SRCS "src/touch.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_i2c xbp_display
                       PRIV_REQUIRES esp_timer log esp_lcd espressif__esp_lcd_touch_gt911)
