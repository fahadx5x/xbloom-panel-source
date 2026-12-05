# Portable core: no ESP-IDF, LVGL or hardware dependencies. Also built by the host tests (tests/host).
idf_component_register(SRCS "src/service.cpp" "src/settings.cpp"
                       INCLUDE_DIRS "include")
