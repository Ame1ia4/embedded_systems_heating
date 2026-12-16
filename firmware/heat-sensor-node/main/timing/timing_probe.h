#pragma once

#include "esp_err.h"
#include "sdkconfig.h"

// Times each control cycle: TIMING_PIN is high while the cycle runs, and the
// same interval is timed with esp_timer. Compiled in only with CONFIG_TIMING_TEST.
#if CONFIG_TIMING_TEST

esp_err_t timing_probe_init(void);

// Only the sensor task calls these. They never block or log.
void timing_probe_begin(void);
void timing_probe_end(void);

// Prints the queued samples as "TIMING,control,<start_us>,<run_us>". It logs,
// so only low-priority tasks may call it.
void timing_probe_log(void);

#else

static inline esp_err_t timing_probe_init(void) { return ESP_OK; }
static inline void timing_probe_begin(void) {}
static inline void timing_probe_end(void) {}
static inline void timing_probe_log(void) {}

#endif
