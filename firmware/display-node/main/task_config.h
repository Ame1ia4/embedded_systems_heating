#pragma once

// All task priorities, stack sizes, cores and queue lengths for the display-node.
// Provisional until the team agrees the task structure (see CLAUDE.md).

#define APP_CORE 1

#define INPUT_TASK_PRIORITY    8
#define INPUT_TASK_STACK_BYTES 3072

#define DISPLAY_TASK_PRIORITY    6
#define DISPLAY_TASK_STACK_BYTES 3072

#define BUTTON_QUEUE_LEN  8  // Room for the edges of one bouncy press.
#define DISPLAY_QUEUE_LEN 1  // Only the latest room matters; senders use xQueueOverwrite.
