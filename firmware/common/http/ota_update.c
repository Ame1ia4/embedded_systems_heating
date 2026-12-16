#include "ota_update.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "fw_version.h"
#include "heating_config.h"
#include "heating_protocol.h"
#include "mqtt_transport.h"
#include "sdkconfig.h"

#define OTA_URL_MAX_LEN        192U
#define OTA_STATUS_MAX_LEN     64U
#define OTA_PROGRESS_STEP_PCT  10
#define OTA_PERCENT            100
#define OTA_STATUS_BUSY        "busy"

// Task notification bits: one per kind of request.
#define OTA_NOTIFY_CHECK           (1U << 0)
#define OTA_NOTIFY_PUBLISH_VERSION (1U << 1)

static const char *TAG = "ota_update";
static TaskHandle_t ota_task_handle;
static ota_update_self_test_t node_self_test;
static ota_update_before_restart_t node_before_restart;
static char image_url[OTA_URL_MAX_LEN];
static char status_topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
static char version_topic[HEATING_PROTOCOL_TOPIC_MAX_LEN];
// True while a check runs, and until a new image has passed its self-test.
static atomic_bool busy = true;
// Counted, not logged: anyone on the broker can send check requests.
static atomic_uint busy_replies;
static atomic_uint busy_status_failures;
static atomic_uint checks_run;
static atomic_uint status_failures;

static const char *state_name(esp_ota_img_states_t state)
{
    switch (state) {
    case ESP_OTA_IMG_NEW:            return "NEW";
    case ESP_OTA_IMG_PENDING_VERIFY: return "PENDING_VERIFY";
    case ESP_OTA_IMG_VALID:          return "VALID";
    case ESP_OTA_IMG_INVALID:        return "INVALID";
    case ESP_OTA_IMG_ABORTED:        return "ABORTED";
    default:                         return "UNDEFINED";
    }
}

static void log_boot_info(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_app_desc_t *app = esp_app_get_description();
    esp_ota_img_states_t state;

    ESP_LOGI(TAG, "running %s v%s from slot %s", app->project_name,
             app->version, running->label);
    if (esp_ota_get_state_partition(running, &state) == ESP_OK) {
        ESP_LOGI(TAG, "slot state: %s", state_name(state));
    } else {
        ESP_LOGI(TAG, "slot state: none (flashed over USB, not by OTA)");
    }
}

// Publishes the status (QoS 1, not retained) if MQTT is up. Logs it only if
// log_it: statuses a host can repeat by sending checks are counted instead.
static void publish_status(bool log_it, const char *format, ...)
{
    char status[OTA_STATUS_MAX_LEN];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(status, sizeof(status), format, args);
    va_end(args);
    if (length < 0) {
        return;
    }
    if ((size_t)length >= sizeof(status)) {
        length = (int)sizeof(status) - 1;
    }

    if (log_it) {
        ESP_LOGI(TAG, "%s", status);
    }
    esp_err_t err = common_mqtt_publish(status_topic, status, length,
                                        HEATING_PROTOCOL_QOS, false, NULL);
    if (err == ESP_OK) {
        return;
    }
    if (log_it) {
        ESP_LOGW(TAG, "status not published: %s", esp_err_to_name(err));
    } else {
        atomic_fetch_add_explicit(&status_failures, 1, memory_order_relaxed);
    }
}

static void publish_version(void)
{
    const char *version = esp_app_get_description()->version;
    esp_err_t err = common_mqtt_publish(version_topic, version,
                                        (int)strlen(version),
                                        HEATING_PROTOCOL_QOS, true, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "version not published: %s", esp_err_to_name(err));
    }
}

// Makes the node safe first, so its outputs are off during the reboot delay.
static void prepare_for_restart(void)
{
    if (node_before_restart != NULL) {
        node_before_restart();
    }
}

static bool self_test_passes(void)
{
    TickType_t start = xTaskGetTickCount();
    while ((TickType_t)(xTaskGetTickCount() - start) <
           pdMS_TO_TICKS(OTA_SELF_TEST_TIMEOUT_MS)) {
        if (common_mqtt_is_connected() &&
            (node_self_test == NULL || node_self_test())) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(OTA_SELF_TEST_POLL_MS));
    }
    return false;
}

// True if this image was just installed by OTA and is not yet confirmed.
static bool running_image_is_pending(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(running, &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

// If this image is new and not yet trusted, keep it or roll back (and reboot).
static void confirm_or_roll_back(void)
{
    if (!running_image_is_pending()) {
        return;
    }

    ESP_LOGI(TAG, "new image: running self-test");
    const char *version = esp_app_get_description()->version;
    if (self_test_passes()) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err == ESP_OK) {
            // The host waits for this, not the version, to report success.
            publish_status(true, "valid %.32s", version);
        } else {
            // Still pending: the next reboot rolls back.
            publish_status(true, "failed mark valid %s", esp_err_to_name(err));
        }
        return;
    }
    // Reaches the host only if MQTT is up (the node's own check failed).
    prepare_for_restart();
    publish_status(true, "failed self-test %.32s, rolling back", version);
    vTaskDelay(pdMS_TO_TICKS(OTA_REBOOT_DELAY_MS));
    esp_err_t err = esp_ota_mark_app_invalid_rollback_and_reboot();
    ESP_LOGE(TAG, "rollback failed: %s", esp_err_to_name(err));
}

// Checks the image header; false (with a status) if it must not be installed.
static bool image_is_acceptable(const esp_app_desc_t *incoming)
{
    const esp_app_desc_t *running = esp_app_get_description();

    if (strncmp(incoming->project_name, running->project_name,
                sizeof(incoming->project_name)) != 0) {
        publish_status(false, "failed wrong image %.32s", incoming->project_name);
        return false;
    }

    // Don't take back a version that already failed its self-test here.
    const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
    esp_app_desc_t bad_desc;
    if (bad != NULL &&
        esp_ota_get_partition_description(bad, &bad_desc) == ESP_OK &&
        strncmp(bad_desc.version, incoming->version,
                sizeof(bad_desc.version)) == 0) {
        publish_status(false, "failed %.32s was rolled back before", incoming->version);
        return false;
    }

    if (!fw_version_is_newer(running->version, incoming->version)) {
        publish_status(false, "up_to_date");
        return false;
    }
    return true;
}

// Downloads the rest of the image into the other slot, publishing progress.
static esp_err_t download_image(esp_https_ota_handle_t handle)
{
    int last_pct = -OTA_PROGRESS_STEP_PCT;
    int total = esp_https_ota_get_image_size(handle);
    esp_err_t err;
    while ((err = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int got = esp_https_ota_get_image_len_read(handle);
        int pct = total > 0 ? (int)((int64_t)got * OTA_PERCENT / total) : 0;
        if (pct >= last_pct + OTA_PROGRESS_STEP_PCT) {
            publish_status(false, "downloading %d%%", pct);
            last_pct = pct;
        }
    }
    if (err == ESP_OK && !esp_https_ota_is_complete_data_received(handle)) {
        err = ESP_FAIL;
    }
    return err;
}

// Returns only if there was nothing to install or the update failed.
static void check_and_update(void)
{
    atomic_fetch_add_explicit(&checks_run, 1, memory_order_relaxed);
    publish_status(false, "checking");

    esp_http_client_config_t http = {
        .url = image_url,
        .timeout_ms = OTA_HTTP_TIMEOUT_MS,
        .keep_alive_enable = true,
    };
    esp_https_ota_config_t ota_config = { .http_config = &http };
    esp_https_ota_handle_t handle = NULL;

    esp_err_t err = esp_https_ota_begin(&ota_config, &handle);
    if (err != ESP_OK) {
        publish_status(false, "failed %s", esp_err_to_name(err));
        return;
    }

    // The image header arrives first: check it before downloading the rest.
    esp_app_desc_t incoming;
    err = esp_https_ota_get_img_desc(handle, &incoming);
    if (err != ESP_OK) {
        publish_status(false, "failed no image header %s", esp_err_to_name(err));
        (void)esp_https_ota_abort(handle);
        return;
    }
    if (!image_is_acceptable(&incoming)) {
        (void)esp_https_ota_abort(handle);
        return;
    }

    err = download_image(handle);
    if (err != ESP_OK) {
        publish_status(false, "failed download %s", esp_err_to_name(err));
        (void)esp_https_ota_abort(handle);
        return;
    }

    // Checks the image and switches the boot slot.
    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        publish_status(false, "failed image rejected %s", esp_err_to_name(err));
        return;
    }
    prepare_for_restart();
    publish_status(true, "rebooting %.32s", incoming.version);
    vTaskDelay(pdMS_TO_TICKS(OTA_REBOOT_DELAY_MS));
    esp_restart();
}

static void ota_task(void *task_arg)
{
    (void)task_arg;
    confirm_or_roll_back();
    atomic_store(&busy, false);

    for (;;) {
        uint32_t requests = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &requests, portMAX_DELAY) != pdPASS) {
            continue;
        }
        if (requests & OTA_NOTIFY_PUBLISH_VERSION) {
            publish_version();
        }
        if (requests & OTA_NOTIFY_CHECK) {
            check_and_update();
            atomic_store(&busy, false);
        }
    }

    vTaskDelete(NULL);
}

esp_err_t ota_update_start(const ota_update_config_t *config)
{
    if (config == NULL || ota_task_handle != NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    log_boot_info();

    if (!heating_protocol_topic_ota_status(status_topic, sizeof(status_topic),
                                           config->room_id) ||
        !heating_protocol_topic_version(version_topic, sizeof(version_topic),
                                        config->room_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    // Named after the project; a sensor's room is compiled in, so each room has its own file.
    const char *project = esp_app_get_description()->project_name;
    int length;
    if (config->room_id == HEATING_PROTOCOL_DISPLAY_NODE) {
        length = snprintf(image_url, sizeof(image_url), "%s/%s.bin",
                          CONFIG_OTA_BASE_URL, project);
    } else {
        length = snprintf(image_url, sizeof(image_url), "%s/%s_room%d.bin",
                          CONFIG_OTA_BASE_URL, project, config->room_id);
    }
    if (length < 0 || (size_t)length >= sizeof(image_url)) {
        return ESP_ERR_INVALID_SIZE;
    }
    ESP_LOGI(TAG, "updates come from %s", image_url);

    node_self_test = config->self_test;
    node_before_restart = config->before_restart;
    if (xTaskCreate(ota_task, "ota", config->task_stack_size, NULL,
                    config->task_priority, &ota_task_handle) != pdPASS) {
        ota_task_handle = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool ota_update_request_check(void)
{
    if (ota_task_handle == NULL) {
        return false;
    }
    bool expected = false;
    if (!atomic_compare_exchange_strong(&busy, &expected, true)) {
        // Queued, not published: this runs in the MQTT event handler.
        atomic_fetch_add_explicit(&busy_replies, 1, memory_order_relaxed);
        if (common_mqtt_enqueue(status_topic, OTA_STATUS_BUSY,
                                (int)strlen(OTA_STATUS_BUSY),
                                HEATING_PROTOCOL_QOS, false) != ESP_OK) {
            atomic_fetch_add_explicit(&busy_status_failures, 1,
                                      memory_order_relaxed);
        }
        return false;
    }
    (void)xTaskNotify(ota_task_handle, OTA_NOTIFY_CHECK, eSetBits);
    return true;
}

void ota_update_warn_if_unconfirmed(void)
{
    if (running_image_is_pending()) {
        ESP_LOGW(TAG, "OTA task not running: this new image is never confirmed "
                 "and rolls back on the next reset");
    }
}

void ota_update_request_version_publish(void)
{
    if (ota_task_handle != NULL) {
        (void)xTaskNotify(ota_task_handle, OTA_NOTIFY_PUBLISH_VERSION, eSetBits);
    }
}

void ota_update_get_stats(ota_update_stats_t *out_stats)
{
    out_stats->busy_replies =
        (uint32_t)atomic_load_explicit(&busy_replies, memory_order_relaxed);
    out_stats->busy_status_failures =
        (uint32_t)atomic_load_explicit(&busy_status_failures, memory_order_relaxed);
    out_stats->checks_run =
        (uint32_t)atomic_load_explicit(&checks_run, memory_order_relaxed);
    out_stats->status_failures =
        (uint32_t)atomic_load_explicit(&status_failures, memory_order_relaxed);
}

void ota_update_log_stats_if_changed(ota_update_stats_t *last_stats)
{
    ota_update_stats_t stats;
    ota_update_get_stats(&stats);
    if (memcmp(&stats, last_stats, sizeof(stats)) == 0) {
        return;
    }
    ESP_LOGI(TAG, "since boot: %" PRIu32 " checks run, %" PRIu32
             " statuses not published, %" PRIu32 " requests answered busy (%"
             PRIu32 " busy status not queued)",
             stats.checks_run, stats.status_failures,
             stats.busy_replies, stats.busy_status_failures);
    *last_stats = stats;
}
