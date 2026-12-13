#pragma once

#include "esp_err.h"
#include "hal/adc_types.h"

esp_err_t adc_oneshot_channel_to_io(adc_unit_t unit, adc_channel_t channel,
                                    int *gpio);
