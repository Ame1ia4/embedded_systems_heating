#include "ack_sender.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "task_config.h"

typedef struct {
    uint32_t command_id;
    bool success;
} ack_request_t;

static QueueHandle_t ack_queue;

// Written by the MQTT, control and ack tasks, read by app_main.
static _Atomic uint32_t acks_sent;
static _Atomic uint32_t ack_retries;
static _Atomic uint32_t acks_dropped;

static esp_err_t publish_ack(uint32_t command_id, bool success)
{
    char topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
    uint8_t payload[HEATING_PROTOCOL_ACK_LEN];
    if (!heating_protocol_topic_ack(topic, sizeof(topic)) ||
        !heating_protocol_encode_ack(payload, sizeof(payload), command_id,
                                     success)) {
        return ESP_ERR_INVALID_SIZE;
    }
    return common_mqtt_publish(topic, (const char *)payload,
                               (int)sizeof(payload), HEATING_PROTOCOL_QOS,
                               false, NULL);
}

// Not connected, or the MQTT client could not take the message right now.
static bool ack_error_is_temporary(esp_err_t err)
{
    return err == ESP_ERR_INVALID_STATE || err == ESP_FAIL;
}

static void ack_publish_task(void *task_arg)
{
    (void)task_arg;
    for (;;) {
        ack_request_t request;
        if (xQueueReceive(ack_queue, &request, portMAX_DELAY) != pdPASS) {
            continue;
        }
        esp_err_t err = publish_ack(request.command_id, request.success);
        // Retry for about as long as the host waits, then drop the ack.
        for (uint32_t retry = 0U;
             ack_error_is_temporary(err) && retry < HEAT_SENSOR_ACK_MAX_RETRIES;
             retry++) {
            atomic_fetch_add(&ack_retries, 1);
            vTaskDelay(pdMS_TO_TICKS(HEAT_SENSOR_ACK_RETRY_DELAY_MS));
            err = publish_ack(request.command_id, request.success);
        }
        if (err == ESP_OK) {
            atomic_fetch_add(&acks_sent, 1);
        } else {
            atomic_fetch_add(&acks_dropped, 1);
        }
    }

    vTaskDelete(NULL);
}

esp_err_t ack_sender_init(void)
{
    ack_queue = xQueueCreate(HEAT_SENSOR_ACK_QUEUE_LENGTH,
                             sizeof(ack_request_t));
    if (ack_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(ack_publish_task, "mqtt_ack",
                    HEAT_SENSOR_ACK_TASK_STACK_SIZE, NULL,
                    HEAT_SENSOR_ACK_TASK_PRIORITY, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ack_sender_queue(uint32_t command_id, bool success)
{
    ack_request_t request = {
        .command_id = command_id,
        .success = success,
    };
    if (xQueueSend(ack_queue, &request, 0) != pdPASS) {
        atomic_fetch_add(&acks_dropped, 1);
    }
}

void ack_sender_get_stats(ack_sender_stats_t *out_stats)
{
    if (out_stats == NULL) {
        return;
    }
    out_stats->acks_sent = atomic_load(&acks_sent);
    out_stats->ack_retries = atomic_load(&ack_retries);
    out_stats->acks_dropped = atomic_load(&acks_dropped);
}
