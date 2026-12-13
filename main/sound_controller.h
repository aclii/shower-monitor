#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "sound_signature.h"

/** Capture duration shared by standby, active sessions, and periodic testing.
 */
#define SOUND_CONTROLLER_CHECK_DURATION_MS 1000U

typedef struct {
    bool noise_valid;
    float noise_floor_dbfs;
    size_t example_count[SOUND_CLASS_COUNT];
    bool classifier_ready;
    float balanced_accuracy_percent; /* NAN when validation is unavailable. */
} sound_controller_status_t;

typedef enum {
    SOUND_RECORD_QUIET = 0,
    SOUND_RECORD_WATER,
    SOUND_RECORD_AMBIENT,
} sound_recording_t;

typedef enum {
    SOUND_RECORD_CAPTURE_FAILED = 0,
    SOUND_RECORD_NEEDS_BASELINE,
    SOUND_RECORD_TOO_QUIET,
    SOUND_RECORD_NO_EXAMPLES,
    SOUND_RECORD_SAVE_FAILED,
    SOUND_RECORD_SAVED,
} sound_record_status_t;

typedef struct {
    sound_record_status_t status;
    float rms_dbfs;
    size_t added_examples;
    size_t replaced_examples;
} sound_record_result_t;

typedef enum {
    SOUND_TRAIN_FAILED = 0,
    SOUND_TRAIN_MODEL_SAVE_FAILED,
    SOUND_TRAIN_ACCURACY_SAVE_FAILED,
    SOUND_TRAIN_SAVED,
} sound_train_status_t;

typedef struct {
    sound_train_status_t status;
    float balanced_accuracy_percent;
} sound_train_result_t;

/** Load calibration and validation accuracy after NVS initialization.
 *  Call once before use, including before the early ULP wake sound check.
 *  Calibration load errors install empty defaults and return the error.
 *  Accuracy load errors are logged and leave accuracy as NAN.
 *  Serialize all calls on the application task with audio playback and other
 *  users of the shared audio power rail.
 */
esp_err_t sound_controller_init(void);

/** Return a value snapshot; no mutable calibration or capture buffers escape.
 */
sound_controller_status_t sound_controller_get_status(void);
/** Last successful detection; zero/unknown initially and after adding examples.
 *  Capture failures leave the previous detection unchanged.
 */
sound_detection_result_t sound_controller_get_last_detection(void);

/** Capture and classify audio, updating the last detection only on success.
 *  Requires audio_service_init(). Both outputs must be non-NULL and remain
 *  unchanged on failure. Blocks for the capture duration and hardware work.
 */
esp_err_t sound_controller_detect(uint32_t duration_ms,
                                  sound_features_t *features,
                                  sound_detection_result_t *match);

/** Capture and save a quiet baseline or class examples after audio init.
 *  Water needs a baseline and must pass its gate; ambient can be recorded
 * first. Output reports the failing stage for UI feedback, or SAVED on success.
 *  Failed saves retain RAM edits. Invalid arguments leave output unchanged.
 *  Blocks through capture and persistence.
 */
esp_err_t sound_controller_record(sound_recording_t recording,
                                  uint32_t duration_ms,
                                  sound_record_result_t *result);

/** Train from saved samples without capture; requires a baseline and the
 *  minimum examples per class. Output reports the failing stage and computed
 *  accuracy (NAN if unavailable). Save failures retain the trained RAM model.
 *  Invalid output leaves state unchanged. Blocks on training and NVS writes.
 */
esp_err_t sound_controller_train(sound_train_result_t *result);

/** Clear calibration and accuracy. RAM is reset only after storage succeeds. */
esp_err_t sound_controller_reset(void);
