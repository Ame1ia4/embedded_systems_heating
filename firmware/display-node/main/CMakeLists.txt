idf_component_register(SRCS "app_main.c" "lcd.c" "display.c" "button.c" "input.c"
                            "display_mqtt.c" "room_state.c"
                       INCLUDE_DIRS "."
                       REQUIRES common esp_driver_gpio esp_rom esp_timer freertos)
