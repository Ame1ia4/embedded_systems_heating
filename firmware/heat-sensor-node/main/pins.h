#pragma once

#include "hal/adc_types.h"
#include "soc/gpio_num.h"

#define TEMP_SENSOR_ADC_CHANNEL ADC_CHANNEL_0

#define RADIATOR_LED_GPIO GPIO_NUM_13

// Timing test only (CONFIG_TIMING_TEST): high while a control cycle runs.
#define TIMING_PIN GPIO_NUM_26
