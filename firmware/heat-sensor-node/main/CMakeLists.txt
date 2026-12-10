idf_component_register(SRCS "app_main.c" "temp_sensor.c" "temp_sensor_task.c"
                       INCLUDE_DIRS "."
                       REQUIRES common esp_adc)
