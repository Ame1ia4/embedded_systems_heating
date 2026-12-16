idf_component_register(SRCS "app_main.c"
                            "drivers/lcd.c" "drivers/button.c"
                            "ui/display_task.c" "ui/input_task.c"
                            "comms/display_mqtt.c" "comms/room_state.c"
                       INCLUDE_DIRS "." "drivers" "ui" "comms"
                       REQUIRES common esp_driver_gpio esp_rom esp_timer freertos)
