#pragma once

// All task priorities, stack sizes, cores and queue lengths for the display-node.

#define APP_CORE 1  // Core 0 is left for Wi-Fi.

#define DISPLAY_TASK_PRIORITY    6
#define DISPLAY_TASK_STACK_BYTES 3072

#define DISPLAY_QUEUE_LEN 1  // Holds only the latest room; written with xQueueOverwrite.
