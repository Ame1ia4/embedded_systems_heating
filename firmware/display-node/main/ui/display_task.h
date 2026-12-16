#pragma once

// Owns the LCD and shows the selected room's latest telemetry.
// arg is display_q, carrying the selected room (uint8_t).
// display_q has length 1: senders must use xQueueOverwrite(), not xQueueSend().
void display_task(void *arg);
