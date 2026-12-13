idf_component_register(SRCS "app_main.c" "lcd.c" "display.c" "button.c" "input.c"
                       INCLUDE_DIRS "."
<<<<<<< HEAD
                       REQUIRES common esp_driver_gpio esp_rom esp_timer freertos cjson)
=======
                       REQUIRES common esp_timer freertos)
>>>>>>> 3bf1a8f (Protocol updated from JSON to binary protocol - fixed length, big endian)
