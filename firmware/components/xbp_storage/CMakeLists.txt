# N3 storage: the LittleFS mount (never formatted, except a blank partition on a new panel: ADR-038) and the
# library service (ADR-014).
idf_component_register(SRCS "src/storage.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_library
                       PRIV_REQUIRES joltwallet__littlefs esp_partition esp_timer log heap xbp_core)
