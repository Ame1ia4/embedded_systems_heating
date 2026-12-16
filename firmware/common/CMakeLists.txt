idf_component_register(SRCS "wifi_connect.c"
                            "mqtt/mqtt_transport.c" "mqtt/heating_protocol.c"
                            "http/ota_update.c" "http/fw_version.c"
                       INCLUDE_DIRS "." "mqtt" "http"
                       REQUIRES app_update esp_app_format esp_event esp_http_client
                                esp_https_ota esp_hw_support esp_netif esp_timer
                                esp_wifi mqtt nvs_flash)
