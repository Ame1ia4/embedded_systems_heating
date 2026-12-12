#include "temp_sensor_task.h"
#include "heat_control.h"


#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdatomic.h>

#include "mqtt_transport.h"
#include "task_config.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "temp_sensor.h"

#if !CONFIG_NODE_ROLE_ROOM
#error "heat-sensor-node requires NODE_ROLE_ROOM"
#endif

#define SENSOR_TASK_TAG "heat_sensor"

static const char *TAG = "heat_sensor_node";
static QueueHandle_t sample_queue;
static atomic_uint_fast32_t queue_overwrite_failures;

typedef struct {
    esp_err_t error;
    float temperature_c;
} sensor_sample_t;

static void mqtt_publish_task(void *task_arg)
{
    (void)task_arg;

    for (;;) {
        sensor_sample_t sample;
        if (xQueueReceive(sample_queue, &sample, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        uint_fast32_t overwrite_failures = atomic_exchange_explicit(
            &queue_overwrite_failures, 0, memory_order_relaxed);
        if (overwrite_failures > 0) {
            ESP_LOGE(TAG, "Sample queue overwrite failed %u times",
                     (unsigned int)overwrite_failures);
        }

        if (sample.error != ESP_OK) {
            ESP_LOGE(TAG, "Temperature sample failed: %s",
                     esp_err_to_name(sample.error));
            continue;
        }

        esp_err_t err = common_mqtt_publish_temperature(sample.temperature_c);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Temperature publish failed: %s",
                     esp_err_to_name(err));
        }
    }

    vTaskDelete(NULL);
}

// Logs good readings every period, but an error only when it starts or changes;
// how often errors happen is reported by log_error_counts_if_changed().
static void log_latest_reading(esp_err_t *last_err)
{
    temp_reading_t reading;
    if (!temp_sensor_task_get_latest(&reading)) {
        return;
    }
    if (reading.err == ESP_OK) {
        if (*last_err != ESP_OK) {
            ESP_LOGI(TAG, "sensor recovered");
        }
        ESP_LOGI(TAG, "%.1f C, radiator %s", reading.celsius,
                 reading.heating_on ? "on" : "off");
    } else if (reading.err != *last_err) {
        ESP_LOGE(TAG, "sensor task error: %s, radiator off", esp_err_to_name(reading.err));
    }
    *last_err = reading.err;
}

static void log_stack_if_new_low(uint32_t *lowest_logged_stack_free)
{
    uint32_t stack_free = temp_sensor_task_stack_free_min();
    if (stack_free < *lowest_logged_stack_free) {
        ESP_LOGI(TAG, "temp_sensor stack free (min): %" PRIu32 " of %d bytes",
                 stack_free, TEMP_SENSOR_TASK_STACK_SIZE);
        *lowest_logged_stack_free = stack_free;
    }
}

static void log_error_counts_if_changed(uint32_t *last_read_errors, uint32_t *last_implausible)
{
    uint32_t read_errors = temp_sensor_task_read_error_count();
    uint32_t implausible = heat_control_implausible_count();
    if (read_errors != *last_read_errors || implausible != *last_implausible) {
        ESP_LOGW(TAG, "since boot: %" PRIu32 " read errors, %" PRIu32 " implausible readings",
                 read_errors, implausible);
        *last_read_errors = read_errors;
        *last_implausible = implausible;
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(temp_sensor_task_start());
    ESP_LOGI(TAG, "started");

    TickType_t last_wake = xTaskGetTickCount();
    uint32_t lowest_logged_stack_free = UINT32_MAX;
    uint32_t last_read_errors = 0;
    uint32_t last_implausible = 0;
    esp_err_t last_err = ESP_OK;
    while (1) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(APP_MAIN_LOG_PERIOD_MS));
        log_latest_reading(&last_err);
        log_stack_if_new_low(&lowest_logged_stack_free);
        log_error_counts_if_changed(&last_read_errors, &last_implausible);
    ESP_ERROR_CHECK(temp_sensor_init());
    ESP_ERROR_CHECK(common_mqtt_start(NULL, NULL));

    sample_queue = xQueueCreate(HEAT_SENSOR_SAMPLE_QUEUE_LENGTH,
                                sizeof(sensor_sample_t));
    ESP_ERROR_CHECK(sample_queue == NULL ? ESP_ERR_NO_MEM : ESP_OK);

    if (xTaskCreate(mqtt_publish_task, "mqtt_publish",
                    MQTT_PUBLISH_TASK_STACK_SIZE, NULL,
                    MQTT_PUBLISH_TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create MQTT publish task");
        abort();
    }
}
