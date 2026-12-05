# B2 (N5a): Wi-Fi station and SNTP clock. Credentials only in NVS namespace xbpn_net (never logged, never committed).
idf_component_register(SRCS "src/net.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_core
                       PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_timer log heap lwip)
