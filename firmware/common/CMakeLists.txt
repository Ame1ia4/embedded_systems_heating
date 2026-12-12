idf_component_register(SRCS "mqtt_transport.c"
                       INCLUDE_DIRS "."
                       REQUIRES cjson esp_event esp_hw_support esp_netif esp_timer esp_wifi mqtt nvs_flash)
