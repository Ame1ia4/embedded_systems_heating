idf_component_register(SRCS "app_main.c" "temp_sensor.c" "temp_sensor_task.c"
                            "telemetry_buffer.c" "heat_control.c" "pi_ctrl.c"
                            "sensor_mqtt.c" "telemetry_publish.c"
                       INCLUDE_DIRS "."
                       REQUIRES common esp_adc esp_driver_gpio esp_timer freertos)
