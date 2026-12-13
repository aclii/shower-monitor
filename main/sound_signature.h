#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define SOUND_FEATURE_BAND_COUNT 6
#define SOUND_CLASS_EXAMPLE_COUNT 50U
#define SOUND_MIN_CLASS_EXAMPLES 5U
#define SOUND_CAPTURE_WINDOW_COUNT 5U
#define SOUND_ANALYSIS_FRAME_SAMPLES 512
#define SOUND_NOISE_MARGIN_DB 4.0f
#define SOUND_CLASSIFIER_FEATURE_COUNT                                         \
    (1U + (SOUND_FEATURE_BAND_COUNT * 2U) + 7U)

typedef enum {
    SOUND_CLASS_WATER = 0,
    SOUND_CLASS_NO_WATER,
    SOUND_CLASS_COUNT,
} sound_class_t;

typedef struct {
    float rms_dbfs;
    float band_ratio[SOUND_FEATURE_BAND_COUNT];
    float band_variation[SOUND_FEATURE_BAND_COUNT];
    float level_variation_db;
    float spectral_flatness;
    float zero_crossing_rate;
    float spectral_flux;
    float low_frequency_ratio;
    float spectral_centroid;
    float spectral_peak_ratio;
} sound_features_t;

typedef struct {
    uint8_t example_count;
    sound_features_t examples[SOUND_CLASS_EXAMPLE_COUNT];
} sound_class_samples_t;

typedef struct {
    bool valid;
    float weights[SOUND_CLASSIFIER_FEATURE_COUNT];
    float bias;
} sound_classifier_t;

_Static_assert(offsetof(sound_classifier_t, weights) == 4U,
               "classifier coefficients must remain float-aligned");
_Static_assert(
    sizeof(sound_classifier_t) ==
        4U + sizeof(float) * (SOUND_CLASSIFIER_FEATURE_COUNT + 1U),
    "classifier storage should contain only logistic coefficients and bias");

typedef struct {
    uint32_t version;
    bool noise_valid;
    float noise_floor_dbfs;
    /* Keep WATER then NO_WATER in the same order as sound_class_t. */
    sound_class_samples_t classes[SOUND_CLASS_COUNT];
    sound_classifier_t classifier;
} sound_calibration_t;

typedef struct {
    double sum_of_squares;
    double band_ratio_sum[SOUND_FEATURE_BAND_COUNT];
    double band_ratio_square_sum[SOUND_FEATURE_BAND_COUNT];
    double frame_level_sum_db;
    double frame_level_square_sum_db;
    double spectral_flatness_sum;
    double zero_crossing_sum;
    double spectral_flux_sum;
    double low_frequency_ratio_sum;
    double spectral_centroid_sum;
    double spectral_peak_ratio_sum;
    double previous_band_ratio[SOUND_FEATURE_BAND_COUNT];
    uint64_t sample_count;
    uint32_t frame_count;
    bool previous_frame_valid;
} sound_feature_accumulator_t;

typedef struct {
    float score;
    bool above_noise_gate;
    bool classifier_ready;
    bool is_water;
} sound_detection_result_t;

/** Clear a caller-owned accumulator before starting a recording. NULL is safe.
 */
void sound_feature_accumulator_reset(sound_feature_accumulator_t *accumulator);
/** Add 1..SOUND_ANALYSIS_FRAME_SAMPLES of 16-bit mono PCM at 16 kHz.
 *  Uses shared FFT scratch storage: serialize extraction on the application
 *  task. Securely erases FFT scratch after processing; the caller owns samples.
 *  Returns false for invalid arguments.
 */
bool sound_feature_accumulator_add_samples(
    sound_feature_accumulator_t *accumulator, const int16_t *samples,
    size_t sample_count);
/** Calculate aggregate features; returns false for empty or invalid input. */
bool sound_feature_accumulator_finish(
    const sound_feature_accumulator_t *accumulator, sound_features_t *features);

/** Initialize an empty calibration in RAM without changing NVS. NULL is safe.
 */
void sound_calibration_reset(sound_calibration_t *calibration);
/** Erase calibration and validation accuracy; reset RAM after commit succeeds.
 *  NVS must be initialized before any persistence operation in this module.
 */
esp_err_t sound_calibration_clear(sound_calibration_t *calibration);
/** Load and validate calibration. Missing data yields an empty calibration.
 *  Incompatible layouts are replaced with an empty record; invalid features
 *  are discarded. Storage errors propagate to the caller.
 */
esp_err_t sound_calibration_load(sound_calibration_t *calibration);
/** Validate and commit features/model. An untrained model clears saved
 * accuracy.
 */
esp_err_t sound_calibration_save(const sound_calibration_t *calibration);
/** Load held-out accuracy in percent; absent data returns
 * ESP_ERR_NVS_NOT_FOUND.
 */
esp_err_t sound_classifier_validation_accuracy_load(float *accuracy_percent);
/** Persist finite accuracy in [0, 100], rounded to tenths of a percent. */
esp_err_t sound_classifier_validation_accuracy_save(float accuracy_percent);
/** Erase stored accuracy. Missing data is treated as success. */
esp_err_t sound_classifier_validation_accuracy_clear(void);
/** Append validated examples in RAM, replacing the oldest at capacity.
 *  Returns the accepted count, or zero for invalid input. Adding examples
 *  invalidates the trained model; call save explicitly to persist changes.
 */
size_t sound_class_add_examples(sound_calibration_t *calibration,
                                sound_class_t class_id,
                                const sound_features_t *examples,
                                size_t example_count);
/** Whether a class contains a nonempty example pool with a valid count. */
bool sound_class_has_examples(const sound_calibration_t *calibration,
                              sound_class_t class_id);
/** Train the logistic model in RAM; requires at least five examples per class.
 *  Blocking and uses shared scratch storage: call on the application task.
 *  Optional accuracy is NAN when held-out validation cannot run. Save the
 *  calibration and accuracy explicitly to persist the result.
 */
esp_err_t sound_classifier_train(sound_calibration_t *calibration,
                                 float *balanced_accuracy_percent);
/** Whether a trained model and the minimum example counts are available. */
bool sound_classifier_is_ready(const sound_calibration_t *calibration);
/** Evaluate features with the noise gate and trained model, without I/O.
 *  Invalid or untrained input cannot report water; readiness and noise-gate
 *  flags describe available information. NULL output is safe.
 */
void sound_classifier_evaluate(const sound_calibration_t *calibration,
                               const sound_features_t *features,
                               sound_detection_result_t *result);
