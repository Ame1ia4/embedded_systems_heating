#pragma once

#include "esp_err.h"

// Reads this board's room ID (1-9) from the room_cfg partition, written once
// per board over USB (see README). Call once in app_main before other tasks
// use the ID. Returns an error if the ID is missing or out of range.
esp_err_t room_config_load(void);

// The room ID loaded by room_config_load(), or 0 if none was loaded.
int room_config_get_id(void);
