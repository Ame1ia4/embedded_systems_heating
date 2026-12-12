#pragma once

#include "driver/gpio.h"

// LCD1602 in 4-bit mode. Its RW pin is wired to GND, not to a GPIO.
#define LCD_PIN_RS GPIO_NUM_25
#define LCD_PIN_E  GPIO_NUM_26
#define LCD_PIN_D4 GPIO_NUM_27
#define LCD_PIN_D5 GPIO_NUM_18
#define LCD_PIN_D6 GPIO_NUM_19
#define LCD_PIN_D7 GPIO_NUM_23

// Push button to GND, using the internal pull-up (so not GPIO 34-39).
#define BUTTON_PIN GPIO_NUM_13
