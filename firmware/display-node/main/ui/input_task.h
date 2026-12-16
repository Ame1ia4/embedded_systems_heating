#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// A task gets one argument, so input_task's two queues are bundled here.
typedef struct {
    QueueHandle_t button_q;   // input_task reads press times (int64_t) from here.
    QueueHandle_t display_q;  // input_task sends the room number (uint8_t) here.
} input_task_args_t;

// arg must point to a static or global input_task_args_t, never a local variable.
void input_task(void *arg);
