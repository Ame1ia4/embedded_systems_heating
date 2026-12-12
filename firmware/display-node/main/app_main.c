#include <inttypes.h>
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

static const char *TAG = "display_node";

static input_task_args_t input_args;

typedef struct {
    uint32_t seq;
    int room_id;
    int32_t threshold_centi_c;
    bool enabled;
} command_t;

typedef struct {
    bool seen;
    bool stale;
    int64_t last_seen_ms;
} room_state_t;

typedef struct {
    bool active;
    int publish_message_id;
    command_t command;
} pending_ack_t;

static room_state_t rooms[10];
static portMUX_TYPE rooms_mux = portMUX_INITIALIZER_UNLOCKED;
static pending_ack_t pending_acks[DISPLAY_PENDING_ACK_COUNT];
static bool have_last_command;
static command_t last_command;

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

static bool json_threshold(cJSON *object, int32_t *out_centi_c)
{
    const cJSON *item =
        cJSON_GetObjectItemCaseSensitive(object, "threshold");
    if (!cJSON_IsNumber(item) || !isfinite(item->valuedouble)) {
        return false;
    }

    double centi_c = item->valuedouble * 100.0;
    if (centi_c < SETPOINT_MIN_CENTI_C ||
        centi_c > SETPOINT_MAX_CENTI_C ||
        fabs(centi_c - round(centi_c)) > 0.000001) {
        return false;
    }

    *out_centi_c = (int32_t)round(centi_c);
    return true;
}

static bool parse_command(const char *payload, size_t payload_length,
                          command_t *out_command, bool *out_seq_valid,
                          const char **out_error)
{
    *out_seq_valid = false;
    cJSON *json = cJSON_ParseWithLength(payload, payload_length);
    if (json == NULL || !cJSON_IsObject(json)) {
        cJSON_Delete(json);
        *out_error = "invalid";
        return false;
    }

    int64_t seq = 0;
    int64_t room_id = 0;
    bool valid_seq = json_integer(json, "seq", 0, UINT32_MAX, &seq);
    if (valid_seq) {
        out_command->seq = (uint32_t)seq;
        *out_seq_valid = true;
    }
    const cJSON *enabled =
        cJSON_GetObjectItemCaseSensitive(json, "enabled");
    bool valid_fields = valid_seq &&
        json_integer(json, "room", 1, 9, &room_id) &&
        cJSON_IsBool(enabled);
    bool valid_threshold = valid_fields &&
                           json_threshold(json, &out_command->threshold_centi_c);
    if (!valid_fields || !valid_threshold) {
        cJSON_Delete(json);
        *out_error = valid_fields ? "range" : "invalid";
        return false;
    }

    out_command->room_id = (int)room_id;
    out_command->enabled = cJSON_IsTrue(enabled);
    cJSON_Delete(json);
    return true;
}

static bool same_command(const command_t *left, const command_t *right)
{
    return left->room_id == right->room_id &&
           left->threshold_centi_c == right->threshold_centi_c &&
           left->enabled == right->enabled;
}

static esp_err_t publish_ack(uint32_t seq, bool ok, const char *error)
{
    char topic[MQTT_TOPIC_MAX_LENGTH];
    char payload[96];
    int topic_length = snprintf(topic, sizeof(topic), "%s/ack",
                                CONFIG_TEAM_NAME);
    int payload_length = ok
                             ? snprintf(payload, sizeof(payload),
                                        "{\"seq\":%" PRIu32 ",\"ok\":true}",
                                        seq)
                             : snprintf(payload, sizeof(payload),
                                        "{\"seq\":%" PRIu32
                                        ",\"ok\":false,\"err\":\"%s\"}",
                                        seq, error);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(topic) ||
        payload_length < 0 || (size_t)payload_length >= sizeof(payload)) {
        return ESP_ERR_INVALID_SIZE;
    }
    return common_mqtt_publish(topic, payload, payload_length, MQTT_QOS,
                               false, NULL);
}

static pending_ack_t *find_pending_ack(uint32_t seq)
{
    for (size_t i = 0; i < DISPLAY_PENDING_ACK_COUNT; i++) {
        if (pending_acks[i].active && pending_acks[i].command.seq == seq) {
            return &pending_acks[i];
        }
    }
    return NULL;
}

static pending_ack_t *find_free_pending_ack(void)
{
    for (size_t i = 0; i < DISPLAY_PENDING_ACK_COUNT; i++) {
        if (!pending_acks[i].active) {
            return &pending_acks[i];
        }
    }
    return NULL;
}

static void handle_command(const esp_mqtt_event_handle_t event)
{
    if (event->topic == NULL || event->data == NULL ||
        event->topic_len <= 0 || event->data_len <= 0 ||
        event->data_len > MQTT_JSON_MAX_LENGTH ||
        event->current_data_offset != 0 ||
        event->data_len != event->total_data_len) {
        ESP_LOGW(TAG, "Ignoring incomplete or oversized command");
        return;
    }

    char command_topic[MQTT_TOPIC_MAX_LENGTH];
    int topic_length = snprintf(command_topic, sizeof(command_topic),
                                "%s/cmd", CONFIG_TEAM_NAME);
    if (topic_length < 0 || (size_t)topic_length >= sizeof(command_topic) ||
        (size_t)event->topic_len != (size_t)topic_length ||
        memcmp(event->topic, command_topic, (size_t)topic_length) != 0) {
        return;
    }

    command_t command = { 0 };
    bool seq_valid = false;
    const char *error = NULL;
    if (!parse_command(event->data, (size_t)event->data_len,
                       &command, &seq_valid, &error)) {
        ESP_LOGW(TAG, "Rejecting command: %s", error);
        if (seq_valid) {
            esp_err_t err = publish_ack(command.seq, false, error);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Rejected command ack failed: %s",
                         esp_err_to_name(err));
            }
        }
        return;
    }

    pending_ack_t *pending = find_pending_ack(command.seq);
    if (pending != NULL) {
        if (!same_command(&command, &pending->command)) {
            esp_err_t err = publish_ack(command.seq, false, "seq");
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Conflicting duplicate ack failed: %s",
                         esp_err_to_name(err));
            }
        }
        return;
    }

    if (have_last_command) {
        uint32_t delta = command.seq - last_command.seq;
        if (delta == 0) {
            error = same_command(&command, &last_command) ? NULL : "seq";
            esp_err_t err = publish_ack(command.seq, error == NULL, error);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Duplicate command ack failed: %s",
                         esp_err_to_name(err));
            }
            return;
        }
        if (delta >= UINT32_C(0x80000000)) {
            error = "seq";
            esp_err_t err = publish_ack(command.seq, false, error);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Stale command ack failed: %s",
                         esp_err_to_name(err));
            }
            return;
        }
    }

    pending_ack_t *free_ack = find_free_pending_ack();
    if (free_ack == NULL) {
        esp_err_t err = publish_ack(command.seq, false, "busy");
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Busy command ack failed: %s", esp_err_to_name(err));
        }
        return;
    }

    char topic[MQTT_TOPIC_MAX_LENGTH];
    char payload[96];
    int setpoint_topic_length =
        snprintf(topic, sizeof(topic), "%s/room/%d/setpoint",
                 CONFIG_TEAM_NAME, command.room_id);
    int payload_length =
        snprintf(payload, sizeof(payload),
                 "{\"threshold\":%" PRId32 ".%02" PRId32
                 ",\"enabled\":%s}",
                 command.threshold_centi_c / 100,
                 command.threshold_centi_c % 100,
                 command.enabled ? "true" : "false");
    if (setpoint_topic_length < 0 ||
        (size_t)setpoint_topic_length >= sizeof(topic) ||
        payload_length < 0 || (size_t)payload_length >= sizeof(payload)) {
        error = "invalid";
    } else {
        int publish_message_id = 0;
        esp_err_t err = common_mqtt_publish(topic, payload, payload_length,
                                             MQTT_QOS, true,
                                             &publish_message_id);
        if (err == ESP_OK) {
            last_command = command;
            have_last_command = true;
            free_ack->active = true;
            free_ack->publish_message_id = publish_message_id;
            free_ack->command = command;
            return;
        } else {
            ESP_LOGE(TAG, "Setpoint relay failed: %s", esp_err_to_name(err));
            error = "publish";
        }
    }

    esp_err_t err = publish_ack(command.seq, error == NULL, error);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Command ack failed: %s", esp_err_to_name(err));
    }
}

static bool topic_room_id(const char *topic, size_t topic_length, int *out_room_id)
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
    const cJSON *temp = json == NULL ? NULL :
                        cJSON_GetObjectItemCaseSensitive(json, "temp");
    const cJSON *threshold = json == NULL ? NULL :
                             cJSON_GetObjectItemCaseSensitive(json, "threshold");
    const cJSON *enabled = json == NULL ? NULL :
                           cJSON_GetObjectItemCaseSensitive(json, "enabled");
    const cJSON *heater = json == NULL ? NULL :
                          cJSON_GetObjectItemCaseSensitive(json, "heater");
    const cJSON *timestamp = json == NULL ? NULL :
                             cJSON_GetObjectItemCaseSensitive(json, "ts");
    const cJSON *buffered = json == NULL ? NULL :
                            cJSON_GetObjectItemCaseSensitive(json, "buf");
    bool valid = cJSON_IsObject(json) && cJSON_IsNumber(temp) &&
                 isfinite(temp->valuedouble) && cJSON_IsNumber(threshold) &&
                 isfinite(threshold->valuedouble) && cJSON_IsBool(enabled) &&
                 (cJSON_IsNull(heater) || cJSON_IsBool(heater)) &&
                 cJSON_IsNumber(timestamp) &&
                 cJSON_IsBool(buffered);
    if (!valid) {
        ESP_LOGW(TAG, "Ignoring invalid telemetry for room %d", room_id);
        cJSON_Delete(json);
        return;
    }

    if (cJSON_IsFalse(buffered)) {
        portENTER_CRITICAL(&rooms_mux);
        rooms[room_id].seen = true;
        rooms[room_id].stale = false;
        rooms[room_id].last_seen_ms = esp_timer_get_time() / 1000;
        portEXIT_CRITICAL(&rooms_mux);
    }
    ESP_LOGI(TAG,
             "room %d temp=%.2f C threshold=%.2f C enabled=%s heater=%s buf=%s",
             room_id, temp->valuedouble, threshold->valuedouble,
             cJSON_IsTrue(enabled) ? "true" : "false",
             cJSON_IsNull(heater) ? "unknown" :
                 (cJSON_IsTrue(heater) ? "true" : "false"),
             cJSON_IsTrue(buffered) ? "true" : "false");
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
        char command_topic[MQTT_TOPIC_MAX_LENGTH];
        char telemetry_topic[MQTT_TOPIC_MAX_LENGTH];
        int command_length = snprintf(command_topic, sizeof(command_topic),
                                      "%s/cmd", CONFIG_TEAM_NAME);
        int telemetry_length = snprintf(telemetry_topic, sizeof(telemetry_topic),
                                        "%s/room/+/telemetry",
                                        CONFIG_TEAM_NAME);
        if (command_length < 0 ||
            (size_t)command_length >= sizeof(command_topic) ||
            telemetry_length < 0 ||
            (size_t)telemetry_length >= sizeof(telemetry_topic)) {
            ESP_LOGE(TAG, "MQTT subscription topic too long");
            return;
        }
        esp_err_t err = common_mqtt_subscribe(command_topic, MQTT_QOS);
        if (err == ESP_OK) {
            err = common_mqtt_subscribe(telemetry_topic, MQTT_QOS);
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "MQTT subscription failed: %s",
                     esp_err_to_name(err));
        }
    } else if (event->event_id == MQTT_EVENT_DATA) {
        handle_command(event);
        handle_telemetry(event);
    } else if (event->event_id == MQTT_EVENT_PUBLISHED) {
        for (size_t i = 0; i < DISPLAY_PENDING_ACK_COUNT; i++) {
            pending_ack_t *pending = &pending_acks[i];
            if (pending->active &&
                pending->publish_message_id == event->msg_id) {
                esp_err_t err = publish_ack(pending->command.seq, true, NULL);
                pending->active = false;
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "Command ack failed: %s",
                             esp_err_to_name(err));
                }
                break;
            }
        }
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
