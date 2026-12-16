#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"

#include "button.h"
#include "display_mqtt.h"
#include "display_task.h"
#include "heating_protocol.h"
#include "input_task.h"
#include "lcd.h"
#include "ota_update.h"
#include "room_state.h"

#if !CONFIG_NODE_ROLE_CENTRAL
#error "display-node requires NODE_ROLE_CENTRAL"
#endif

static const char *TAG = "display_node";

static input_task_args_t input_args;

static QueueHandle_t create_queue_or_abort(UBaseType_t length, UBaseType_t item_size, const char *name)
{
    QueueHandle_t q = xQueueCreate(length, item_size);
    if (q == NULL) {
        ESP_LOGE(TAG, "failed to create %s", name);
        abort();
    }
    return q;
}

static void create_task_or_abort(TaskFunction_t fn, const char *name, uint32_t stack_bytes,
                                 void *arg, UBaseType_t priority)
{
    if (xTaskCreatePinnedToCore(fn, name, stack_bytes, arg, priority, NULL, APP_CORE) != pdPASS) {
        ESP_LOGE(TAG, "failed to create %s", name);
        abort();
    }
}

static void log_message_stats_if_changed(display_mqtt_stats_t *last_stats)
{
    display_mqtt_stats_t stats;
    display_mqtt_get_stats(&stats);
    if (memcmp(&stats, last_stats, sizeof(stats)) == 0) {
        return;
    }
    ESP_LOGI(TAG, "MQTT since boot: %" PRIu32 " node online, %" PRIu32
             " node offline, %" PRIu32 " messages rejected",
             stats.status_online, stats.status_offline, stats.messages_rejected);
    *last_stats = stats;
}

void app_main(void)
{
    ESP_ERROR_CHECK(lcd_init());

    QueueHandle_t button_q = create_queue_or_abort(BUTTON_QUEUE_LEN, sizeof(int64_t), "button_q");
    QueueHandle_t display_q = create_queue_or_abort(DISPLAY_QUEUE_LEN, sizeof(uint8_t), "display_q");

    create_task_or_abort(display_task, "display_task", DISPLAY_TASK_STACK_SIZE,
                         display_q, DISPLAY_TASK_PRIORITY);

    input_args.button_q = button_q;
    input_args.display_q = display_q;
    create_task_or_abort(input_task, "input_task", INPUT_TASK_STACK_SIZE,
                         &input_args, INPUT_TASK_PRIORITY);

    ESP_ERROR_CHECK(room_state_start());

    ESP_ERROR_CHECK(button_init(button_q));

    // Started before MQTT so OTA requests have a task to go to. The LCD is
    // already up, so the self-test only needs MQTT.
    const ota_update_config_t ota_config = {
        .room_id = HEATING_PROTOCOL_DISPLAY_NODE,
        .self_test = NULL,
        .before_restart = NULL,
        .task_stack_size = OTA_TASK_STACK_SIZE,
        .task_priority = OTA_TASK_PRIORITY,
    };
    esp_err_t ota_err = ota_update_start(&ota_config);
    if (ota_err != ESP_OK) {
        ESP_LOGE(TAG, "OTA disabled: %s", esp_err_to_name(ota_err));
        ota_update_warn_if_unconfirmed();
    }

    esp_err_t mqtt_err = display_mqtt_start();
    if (mqtt_err != ESP_OK) {
        ESP_LOGE(TAG, "MQTT startup failed; local display remains active: %s",
                 esp_err_to_name(mqtt_err));
    }
    ESP_LOGI(TAG, "started");

    // After start-up, app_main only reports counters that changed.
    TickType_t last_wake = xTaskGetTickCount();
    display_mqtt_stats_t last_message_stats = { 0 };
    common_mqtt_stats_t last_mqtt_stats = { 0 };
    ota_update_stats_t last_ota_stats = { 0 };
    for (;;) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(STATS_LOG_PERIOD_MS));
        log_message_stats_if_changed(&last_message_stats);
        common_mqtt_log_stats_if_changed(&last_mqtt_stats);
        ota_update_log_stats_if_changed(&last_ota_stats);
    }
}
