#pragma once

#include "sdkconfig.h"

// Call once a second from app_main. Prints CPU load and free stack for every
// task each minute, and after LOAD_TEST_START_S overloads both cores with
// low-priority work. Compiled in only with CONFIG_TIMING_TEST.
#if CONFIG_TIMING_TEST
void load_test_tick(void);
#else
static inline void load_test_tick(void) {}
#endif
