#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Sets up the button pin. On every falling edge the ISR sends the time in
// microseconds (int64_t, from esp_timer_get_time) to press_q.
esp_err_t button_init(QueueHandle_t press_q);

bool button_is_pressed(void);
