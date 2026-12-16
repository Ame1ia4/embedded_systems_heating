#pragma once

// Provisional until the team agrees the task structure (see CLAUDE.md).

#define APP_CORE 1

#define INPUT_TASK_PRIORITY   8
#define INPUT_TASK_STACK_SIZE 3072

#define DISPLAY_TASK_PRIORITY   6
#define DISPLAY_TASK_STACK_SIZE 3072
#define DISPLAY_REFRESH_PERIOD_MS 500U

#define BUTTON_QUEUE_LEN  8
#define DISPLAY_QUEUE_LEN 1

#define DISPLAY_STALE_AFTER_MS        15000U
#define DISPLAY_STALE_CHECK_PERIOD_MS 1000U
#define DISPLAY_STALE_TASK_STACK_SIZE 3072U
#define DISPLAY_STALE_TASK_PRIORITY   3U

// app_main (priority 1) logs changed counters this often.
#define STATS_LOG_PERIOD_MS 30000U
// OTA download and self-test (common/http/ota_update.c): lowest priority, HTTP needs a large stack.
#define OTA_TASK_STACK_SIZE 8192U
#define OTA_TASK_PRIORITY   2U
