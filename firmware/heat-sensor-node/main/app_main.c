#include "temp_sensor_task.h"
#include "task_config.h"

#include <inttypes.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "heat_sensor_node";

void app_main(void)
{
    ESP_ERROR_CHECK(temp_sensor_task_start());
    ESP_LOGI(TAG, "started");

    // Low-priority logging, so the sensor task itself never logs.
    TickType_t last_wake = xTaskGetTickCount();
    uint32_t logged_stack_free = UINT32_MAX;
    while (1) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(APP_MAIN_LOG_PERIOD_MS));

        temp_reading_t reading;
        if (!temp_sensor_task_get_latest(&reading)) {
            continue;
        }
        if (reading.err == ESP_OK) {
            ESP_LOGI(TAG, "%.1f C, radiator %s", reading.celsius,
                     reading.heating_on ? "on" : "off");
        } else {
            ESP_LOGE(TAG, "read failed: %s, radiator off", esp_err_to_name(reading.err));
        }

        // Logs only when the sensor task's stack headroom shrinks.
        uint32_t stack_free = temp_sensor_task_stack_free_min();
        if (stack_free < logged_stack_free) {
            ESP_LOGI(TAG, "temp_sensor stack free (min): %" PRIu32 " of %d bytes",
                     stack_free, TEMP_SENSOR_TASK_STACK_SIZE);
            logged_stack_free = stack_free;
        }
    }
}
