#pragma once

#include "esp_err.h"
#include "hal/adc_types.h"

/** Create the shared ADC1 oneshot unit. Repeated calls are safe.
 *  Initialize and configure channels before starting sensor consumers.
 */
esp_err_t adc1_reader_init(void);
/** Release ADC1 after all sensor consumers have stopped. Safe before init. */
esp_err_t adc1_reader_deinit(void);

/** Configure a channel for 12-bit raw reads at 12 dB attenuation. */
esp_err_t adc1_reader_configure_channel(adc_channel_t channel);

/** Read a raw conversion from a previously configured ADC1 channel.
 *  Returns ESP_ERR_INVALID_STATE before init, or the ADC driver's error.
 */
esp_err_t adc1_reader_read_raw(adc_channel_t channel, int *raw);
