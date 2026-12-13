#pragma once

// Owns the LCD. arg is display_q, carrying the selected room (uint8_t).
// display_q has length 1: senders must use xQueueOverwrite(), not xQueueSend().
void display_task(void *arg);
