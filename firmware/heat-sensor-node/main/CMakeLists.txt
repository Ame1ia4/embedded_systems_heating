idf_component_register(SRCS "app_main.c" "temp_sensor.c"
                       INCLUDE_DIRS "."
                       REQUIRES common esp_adc freertos)
