#include "temp_sensor.h"

#include "esp_adc/adc_oneshot.h"

#define SENSOR_CHANNEL ADC_CHANNEL_0
#define SAMPLES        16

static adc_oneshot_unit_handle_t adc;

esp_err_t temp_sensor_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = { .unit_id = ADC_UNIT_1 };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &adc);
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_0,
        .bitwidth = ADC_BITWIDTH_12,
    };
    return adc_oneshot_config_channel(adc, SENSOR_CHANNEL, &chan_cfg);
}

esp_err_t read_temp_sensor(float *out_raw)
{
    int sum = 0;
    for (int i = 0; i < SAMPLES; i++) {
        int raw;
        esp_err_t err = adc_oneshot_read(adc, SENSOR_CHANNEL, &raw);
        if (err != ESP_OK) {
            return err;
        }
        sum += raw;
    }

    *out_raw = (float)sum / SAMPLES;
    return ESP_OK;
}

float adc_reading_to_celsius(float raw)
{
    float mv = raw * 1100.0f / 4095.0f;
    return mv / 10.0f;
}
