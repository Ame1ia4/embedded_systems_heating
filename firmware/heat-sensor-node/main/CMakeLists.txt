idf_component_register(SRCS "app_main.c"
                            "sensing/temp_sensor.c" "sensing/temp_sensor_task.c"
                            "control/heat_control.c" "control/pi_ctrl.c"
                            "comms/sensor_mqtt.c" "comms/ack_sender.c"
                            "comms/telemetry_buffer.c" "comms/telemetry_publish.c"
                       INCLUDE_DIRS "." "sensing" "control" "comms"
                       REQUIRES common esp_adc esp_driver_gpio esp_timer freertos)
