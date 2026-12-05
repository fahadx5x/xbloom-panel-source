idf_component_register(SRCS "src/board.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_driver_i2c esp_driver_gpio
                       PRIV_REQUIRES log)
