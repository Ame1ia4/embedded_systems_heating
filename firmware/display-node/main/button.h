#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// On each falling edge the ISR sends esp_timer_get_time() (int64_t, µs) to press_q.
esp_err_t button_init(QueueHandle_t press_q);

bool button_is_pressed(void);
