#include "room_config.h"

#include <stdint.h>

#include "heating_protocol.h"
#include "nvs.h"
#include "nvs_flash.h"

#define ROOM_CONFIG_PARTITION "room_cfg"
#define ROOM_CONFIG_NAMESPACE "room"
#define ROOM_CONFIG_KEY       "room_id"

// Written once by room_config_load() before the tasks that read it start.
static int room_id;

esp_err_t room_config_load(void)
{
    esp_err_t err = nvs_flash_init_partition(ROOM_CONFIG_PARTITION);
    if (err != ESP_OK) {
        return err;
    }

    nvs_handle_t handle;
    err = nvs_open_from_partition(ROOM_CONFIG_PARTITION, ROOM_CONFIG_NAMESPACE,
                                  NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t value = 0;
    err = nvs_get_u8(handle, ROOM_CONFIG_KEY, &value);
    nvs_close(handle);
    if (err != ESP_OK) {
        return err;
    }
    if (value < HEATING_PROTOCOL_ROOM_ID_MIN ||
        value > HEATING_PROTOCOL_ROOM_ID_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    room_id = value;
    return ESP_OK;
}

int room_config_get_id(void)
{
    return room_id;
}
