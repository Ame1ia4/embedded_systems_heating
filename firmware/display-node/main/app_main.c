#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>

#include "mqtt_transport.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "button.h"
#include "display.h"
#include "input.h"
#include "lcd.h"
#include "task_config.h"

#if !CONFIG_NODE_ROLE_CENTRAL
#error "display-node requires NODE_ROLE_CENTRAL"
#endif

static const char *TAG = "display_node";

static input_task_args_t input_args;

static void log_temperature(int room_id, int32_t centi_c)
{
    int64_t absolute_centi_c = centi_c < 0
                                   ? -(int64_t)centi_c
                                   : (int64_t)centi_c;

    ESP_LOGI(TAG, "room %d: %s%" PRId64 ".%02" PRId64 " C",
             room_id, centi_c < 0 ? "-" : "",
             absolute_centi_c / 100, absolute_centi_c % 100);
}

static void mqtt_event_handler(void *handler_arg,
                               esp_mqtt_event_handle_t event)
{
    (void)handler_arg;

    if (event == NULL) {
        return;
    }

    if (event->event_id == MQTT_EVENT_CONNECTED) {
        esp_err_t err = common_mqtt_subscribe_temperatures();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Temperature subscription failed: %s",
                     esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_SUBSCRIBED) {
        ESP_LOGI(TAG, "Subscribed to room temperatures");
    } else if (event->event_id == MQTT_EVENT_DATA) {
        if (event->topic == NULL || event->topic_len <= 0 ||
            event->data == NULL || event->data_len <= 0 ||
            event->current_data_offset != 0 ||
            event->data_len != event->total_data_len) {
            ESP_LOGW(TAG, "Ignoring incomplete MQTT temperature message");
            return;
        }

        int room_id = 0;
        int32_t centi_c = 0;
        esp_err_t err = common_mqtt_parse_room_topic(
            event->topic, (size_t)event->topic_len, &room_id);
        if (err == ESP_OK) {
            err = common_mqtt_parse_temperature_centi_c(
                event->data, (size_t)event->data_len, &centi_c);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Ignoring invalid room temperature message");
            return;
        }

        log_temperature(room_id, centi_c);
    }
}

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

    ESP_ERROR_CHECK(button_init(button_q));

    ESP_LOGI(TAG, "started");
    ESP_ERROR_CHECK(common_mqtt_start(mqtt_event_handler, NULL));
}
