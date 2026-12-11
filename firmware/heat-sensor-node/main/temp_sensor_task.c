#include "temp_sensor_task.h"
#include "temp_sensor.h"
#include "heat_control.h"
#include "task_config.h"

#include <stddef.h>

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#define LATEST_READING_QUEUE_LEN 1

static const char *TAG = "temp_sensor_task";

static QueueHandle_t latest_reading = NULL;
static TaskHandle_t task_handle = NULL;

static void temp_sensor_task(void *arg)
{
    (void)arg;
    TickType_t last_wake = xTaskGetTickCount();

    esp_err_t wdt_err = esp_task_wdt_add(NULL);

    while (1) {
        if (wdt_err == ESP_OK) {
            wdt_err = esp_task_wdt_reset();
        }

        temp_reading_t reading = { .celsius = 0.0f };
        int raw;
        reading.err = temp_sensor_read(&raw);
        if (reading.err == ESP_OK) {
            reading.err = temp_sensor_raw_to_celsius(raw, &reading.celsius);
        }
        if (reading.err == ESP_OK) {
            reading.err = wdt_err;
        }
        reading.tick = xTaskGetTickCount();
        reading.heating_on = heat_control_update(&reading);

        xQueueOverwrite(latest_reading, &reading);

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TEMP_SENSOR_TASK_PERIOD_MS));
    }

    vTaskDelete(NULL);
}

static void release_sensor(void)
{
    esp_err_t err = temp_sensor_deinit();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "temp_sensor_deinit failed: %s", esp_err_to_name(err));
    }
}

esp_err_t temp_sensor_task_start(void)
{
    if (latest_reading != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = heat_control_init();
    if (err != ESP_OK) {
        return err;
    }

    err = temp_sensor_init();
    if (err != ESP_OK) {
        return err;
    }

    latest_reading = xQueueCreate(LATEST_READING_QUEUE_LEN, sizeof(temp_reading_t));
    if (latest_reading == NULL) {
        release_sensor();
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ok = xTaskCreate(temp_sensor_task, "temp_sensor",
                                TEMP_SENSOR_TASK_STACK_SIZE, NULL,
                                TEMP_SENSOR_TASK_PRIORITY, &task_handle);
    if (ok != pdPASS) {
        vQueueDelete(latest_reading);
        latest_reading = NULL;
        task_handle = NULL;
        release_sensor();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool temp_sensor_task_get_latest(temp_reading_t *out)
{
    if (out == NULL || latest_reading == NULL) {
        return false;
    }
    return xQueuePeek(latest_reading, out, 0) == pdTRUE;
}

uint32_t temp_sensor_task_stack_free_min(void)
{
    if (task_handle == NULL) {
        return 0;
    }
    return uxTaskGetStackHighWaterMark(task_handle);
}
