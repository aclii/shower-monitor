#include "audio_service.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "active_power.h"
#include "board_i2c.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#define SOUND_CAPTURE_SAMPLE_RATE_HZ 16000U
#define SOUND_CAPTURE_BLOCK_FRAMES SOUND_ANALYSIS_FRAME_SAMPLES
#define SOUND_CAPTURE_WARMUP_BLOCKS 5U
#define SOUND_CAPTURE_GAIN_DB 24.0f
#define AUDIO_POWER_SETTLE_MS 50U

/* Stock boards keep the I2C pull-ups powered through deep sleep. */
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
#define AUDIO_STARTUP_PRECHARGE_MS 100U
#define AUDIO_STARTUP_SETTLE_MS 100U
#else
#define AUDIO_STARTUP_PRECHARGE_MS 20U
#define AUDIO_STARTUP_SETTLE_MS AUDIO_POWER_SETTLE_MS
#endif

static const char *TAG = "audio";
static i2c_master_bus_handle_t s_i2c_bus;
static int16_t s_audio_capture_samples[SOUND_CAPTURE_BLOCK_FRAMES];

static const gpio_num_t s_audio_output_pins[] = {
    BOARD_AUDIO_MCLK_GPIO,
    BOARD_AUDIO_BCLK_GPIO,
    BOARD_AUDIO_WS_GPIO,
    BOARD_AUDIO_DOUT_GPIO,
};

static esp_err_t release_audio_pin_holds(void)
{
    esp_err_t first_err = ESP_OK;
    for (size_t i = 0;
         i < sizeof(s_audio_output_pins) / sizeof(s_audio_output_pins[0]);
         ++i) {
        const esp_err_t err = gpio_hold_dis(s_audio_output_pins[i]);
        if (first_err == ESP_OK && err != ESP_OK) {
            first_err = err;
        }
    }
    return first_err;
}

static void log_sound_features(const char *label,
                               const sound_features_t *features)
{
    ESP_LOGI(
        TAG,
        "%s: rms=%.1f dBFS flat=%.3f level_var=%.2f zcr=%.3f flux=%.3f "
        "low=%.3f centroid=%.3f peak=%.3f bands=%.3f %.3f %.3f %.3f %.3f %.3f",
        label, features->rms_dbfs, features->spectral_flatness,
        features->level_variation_db, features->zero_crossing_rate,
        features->spectral_flux, features->low_frequency_ratio,
        features->spectral_centroid, features->spectral_peak_ratio,
        features->band_ratio[0], features->band_ratio[1],
        features->band_ratio[2], features->band_ratio[3],
        features->band_ratio[4], features->band_ratio[5]);
}

static bool combine_sound_feature_windows(sound_features_t *combined,
                                          const sound_features_t *windows,
                                          size_t window_count)
{
    if (combined == NULL || windows == NULL || window_count == 0 ||
        window_count > SOUND_CAPTURE_WINDOW_COUNT) {
        return false;
    }
    memset(combined, 0, sizeof(*combined));
    double mean_square_level = 0.0;
    double band_mean[SOUND_FEATURE_BAND_COUNT] = {0};
    double band_second_moment[SOUND_FEATURE_BAND_COUNT] = {0};
    for (size_t window = 0; window < window_count; ++window) {
        mean_square_level += pow(10.0, (double)windows[window].rms_dbfs / 10.0);
        for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
            band_mean[band] += windows[window].band_ratio[band];
            band_second_moment[band] +=
                (double)windows[window].band_variation[band] *
                    windows[window].band_variation[band] +
                (double)windows[window].band_ratio[band] *
                    windows[window].band_ratio[band];
        }
        combined->level_variation_db += windows[window].level_variation_db;
        combined->spectral_flatness += windows[window].spectral_flatness;
        combined->zero_crossing_rate += windows[window].zero_crossing_rate;
        combined->spectral_flux += windows[window].spectral_flux;
        combined->low_frequency_ratio += windows[window].low_frequency_ratio;
        combined->spectral_centroid += windows[window].spectral_centroid;
        combined->spectral_peak_ratio += windows[window].spectral_peak_ratio;
    }
    const double count = (double)window_count;
    combined->rms_dbfs = (float)(10.0 * log10(mean_square_level / count));
    combined->level_variation_db /= count;
    combined->spectral_flatness /= count;
    combined->zero_crossing_rate /= count;
    combined->spectral_flux /= count;
    combined->low_frequency_ratio /= count;
    combined->spectral_centroid /= count;
    combined->spectral_peak_ratio /= count;
    for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
        band_mean[band] /= count;
        band_second_moment[band] /= count;
        const double variance = fmax(
            0.0, band_second_moment[band] - band_mean[band] * band_mean[band]);
        combined->band_ratio[band] = (float)band_mean[band];
        combined->band_variation[band] = (float)sqrt(variance);
    }
    return isfinite(combined->rms_dbfs);
}

size_t audio_service_window_count(uint32_t duration_ms)
{
    size_t window_count = duration_ms / 1000U + (duration_ms % 1000U != 0U);
    if (window_count == 0U) {
        window_count = 1U;
    }
    if (window_count > SOUND_CAPTURE_WINDOW_COUNT) {
        window_count = SOUND_CAPTURE_WINDOW_COUNT;
    }
    return window_count;
}

static bool capture_features(uint32_t duration_ms, audio_capture_t *capture)
{
    *capture = (audio_capture_t){0};
    sound_features_t *features = &capture->combined;
    /* Keep the I2S sample clock continuous while capture is in progress. */
    active_power_acquire();

    i2s_chan_handle_t rx_channel = NULL;
    const audio_codec_ctrl_if_t *control_if = NULL;
    const audio_codec_gpio_if_t *codec_gpio_if = NULL;
    const audio_codec_if_t *codec_if = NULL;
    const audio_codec_data_if_t *data_if = NULL;
    esp_codec_dev_handle_t codec_device = NULL;
    bool codec_opened = false;
    bool capture_succeeded = false;
    sound_feature_accumulator_t window_accumulator;
    sound_feature_accumulator_reset(&window_accumulator);
    capture->window_count = 0;

    ESP_LOGI(TAG, "Enabling microphone rail for %" PRIu32 " ms capture",
             duration_ms);
    esp_err_t err = release_audio_pin_holds();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not release audio GPIO holds: %s",
                 esp_err_to_name(err));
        goto cleanup;
    }
    err = gpio_set_level(BOARD_AUDIO_POWER_GPIO, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not enable audio rail: %s", esp_err_to_name(err));
        goto cleanup;
    }
    vTaskDelay(pdMS_TO_TICKS(AUDIO_POWER_SETTLE_MS));

    i2s_chan_config_t channel_config =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel_config.auto_clear = true;
    err = i2s_new_channel(&channel_config, NULL, &rx_channel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not create I2S RX channel: %s",
                 esp_err_to_name(err));
        goto cleanup;
    }

    const i2s_std_config_t i2s_config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SOUND_CAPTURE_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg =
            {
                .mclk = BOARD_AUDIO_MCLK_GPIO,
                .bclk = BOARD_AUDIO_BCLK_GPIO,
                .ws = BOARD_AUDIO_WS_GPIO,
                .dout = I2S_GPIO_UNUSED,
                .din = BOARD_AUDIO_DIN_GPIO,
                .invert_flags =
                    {
                        .mclk_inv = false,
                        .bclk_inv = false,
                        .ws_inv = false,
                    },
            },
    };
    err = i2s_channel_init_std_mode(rx_channel, &i2s_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not initialize I2S RX: %s", esp_err_to_name(err));
        goto cleanup;
    }

    audio_codec_i2c_cfg_t i2c_codec_config = {
        .port = I2C_NUM_0,
        .addr = BOARD_ES8311_I2C_ADDRESS_8BIT,
        .bus_handle = s_i2c_bus,
        .clock_speed_hz = 100000,
    };
    control_if = audio_codec_new_i2c_ctrl(&i2c_codec_config);
    codec_gpio_if = audio_codec_new_gpio();
    if (control_if == NULL || codec_gpio_if == NULL) {
        ESP_LOGE(TAG, "Could not create ES8311 control interfaces");
        goto cleanup;
    }

    es8311_codec_cfg_t es8311_config = {
        .ctrl_if = control_if,
        .gpio_if = codec_gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_ADC,
        .pa_pin = -1,
        .master_mode = false,
        .use_mclk = true,
        .digital_mic = false,
    };
    codec_if = es8311_codec_new(&es8311_config);
    audio_codec_i2s_cfg_t i2s_data_config = {
        .port = I2S_NUM_0,
        .rx_handle = rx_channel,
        .tx_handle = NULL,
    };
    data_if = audio_codec_new_i2s_data(&i2s_data_config);
    if (codec_if == NULL || data_if == NULL) {
        ESP_LOGE(TAG, "Could not create ES8311/I2S audio interfaces");
        goto cleanup;
    }

    esp_codec_dev_cfg_t device_config = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    codec_device = esp_codec_dev_new(&device_config);
    if (codec_device == NULL) {
        ESP_LOGE(TAG, "Could not create audio codec device");
        goto cleanup;
    }

    esp_codec_dev_sample_info_t sample_format = {
        .sample_rate = SOUND_CAPTURE_SAMPLE_RATE_HZ,
        .channel = 1,
        .bits_per_sample = 16,
    };
    int codec_status = esp_codec_dev_open(codec_device, &sample_format);
    if (codec_status != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open ES8311 capture path: %d", codec_status);
        goto cleanup;
    }
    codec_opened = true;

    codec_status =
        esp_codec_dev_set_in_gain(codec_device, SOUND_CAPTURE_GAIN_DB);
    if (codec_status != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "Could not set microphone gain: %d", codec_status);
    }

    for (unsigned int warmup = 0; warmup < SOUND_CAPTURE_WARMUP_BLOCKS;
         ++warmup) {
        codec_status =
            esp_codec_dev_read(codec_device, (uint8_t *)s_audio_capture_samples,
                               sizeof(s_audio_capture_samples));
        if (codec_status != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Audio warm-up read failed: %d", codec_status);
            goto cleanup;
        }
        explicit_bzero(s_audio_capture_samples,
                       sizeof(s_audio_capture_samples));
    }

    const uint64_t requested_samples =
        ((uint64_t)duration_ms * SOUND_CAPTURE_SAMPLE_RATE_HZ + 999U) / 1000U;
    const uint64_t frames_per_block = SOUND_CAPTURE_BLOCK_FRAMES;
    const uint64_t block_count =
        (requested_samples + frames_per_block - 1U) / frames_per_block;
    const size_t window_count = audio_service_window_count(duration_ms);
    ESP_LOGI(TAG,
             "Recording %" PRIu64
             " audio blocks as %u one-second feature windows",
             block_count, (unsigned int)window_count);
    size_t window_index = 0;
    uint64_t next_window_end =
        (block_count * (window_index + 1U)) / window_count;
    for (uint64_t block = 0; block < block_count; ++block) {
        codec_status =
            esp_codec_dev_read(codec_device, (uint8_t *)s_audio_capture_samples,
                               sizeof(s_audio_capture_samples));
        if (codec_status != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Audio capture read failed: %d", codec_status);
            goto cleanup;
        }
        const bool accumulated = sound_feature_accumulator_add_samples(
            &window_accumulator, s_audio_capture_samples,
            SOUND_CAPTURE_BLOCK_FRAMES);
        explicit_bzero(s_audio_capture_samples,
                       sizeof(s_audio_capture_samples));
        if (!accumulated) {
            ESP_LOGE(TAG, "Could not accumulate microphone audio features");
            goto cleanup;
        }
        if (block + 1U == next_window_end) {
            if (!sound_feature_accumulator_finish(
                    &window_accumulator, &capture->windows[window_index])) {
                ESP_LOGE(TAG, "Could not finish audio feature window %u",
                         (unsigned int)window_index);
                goto cleanup;
            }
            ++window_index;
            sound_feature_accumulator_reset(&window_accumulator);
            if (window_index < window_count) {
                next_window_end =
                    (block_count * (window_index + 1U)) / window_count;
            }
        }
    }
    capture_succeeded =
        window_index == window_count &&
        combine_sound_feature_windows(features, capture->windows, window_count);
    if (capture_succeeded) {
        capture->window_count = window_count;
        if (capture->window_count > 1U) {
            log_sound_features("AUDIO combined summary", features);
        }
        for (size_t window = 0; window < capture->window_count; ++window) {
            char window_label[32];
            snprintf(window_label, sizeof(window_label), "AUDIO window %zu",
                     window);
            log_sound_features(window_label, &capture->windows[window]);
        }
    }

cleanup:
    /* Also erase partial reads on failure; these writes must survive
     * optimization. */
    explicit_bzero(s_audio_capture_samples, sizeof(s_audio_capture_samples));
    if (codec_device != NULL) {
        if (codec_opened) {
            const int close_status = esp_codec_dev_close(codec_device);
            if (close_status != ESP_CODEC_DEV_OK) {
                ESP_LOGW(TAG, "Codec close returned %d", close_status);
            }
        }
        esp_codec_dev_delete(codec_device);
    }
    if (data_if != NULL) {
        audio_codec_delete_data_if(data_if);
    }
    if (codec_if != NULL) {
        audio_codec_delete_codec_if(codec_if);
    }
    if (control_if != NULL) {
        audio_codec_delete_ctrl_if(control_if);
    }
    if (codec_gpio_if != NULL) {
        audio_codec_delete_gpio_if(codec_gpio_if);
    }
    if (rx_channel != NULL) {
        err = i2s_del_channel(rx_channel);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "I2S channel delete returned %s",
                     esp_err_to_name(err));
        }
    }
    const esp_err_t power_err = audio_service_power_down();
    if (power_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not power down audio: %s",
                 esp_err_to_name(power_err));
        capture_succeeded = false;
    }
    active_power_release();
    if (!capture_succeeded) {
        memset(capture->windows, 0, sizeof(capture->windows));
        capture->window_count = 0;
    }
    ESP_LOGI(TAG, "Audio capture cleanup complete; PCM sample buffer erased");
    return capture_succeeded;
}

static bool play_sound(const beep_config_t *saved_config, audio_sound_t sound)
{
    enum {
        BEEP_SAMPLE_RATE_HZ = 16000,
        BEEP_FREQUENCY_HZ = 1000,
        CHIME_LOW_FREQUENCY_HZ = 523,
        CHIME_HIGH_FREQUENCY_HZ = 784,
        BEEP_STARTUP_SILENCE_MS = 150,
        BEEP_SHUTDOWN_SILENCE_MS = 150,
        BEEP_DURATION_MS = 120,
        BEEP_GAP_MS = 80,
        CHIME_GAP_MS = 20,
        BEEP_CHUNK_FRAMES = 256,
        BEEP_PEAK_AMPLITUDE = 9000,
    };

    if (saved_config == NULL) {
        ESP_LOGE(TAG, "Cannot play sound without saved settings");
        return false;
    }
    const beep_config_t beep_config = *saved_config;
    const bool is_session_chime = sound != AUDIO_SOUND_WATER_BEEPS;
    const unsigned int tone_count = is_session_chime ? 2U : beep_config.count;
    const unsigned int gap_ms = is_session_chime ? CHIME_GAP_MS : BEEP_GAP_MS;
    const char *sound_name =
        sound == AUDIO_SOUND_SESSION_START
            ? "session start chime"
            : (sound == AUDIO_SOUND_SESSION_END ? "session end chime"
                                                : "water-use beep");
    esp_err_t err = ESP_OK;
    if (beep_config.volume == 0U) {
        ESP_LOGI(TAG, "Speaker %s muted because volume is set to zero",
                 sound_name);
        return true;
    }

    i2s_chan_handle_t tx_channel = NULL;
    const audio_codec_ctrl_if_t *control_if = NULL;
    const audio_codec_gpio_if_t *codec_gpio_if = NULL;
    const audio_codec_if_t *codec_if = NULL;
    const audio_codec_data_if_t *data_if = NULL;
    esp_codec_dev_handle_t codec_device = NULL;
    bool codec_opened = false;
    bool playback_succeeded = false;
    err = ESP_OK;

    if (s_i2c_bus == NULL) {
        ESP_LOGE(TAG, "Cannot play %s: I2C bus is not initialized", sound_name);
        return false;
    }

    active_power_acquire();

    err = release_audio_pin_holds();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not release audio GPIO holds: %s",
                 esp_err_to_name(err));
        goto cleanup;
    }
    ESP_LOGI(TAG, "Enabling audio rail for %s", sound_name);
    err = gpio_set_level(BOARD_AUDIO_POWER_GPIO, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not enable audio rail: %s", esp_err_to_name(err));
        goto cleanup;
    }
    vTaskDelay(pdMS_TO_TICKS(AUDIO_POWER_SETTLE_MS));

    i2s_chan_config_t channel_config =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel_config.auto_clear = true;
    err = i2s_new_channel(&channel_config, &tx_channel, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not create I2S TX channel: %s",
                 esp_err_to_name(err));
        goto cleanup;
    }

    const i2s_std_config_t i2s_config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(BEEP_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg =
            {
                .mclk = BOARD_AUDIO_MCLK_GPIO,
                .bclk = BOARD_AUDIO_BCLK_GPIO,
                .ws = BOARD_AUDIO_WS_GPIO,
                .dout = BOARD_AUDIO_DOUT_GPIO,
                .din = I2S_GPIO_UNUSED,
                .invert_flags =
                    {
                        .mclk_inv = false,
                        .bclk_inv = false,
                        .ws_inv = false,
                    },
            },
    };
    err = i2s_channel_init_std_mode(tx_channel, &i2s_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not initialize I2S TX: %s", esp_err_to_name(err));
        goto cleanup;
    }

    audio_codec_i2c_cfg_t i2c_codec_config = {
        .port = I2C_NUM_0,
        .addr = BOARD_ES8311_I2C_ADDRESS_8BIT,
        .bus_handle = s_i2c_bus,
        .clock_speed_hz = 100000,
    };
    control_if = audio_codec_new_i2c_ctrl(&i2c_codec_config);
    codec_gpio_if = audio_codec_new_gpio();
    if (control_if == NULL || codec_gpio_if == NULL) {
        ESP_LOGE(TAG, "Could not create ES8311 playback control interfaces");
        goto cleanup;
    }

    es8311_codec_cfg_t es8311_config = {
        .ctrl_if = control_if,
        .gpio_if = codec_gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = BOARD_AUDIO_PA_CONTROL_GPIO,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .digital_mic = false,
        .hw_gain =
            {
                .pa_voltage = 3.3f,
                .codec_dac_voltage = 3.3f,
                .pa_gain = 0.0f,
            },
    };
    codec_if = es8311_codec_new(&es8311_config);
    audio_codec_i2s_cfg_t i2s_data_config = {
        .port = I2S_NUM_0,
        .rx_handle = NULL,
        .tx_handle = tx_channel,
    };
    data_if = audio_codec_new_i2s_data(&i2s_data_config);
    if (codec_if == NULL || data_if == NULL) {
        ESP_LOGE(TAG, "Could not create ES8311/I2S playback interfaces");
        goto cleanup;
    }

    esp_codec_dev_cfg_t device_config = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = codec_if,
        .data_if = data_if,
    };
    codec_device = esp_codec_dev_new(&device_config);
    if (codec_device == NULL) {
        ESP_LOGE(TAG, "Could not create ES8311 playback device");
        goto cleanup;
    }

    esp_codec_dev_sample_info_t sample_format = {
        .sample_rate = BEEP_SAMPLE_RATE_HZ,
        .channel = 1,
        .bits_per_sample = 16,
    };
    int codec_status = esp_codec_dev_open(codec_device, &sample_format);
    if (codec_status != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open ES8311 playback path: %d", codec_status);
        goto cleanup;
    }
    codec_opened = true;

    codec_status = esp_codec_dev_set_out_vol(codec_device, beep_config.volume);
    if (codec_status != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not set speaker output volume: %d", codec_status);
        goto cleanup;
    }

    int16_t samples[BEEP_CHUNK_FRAMES];
    const size_t gap_frames = (BEEP_SAMPLE_RATE_HZ * gap_ms) / 1000;
    const size_t startup_silence_frames =
        (BEEP_SAMPLE_RATE_HZ * BEEP_STARTUP_SILENCE_MS) / 1000;
    const size_t shutdown_silence_frames =
        (BEEP_SAMPLE_RATE_HZ * BEEP_SHUTDOWN_SILENCE_MS) / 1000;
    /* Start I2S with silence first so codec and amplifier startup cannot clip
     * the beginning of the first audible beep. */
    for (size_t offset = 0; offset < startup_silence_frames;) {
        const size_t frames =
            startup_silence_frames - offset < BEEP_CHUNK_FRAMES
                ? startup_silence_frames - offset
                : BEEP_CHUNK_FRAMES;
        memset(samples, 0, frames * sizeof(samples[0]));
        codec_status = esp_codec_dev_write(codec_device, samples,
                                           (int)(frames * sizeof(samples[0])));
        if (codec_status != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Speaker startup silence write failed: %d",
                     codec_status);
            goto cleanup;
        }
        offset += frames;
    }

    for (unsigned int tone = 0; tone < tone_count; ++tone) {
        uint32_t frequency_hz = BEEP_FREQUENCY_HZ;
        if (sound == AUDIO_SOUND_SESSION_START) {
            frequency_hz =
                tone == 0U ? CHIME_LOW_FREQUENCY_HZ : CHIME_HIGH_FREQUENCY_HZ;
        } else if (sound == AUDIO_SOUND_SESSION_END) {
            frequency_hz =
                tone == 0U ? CHIME_HIGH_FREQUENCY_HZ : CHIME_LOW_FREQUENCY_HZ;
        }
        /* Fit a whole number of cycles near the requested duration, then
         * quantize the period to the sample clock. The extra endpoint sample
         * lets the tone begin and end at an exact zero sample before silence.
         */
        const unsigned int tone_cycles =
            (frequency_hz * BEEP_DURATION_MS + 500U) / 1000U;
        const size_t tone_interval_frames =
            (size_t)(((uint64_t)BEEP_SAMPLE_RATE_HZ * tone_cycles +
                      frequency_hz / 2U) /
                     frequency_hz);
        const size_t tone_sample_count = tone_interval_frames + 1U;
        const float phase_step =
            (float)M_TWOPI * (float)tone_cycles / (float)tone_interval_frames;
        for (size_t offset = 0; offset < tone_sample_count;) {
            const size_t frames = tone_sample_count - offset < BEEP_CHUNK_FRAMES
                                      ? tone_sample_count - offset
                                      : BEEP_CHUNK_FRAMES;
            for (size_t index = 0; index < frames; ++index) {
                const size_t sample_index = offset + index;
                if (sample_index == 0U ||
                    sample_index == tone_interval_frames) {
                    samples[index] = 0;
                } else {
                    const float phase = phase_step * (float)sample_index;
                    samples[index] =
                        (int16_t)(sinf(phase) * BEEP_PEAK_AMPLITUDE);
                }
            }
            codec_status = esp_codec_dev_write(
                codec_device, samples, (int)(frames * sizeof(samples[0])));
            if (codec_status != ESP_CODEC_DEV_OK) {
                ESP_LOGE(TAG, "Speaker beep write failed: %d", codec_status);
                goto cleanup;
            }
            offset += frames;
        }
        if (tone + 1U < tone_count) {
            for (size_t offset = 0; offset < gap_frames;) {
                const size_t frames = gap_frames - offset < BEEP_CHUNK_FRAMES
                                          ? gap_frames - offset
                                          : BEEP_CHUNK_FRAMES;
                memset(samples, 0, frames * sizeof(samples[0]));
                codec_status = esp_codec_dev_write(
                    codec_device, samples, (int)(frames * sizeof(samples[0])));
                if (codec_status != ESP_CODEC_DEV_OK) {
                    ESP_LOGE(TAG, "Speaker beep silence write failed: %d",
                             codec_status);
                    goto cleanup;
                }
                offset += frames;
            }
        }
    }

    /* Keep the codec and amplifier active long enough to drain the final tone
     * before closing playback and disabling the audio rail. */
    for (size_t offset = 0; offset < shutdown_silence_frames;) {
        const size_t frames =
            shutdown_silence_frames - offset < BEEP_CHUNK_FRAMES
                ? shutdown_silence_frames - offset
                : BEEP_CHUNK_FRAMES;
        memset(samples, 0, frames * sizeof(samples[0]));
        codec_status = esp_codec_dev_write(codec_device, samples,
                                           (int)(frames * sizeof(samples[0])));
        if (codec_status != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Speaker shutdown silence write failed: %d",
                     codec_status);
            goto cleanup;
        }
        offset += frames;
    }
    vTaskDelay(pdMS_TO_TICKS(30));
    playback_succeeded = true;

cleanup:
    if (codec_device != NULL) {
        if (codec_opened) {
            const int close_status = esp_codec_dev_close(codec_device);
            if (close_status != ESP_CODEC_DEV_OK) {
                ESP_LOGW(TAG, "Playback codec close returned %d", close_status);
            }
        }
        esp_codec_dev_delete(codec_device);
    }
    if (data_if != NULL) {
        audio_codec_delete_data_if(data_if);
    }
    if (codec_if != NULL) {
        audio_codec_delete_codec_if(codec_if);
    }
    if (control_if != NULL) {
        audio_codec_delete_ctrl_if(control_if);
    }
    if (codec_gpio_if != NULL) {
        audio_codec_delete_gpio_if(codec_gpio_if);
    }
    if (tx_channel != NULL) {
        err = i2s_del_channel(tx_channel);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "I2S TX channel delete returned %s",
                     esp_err_to_name(err));
        }
    }
    const esp_err_t power_err = audio_service_power_down();
    if (power_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not power down audio: %s",
                 esp_err_to_name(power_err));
        playback_succeeded = false;
    }
    active_power_release();
    ESP_LOGI(TAG, "Speaker %s %s: tones=%u volume=%u", sound_name,
             playback_succeeded ? "completed" : "failed", tone_count,
             (unsigned)beep_config.volume);
    return playback_succeeded;
}

esp_err_t audio_service_init_power(void)
{
    esp_err_t err = release_audio_pin_holds();
    if (err != ESP_OK) {
        return err;
    }
    /* GPIO42 defaults to the ESP32-S3 MTMS/JTAG function. Release that mux
     * before claiming the pin for the audio rail. */
    err = gpio_reset_pin(BOARD_AUDIO_POWER_GPIO);
    if (err != ESP_OK) {
        return err;
    }
    const gpio_config_t power_config = {
        .pin_bit_mask = 1ULL << BOARD_AUDIO_POWER_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    /* Preload the inactive level so enabling the output cannot pulse Q6. */
    err = gpio_set_level(BOARD_AUDIO_POWER_GPIO, 1);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_config(&power_config);
    if (err != ESP_OK) {
        return err;
    }
    /* The scheduler can enter light sleep during the settling delay. If
     * GPIO42 floats, R73 turns Q6 off and wake-up powers the rail again. */
    err = gpio_sleep_sel_dis(BOARD_AUDIO_POWER_GPIO);
    if (err != ESP_OK) {
        return err;
    }
    /* Switched pull-ups leave the codec rail discharged in standby.
     * Precharge it through SDA/SCL before Q6 turns on to reduce the
     * 3.3 V dip that caused brownouts on ULP wake. Keep I2C idle. */
    err = board_i2c_enable_pullups();
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(AUDIO_STARTUP_PRECHARGE_MS));
    err = gpio_set_level(BOARD_AUDIO_POWER_GPIO, 0);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(AUDIO_STARTUP_SETTLE_MS));
    ESP_LOGI(TAG, "Audio rail enabled for I2C initialization");
    return ESP_OK;
}

static esp_err_t hold_idle_audio_outputs(void)
{
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    /* Once the I2C pull-up supply is low, audio signals must not supply the
     * unpowered codec either. Release these holds before starting I2S. */
    esp_err_t first_err = ESP_OK;
    for (size_t i = 0;
         i < sizeof(s_audio_output_pins) / sizeof(s_audio_output_pins[0]);
         ++i) {
        const gpio_num_t pin = s_audio_output_pins[i];
        esp_err_t err = gpio_hold_dis(pin);
        if (err == ESP_OK) {
            err = gpio_set_level(pin, 0);
        }
        if (err == ESP_OK) {
            err = gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT);
        }
        if (err == ESP_OK) {
            err = gpio_hold_en(pin);
        }
        if (first_err == ESP_OK && err != ESP_OK) {
            first_err = err;
        }
    }
    return first_err;
#else
    esp_err_t err = gpio_hold_dis(BOARD_AUDIO_WS_GPIO);
    if (err != ESP_OK) {
        return err;
    }

    /* On Waveshare V2 boards, retaining WS high reduced measured deep-sleep
     * current from ~1.0 mA to ~0.6 mA, even before the first audio capture.
     * A plain high GPIO output did not help: ESP-IDF isolates unheld digital
     * GPIOs before deep sleep. Disabling the codec's BCLK/LRCK pull-ups via
     * register 0x45 bit 0, with readback before rail shutdown, also did not
     * help. Hold the pad here; release it before I2S use. The underlying
     * electrical cause has not been established. Preload the latch before
     * changing the mux to avoid a low pulse. */
    err = gpio_set_level(BOARD_AUDIO_WS_GPIO, 1);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_set_direction(BOARD_AUDIO_WS_GPIO, GPIO_MODE_INPUT_OUTPUT);
    if (err != ESP_OK) {
        return err;
    }
    return gpio_hold_en(BOARD_AUDIO_WS_GPIO);
#endif
}

esp_err_t audio_service_power_down(void)
{
    active_power_acquire();
    const esp_err_t idle_err = hold_idle_audio_outputs();
    /* Always attempt to disable the rail, including when pin setup fails. */
    const esp_err_t power_err = gpio_set_level(BOARD_AUDIO_POWER_GPIO, 1);
    active_power_release();
    if (idle_err != ESP_OK) {
        return idle_err;
    }
    if (power_err == ESP_OK) {
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
        ESP_LOGI(TAG, "Audio rail disabled; I2S outputs held low");
#else
        ESP_LOGI(TAG, "Audio rail disabled; WS held high on GPIO%d",
                 (int)BOARD_AUDIO_WS_GPIO);
#endif
    }
    return power_err;
}

esp_err_t audio_service_init(i2c_master_bus_handle_t bus)
{
    if (bus == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_i2c_bus != NULL && s_i2c_bus != bus) {
        return ESP_ERR_INVALID_STATE;
    }
    s_i2c_bus = bus;
    return ESP_OK;
}

esp_err_t audio_service_capture(uint32_t duration_ms, audio_capture_t *capture)
{
    if (capture == NULL || duration_ms == 0U ||
        duration_ms > AUDIO_SERVICE_MAX_CAPTURE_MS) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_i2c_bus == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return capture_features(duration_ms, capture) ? ESP_OK : ESP_FAIL;
}

esp_err_t audio_service_play(const beep_config_t *config, audio_sound_t sound)
{
    if (config == NULL || (unsigned)sound > AUDIO_SOUND_SESSION_END ||
        config->count < BEEP_COUNT_MIN || config->count > BEEP_COUNT_MAX ||
        config->volume > BEEP_VOLUME_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_i2c_bus == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return play_sound(config, sound) ? ESP_OK : ESP_FAIL;
}
