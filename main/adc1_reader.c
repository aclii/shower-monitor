#include "adc1_reader.h"

#include <stddef.h>

#include "esp_adc/adc_oneshot.h"

static adc_oneshot_unit_handle_t s_adc1_unit;

esp_err_t adc1_reader_init(void)
{
    if (s_adc1_unit != NULL) {
        return ESP_OK;
    }

    const adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = ADC_UNIT_1,
    };
    return adc_oneshot_new_unit(&unit_config, &s_adc1_unit);
}

esp_err_t adc1_reader_deinit(void)
{
    if (s_adc1_unit == NULL) {
        return ESP_OK;
    }

    const esp_err_t err = adc_oneshot_del_unit(s_adc1_unit);
    if (err == ESP_OK) {
        s_adc1_unit = NULL;
    }
    return err;
}

esp_err_t adc1_reader_configure_channel(adc_channel_t channel)
{
    if (s_adc1_unit == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const adc_oneshot_chan_cfg_t channel_config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    return adc_oneshot_config_channel(s_adc1_unit, channel, &channel_config);
}

esp_err_t adc1_reader_read_raw(adc_channel_t channel, int *raw)
{
    if (s_adc1_unit == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (raw == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    return adc_oneshot_read(s_adc1_unit, channel, raw);
}
