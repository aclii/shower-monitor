#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_menu.h"
#include "audio_service.h"
#include "device_info.h"
#include "light_sensor.h"
#include "nvs.h"
#include "sound_controller.h"
#include "ui_display.h"

/* Exercise the production controllers together. Hardware, rendering, DSP, and
 * persistence are replaced at their public boundaries to inject failures. */
static TickType_t s_now;
static sound_calibration_t s_saved_calibration;
static esp_err_t s_load_error;
static esp_err_t s_save_error;
static esp_err_t s_clear_error;
static esp_err_t s_accuracy_error;
static esp_err_t s_accuracy_load_error;
static esp_err_t s_train_error;
static esp_err_t s_capture_error;
static esp_err_t s_beep_error;
static esp_err_t s_light_error;
static bool s_update_succeeds = true;
static float s_capture_level = -20.0f;
static size_t s_window_count = SOUND_CAPTURE_WINDOW_COUNT;
static unsigned s_capture_count;
static unsigned s_save_count;
static unsigned s_train_count;
static unsigned s_beep_count;
static unsigned s_info_count;
static unsigned s_show_count;
static uint32_t s_capture_duration;
static beep_config_t s_beep_config = {.volume = 50U, .count = 1U};
static char s_title[64];
static char s_text[2048];
static const char *const *s_menu_items;
static size_t s_menu_count;
static unsigned int s_selection;

TickType_t xTaskGetTickCount(void) { return s_now; }

void sound_calibration_reset(sound_calibration_t *calibration)
{
    memset(calibration, 0, sizeof(*calibration));
    calibration->noise_floor_dbfs = -100.0f;
}

esp_err_t sound_calibration_load(sound_calibration_t *calibration)
{
    *calibration = s_saved_calibration;
    return s_load_error;
}

esp_err_t sound_calibration_save(const sound_calibration_t *calibration)
{
    ++s_save_count;
    if (s_save_error == ESP_OK) {
        s_saved_calibration = *calibration;
    }
    return s_save_error;
}

esp_err_t sound_calibration_clear(sound_calibration_t *calibration)
{
    if (s_clear_error == ESP_OK) {
        sound_calibration_reset(calibration);
        s_saved_calibration = *calibration;
    }
    return s_clear_error;
}

esp_err_t sound_classifier_validation_accuracy_load(float *accuracy)
{
    if (s_accuracy_load_error == ESP_OK) {
        *accuracy = 92.5f;
    }
    return s_accuracy_load_error;
}

esp_err_t sound_classifier_validation_accuracy_save(float accuracy)
{
    assert(accuracy == 92.5f);
    return s_accuracy_error;
}

esp_err_t sound_classifier_validation_accuracy_clear(void)
{
    return s_accuracy_error;
}

bool sound_classifier_is_ready(const sound_calibration_t *calibration)
{
    return calibration != NULL && calibration->classifier.valid &&
           calibration->classes[SOUND_CLASS_WATER].example_count >=
               SOUND_MIN_CLASS_EXAMPLES &&
           calibration->classes[SOUND_CLASS_NO_WATER].example_count >=
               SOUND_MIN_CLASS_EXAMPLES;
}

void sound_classifier_evaluate(const sound_calibration_t *calibration,
                               const sound_features_t *features,
                               sound_detection_result_t *match)
{
    *match = (sound_detection_result_t){
        .classifier_ready = sound_classifier_is_ready(calibration),
        .above_noise_gate =
            calibration->noise_valid &&
            features->rms_dbfs >=
                calibration->noise_floor_dbfs + SOUND_NOISE_MARGIN_DB,
        .is_water = sound_classifier_is_ready(calibration),
        .score = 0.9f,
    };
}

size_t sound_class_add_examples(sound_calibration_t *calibration,
                                sound_class_t class_id,
                                const sound_features_t *examples, size_t count)
{
    assert(class_id == SOUND_CLASS_WATER || class_id == SOUND_CLASS_NO_WATER);
    assert(count == 0U || examples[0].rms_dbfs == s_capture_level);
    size_t total = calibration->classes[class_id].example_count + count;
    calibration->classes[class_id].example_count =
        total > SOUND_CLASS_EXAMPLE_COUNT ? SOUND_CLASS_EXAMPLE_COUNT : total;
    if (count > 0U) {
        calibration->classifier.valid = false;
    }
    return count;
}

esp_err_t sound_classifier_train(sound_calibration_t *calibration,
                                 float *accuracy)
{
    ++s_train_count;
    assert(calibration->noise_valid);
    assert(calibration->classes[SOUND_CLASS_WATER].example_count >=
           SOUND_MIN_CLASS_EXAMPLES);
    assert(calibration->classes[SOUND_CLASS_NO_WATER].example_count >=
           SOUND_MIN_CLASS_EXAMPLES);
    if (s_train_error == ESP_OK) {
        calibration->classifier.valid = true;
        *accuracy = 92.5f;
    }
    return s_train_error;
}

esp_err_t audio_service_capture(uint32_t duration, audio_capture_t *capture)
{
    ++s_capture_count;
    s_capture_duration = duration;
    if (duration == 0U || duration > AUDIO_SERVICE_MAX_CAPTURE_MS) {
        return ESP_ERR_INVALID_ARG;
    }
    *capture = (audio_capture_t){.combined.rms_dbfs = s_capture_level,
                                 .window_count = s_window_count};
    for (size_t index = 0; index < s_window_count; ++index) {
        capture->windows[index].rms_dbfs = s_capture_level;
    }
    return s_capture_error;
}

size_t audio_service_window_count(uint32_t duration)
{
    assert(duration == 5000U);
    return SOUND_CAPTURE_WINDOW_COUNT;
}

esp_err_t audio_service_play(const beep_config_t *config, audio_sound_t sound)
{
    assert(config->volume > 0U);
    assert(sound == AUDIO_SOUND_WATER_BEEPS);
    ++s_beep_count;
    return ESP_OK;
}

esp_err_t beep_config_get(beep_config_t *config)
{
    *config = s_beep_config;
    return s_beep_error;
}

esp_err_t light_sensor_read(light_sensor_reading_t *reading)
{
    *reading = (light_sensor_reading_t){
        .average_raw = 1000U, .minimum_raw = 990U, .maximum_raw = 1010U};
    return s_light_error;
}

esp_err_t light_sensor_get_config(light_sensor_config_t *config)
{
    *config = (light_sensor_config_t){.configured = true,
                                      .light_off_threshold_raw = 500U,
                                      .light_on_threshold_raw = 1500U};
    return s_light_error;
}

esp_err_t device_info_read(device_info_snapshot_t *snapshot)
{
    ++s_info_count;
    for (size_t index = 0; index < DEVICE_INFO_FIELD_COUNT; ++index) {
        snprintf(snapshot->lines[index], DEVICE_INFO_LINE_SIZE, "VALUE %zu",
                 index);
    }
    return ESP_OK;
}

static void append_text(const char *text)
{
    assert(text != NULL);
    assert(strlen(s_text) + strlen(text) + 2U < sizeof(s_text));
    strcat(s_text, text);
    strcat(s_text, "\n");
}

static void begin_screen(const char *title)
{
    ++s_show_count;
    snprintf(s_title, sizeof(s_title), "%s", title);
    s_text[0] = '\0';
    s_menu_items = NULL;
    s_menu_count = 0U;
}

bool ui_display_show_menu(const char *title, const char *const items[],
                          size_t count, unsigned int selected,
                          const char *footer, const char *hint)
{
    (void)footer;
    (void)hint;
    assert(selected < count);
    begin_screen(title);
    s_menu_items = items;
    s_menu_count = count;
    s_selection = selected;
    return true;
}

bool ui_display_set_menu_selection(unsigned int selected)
{
    assert(selected < s_menu_count);
    s_selection = selected;
    return true;
}

bool ui_display_update_menu_items(const char *const items[], size_t count)
{
    assert(count == s_menu_count);
    s_menu_items = items;
    return true;
}

bool ui_display_show_live_info(const char *title, const char *const lines[],
                               size_t count, const char *footer)
{
    (void)footer;
    begin_screen(title);
    for (size_t index = 0; index < count; ++index) {
        append_text(lines[index]);
    }
    return true;
}

bool ui_display_update_live_info(const char *const lines[], size_t count)
{
    s_text[0] = '\0';
    for (size_t index = 0; index < count; ++index) {
        append_text(lines[index]);
    }
    return s_update_succeeds;
}

bool ui_display_show_sectioned_info(const char *title,
                                    const ui_display_info_section_t sections[],
                                    size_t count, const char *footer)
{
    (void)footer;
    begin_screen(title);
    for (size_t section = 0; section < count; ++section) {
        append_text(sections[section].heading);
        for (size_t line = 0; line < sections[section].line_count; ++line) {
            append_text(sections[section].lines[line]);
        }
    }
    return true;
}

bool ui_display_show_live_sectioned_info(
    const char *title, const ui_display_info_section_t sections[], size_t count,
    const char *footer)
{
    return ui_display_show_sectioned_info(title, sections, count, footer);
}

bool ui_display_show_live_sectioned_info_compact(
    const char *title, const ui_display_info_section_t sections[], size_t count,
    const char *footer)
{
    return ui_display_show_sectioned_info(title, sections, count, footer);
}

static void assert_text(const char *text)
{
    assert(strstr(s_text, text) != NULL);
}
static void boot(void)
{
    assert(app_menu_handle_button(APP_MENU_BUTTON_BOOT) ==
           APP_MENU_REQUEST_NONE);
}
static app_menu_request_t power(void)
{
    return app_menu_handle_button(APP_MENU_BUTTON_POWER);
}

static void choose(const char *label)
{
    assert(s_menu_items != NULL && s_menu_count > 0U);
    for (size_t step = 0; step < s_menu_count; ++step) {
        if (strcmp(s_menu_items[s_selection], label) == 0) {
            return;
        }
        boot();
    }
    assert(!"menu item was not found");
}

static void load_trained_calibration(void)
{
    sound_calibration_reset(&s_saved_calibration);
    s_saved_calibration.noise_valid = true;
    s_saved_calibration.noise_floor_dbfs = -50.0f;
    s_saved_calibration.classes[SOUND_CLASS_WATER].example_count =
        SOUND_CLASS_EXAMPLE_COUNT;
    s_saved_calibration.classes[SOUND_CLASS_NO_WATER].example_count =
        SOUND_CLASS_EXAMPLE_COUNT;
    s_saved_calibration.classifier.valid = true;
    assert(sound_controller_init() == ESP_OK);
}

static void test_sound_failures(void)
{
    load_trained_calibration();
    s_load_error = ESP_FAIL;
    assert(sound_controller_init() == ESP_FAIL);
    assert(!sound_controller_get_status().noise_valid);
    assert(!sound_controller_get_status().classifier_ready);
    s_load_error = ESP_OK;
    load_trained_calibration();
    assert(sound_controller_get_status().balanced_accuracy_percent == 92.5f);
    s_accuracy_load_error = ESP_ERR_NVS_NOT_FOUND;
    assert(sound_controller_init() == ESP_OK);
    assert(isnan(sound_controller_get_status().balanced_accuracy_percent));
    s_accuracy_load_error = ESP_FAIL;
    assert(sound_controller_init() == ESP_OK);
    assert(isnan(sound_controller_get_status().balanced_accuracy_percent));
    s_accuracy_load_error = ESP_OK;
    assert(sound_controller_init() == ESP_OK);

    sound_features_t features = {.rms_dbfs = 123.0f};
    sound_detection_result_t match = {.score = 0.123f};
    unsigned captures = s_capture_count;
    assert(sound_controller_detect(1000U, NULL, &match) == ESP_ERR_INVALID_ARG);
    assert(s_capture_count == captures);
    assert(sound_controller_detect(1000U, &features, &match) == ESP_OK);
    assert(sound_controller_get_last_detection().is_water);
    s_capture_error = ESP_FAIL;
    features.rms_dbfs = 123.0f;
    match.score = 0.123f;
    assert(sound_controller_detect(1000U, &features, &match) == ESP_FAIL);
    assert(features.rms_dbfs == 123.0f && match.score == 0.123f);
    assert(sound_controller_get_last_detection().is_water);

    sound_record_result_t recording;
    unsigned saves = s_save_count;
    assert(sound_controller_record(SOUND_RECORD_WATER, 5000U, &recording) ==
           ESP_FAIL);
    assert(recording.status == SOUND_RECORD_CAPTURE_FAILED &&
           s_save_count == saves);
    s_capture_error = ESP_OK;
    recording.rms_dbfs = 123.0f;
    captures = s_capture_count;
    assert(sound_controller_record((sound_recording_t)99, 5000U, &recording) ==
           ESP_ERR_INVALID_ARG);
    assert(sound_controller_record(SOUND_RECORD_WATER, 0U, &recording) ==
           ESP_ERR_INVALID_ARG);
    assert(recording.rms_dbfs == 123.0f && s_capture_count == captures);

    s_capture_level = -49.0f;
    assert(sound_controller_record(SOUND_RECORD_WATER, 5000U, &recording) ==
           ESP_ERR_INVALID_STATE);
    assert(recording.status == SOUND_RECORD_TOO_QUIET && s_save_count == saves);
    s_capture_level = -20.0f;
    s_window_count = 0U;
    assert(sound_controller_record(SOUND_RECORD_WATER, 5000U, &recording) ==
           ESP_ERR_INVALID_RESPONSE);
    assert(recording.status == SOUND_RECORD_NO_EXAMPLES);
    s_window_count = SOUND_CAPTURE_WINDOW_COUNT;
    s_save_error = ESP_FAIL;
    assert(sound_controller_record(SOUND_RECORD_WATER, 5000U, &recording) ==
           ESP_FAIL);
    assert(recording.status == SOUND_RECORD_SAVE_FAILED &&
           recording.replaced_examples == 5U);
    assert(!sound_controller_get_status().classifier_ready);
    assert(!sound_controller_get_last_detection().classifier_ready);
    assert(s_saved_calibration.classifier.valid);
    s_save_error = ESP_OK;

    sound_train_result_t training;
    captures = s_capture_count;
    s_train_error = ESP_FAIL;
    assert(sound_controller_train(&training) == ESP_FAIL);
    assert(training.status == SOUND_TRAIN_FAILED);
    s_train_error = ESP_OK;
    s_save_error = ESP_FAIL;
    assert(sound_controller_train(&training) == ESP_FAIL);
    assert(training.status == SOUND_TRAIN_MODEL_SAVE_FAILED);
    assert(sound_controller_get_status().classifier_ready);
    s_save_error = ESP_OK;
    s_accuracy_error = ESP_FAIL;
    assert(sound_controller_train(&training) == ESP_FAIL);
    assert(training.status == SOUND_TRAIN_ACCURACY_SAVE_FAILED);
    assert(training.balanced_accuracy_percent == 92.5f);
    assert(isnan(sound_controller_get_status().balanced_accuracy_percent));
    s_accuracy_error = ESP_OK;
    assert(sound_controller_train(&training) == ESP_OK);
    assert(training.status == SOUND_TRAIN_SAVED);
    assert(sound_controller_get_status().balanced_accuracy_percent == 92.5f);
    assert(s_capture_count == captures);
    s_clear_error = ESP_FAIL;
    assert(sound_controller_reset() == ESP_FAIL);
    assert(sound_controller_get_status().classifier_ready);
    s_clear_error = ESP_OK;
    assert(sound_controller_reset() == ESP_OK);
    assert(!sound_controller_get_status().noise_valid);
    assert(sound_controller_record(SOUND_RECORD_WATER, 5000U, &recording) ==
           ESP_ERR_INVALID_STATE);
    assert(recording.status == SOUND_RECORD_NEEDS_BASELINE);
    assert(sound_controller_record(SOUND_RECORD_AMBIENT, 5000U, &recording) ==
           ESP_OK);
    assert(sound_controller_get_status().example_count[SOUND_CLASS_NO_WATER] ==
           5U);
    assert(sound_controller_reset() == ESP_OK);
}

static void test_sound_setup_menu(void)
{
    TickType_t deadline = 123U;
    assert(!app_menu_is_open());
    app_menu_show_current_page();
    assert(!app_menu_is_open());
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(!app_menu_get_deadline(&deadline) && deadline == 123U);
    assert(!app_menu_get_deadline(NULL));
    app_menu_open();
    assert(app_menu_is_open() && strcmp(s_title, "Settings") == 0);
    choose("Sound profiles");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(s_selection == 0U && strcmp(s_title, "Sound profiles") == 0);
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "QUIET ROOM") == 0);
    s_capture_level = -50.0f;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("BASELINE SAVED");
    assert(s_capture_duration == 5000U);
    boot();
    choose("Running water recording");
    assert(power() == APP_MENU_REQUEST_NONE);
    s_capture_level = -20.0f;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("SAMPLE SAVED");
    assert_text("RECORDING 1 OF 10");
    boot();
    choose("Ambient recording");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("SAMPLE SAVED");
    boot();
    choose("Train classifier");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("CLASSIFIER: NEEDS TRAINING");
    unsigned captures = s_capture_count;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("STATUS: TRAINING COMPLETE");
    assert(s_capture_count == captures &&
           sound_controller_get_status().classifier_ready);
    boot();
    choose("Reset profiles");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("PROFILES UNCHANGED");
    boot();
    assert(sound_controller_get_status().classifier_ready);
    assert(power() == APP_MENU_REQUEST_NONE);
    s_clear_error = ESP_FAIL;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("RESET FAILED");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "Sound profiles") == 0 && s_selection == 4U);
    s_clear_error = ESP_OK;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("RESET COMPLETE");
    assert(!sound_controller_get_status().noise_valid);
    boot();
    choose("Back");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "Settings") == 0 && s_selection == 0U);
}

static void open_classifier_tests(void)
{
    app_menu_open();
    choose("Testing");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(s_selection == 0U);
    choose("Sound classifier");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(s_selection == 0U);
}

static void test_periodic_diagnostics(void)
{
    open_classifier_tests();
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("RECORDS 2 SEC AUDIO");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("RESULT: SETUP NEEDED");
    assert(s_capture_duration == 2000U);
    boot();
    load_trained_calibration();
    choose("Periodic test");
    s_now = 100U;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("WAITING FOR SAMPLE");
    TickType_t deadline;
    assert(app_menu_get_deadline(&deadline) && deadline == 2100U);
    unsigned captures = s_capture_count;
    s_now = 2099U;
    app_menu_poll(s_now);
    assert(s_capture_count == captures);
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(app_menu_get_deadline(&deadline) && deadline == 2100U);
    s_now = 2100U;
    app_menu_poll(s_now);
    assert(s_capture_count == captures + 1U && s_capture_duration == 1000U);
    assert_text("WATER DETECTED");
    assert(app_menu_get_deadline(&deadline) && deadline == 12100U);
    s_capture_error = ESP_FAIL;
    s_now = deadline;
    app_menu_poll(s_now);
    assert_text("MICROPHONE ERROR");
    assert(app_menu_get_deadline(&deadline) && deadline == 22100U);
    s_capture_error = ESP_OK;
    boot();
    assert(strcmp(s_title, "Sound classifier") == 0 && s_selection == 1U);
    assert(!app_menu_get_deadline(&deadline));
    captures = s_capture_count;
    app_menu_poll(30000U);
    assert(s_capture_count == captures);

    /* Verify scheduling through the FreeRTOS tick counter wrapping to zero. */
    s_now = UINT32_MAX - 1000U;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(app_menu_get_deadline(&deadline) && deadline == 999U);
    s_now = UINT32_MAX;
    app_menu_poll(s_now);
    assert(s_capture_count == captures);
    s_now = 999U;
    app_menu_poll(s_now);
    assert(s_capture_count == captures + 1U);
    app_menu_close();
    assert(!app_menu_get_deadline(&deadline));
    app_menu_poll(30000U);
    assert(s_capture_count == captures + 1U);
    open_classifier_tests();
    choose("Back");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "Testing") == 0 && s_selection == 1U);
}

static void test_other_pages(void)
{
    app_menu_open();
    choose("Testing");
    assert(power() == APP_MENU_REQUEST_NONE);
    choose("Light sensor");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("AVG: 1000");
    unsigned shows = s_show_count;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(s_show_count == shows);
    s_update_succeeds = false;
    s_light_error = ESP_FAIL;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(s_show_count == shows + 1U);
    assert_text("READING UNAVAILABLE");
    s_light_error = ESP_OK;
    s_update_succeeds = true;
    boot();
    choose("Beep");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("READY TO TEST");
    unsigned beeps = s_beep_count;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("BEEP PLAYED");
    assert(s_beep_count == beeps + 1U);
    s_beep_config.volume = 0U;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("MUTED: VOLUME ZERO");
    assert(s_beep_count == beeps + 1U);
    s_beep_error = ESP_FAIL;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert_text("SETTINGS READ ERROR");
    s_beep_error = ESP_OK;
    s_beep_config.volume = 50U;
    boot();
    choose("Back");
    assert(power() == APP_MENU_REQUEST_NONE);
    choose("Device info");
    unsigned reads = s_info_count;
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(s_info_count == reads + 1U &&
           s_menu_count == DEVICE_INFO_FIELD_COUNT + 1U);
    boot();
    assert(s_info_count == reads + 1U && s_selection == 1U);
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(s_info_count == reads + 2U && s_selection == 1U);
    choose("BACK");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "Settings") == 0 && s_selection == 2U);
    choose("Power");
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "Power") == 0 && s_menu_count == 4U);
    assert(s_selection == 0U &&
           strcmp(s_menu_items[s_selection], "Recovery") == 0);
    assert(power() == APP_MENU_REQUEST_RECOVERY);
    boot();
    assert(strcmp(s_menu_items[s_selection], "Reboot") == 0);
    assert(power() == APP_MENU_REQUEST_REBOOT);
    boot();
    assert(strcmp(s_menu_items[s_selection], "Shutdown") == 0);
    assert(power() == APP_MENU_REQUEST_SHUTDOWN);
    boot();
    assert(strcmp(s_menu_items[s_selection], "Back") == 0);
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "Settings") == 0 && s_selection == 3U);
    assert(power() == APP_MENU_REQUEST_NONE);
    assert(strcmp(s_title, "Power") == 0 && s_selection == 0U);
    choose("Back");
    assert(power() == APP_MENU_REQUEST_NONE);
    choose("Exit");
    assert(power() == APP_MENU_REQUEST_EXIT);
    assert(app_menu_is_open());
    /* A failed application transition leaves Exit available for retry. */
    assert(power() == APP_MENU_REQUEST_EXIT);
    app_menu_close();
    assert(!app_menu_is_open());
    assert(power() == APP_MENU_REQUEST_NONE);
}

int main(void)
{
    test_sound_failures();
    test_sound_setup_menu();
    test_periodic_diagnostics();
    test_other_pages();
    puts("menu and sound controller tests passed");
    return 0;
}
