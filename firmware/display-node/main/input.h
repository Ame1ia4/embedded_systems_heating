#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef struct {
    QueueHandle_t button_q;   // In: press timestamps (int64_t) from the button ISR.
    QueueHandle_t display_q;  // Out: selected room (uint8_t) for display_task.
} input_task_args_t;

// FreeRTOS task. arg points to an input_task_args_t that outlives the task.
void input_task(void *arg);
