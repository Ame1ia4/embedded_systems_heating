set(srcs "app_main.c"
         "sensing/temp_sensor.c" "sensing/temp_sensor_task.c"
         "control/heat_control.c" "control/pi_ctrl.c"
         "comms/sensor_mqtt.c" "comms/ack_sender.c"
         "comms/telemetry_buffer.c" "comms/telemetry_publish.c")

if(CONFIG_TIMING_TEST)
    list(APPEND srcs "timing/timing_probe.c" "timing/load_test.c")
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "." "config" "sensing" "control" "comms" "timing"
                       REQUIRES common esp_adc esp_driver_gpio esp_timer freertos nvs_flash)
