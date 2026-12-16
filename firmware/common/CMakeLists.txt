idf_component_register(SRCS "wifi_connect.c" "mqtt_transport.c" "heating_protocol.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_event esp_hw_support esp_netif esp_timer esp_wifi mqtt nvs_flash)
