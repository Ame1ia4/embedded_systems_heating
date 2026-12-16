#include "temp_sensor_task.h"
#include "temp_sensor.h"
#include "heat_control.h"
#include "telemetry_buffer.h"
#include "timing_probe.h"
#include "task_config.h"

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#define LATEST_READING_QUEUE_LEN 1

static const char *TAG = "temp_sensor_task";

static QueueHandle_t latest_reading_queue = NULL;
static TaskHandle_t sensor_task_handle = NULL;
static _Atomic uint32_t read_error_count = 0;  // Written by the sensor task, read by app_main.
// Written by the sensor task only, read by app_main.
static _Atomic uint32_t max_period_us = 0;
static _Atomic uint32_t late_periods = 0;

// Sensor task only, so no lock.
static bool have_sent = false;
static int32_t last_sent_centi_c;
static TickType_t last_sent_tick;
static bool have_loop_start = false;
static int64_t last_loop_start_us;

// Updates the timing counters with the time since the previous loop started.
static void record_loop_start(void)
{
    int64_t now_us = esp_timer_get_time();
    if (have_loop_start) {
        uint32_t period_us = (uint32_t)(now_us - last_loop_start_us);
        // Only this task writes, so a plain load and store is enough.
        if (period_us > atomic_load(&max_period_us)) {
            atomic_store(&max_period_us, period_us);
        }
        if (period_us > (TEMP_SENSOR_TASK_PERIOD_MS + TEMP_SENSOR_LATE_MARGIN_MS) * 1000U) {
            atomic_fetch_add(&late_periods, 1);
        }
    }
    last_loop_start_us = now_us;
    have_loop_start = true;
}

static bool telemetry_due(const temp_reading_t *reading, int32_t centi_c)
{
    return !have_sent
           || centi_c != last_sent_centi_c
           || (TickType_t)(reading->tick - last_sent_tick)
                  >= pdMS_TO_TICKS(TELEMETRY_HEARTBEAT_MS);
}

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
        timing_probe_begin();
        record_loop_start();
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
        int32_t centi_c;
        if (heat_control_reading_is_valid(&reading)
            && temp_sensor_task_centi_c(&reading, &centi_c)
            && telemetry_due(&reading, centi_c)
            && telemetry_buffer_submit(&reading) == ESP_OK) {
            have_sent = true;
            last_sent_centi_c = centi_c;
            last_sent_tick = reading.tick;
        }

        timing_probe_end();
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

    BaseType_t ok = xTaskCreate(temp_sensor_task, "temp_sensor",
                                TEMP_SENSOR_TASK_STACK_SIZE, NULL,
                                TEMP_SENSOR_TASK_PRIORITY, &sensor_task_handle);
    if (ok != pdPASS) {
        vQueueDelete(latest_reading_queue);
        latest_reading_queue = NULL;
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

void temp_sensor_task_get_timing(temp_sensor_timing_t *out)
{
    if (out == NULL) {
        return;
    }
    out->max_period_us = atomic_load(&max_period_us);
    out->late_periods = atomic_load(&late_periods);
}

bool temp_sensor_task_centi_c(const temp_reading_t *reading, int32_t *out_centi_c)
{
    float centi_c = reading->celsius * 100.0f;
    if (!isfinite(centi_c) || centi_c < (float)INT32_MIN || centi_c >= (float)INT32_MAX) {
        return false;
    }
    *out_centi_c = (int32_t)lroundf(centi_c);
    return true;
}
