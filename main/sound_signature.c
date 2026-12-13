#include "sound_signature.h"

#include <math.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#define SOUND_NVS_NAMESPACE "sound"
#define SOUND_NVS_KEY "calibration"
#define SOUND_NVS_BALANCED_ACCURACY_KEY "balanced_acc"
#define SOUND_CALIBRATION_VERSION 1U
#define SOUND_WATER_SCORE_THRESHOLD 0.65f
#define SOUND_CLASSIFIER_YIELD_EPOCH_INTERVAL 10U
#define SOUND_LOGISTIC_CLASSIFIER_EPOCHS 300U
#define SOUND_LOGISTIC_CLASSIFIER_LEARNING_RATE 0.12f
#define SOUND_LOGISTIC_CLASSIFIER_L2 0.01f
#define SOUND_MIN_DBFS (-120.0f)
#define SOUND_MAX_DBFS 0.0f

static const char *TAG = "sound_signature";
static float s_fft_real[SOUND_ANALYSIS_FRAME_SAMPLES];
static float s_fft_imag[SOUND_ANALYSIS_FRAME_SAMPLES];
static float s_hann_window[SOUND_ANALYSIS_FRAME_SAMPLES];
static bool s_hann_ready;

/* Training runs on the small main task stack; keep scratch storage in static
 * RAM. */
static sound_classifier_t s_training_classifier;
static sound_classifier_t s_validation_classifier;
static float
    s_training_gradient_logistic_weights[SOUND_CLASSIFIER_FEATURE_COUNT];
static size_t s_training_count[SOUND_CLASS_COUNT];

static void initialize_hann_window(void)
{
    if (s_hann_ready) {
        return;
    }
    const float pi = (float)M_PI;
    for (size_t i = 0; i < SOUND_ANALYSIS_FRAME_SAMPLES; ++i) {
        s_hann_window[i] =
            0.5f - 0.5f * cosf((2.0f * pi * (float)i) /
                               (float)(SOUND_ANALYSIS_FRAME_SAMPLES - 1));
    }
    s_hann_ready = true;
}

static void fft_in_place(float *real, float *imag)
{
    const size_t count = SOUND_ANALYSIS_FRAME_SAMPLES;
    size_t reverse = 0;
    for (size_t i = 1; i < count; ++i) {
        size_t bit = count >> 1;
        while ((reverse & bit) != 0) {
            reverse ^= bit;
            bit >>= 1;
        }
        reverse ^= bit;
        if (i < reverse) {
            const float real_temp = real[i];
            const float imag_temp = imag[i];
            real[i] = real[reverse];
            imag[i] = imag[reverse];
            real[reverse] = real_temp;
            imag[reverse] = imag_temp;
        }
    }

    const float pi = (float)M_PI;
    for (size_t length = 2; length <= count; length <<= 1) {
        const float angle = -2.0f * pi / (float)length;
        const float step_real = cosf(angle);
        const float step_imag = sinf(angle);
        const size_t half_length = length >> 1;
        for (size_t offset = 0; offset < count; offset += length) {
            float twiddle_real = 1.0f;
            float twiddle_imag = 0.0f;
            for (size_t i = 0; i < half_length; ++i) {
                const size_t even = offset + i;
                const size_t odd = even + half_length;
                const float odd_real =
                    real[odd] * twiddle_real - imag[odd] * twiddle_imag;
                const float odd_imag =
                    real[odd] * twiddle_imag + imag[odd] * twiddle_real;
                const float even_real = real[even];
                const float even_imag = imag[even];
                real[even] = even_real + odd_real;
                imag[even] = even_imag + odd_imag;
                real[odd] = even_real - odd_real;
                imag[odd] = even_imag - odd_imag;

                const float next_twiddle_real =
                    twiddle_real * step_real - twiddle_imag * step_imag;
                twiddle_imag =
                    twiddle_real * step_imag + twiddle_imag * step_real;
                twiddle_real = next_twiddle_real;
            }
        }
    }
}

void sound_feature_accumulator_reset(sound_feature_accumulator_t *accumulator)
{
    if (accumulator != NULL) {
        memset(accumulator, 0, sizeof(*accumulator));
    }
}

bool sound_feature_accumulator_add_samples(
    sound_feature_accumulator_t *accumulator, const int16_t *samples,
    size_t sample_count)
{
    if (accumulator == NULL || samples == NULL || sample_count == 0 ||
        sample_count > SOUND_ANALYSIS_FRAME_SAMPLES) {
        return false;
    }

    initialize_hann_window();
    double mean = 0.0;
    for (size_t i = 0; i < sample_count; ++i) {
        mean += (double)samples[i];
    }
    mean /= (double)sample_count;

    double frame_sum_of_squares = 0.0;
    size_t zero_crossings = 0;
    bool previous_positive = false;
    for (size_t i = 0; i < SOUND_ANALYSIS_FRAME_SAMPLES; ++i) {
        float mono = 0.0f;
        if (i < sample_count) {
            mono = (float)samples[i];
            const double centered = (double)mono - mean;
            frame_sum_of_squares += centered * centered;
            const bool positive = centered >= 0.0;
            if (i > 0 && positive != previous_positive) {
                ++zero_crossings;
            }
            previous_positive = positive;
        }
        s_fft_real[i] = (mono - (float)mean) * s_hann_window[i];
        s_fft_imag[i] = 0.0f;
    }
    fft_in_place(s_fft_real, s_fft_imag);

    static const size_t band_start[SOUND_FEATURE_BAND_COUNT] = {3,  8,  16,
                                                                32, 64, 128};
    static const size_t band_end[SOUND_FEATURE_BAND_COUNT] = {8,  16,  32,
                                                              64, 128, 256};
    double band_energy[SOUND_FEATURE_BAND_COUNT] = {0};
    double total_band_energy = 0.0;
    double log_power_sum = 0.0;
    for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
        for (size_t bin = band_start[band]; bin < band_end[band]; ++bin) {
            const double real = s_fft_real[bin];
            const double imag = s_fft_imag[bin];
            const double power = real * real + imag * imag;
            band_energy[band] += power;
            total_band_energy += power;
            log_power_sum += log(fmax(power, 1.0e-12));
        }
    }
    double low_frequency_energy = 0.0;
    double spectral_peak_power = 0.0;
    double spectral_bin_moment = 0.0;
    for (size_t bin = 1; bin < 256U; ++bin) {
        const double real = s_fft_real[bin];
        const double imag = s_fft_imag[bin];
        const double power = real * real + imag * imag;
        if (bin < band_start[0]) {
            low_frequency_energy += power;
        }
        if (power > spectral_peak_power) {
            spectral_peak_power = power;
        }
        spectral_bin_moment += (double)bin * power;
    }
    const double total_spectral_energy =
        total_band_energy + low_frequency_energy;
    const double low_frequency_ratio =
        total_spectral_energy > 0.0
            ? low_frequency_energy / total_spectral_energy
            : 0.0;
    const double spectral_centroid =
        total_spectral_energy > 0.0
            ? spectral_bin_moment / (total_spectral_energy * 255.0)
            : 0.0;
    const double spectral_peak_ratio =
        total_spectral_energy > 0.0
            ? spectral_peak_power / total_spectral_energy
            : 0.0;

    double frame_level_db = SOUND_MIN_DBFS;
    if (frame_sum_of_squares > 0.0) {
        const double frame_rms =
            sqrt(frame_sum_of_squares / (double)sample_count);
        frame_level_db = 20.0 * log10(frame_rms / 32768.0);
    }
    accumulator->frame_level_sum_db += frame_level_db;
    accumulator->frame_level_square_sum_db += frame_level_db * frame_level_db;

    double current_band_ratio[SOUND_FEATURE_BAND_COUNT] = {0};
    if (total_band_energy > 0.0) {
        for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
            current_band_ratio[band] = band_energy[band] / total_band_energy;
        }
    }

    if (total_band_energy > 0.0) {
        const double bin_count = 253.0;
        const double arithmetic_mean = total_band_energy / bin_count;
        const double geometric_mean = exp(log_power_sum / bin_count);
        accumulator->spectral_flatness_sum += geometric_mean / arithmetic_mean;
    }
    if (sample_count > 1) {
        accumulator->zero_crossing_sum +=
            (double)zero_crossings / (double)(sample_count - 1U);
    }
    if (accumulator->previous_frame_valid) {
        double flux = 0.0;
        for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
            flux += fabs(current_band_ratio[band] -
                         accumulator->previous_band_ratio[band]);
        }
        accumulator->spectral_flux_sum += 0.5 * flux;
    }
    accumulator->low_frequency_ratio_sum += low_frequency_ratio;
    accumulator->spectral_centroid_sum += spectral_centroid;
    accumulator->spectral_peak_ratio_sum += spectral_peak_ratio;
    for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
        accumulator->band_ratio_sum[band] += current_band_ratio[band];
        accumulator->band_ratio_square_sum[band] +=
            current_band_ratio[band] * current_band_ratio[band];
        accumulator->previous_band_ratio[band] = current_band_ratio[band];
    }
    accumulator->previous_frame_valid = true;
    accumulator->sum_of_squares += frame_sum_of_squares;
    accumulator->sample_count += sample_count;
    ++accumulator->frame_count;

    explicit_bzero(s_fft_real, sizeof(s_fft_real));
    explicit_bzero(s_fft_imag, sizeof(s_fft_imag));
    return true;
}

bool sound_feature_accumulator_finish(
    const sound_feature_accumulator_t *accumulator, sound_features_t *features)
{
    if (accumulator == NULL || features == NULL ||
        accumulator->frame_count == 0 || accumulator->sample_count == 0) {
        return false;
    }

    memset(features, 0, sizeof(*features));
    const double rms =
        sqrt(accumulator->sum_of_squares / (double)accumulator->sample_count);
    if (rms > 0.0) {
        const double dbfs = 20.0 * log10(rms / 32768.0);
        features->rms_dbfs =
            (float)fmax(SOUND_MIN_DBFS, fmin(SOUND_MAX_DBFS, dbfs));
    } else {
        features->rms_dbfs = SOUND_MIN_DBFS;
    }

    const double frames = (double)accumulator->frame_count;
    for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
        const double mean = accumulator->band_ratio_sum[band] / frames;
        const double variance =
            fmax(0.0, accumulator->band_ratio_square_sum[band] / frames -
                          mean * mean);
        features->band_ratio[band] = (float)mean;
        features->band_variation[band] = (float)sqrt(variance);
    }
    const double level_mean = accumulator->frame_level_sum_db / frames;
    const double level_variance =
        fmax(0.0, accumulator->frame_level_square_sum_db / frames -
                      level_mean * level_mean);
    features->level_variation_db = (float)sqrt(level_variance);
    features->spectral_flatness =
        (float)(accumulator->spectral_flatness_sum / frames);
    features->zero_crossing_rate =
        (float)(accumulator->zero_crossing_sum / frames);
    const double flux_frames = accumulator->frame_count > 1
                                   ? (double)(accumulator->frame_count - 1U)
                                   : 1.0;
    features->spectral_flux =
        (float)(accumulator->spectral_flux_sum / flux_frames);
    features->low_frequency_ratio =
        (float)(accumulator->low_frequency_ratio_sum / frames);
    features->spectral_centroid =
        (float)(accumulator->spectral_centroid_sum / frames);
    features->spectral_peak_ratio =
        (float)(accumulator->spectral_peak_ratio_sum / frames);
    return isfinite(features->rms_dbfs) &&
           isfinite(features->spectral_flatness) &&
           isfinite(features->low_frequency_ratio) &&
           isfinite(features->spectral_centroid) &&
           isfinite(features->spectral_peak_ratio);
}

void sound_calibration_reset(sound_calibration_t *calibration)
{
    if (calibration == NULL) {
        return;
    }
    memset(calibration, 0, sizeof(*calibration));
    calibration->version = SOUND_CALIBRATION_VERSION;
    calibration->noise_floor_dbfs = SOUND_MIN_DBFS;
}

esp_err_t sound_calibration_clear(sound_calibration_t *calibration)
{
    if (calibration == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t storage;
    esp_err_t err = nvs_open(SOUND_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_erase_key(storage, SOUND_NVS_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        esp_err_t accuracy_err =
            nvs_erase_key(storage, SOUND_NVS_BALANCED_ACCURACY_KEY);
        if (accuracy_err == ESP_ERR_NVS_NOT_FOUND) {
            accuracy_err = ESP_OK;
        }
        err = accuracy_err;
    }
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);

    if (err == ESP_OK) {
        sound_calibration_reset(calibration);
    }
    return err;
}

esp_err_t sound_classifier_validation_accuracy_load(float *accuracy_percent)
{
    if (accuracy_percent == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t storage;
    esp_err_t err = nvs_open(SOUND_NVS_NAMESPACE, NVS_READONLY, &storage);
    if (err != ESP_OK) {
        return err;
    }
    uint16_t stored_tenths = 0;
    err = nvs_get_u16(storage, SOUND_NVS_BALANCED_ACCURACY_KEY, &stored_tenths);
    nvs_close(storage);
    if (err != ESP_OK) {
        return err;
    }
    if (stored_tenths > 1000U) {
        return ESP_ERR_INVALID_SIZE;
    }

    *accuracy_percent = (float)stored_tenths / 10.0f;
    return ESP_OK;
}

esp_err_t sound_classifier_validation_accuracy_save(float accuracy_percent)
{
    if (!isfinite(accuracy_percent) || accuracy_percent < 0.0f ||
        accuracy_percent > 100.0f) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint16_t stored_tenths = (uint16_t)lroundf(accuracy_percent * 10.0f);
    nvs_handle_t storage;
    esp_err_t err = nvs_open(SOUND_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u16(storage, SOUND_NVS_BALANCED_ACCURACY_KEY, stored_tenths);
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    return err;
}

esp_err_t sound_classifier_validation_accuracy_clear(void)
{
    nvs_handle_t storage;
    esp_err_t err = nvs_open(SOUND_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_erase_key(storage, SOUND_NVS_BALANCED_ACCURACY_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    return err;
}

static bool valid_features(const sound_features_t *features)
{
    if (!isfinite(features->rms_dbfs) || features->rms_dbfs < SOUND_MIN_DBFS ||
        features->rms_dbfs > SOUND_MAX_DBFS ||
        !isfinite(features->level_variation_db) ||
        features->level_variation_db < 0.0f ||
        features->level_variation_db > 120.0f ||
        !isfinite(features->spectral_flatness) ||
        features->spectral_flatness < 0.0f ||
        features->spectral_flatness > 1.01f ||
        !isfinite(features->zero_crossing_rate) ||
        features->zero_crossing_rate < 0.0f ||
        features->zero_crossing_rate > 1.0f ||
        !isfinite(features->spectral_flux) || features->spectral_flux < 0.0f ||
        features->spectral_flux > 1.01f ||
        !isfinite(features->low_frequency_ratio) ||
        features->low_frequency_ratio < 0.0f ||
        features->low_frequency_ratio > 1.0f ||
        !isfinite(features->spectral_centroid) ||
        features->spectral_centroid < 0.0f ||
        features->spectral_centroid > 1.0f ||
        !isfinite(features->spectral_peak_ratio) ||
        features->spectral_peak_ratio < 0.0f ||
        features->spectral_peak_ratio > 1.0f) {
        return false;
    }
    float ratio_sum = 0.0f;
    for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
        if (!isfinite(features->band_ratio[band]) ||
            features->band_ratio[band] < 0.0f ||
            features->band_ratio[band] > 1.0f ||
            !isfinite(features->band_variation[band]) ||
            features->band_variation[band] < 0.0f ||
            features->band_variation[band] > 1.0f) {
            return false;
        }
        ratio_sum += features->band_ratio[band];
    }
    return ratio_sum <= 1.01f && ratio_sum >= 0.0f;
}

bool sound_class_has_examples(const sound_calibration_t *calibration,
                              sound_class_t class_id)
{
    if (calibration == NULL || (unsigned int)class_id >= SOUND_CLASS_COUNT) {
        return false;
    }
    const sound_class_samples_t *samples = &calibration->classes[class_id];
    return samples->example_count > 0 &&
           samples->example_count <= SOUND_CLASS_EXAMPLE_COUNT;
}

static bool valid_noise_floor(bool valid, float value)
{
    return !valid || (isfinite(value) && value >= SOUND_MIN_DBFS &&
                      value <= SOUND_MAX_DBFS);
}

static bool valid_classifier(const sound_classifier_t *classifier)
{
    if (classifier == NULL || !classifier->valid) {
        return true;
    }
    if (!isfinite(classifier->bias) || fabsf(classifier->bias) > 100.0f) {
        return false;
    }
    for (size_t feature = 0; feature < SOUND_CLASSIFIER_FEATURE_COUNT;
         ++feature) {
        const float weight = classifier->weights[feature];
        if (!isfinite(weight) || fabsf(weight) > 100.0f) {
            return false;
        }
    }
    return true;
}

esp_err_t sound_calibration_save(const sound_calibration_t *calibration)
{
    if (calibration == NULL ||
        calibration->version != SOUND_CALIBRATION_VERSION ||
        !valid_noise_floor(calibration->noise_valid,
                           calibration->noise_floor_dbfs) ||
        !valid_classifier(&calibration->classifier)) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t class_id = 0; class_id < SOUND_CLASS_COUNT; ++class_id) {
        const sound_class_samples_t *samples = &calibration->classes[class_id];
        if (samples->example_count > SOUND_CLASS_EXAMPLE_COUNT) {
            return ESP_ERR_INVALID_ARG;
        }
        for (size_t example = 0; example < samples->example_count; ++example) {
            if (!valid_features(&samples->examples[example])) {
                return ESP_ERR_INVALID_ARG;
            }
        }
    }

    nvs_handle_t storage;
    esp_err_t err = nvs_open(SOUND_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err =
        nvs_set_blob(storage, SOUND_NVS_KEY, calibration, sizeof(*calibration));
    if (err == ESP_OK && !calibration->classifier.valid) {
        esp_err_t accuracy_err =
            nvs_erase_key(storage, SOUND_NVS_BALANCED_ACCURACY_KEY);
        if (accuracy_err != ESP_OK && accuracy_err != ESP_ERR_NVS_NOT_FOUND) {
            err = accuracy_err;
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    return err;
}

esp_err_t sound_calibration_load(sound_calibration_t *calibration)
{
    if (calibration == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    sound_calibration_reset(calibration);

    nvs_handle_t storage;
    esp_err_t err = nvs_open(SOUND_NVS_NAMESPACE, NVS_READONLY, &storage);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    size_t blob_size = 0;
    err = nvs_get_blob(storage, SOUND_NVS_KEY, NULL, &blob_size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(storage);
        return ESP_OK;
    }
    if (err != ESP_OK) {
        nvs_close(storage);
        return err;
    }

    if (blob_size != sizeof(*calibration)) {
        nvs_close(storage);
        sound_calibration_reset(calibration);
        err = sound_calibration_save(calibration);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Sound calibration format changed; old samples "
                          "cleared for fresh recording");
        }
        return err;
    }
    size_t current_size = sizeof(*calibration);
    err = nvs_get_blob(storage, SOUND_NVS_KEY, calibration, &current_size);
    nvs_close(storage);
    if (err != ESP_OK) {
        sound_calibration_reset(calibration);
        return err;
    }
    if (current_size != sizeof(*calibration)) {
        sound_calibration_reset(calibration);
        return ESP_ERR_INVALID_SIZE;
    }
    if (calibration->version != SOUND_CALIBRATION_VERSION) {
        sound_calibration_reset(calibration);
        err = sound_calibration_save(calibration);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Sound calibration format changed; old samples "
                          "cleared for fresh recording");
        }
        return err;
    }

    if (!valid_noise_floor(calibration->noise_valid,
                           calibration->noise_floor_dbfs)) {
        calibration->noise_valid = false;
    }
    for (size_t class_id = 0; class_id < SOUND_CLASS_COUNT; ++class_id) {
        sound_class_samples_t *samples = &calibration->classes[class_id];
        if (samples->example_count > SOUND_CLASS_EXAMPLE_COUNT) {
            samples->example_count = 0;
            continue;
        }
        for (size_t example = 0; example < samples->example_count; ++example) {
            if (!valid_features(&samples->examples[example])) {
                samples->example_count = 0;
                break;
            }
        }
    }
    if (!valid_classifier(&calibration->classifier)) {
        memset(&calibration->classifier, 0, sizeof(calibration->classifier));
        err = sound_calibration_save(calibration);
        if (err != ESP_OK) {
            return err;
        }
        ESP_LOGI(TAG, "Stored classifier is unsupported; saved examples "
                      "retained, retraining required");
    }
    return ESP_OK;
}

static size_t append_examples(sound_class_samples_t *samples,
                              const sound_features_t *examples,
                              size_t example_count)
{
    if (samples == NULL || examples == NULL || example_count == 0 ||
        example_count > SOUND_CLASS_EXAMPLE_COUNT) {
        return 0;
    }
    for (size_t example = 0; example < example_count; ++example) {
        if (!valid_features(&examples[example])) {
            return 0;
        }
    }

    const size_t old_count = samples->example_count <= SOUND_CLASS_EXAMPLE_COUNT
                                 ? samples->example_count
                                 : 0;
    const size_t overflow =
        old_count + example_count > SOUND_CLASS_EXAMPLE_COUNT
            ? old_count + example_count - SOUND_CLASS_EXAMPLE_COUNT
            : 0;
    if (overflow > 0) {
        memmove(samples->examples, samples->examples + overflow,
                (old_count - overflow) * sizeof(samples->examples[0]));
    }
    const size_t retained_count = old_count - overflow;
    memcpy(samples->examples + retained_count, examples,
           example_count * sizeof(samples->examples[0]));
    samples->example_count = (uint8_t)(retained_count + example_count);
    return example_count;
}

size_t sound_class_add_examples(sound_calibration_t *calibration,
                                sound_class_t class_id,
                                const sound_features_t *examples,
                                size_t example_count)
{
    if (calibration == NULL || (unsigned int)class_id >= SOUND_CLASS_COUNT) {
        return 0;
    }
    const size_t added = append_examples(&calibration->classes[class_id],
                                         examples, example_count);
    if (added > 0U) {
        calibration->classifier.valid = false;
    }
    return added;
}

static float clamp_unit(float value) { return fmaxf(0.0f, fminf(1.0f, value)); }

static void normalize_features(const sound_features_t *features,
                               float normalized[SOUND_CLASSIFIER_FEATURE_COUNT])
{
    size_t index = 0;
    const float level = clamp_unit((features->rms_dbfs + 100.0f) / 100.0f);
    normalized[index++] = 2.0f * level - 1.0f;
    for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
        normalized[index++] =
            2.0f * clamp_unit(features->band_ratio[band]) - 1.0f;
    }
    for (size_t band = 0; band < SOUND_FEATURE_BAND_COUNT; ++band) {
        normalized[index++] =
            2.0f * clamp_unit(features->band_variation[band] / 0.25f) - 1.0f;
    }
    normalized[index++] =
        2.0f * clamp_unit(features->level_variation_db / 12.0f) - 1.0f;
    normalized[index++] = 2.0f * clamp_unit(features->spectral_flatness) - 1.0f;
    normalized[index++] =
        2.0f * clamp_unit(features->zero_crossing_rate) - 1.0f;
    normalized[index++] =
        2.0f * clamp_unit(features->spectral_flux / 0.5f) - 1.0f;
    normalized[index++] =
        2.0f * clamp_unit(features->low_frequency_ratio) - 1.0f;
    normalized[index++] = 2.0f * clamp_unit(features->spectral_centroid) - 1.0f;
    normalized[index++] =
        2.0f * clamp_unit(features->spectral_peak_ratio * 32.0f) - 1.0f;
}

static float sigmoid(float value)
{
    const float bounded = fmaxf(-16.0f, fminf(16.0f, value));
    return 1.0f / (1.0f + expf(-bounded));
}

static float classifier_predict(const sound_classifier_t *classifier,
                                const sound_features_t *features)
{
    float normalized[SOUND_CLASSIFIER_FEATURE_COUNT];
    normalize_features(features, normalized);
    float activation = classifier->bias;
    for (size_t feature = 0; feature < SOUND_CLASSIFIER_FEATURE_COUNT;
         ++feature) {
        activation += classifier->weights[feature] * normalized[feature];
    }
    return sigmoid(activation);
}

bool sound_classifier_is_ready(const sound_calibration_t *calibration)
{
    return calibration != NULL && calibration->classifier.valid &&
           calibration->classes[SOUND_CLASS_WATER].example_count >=
               SOUND_MIN_CLASS_EXAMPLES &&
           calibration->classes[SOUND_CLASS_NO_WATER].example_count >=
               SOUND_MIN_CLASS_EXAMPLES &&
           valid_classifier(&calibration->classifier);
}

static bool example_is_held_out(size_t example, size_t start, size_t count)
{
    return count > 0U && example >= start && example - start < count;
}

static esp_err_t
train_classifier_model(const sound_class_samples_t classes[SOUND_CLASS_COUNT],
                       const size_t excluded_start[SOUND_CLASS_COUNT],
                       const size_t excluded_count[SOUND_CLASS_COUNT],
                       sound_classifier_t *classifier)
{
    if (classes == NULL || excluded_start == NULL || excluded_count == NULL ||
        classifier == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t class_index = 0; class_index < SOUND_CLASS_COUNT;
         ++class_index) {
        const size_t sample_count = classes[class_index].example_count;
        if (sample_count > SOUND_CLASS_EXAMPLE_COUNT ||
            excluded_count[class_index] > sample_count ||
            excluded_start[class_index] >
                sample_count - excluded_count[class_index]) {
            return ESP_ERR_INVALID_ARG;
        }
        s_training_count[class_index] =
            sample_count - excluded_count[class_index];
        if (s_training_count[class_index] < SOUND_MIN_CLASS_EXAMPLES) {
            return ESP_ERR_INVALID_STATE;
        }
        for (size_t example = 0; example < sample_count; ++example) {
            if (!example_is_held_out(example, excluded_start[class_index],
                                     excluded_count[class_index]) &&
                !valid_features(&classes[class_index].examples[example])) {
                return ESP_ERR_INVALID_ARG;
            }
        }
    }

    memset(&s_training_classifier, 0, sizeof(s_training_classifier));
    for (unsigned int epoch = 0; epoch < SOUND_LOGISTIC_CLASSIFIER_EPOCHS;
         ++epoch) {
        memset(s_training_gradient_logistic_weights, 0,
               sizeof(s_training_gradient_logistic_weights));
        float gradient_bias = 0.0f;

        for (size_t class_index = 0; class_index < SOUND_CLASS_COUNT;
             ++class_index) {
            const float target = class_index == SOUND_CLASS_WATER ? 1.0f : 0.0f;
            const float sample_weight =
                0.5f / (float)s_training_count[class_index];
            for (size_t example = 0;
                 example < classes[class_index].example_count; ++example) {
                if (example_is_held_out(example, excluded_start[class_index],
                                        excluded_count[class_index])) {
                    continue;
                }

                float normalized[SOUND_CLASSIFIER_FEATURE_COUNT];
                normalize_features(&classes[class_index].examples[example],
                                   normalized);
                float activation = s_training_classifier.bias;
                for (size_t feature = 0;
                     feature < SOUND_CLASSIFIER_FEATURE_COUNT; ++feature) {
                    activation += s_training_classifier.weights[feature] *
                                  normalized[feature];
                }
                const float output_delta =
                    (sigmoid(activation) - target) * sample_weight;
                gradient_bias += output_delta;
                for (size_t feature = 0;
                     feature < SOUND_CLASSIFIER_FEATURE_COUNT; ++feature) {
                    s_training_gradient_logistic_weights[feature] +=
                        output_delta * normalized[feature];
                }
            }
        }

        s_training_classifier.bias -=
            SOUND_LOGISTIC_CLASSIFIER_LEARNING_RATE * gradient_bias;
        for (size_t feature = 0; feature < SOUND_CLASSIFIER_FEATURE_COUNT;
             ++feature) {
            s_training_classifier.weights[feature] -=
                SOUND_LOGISTIC_CLASSIFIER_LEARNING_RATE *
                (s_training_gradient_logistic_weights[feature] +
                 SOUND_LOGISTIC_CLASSIFIER_L2 *
                     s_training_classifier.weights[feature]);
        }

        if ((epoch + 1U) % SOUND_CLASSIFIER_YIELD_EPOCH_INTERVAL == 0U) {
            vTaskDelay(1);
        }
    }

    s_training_classifier.valid = true;
    if (!valid_classifier(&s_training_classifier)) {
        return ESP_FAIL;
    }
    *classifier = s_training_classifier;
    return ESP_OK;
}

static void log_take_held_out_validation(const sound_calibration_t *calibration,
                                         float *balanced_accuracy_percent)
{
    if (balanced_accuracy_percent != NULL) {
        *balanced_accuracy_percent = NAN;
    }
    size_t take_count[SOUND_CLASS_COUNT];
    for (size_t class_index = 0; class_index < SOUND_CLASS_COUNT;
         ++class_index) {
        const size_t count = calibration->classes[class_index].example_count;
        if (count % SOUND_CAPTURE_WINDOW_COUNT != 0U) {
            ESP_LOGI(TAG, "Take-held-out validation skipped: stored examples "
                          "do not align to complete takes");
            return;
        }
        take_count[class_index] = count / SOUND_CAPTURE_WINDOW_COUNT;
    }
    if (take_count[SOUND_CLASS_WATER] < 2U ||
        take_count[SOUND_CLASS_NO_WATER] < 2U) {
        ESP_LOGI(TAG,
                 "Take-held-out validation needs at least 2 takes per class "
                 "(water=%u, no-water=%u)",
                 (unsigned int)take_count[SOUND_CLASS_WATER],
                 (unsigned int)take_count[SOUND_CLASS_NO_WATER]);
        return;
    }
    if (!calibration->noise_valid) {
        ESP_LOGI(TAG,
                 "Take-held-out validation skipped: quiet baseline is not set");
        return;
    }

    size_t water_correct = 0U;
    size_t water_total = 0U;
    size_t no_water_correct = 0U;
    size_t no_water_total = 0U;
    const size_t fold_count =
        take_count[SOUND_CLASS_WATER] > take_count[SOUND_CLASS_NO_WATER]
            ? take_count[SOUND_CLASS_WATER]
            : take_count[SOUND_CLASS_NO_WATER];
    for (size_t take = 0; take < fold_count; ++take) {
        size_t excluded_start[SOUND_CLASS_COUNT] = {0};
        size_t excluded_count[SOUND_CLASS_COUNT] = {0};
        size_t fold_water_correct = 0U;
        size_t fold_water_total = 0U;
        size_t fold_no_water_correct = 0U;
        size_t fold_no_water_total = 0U;
        for (size_t class_index = 0; class_index < SOUND_CLASS_COUNT;
             ++class_index) {
            if (take < take_count[class_index]) {
                excluded_start[class_index] = take * SOUND_CAPTURE_WINDOW_COUNT;
                excluded_count[class_index] = SOUND_CAPTURE_WINDOW_COUNT;
            }
        }

        if (train_classifier_model(calibration->classes, excluded_start,
                                   excluded_count,
                                   &s_validation_classifier) != ESP_OK) {
            ESP_LOGI(
                TAG,
                "Take-held-out logistic validation skipped: training failed");
            return;
        }

        for (size_t class_index = 0; class_index < SOUND_CLASS_COUNT;
             ++class_index) {
            const bool expected_water = class_index == SOUND_CLASS_WATER;
            const size_t start = excluded_start[class_index];
            const size_t end = start + excluded_count[class_index];
            for (size_t example = start; example < end; ++example) {
                const sound_features_t *features =
                    &calibration->classes[class_index].examples[example];
                const bool above_noise_gate =
                    features->rms_dbfs >=
                    calibration->noise_floor_dbfs + SOUND_NOISE_MARGIN_DB;
                const bool predicted_water =
                    above_noise_gate &&
                    classifier_predict(&s_validation_classifier, features) >=
                        SOUND_WATER_SCORE_THRESHOLD;
                if (expected_water) {
                    ++water_total;
                    ++fold_water_total;
                    if (predicted_water) {
                        ++water_correct;
                        ++fold_water_correct;
                    }
                } else {
                    ++no_water_total;
                    ++fold_no_water_total;
                    if (!predicted_water) {
                        ++no_water_correct;
                        ++fold_no_water_correct;
                    }
                }
            }
        }

        ESP_LOGI(
            TAG, "Held-out group %u/%u: logistic water=%u/%u no-water=%u/%u",
            (unsigned int)(take + 1U), (unsigned int)fold_count,
            (unsigned int)fold_water_correct, (unsigned int)fold_water_total,
            (unsigned int)fold_no_water_correct,
            (unsigned int)fold_no_water_total);
    }

    float balanced_accuracy = 0.0f;
    if (water_total > 0U && no_water_total > 0U) {
        balanced_accuracy =
            50.0f * ((float)water_correct / (float)water_total +
                     (float)no_water_correct / (float)no_water_total);
    }
    if (balanced_accuracy_percent != NULL) {
        *balanced_accuracy_percent = balanced_accuracy;
    }
    ESP_LOGI(
        TAG,
        "Take-held-out logistic: water=%u/%u no-water=%u/%u balanced=%.1f%%",
        (unsigned int)water_correct, (unsigned int)water_total,
        (unsigned int)no_water_correct, (unsigned int)no_water_total,
        (double)balanced_accuracy);
}

esp_err_t sound_classifier_train(sound_calibration_t *calibration,
                                 float *balanced_accuracy_percent)
{
    if (calibration == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (balanced_accuracy_percent != NULL) {
        *balanced_accuracy_percent = NAN;
    }
    const sound_class_samples_t *water =
        &calibration->classes[SOUND_CLASS_WATER];
    const sound_class_samples_t *no_water =
        &calibration->classes[SOUND_CLASS_NO_WATER];
    if (water->example_count < SOUND_MIN_CLASS_EXAMPLES ||
        water->example_count > SOUND_CLASS_EXAMPLE_COUNT ||
        no_water->example_count < SOUND_MIN_CLASS_EXAMPLES ||
        no_water->example_count > SOUND_CLASS_EXAMPLE_COUNT) {
        return ESP_ERR_INVALID_STATE;
    }

    const size_t excluded_start[SOUND_CLASS_COUNT] = {0};
    const size_t excluded_count[SOUND_CLASS_COUNT] = {0};
    log_take_held_out_validation(calibration, balanced_accuracy_percent);
    const esp_err_t train_err =
        train_classifier_model(calibration->classes, excluded_start,
                               excluded_count, &calibration->classifier);
    if (train_err != ESP_OK) {
        return train_err;
    }

    size_t correct = 0;
    size_t total = 0;
    for (size_t class_index = 0; class_index < SOUND_CLASS_COUNT;
         ++class_index) {
        const sound_class_samples_t *class_samples =
            &calibration->classes[class_index];
        const bool expected_water = class_index == SOUND_CLASS_WATER;
        for (size_t example = 0; example < class_samples->example_count;
             ++example) {
            const sound_features_t *features =
                &class_samples->examples[example];
            const bool above_noise_gate =
                calibration->noise_valid &&
                features->rms_dbfs >=
                    calibration->noise_floor_dbfs + SOUND_NOISE_MARGIN_DB;
            const bool predicted_water =
                above_noise_gate &&
                classifier_predict(&calibration->classifier, features) >=
                    SOUND_WATER_SCORE_THRESHOLD;
            if (predicted_water == expected_water) {
                ++correct;
            }
            ++total;
        }
    }
    ESP_LOGI(TAG,
             "Trained logistic water/no-water classifier with %u/%u examples; "
             "in-sample runtime-path accuracy %.1f%%",
             (unsigned int)water->example_count,
             (unsigned int)no_water->example_count,
             total > 0 ? 100.0f * (float)correct / (float)total : 0.0f);
    return ESP_OK;
}

void sound_classifier_evaluate(const sound_calibration_t *calibration,
                               const sound_features_t *features,
                               sound_detection_result_t *result)
{
    if (result == NULL) {
        return;
    }
    result->score = 0.0f;
    result->above_noise_gate = false;
    result->classifier_ready = sound_classifier_is_ready(calibration);
    result->is_water = false;
    if (calibration == NULL || features == NULL || !calibration->noise_valid ||
        !valid_features(features)) {
        return;
    }

    result->above_noise_gate =
        features->rms_dbfs >=
        calibration->noise_floor_dbfs + SOUND_NOISE_MARGIN_DB;
    if (!result->above_noise_gate || !result->classifier_ready) {
        return;
    }

    result->score = classifier_predict(&calibration->classifier, features);
    result->is_water = result->score >= SOUND_WATER_SCORE_THRESHOLD;
}
