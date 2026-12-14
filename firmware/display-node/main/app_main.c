#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"
#include "task_config.h"

#include "button.h"
#include "display.h"
#include "input.h"
#include "lcd.h"

#if !CONFIG_NODE_ROLE_CENTRAL
#error "display-node requires NODE_ROLE_CENTRAL"
#endif

#define MQTT_QOS 1
#define MQTT_JSON_MAX_LENGTH 256
#define MQTT_TOPIC_MAX_LENGTH 128
#define REQUEST_ID_MAX_LENGTH 36U

static const char *TAG = "display_node";

static input_task_args_t input_args;

typedef struct {
    int room_id;
} threshold_request_t;

typedef struct {
    bool seen;
    bool stale;
    int64_t last_seen_ms;
} room_state_t;

static room_state_t rooms[10];
static portMUX_TYPE rooms_mux = portMUX_INITIALIZER_UNLOCKED;

static bool request_id_is_valid(const char *request_id)
{
    if (request_id == NULL || request_id[0] == '\0') {
        return false;
    }

    size_t length = 0;
    for (const char *character = request_id; *character != '\0'; character++) {
        bool allowed = (*character >= 'a' && *character <= 'z') ||
                       (*character >= 'A' && *character <= 'Z') ||
                       (*character >= '0' && *character <= '9') ||
                       *character == '-' || *character == '_';
        if (!allowed || ++length > REQUEST_ID_MAX_LENGTH) {
            return false;
        }
    }
    return true;
}

static bool json_integer(cJSON *object, const char *name,
                         int64_t minimum, int64_t maximum, int64_t *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(item) || !isfinite(item->valuedouble) ||
        floor(item->valuedouble) != item->valuedouble ||
        item->valuedouble < (double)minimum ||
        item->valuedouble > (double)maximum) {
        return false;
    }

    *out = (int64_t)item->valuedouble;
    return true;
}

static bool parse_threshold_request(const char *payload, size_t payload_length,
                                    threshold_request_t *out_request)
{
    cJSON *json = cJSON_ParseWithLength(payload, payload_length);
    const cJSON *type = json == NULL ? NULL :
                        cJSON_GetObjectItemCaseSensitive(json, "type");
    const cJSON *value = json == NULL ? NULL :
                         cJSON_GetObjectItemCaseSensitive(json, "value");
    const cJSON *request_id = json == NULL ? NULL :
                              cJSON_GetObjectItemCaseSensitive(json,
                                                               "request_id");
    int64_t room_id = 0;
    bool valid = cJSON_IsObject(json) && cJSON_IsString(type) &&
                 strcmp(type->valuestring, "set_threshold") == 0 &&
                 json_integer(json, "room_id", 1, 9, &room_id) &&
                 cJSON_IsNumber(value) && isfinite(value->valuedouble) &&
                 cJSON_IsString(request_id) &&
                 request_id_is_valid(request_id->valuestring);

    if (valid) {
        double centi_c = value->valuedouble * 100.0;
        valid = centi_c >= SETPOINT_MIN_CENTI_C &&
                centi_c <= SETPOINT_MAX_CENTI_C &&
                fabs(centi_c - round(centi_c)) <= 0.000001;
        if (valid) {
            out_request->room_id = (int)room_id;
        }
    }

    cJSON_Delete(json);
    return valid;
}

static void handle_set_threshold(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->data_len > MQTT_JSON_MAX_LENGTH ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len) {
        ESP_LOGW(TAG, "Ignoring incomplete or oversized set_threshold");
        return;
    }

    char expected_topic[MQTT_TOPIC_MAX_LENGTH];
    int topic_length = snprintf(expected_topic, sizeof(expected_topic),
                                "%s/set_threshold", CONFIG_TEAM_NAME);
    if (topic_length < 0 ||
        (size_t)topic_length >= sizeof(expected_topic) ||
        (size_t)event->topic_len != (size_t)topic_length ||
        memcmp(event->topic, expected_topic, (size_t)topic_length) != 0) {
        return;
    }

    threshold_request_t request = { 0 };
    if (!parse_threshold_request(event->data, (size_t)event->data_len,
                                 &request)) {
        ESP_LOGW(TAG, "Ignoring invalid set_threshold request");
        return;
    }

    char topic[MQTT_TOPIC_MAX_LENGTH];
    int relay_topic_length =
        snprintf(topic, sizeof(topic), "%s/room/%d/set_threshold",
                 CONFIG_TEAM_NAME, request.room_id);
    if (relay_topic_length < 0 ||
        (size_t)relay_topic_length >= sizeof(topic)) {
        ESP_LOGE(TAG, "Set_threshold relay topic too long");
        return;
    }

    esp_err_t err = common_mqtt_publish(topic, event->data, event->data_len,
                                        MQTT_QOS, true, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Set_threshold relay failed: %s", esp_err_to_name(err));
    }
}

static bool topic_room_id(const char *topic, size_t topic_length,
                          int *out_room_id)
{
    char expected[MQTT_TOPIC_MAX_LENGTH];
    for (int room_id = 1; room_id <= 9; room_id++) {
        int length = snprintf(expected, sizeof(expected),
                              "%s/room/%d/telemetry",
                              CONFIG_TEAM_NAME, room_id);
        if (length > 0 && (size_t)length == topic_length &&
            (size_t)length < sizeof(expected) &&
            memcmp(topic, expected, topic_length) == 0) {
            *out_room_id = room_id;
            return true;
        }
    }
    return false;
}

static void handle_telemetry(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->data_len > MQTT_JSON_MAX_LENGTH ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len) {
        ESP_LOGW(TAG, "Ignoring incomplete or oversized telemetry");
        return;
    }

    int room_id = 0;
    if (!topic_room_id(event->topic, (size_t)event->topic_len, &room_id)) {
        return;
    }

    cJSON *json = cJSON_ParseWithLength(event->data, (size_t)event->data_len);
    const cJSON *type = json == NULL ? NULL :
                        cJSON_GetObjectItemCaseSensitive(json, "type");
    const cJSON *temperature = json == NULL ? NULL :
                              cJSON_GetObjectItemCaseSensitive(json,
                                                               "temperature");
    const cJSON *heating = json == NULL ? NULL :
                           cJSON_GetObjectItemCaseSensitive(json, "heating");
    const cJSON *sensor_status = json == NULL ? NULL :
                                 cJSON_GetObjectItemCaseSensitive(json,
                                                                  "sensor_status");
    const cJSON *buffered = json == NULL ? NULL :
                            cJSON_GetObjectItemCaseSensitive(json, "buf");
    int64_t payload_room = 0;
    bool valid = cJSON_IsObject(json) && cJSON_IsString(type) &&
                 strcmp(type->valuestring, "telemetry") == 0 &&
                 json_integer(json, "room_id", 1, 9, &payload_room) &&
                 payload_room == room_id &&
                 (cJSON_IsNull(temperature) ||
                  (cJSON_IsNumber(temperature) &&
                   isfinite(temperature->valuedouble))) &&
                 cJSON_IsBool(heating) && cJSON_IsString(sensor_status) &&
                 (strcmp(sensor_status->valuestring, "online") == 0 ||
                  strcmp(sensor_status->valuestring, "offline") == 0) &&
                 cJSON_IsBool(buffered);
    if (!valid) {
        ESP_LOGW(TAG, "Ignoring invalid telemetry for room %d", room_id);
        cJSON_Delete(json);
        return;
    }

    if (cJSON_IsFalse(buffered) &&
        strcmp(sensor_status->valuestring, "online") == 0) {
        portENTER_CRITICAL(&rooms_mux);
        rooms[room_id].seen = true;
        rooms[room_id].stale = false;
        rooms[room_id].last_seen_ms = esp_timer_get_time() / 1000;
        portEXIT_CRITICAL(&rooms_mux);
    }
    ESP_LOGI(TAG, "room %d temp=%s heating=%s sensor=%s buf=%s",
             room_id,
             cJSON_IsNull(temperature) ? "unavailable" : "reported",
             cJSON_IsTrue(heating) ? "on" : "off",
             sensor_status->valuestring,
             cJSON_IsTrue(buffered) ? "true" : "false");
    if (cJSON_IsNumber(temperature)) {
        ESP_LOGI(TAG, "room %d temperature=%.2f C", room_id,
                 temperature->valuedouble);
    }
    cJSON_Delete(json);
}

static void mqtt_event_handler(void *handler_arg,
                               esp_mqtt_event_handle_t event)
{
    (void)handler_arg;
    if (event == NULL) {
        return;
    }

    if (event->event_id == MQTT_EVENT_CONNECTED) {
        char set_threshold_topic[MQTT_TOPIC_MAX_LENGTH];
        char telemetry_topic[MQTT_TOPIC_MAX_LENGTH];
        int set_threshold_length =
            snprintf(set_threshold_topic, sizeof(set_threshold_topic),
                     "%s/set_threshold", CONFIG_TEAM_NAME);
        int telemetry_length = snprintf(telemetry_topic, sizeof(telemetry_topic),
                                        "%s/room/+/telemetry",
                                        CONFIG_TEAM_NAME);
        if (set_threshold_length < 0 ||
            (size_t)set_threshold_length >= sizeof(set_threshold_topic) ||
            telemetry_length < 0 ||
            (size_t)telemetry_length >= sizeof(telemetry_topic)) {
            ESP_LOGE(TAG, "MQTT subscription topic too long");
            return;
        }
        esp_err_t err = common_mqtt_subscribe(set_threshold_topic, MQTT_QOS);
        if (err == ESP_OK) {
            err = common_mqtt_subscribe(telemetry_topic, MQTT_QOS);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "MQTT subscription failed: %s",
                     esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_DATA) {
        handle_set_threshold(event);
        handle_telemetry(event);
    } else if (event->event_id == MQTT_EVENT_SUBSCRIBED) {
        ESP_LOGI(TAG, "MQTT subscription acknowledged");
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

static void stale_room_task(void *task_arg)
{
    (void)task_arg;
    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period =
        pdMS_TO_TICKS(DISPLAY_STALE_CHECK_PERIOD_MS);

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        for (int room_id = 1; room_id <= 9; room_id++) {
            portENTER_CRITICAL(&rooms_mux);
            bool stale = rooms[room_id].seen &&
                         now_ms - rooms[room_id].last_seen_ms >=
                             DISPLAY_STALE_AFTER_MS;
            bool became_stale = stale && !rooms[room_id].stale;
            rooms[room_id].stale = stale;
            portEXIT_CRITICAL(&rooms_mux);
            if (became_stale) {
                ESP_LOGW(TAG, "room %d telemetry is stale", room_id);
            }
        }
        vTaskDelayUntil(&last_wake, period);
    }

    vTaskDelete(NULL);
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
    int64_t now_ms = esp_timer_get_time() / 1000;
    for (int room_id = 1; room_id <= 9; room_id++) {
        rooms[room_id].last_seen_ms = now_ms;
        rooms[room_id].seen = false;
        rooms[room_id].stale = false;
    }

    if (xTaskCreate(stale_room_task, "room_stale",
                    DISPLAY_STALE_TASK_STACK_SIZE, NULL,
                    DISPLAY_STALE_TASK_PRIORITY, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create stale-room task");
        return;
    }
    ESP_ERROR_CHECK(common_mqtt_start(mqtt_event_handler, NULL));
}
