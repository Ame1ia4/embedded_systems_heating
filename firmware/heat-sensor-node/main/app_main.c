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

void app_main(void)
{
    ESP_LOGI(TAG, "started");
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
