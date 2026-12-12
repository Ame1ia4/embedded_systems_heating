idf_component_register(SRCS "app_main.c" "lcd.c" "display.c"
                       INCLUDE_DIRS "."
                       REQUIRES common esp_driver_gpio esp_rom freertos)
