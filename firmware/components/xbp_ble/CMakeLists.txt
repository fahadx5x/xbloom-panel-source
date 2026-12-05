# N4 (B1): BLE transport for the machine controller (NimBLE central, on demand). Not used with the real machine
# before B02; see include/xbp/ble_link.hpp.
idf_component_register(SRCS "src/ble_link.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_machine
                       PRIV_REQUIRES bt esp_timer heap log)
