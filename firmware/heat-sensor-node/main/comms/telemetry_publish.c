#include "telemetry_publish.h"

#include <stdatomic.h>
#include <stdint.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"
#include "telemetry_buffer.h"

typedef struct {
    int message_id;
    bool acknowledged;
} publish_completion_t;

static const char *TAG = "telemetry_publish";
static QueueHandle_t publish_completion_queue;

// Written by the MQTT and mqtt_publish tasks, read by app_main.
static _Atomic uint32_t completions_dropped;
static _Atomic uint32_t ack_timeouts;

void telemetry_publish_on_complete(int message_id, bool acknowledged)
{
    publish_completion_t completion = {
        .message_id = message_id,
        .acknowledged = acknowledged,
    };
    if (xQueueSend(publish_completion_queue, &completion, 0) != pdPASS) {
        atomic_fetch_add(&completions_dropped, 1);
    }
}

void telemetry_publish_get_stats(telemetry_publish_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }
    out_stats->completions_dropped = atomic_load(&completions_dropped);
    out_stats->ack_timeouts = atomic_load(&ack_timeouts);
}

static esp_err_t publish_telemetry(const telemetry_buffer_entry_t *entry,
                                   int *out_message_id)
{
    const temp_reading_t *reading = &entry->reading;
    int32_t temperature_centi_c;
    if (reading->err != ESP_OK
        || !temp_sensor_task_centi_c(reading, &temperature_centi_c)) {
        return ESP_ERR_INVALID_ARG;
    }

    char topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    if (!heating_protocol_topic_telemetry(topic, sizeof(topic),
                                          CONFIG_SENSOR_ROOM_ID)) {
        return ESP_ERR_INVALID_SIZE;
    }

    // A reading that waited behind a backlog is no longer live.
    TickType_t age = xTaskGetTickCount() - reading->tick;
    bool buffered = entry->buffered ||
                    age > pdMS_TO_TICKS(TELEMETRY_LIVE_MAX_AGE_MS);

    uint8_t payload[HEATING_PROTOCOL_TELEMETRY_LEN];
    if (!heating_protocol_encode_telemetry(
            payload, sizeof(payload), (uint8_t)CONFIG_SENSOR_ROOM_ID,
            temperature_centi_c, buffered)) {
        return ESP_ERR_INVALID_SIZE;
    }

    return common_mqtt_publish(topic, (const char *)payload,
                               (int)sizeof(payload), HEATING_PROTOCOL_QOS,
                               false, out_message_id);
}

static void mqtt_publish_task(void *task_arg)
{
    (void)task_arg;
    bool publish_pending = false;
    bool publish_failure_active = false;
    esp_err_t last_publish_error = ESP_OK;
    uint32_t pending_sequence = 0;
    int pending_message_id = -1;
    TickType_t pending_started_at = 0;
    bool was_connected = false;
    const TickType_t ack_timeout =
        pdMS_TO_TICKS(MQTT_PUBLISH_ACK_TIMEOUT_MS);

    for (;;) {
        bool connected = common_mqtt_is_connected();
        if (was_connected && !connected) {
            telemetry_buffer_mark_all_buffered();
        }
        was_connected = connected;
        telemetry_buffer_drain(connected);

        if (publish_pending) {
            publish_completion_t completion;
            if (xQueueReceive(
                    publish_completion_queue, &completion,
                    pdMS_TO_TICKS(MQTT_CONNECTION_POLL_PERIOD_MS)) == pdPASS) {
                if (completion.message_id == pending_message_id) {
                    if (completion.acknowledged) {
                        (void)telemetry_buffer_remove(pending_sequence);
                    } else {
                        telemetry_buffer_mark_buffered(pending_sequence);
                    }
                    publish_pending = false;
                }
            }
            if (publish_pending && common_mqtt_is_connected() &&
                (TickType_t)(xTaskGetTickCount() - pending_started_at) >=
                    ack_timeout) {
                atomic_fetch_add(&ack_timeouts, 1);
                telemetry_buffer_mark_buffered(pending_sequence);
                publish_pending = false;
            }
            continue;
        }

        publish_completion_t completion;
        while (xQueueReceive(publish_completion_queue, &completion, 0) ==
               pdPASS) {
            /* Ignore QoS 1 acknowledgements for non-telemetry messages. */
        }

        if (!common_mqtt_is_connected()) {
            vTaskDelay(pdMS_TO_TICKS(MQTT_CONNECTION_POLL_PERIOD_MS));
            continue;
        }

        telemetry_buffer_entry_t entry;
        if (!telemetry_buffer_peek(&entry)) {
            vTaskDelay(pdMS_TO_TICKS(MQTT_CONNECTION_POLL_PERIOD_MS));
            continue;
        }

        int message_id = -1;
        esp_err_t err = publish_telemetry(&entry, &message_id);
        if (err != ESP_OK) {
            if (!publish_failure_active || err != last_publish_error) {
                ESP_LOGE(TAG, "Telemetry publish failed: %s",
                         esp_err_to_name(err));
                publish_failure_active = true;
                last_publish_error = err;
            }
            telemetry_buffer_mark_buffered(entry.sequence);
            vTaskDelay(pdMS_TO_TICKS(MQTT_CONNECTION_POLL_PERIOD_MS));
            continue;
        }
        if (publish_failure_active) {
            ESP_LOGI(TAG, "Telemetry publish recovered");
            publish_failure_active = false;
            last_publish_error = ESP_OK;
        }

        pending_sequence = entry.sequence;
        pending_message_id = message_id;
        pending_started_at = xTaskGetTickCount();
        publish_pending = true;
    }

    vTaskDelete(NULL);
}

esp_err_t telemetry_publish_init(void)
{
    publish_completion_queue = xQueueCreate(MQTT_PUBLISH_COMPLETION_QUEUE_LENGTH,
                                            sizeof(publish_completion_t));
    if (publish_completion_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(mqtt_publish_task, "mqtt_publish",
                    MQTT_PUBLISH_TASK_STACK_SIZE, NULL,
                    MQTT_PUBLISH_TASK_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
