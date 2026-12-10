#include "temp_sensor_task.h"
#include "task_config.h"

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
    while (1) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(APP_MAIN_LOG_PERIOD_MS));

        temp_reading_t reading;
        if (!temp_sensor_task_get_latest(&reading)) {
            continue;
        }
        if (reading.err == ESP_OK) {
            ESP_LOGI(TAG, "%.1f C", reading.celsius);
        } else {
            ESP_LOGE(TAG, "read failed: %s", esp_err_to_name(reading.err));
        }
    }
}
