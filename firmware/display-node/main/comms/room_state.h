#pragma once

#include "esp_err.h"

// Marks every room as just seen and starts the task that logs stale rooms.
// Call once at boot, before MQTT starts.
esp_err_t room_state_start(void);

// Records live telemetry for room_id (FIRST_ROOM..FIRST_ROOM + ROOM_COUNT - 1).
// Ignores an out-of-range room_id. Safe to call from any task.
void room_state_mark_seen(int room_id);
