#include "temp_sensor_task.h"
#include "temp_sensor.h"
#include "heat_control.h"
#include "task_config.h"

#include <stdatomic.h>
#include <stddef.h>

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#define LATEST_READING_QUEUE_LEN 1

static const char *TAG = "temp_sensor_task";

static QueueHandle_t latest_reading_queue = NULL;
static QueueHandle_t output_queue = NULL;
static TaskHandle_t sensor_task_handle = NULL;
static _Atomic uint32_t read_error_count = 0;  // Written by the sensor task, read by app_main.
static _Atomic uint32_t output_queue_error_count = 0;

static temp_reading_t read_temperature(void)
{
    temp_reading_t reading = { .celsius = 0.0f };
    int raw;
    reading.err = temp_sensor_read(&raw);
    if (reading.err == ESP_OK) {
        reading.err = temp_sensor_raw_to_celsius(raw, &reading.celsius);
    }
    reading.tick = xTaskGetTickCount();
    return reading;
}

static void temp_sensor_task(void *arg)
{
    (void)arg;
    TickType_t last_wake = xTaskGetTickCount();

    esp_err_t watchdog_err = esp_task_wdt_add(NULL);

    while (1) {
        if (watchdog_err == ESP_OK) {
            watchdog_err = esp_task_wdt_reset();
        }

        temp_reading_t reading = read_temperature();
        if (reading.err == ESP_OK) {
            reading.err = watchdog_err;
        } else {
            atomic_fetch_add(&read_error_count, 1);
        }
        reading.heating_on = heat_control_update(&reading);

        xQueueOverwrite(latest_reading_queue, &reading);
        if (xQueueOverwrite(output_queue, &reading) != pdPASS) {
            atomic_fetch_add(&output_queue_error_count, 1);
        }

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

esp_err_t temp_sensor_task_start(QueueHandle_t task_output_queue)
{
    if (task_output_queue == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (latest_reading_queue != NULL) {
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

    latest_reading_queue = xQueueCreate(LATEST_READING_QUEUE_LEN, sizeof(temp_reading_t));
    if (latest_reading_queue == NULL) {
        release_sensor();
        return ESP_ERR_NO_MEM;
    }

    output_queue = task_output_queue;
    BaseType_t ok = xTaskCreate(temp_sensor_task, "temp_sensor",
                                TEMP_SENSOR_TASK_STACK_SIZE, NULL,
                                TEMP_SENSOR_TASK_PRIORITY, &sensor_task_handle);
    if (ok != pdPASS) {
        vQueueDelete(latest_reading_queue);
        latest_reading_queue = NULL;
        output_queue = NULL;
        sensor_task_handle = NULL;
        release_sensor();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool temp_sensor_task_get_latest(temp_reading_t *out)
{
    if (out == NULL || latest_reading_queue == NULL) {
        return false;
    }
    return xQueuePeek(latest_reading_queue, out, 0) == pdTRUE;
}

uint32_t temp_sensor_task_stack_free_min(void)
{
    if (sensor_task_handle == NULL) {
        return 0;
    }
    return uxTaskGetStackHighWaterMark(sensor_task_handle);
}

uint32_t temp_sensor_task_read_error_count(void)
{
    return atomic_load(&read_error_count);
}

uint32_t temp_sensor_task_output_queue_error_count(void)
{
    return atomic_load(&output_queue_error_count);
}
