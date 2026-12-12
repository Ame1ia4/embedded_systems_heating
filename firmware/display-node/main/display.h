#pragma once

// FreeRTOS task that owns the LCD. arg is the display_q handle (QueueHandle_t)
// carrying the selected room (uint8_t). lcd_init() must have succeeded first.
void display_task(void *arg);
