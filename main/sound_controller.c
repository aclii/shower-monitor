#include "sound_controller.h"

#include <math.h>
#include <string.h>

#include "audio_service.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "sound_controller";

static sound_calibration_t s_calibration;
static float s_balanced_accuracy_percent = NAN;
static audio_capture_t s_capture;
static sound_detection_result_t s_last_detection;

esp_err_t sound_controller_init(void)
{
    const esp_err_t err = sound_calibration_load(&s_calibration);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Sound calibration was not loaded (%s); using defaults",
                 esp_err_to_name(err));
        sound_calibration_reset(&s_calibration);
    } else {
        ESP_LOGI(TAG,
                 "Sound calibration loaded: noise=%s water=%u no_water=%u "
                 "classifier=%s",
                 s_calibration.noise_valid ? "yes" : "no",
                 (unsigned int)s_calibration.classes[SOUND_CLASS_WATER]
                     .example_count,
                 (unsigned int)s_calibration.classes[SOUND_CLASS_NO_WATER]
                     .example_count,
                 sound_classifier_is_ready(&s_calibration) ? "ready"
                                                           : "needs training");
    }
    s_balanced_accuracy_percent = NAN;
    memset(&s_last_detection, 0, sizeof(s_last_detection));
    if (err == ESP_OK && sound_classifier_is_ready(&s_calibration)) {
        const esp_err_t accuracy_err =
            sound_classifier_validation_accuracy_load(
                &s_balanced_accuracy_percent);
        if (accuracy_err != ESP_OK && accuracy_err != ESP_ERR_NVS_NOT_FOUND) {
            s_balanced_accuracy_percent = NAN;
            ESP_LOGW(TAG, "Could not load classifier balanced accuracy: %s",
                     esp_err_to_name(accuracy_err));
        }
    }
    return err;
}

sound_controller_status_t sound_controller_get_status(void)
{
    sound_controller_status_t status = {
        .noise_valid = s_calibration.noise_valid,
        .noise_floor_dbfs = s_calibration.noise_floor_dbfs,
        .classifier_ready = sound_classifier_is_ready(&s_calibration),
        .balanced_accuracy_percent = s_balanced_accuracy_percent,
    };
    for (size_t index = 0; index < SOUND_CLASS_COUNT; ++index) {
        status.example_count[index] =
            s_calibration.classes[index].example_count;
    }
    return status;
}

sound_detection_result_t sound_controller_get_last_detection(void)
{
    return s_last_detection;
}

static esp_err_t capture_audio(uint32_t duration_ms)
{
    const esp_err_t err = audio_service_capture(duration_ms, &s_capture);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Audio capture failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t sound_controller_detect(uint32_t duration_ms,
                                  sound_features_t *features,
                                  sound_detection_result_t *match)
{
    if (features == NULL || match == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_err_t err = capture_audio(duration_ms);
    if (err != ESP_OK) {
        return err;
    }
    sound_classifier_evaluate(&s_calibration, &s_capture.combined,
                              &s_last_detection);
    *features = s_capture.combined;
    *match = s_last_detection;
    return ESP_OK;
}

esp_err_t sound_controller_record(sound_recording_t recording,
                                  uint32_t duration_ms,
                                  sound_record_result_t *result)
{
    if (result == NULL || recording < SOUND_RECORD_QUIET ||
        recording > SOUND_RECORD_AMBIENT || duration_ms == 0U ||
        duration_ms > AUDIO_SERVICE_MAX_CAPTURE_MS) {
        return ESP_ERR_INVALID_ARG;
    }
    *result = (sound_record_result_t){.status = SOUND_RECORD_CAPTURE_FAILED};
    esp_err_t err = capture_audio(duration_ms);
    if (err != ESP_OK) {
        return err;
    }
    result->rms_dbfs = s_capture.combined.rms_dbfs;
    if (recording == SOUND_RECORD_QUIET) {
        s_calibration.noise_floor_dbfs = result->rms_dbfs;
        s_calibration.noise_valid = true;
        s_balanced_accuracy_percent = NAN;
        const esp_err_t accuracy_err =
            sound_classifier_validation_accuracy_clear();
        if (accuracy_err != ESP_OK) {
            ESP_LOGW(TAG, "Could not clear stale sound validation accuracy: %s",
                     esp_err_to_name(accuracy_err));
        }
    } else {
        if (recording == SOUND_RECORD_WATER) {
            if (!s_calibration.noise_valid) {
                result->status = SOUND_RECORD_NEEDS_BASELINE;
                return ESP_ERR_INVALID_STATE;
            }
            if (result->rms_dbfs <
                s_calibration.noise_floor_dbfs + SOUND_NOISE_MARGIN_DB) {
                result->status = SOUND_RECORD_TOO_QUIET;
                return ESP_ERR_INVALID_STATE;
            }
        }
        const sound_class_t class_id = recording == SOUND_RECORD_WATER
                                           ? SOUND_CLASS_WATER
                                           : SOUND_CLASS_NO_WATER;
        const size_t previous_count =
            s_calibration.classes[class_id].example_count;
        result->added_examples =
            sound_class_add_examples(&s_calibration, class_id,
                                     s_capture.windows, s_capture.window_count);
        if (result->added_examples == 0U) {
            result->status = SOUND_RECORD_NO_EXAMPLES;
            return ESP_ERR_INVALID_RESPONSE;
        }
        const size_t total = previous_count + result->added_examples;
        result->replaced_examples = total > SOUND_CLASS_EXAMPLE_COUNT
                                        ? total - SOUND_CLASS_EXAMPLE_COUNT
                                        : 0U;
        s_balanced_accuracy_percent = NAN;
        memset(&s_last_detection, 0, sizeof(s_last_detection));
    }

    result->status = SOUND_RECORD_SAVE_FAILED;
    err = sound_calibration_save(&s_calibration);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not save sound recording: %s",
                 esp_err_to_name(err));
        return err;
    }
    result->status = SOUND_RECORD_SAVED;
    return ESP_OK;
}

esp_err_t sound_controller_train(sound_train_result_t *result)
{
    if (result == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *result = (sound_train_result_t){
        .status = SOUND_TRAIN_FAILED,
        .balanced_accuracy_percent = NAN,
    };
    if (!s_calibration.noise_valid) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = sound_classifier_train(&s_calibration,
                                           &result->balanced_accuracy_percent);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not train sound classifier: %s",
                 esp_err_to_name(err));
        return err;
    }
    result->status = SOUND_TRAIN_MODEL_SAVE_FAILED;
    err = sound_calibration_save(&s_calibration);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not save retrained classifier: %s",
                 esp_err_to_name(err));
        return err;
    }
    result->status = SOUND_TRAIN_ACCURACY_SAVE_FAILED;
    err = isfinite(result->balanced_accuracy_percent)
              ? sound_classifier_validation_accuracy_save(
                    result->balanced_accuracy_percent)
              : sound_classifier_validation_accuracy_clear();
    s_balanced_accuracy_percent =
        err == ESP_OK ? result->balanced_accuracy_percent : NAN;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not save classifier balanced accuracy: %s",
                 esp_err_to_name(err));
        return err;
    }
    result->status = SOUND_TRAIN_SAVED;
    ESP_LOGI(TAG,
             "Trained classifier from saved samples; no audio was recorded");
    return ESP_OK;
}

esp_err_t sound_controller_reset(void)
{
    const esp_err_t err = sound_calibration_clear(&s_calibration);
    if (err == ESP_OK) {
        s_balanced_accuracy_percent = NAN;
    }
    return err;
}
