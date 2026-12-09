#include "temp_sensor.h"

#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

#define SENSOR_UNIT    ADC_UNIT_1
#define SENSOR_CHANNEL ADC_CHANNEL_0
#define SENSOR_ATTEN   ADC_ATTEN_DB_0
#define SENSOR_BITS    ADC_BITWIDTH_12
#define SAMPLES        16

static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t cali;

esp_err_t temp_sensor_init(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = { .unit_id = SENSOR_UNIT };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &adc);
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = SENSOR_ATTEN,
        .bitwidth = SENSOR_BITS,
    };
    err = adc_oneshot_config_channel(adc, SENSOR_CHANNEL, &chan_cfg);
    if (err != ESP_OK) {
        return err;
    }

    adc_cali_line_fitting_config_t cali_cfg = {
        .unit_id = SENSOR_UNIT,
        .atten = SENSOR_ATTEN,
        .bitwidth = SENSOR_BITS,
        .default_vref = 1100,
    };
    return adc_cali_create_scheme_line_fitting(&cali_cfg, &cali);
}

esp_err_t read_temp_sensor(int *out_raw)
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

    *out_raw = (sum + SAMPLES / 2) / SAMPLES;
    return ESP_OK;
}

esp_err_t adc_reading_to_celsius(int raw, float *out_celsius)
{
    int mv;
    esp_err_t err = adc_cali_raw_to_voltage(cali, raw, &mv);
    if (err != ESP_OK) {
        return err;
    }

    *out_celsius = mv / 10.0f;
    return ESP_OK;
}
