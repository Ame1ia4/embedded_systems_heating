#pragma once

#include <stdint.h>

#include "esp_err.h"

#define LCD_COLS 16
#define LCD_ROWS 2

// Not thread-safe: after start-up only display_task may call these (see docs/display-node/lcd.md).

esp_err_t lcd_init(void);

esp_err_t lcd_clear(void);

esp_err_t lcd_set_cursor(uint8_t col, uint8_t row);

esp_err_t lcd_print(const char *text);
