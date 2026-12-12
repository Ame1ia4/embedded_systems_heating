idf_component_register(SRCS "app_main.c" "temp_sensor.c" "temp_sensor_task.c" "heat_control.c"
                            "pi_ctrl.c"
                       INCLUDE_DIRS "."
                       REQUIRES common esp_adc esp_driver_gpio
                       REQUIRES common esp_adc freertos)
