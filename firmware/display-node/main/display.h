#pragma once

// FreeRTOS task that owns the LCD. arg is the display_q handle (QueueHandle_t)
// carrying the selected room (uint8_t). lcd_init() must have succeeded first.
// display_q has length 1: send with xQueueOverwrite(), never xQueueSend(),
// or an update is dropped whenever an older one is still unread.
void display_task(void *arg);
