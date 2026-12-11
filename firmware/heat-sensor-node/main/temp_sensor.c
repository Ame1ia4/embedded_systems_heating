#include "temp_sensor.h"
#include "pins.h"

#include <stddef.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"

#define SENSOR_UNIT    ADC_UNIT_1
#define SENSOR_ATTEN   ADC_ATTEN_DB_2_5
#define SENSOR_BITS    ADC_BITWIDTH_12
#define TEMP_SENSOR_SAMPLES 16
#define TEMP_SENSOR_DEFAULT_VREF_MV 1100
#define LM35_MV_PER_C 10.0f

static const char *TAG = "temp_sensor";

static adc_oneshot_unit_handle_t adc = NULL;
static adc_cali_handle_t cali = NULL;  // Non-NULL only after init fully succeeds.

esp_err_t temp_sensor_init(void)
{
    if (cali != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    adc_oneshot_unit_init_cfg_t unit_cfg = { .unit_id = SENSOR_UNIT };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &adc);
    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = SENSOR_ATTEN,
        .bitwidth = SENSOR_BITS,
    };
    err = adc_oneshot_config_channel(adc, TEMP_SENSOR_ADC_CHANNEL, &chan_cfg);

    adc_cali_handle_t new_cali = NULL;
    if (err == ESP_OK) {
        adc_cali_line_fitting_config_t cali_cfg = {
            .unit_id = SENSOR_UNIT,
            .atten = SENSOR_ATTEN,
            .bitwidth = SENSOR_BITS,
            .default_vref = TEMP_SENSOR_DEFAULT_VREF_MV,
        };
        err = adc_cali_create_scheme_line_fitting(&cali_cfg, &new_cali);
    }

    if (err != ESP_OK) {
        // Release the ADC unit so a later retry of init can claim it again.
        esp_err_t del_err = adc_oneshot_del_unit(adc);
        if (del_err != ESP_OK) {
            ESP_LOGE(TAG, "adc_oneshot_del_unit failed: %s", esp_err_to_name(del_err));
        }
        adc = NULL;
        return err;
    }

    cali = new_cali;
    return ESP_OK;
}

esp_err_t temp_sensor_deinit(void)
{
    if (cali == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = adc_cali_delete_scheme_line_fitting(cali);
    cali = NULL;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc_cali_delete_scheme_line_fitting failed: %s", esp_err_to_name(err));
    }

    esp_err_t del_err = adc_oneshot_del_unit(adc);
    adc = NULL;
    if (del_err != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_del_unit failed: %s", esp_err_to_name(del_err));
        if (err == ESP_OK) {
            err = del_err;
        }
    }
    return err;
}

esp_err_t temp_sensor_read(int *out_raw)
{
    if (out_raw == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cali == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    int sum = 0;
    for (int i = 0; i < TEMP_SENSOR_SAMPLES; i++) {
        int raw;
        esp_err_t err = adc_oneshot_read(adc, TEMP_SENSOR_ADC_CHANNEL, &raw);
        if (err != ESP_OK) {
            return err;
        }
        sum += raw;
    }

    *out_raw = (sum + TEMP_SENSOR_SAMPLES / 2) / TEMP_SENSOR_SAMPLES;
    return ESP_OK;
}

esp_err_t temp_sensor_raw_to_celsius(int raw, float *out_celsius)
{
    if (out_celsius == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cali == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    int mv;
    esp_err_t err = adc_cali_raw_to_voltage(cali, raw, &mv);
    if (err != ESP_OK) {
        return err;
    }

    *out_celsius = mv / LM35_MV_PER_C;
    return ESP_OK;
}
