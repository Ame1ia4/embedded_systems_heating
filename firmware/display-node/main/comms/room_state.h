#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool has_temperature;  // False until the first live reading since boot.
    bool stale;
    int32_t temperature_centi_c;
} room_reading_t;

// Marks every room as just seen and starts the task that logs stale rooms.
// Call once at boot, before MQTT starts.
esp_err_t room_state_start(void);

// Records a live reading for room_id (FIRST_ROOM..FIRST_ROOM + ROOM_COUNT - 1).
// Ignores an out-of-range room_id. Safe to call from any task.
void room_state_record(int room_id, int32_t temperature_centi_c);

// Copies room_id's latest reading. Returns false if room_id is out of range.
// Safe to call from any task.
bool room_state_get(int room_id, room_reading_t *out_reading);
