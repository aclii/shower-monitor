#include "app_menu.h"

#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>

#include "audio_service.h"
#include "beep_config.h"
#include "device_info.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "light_sensor.h"
#include "sound_controller.h"
#include "ui_display.h"

#define SOUND_PROFILE_CAPTURE_DURATION_MS 5000U
#define SOUND_RUN_ONCE_CAPTURE_DURATION_MS 2000U
#define SOUND_PERIODIC_TEST_INTERVAL_MS 10000U
#define SOUND_PERIODIC_TEST_START_DELAY_MS 2000U
#define DEVICE_INFO_BACK_INDEX DEVICE_INFO_FIELD_COUNT
#define DEVICE_INFO_ITEM_COUNT (DEVICE_INFO_FIELD_COUNT + 1U)
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

_Static_assert(SOUND_PROFILE_CAPTURE_DURATION_MS > 0U &&
                   SOUND_PROFILE_CAPTURE_DURATION_MS <=
                       AUDIO_SERVICE_MAX_CAPTURE_MS &&
                   SOUND_RUN_ONCE_CAPTURE_DURATION_MS > 0U &&
                   SOUND_RUN_ONCE_CAPTURE_DURATION_MS <=
                       AUDIO_SERVICE_MAX_CAPTURE_MS,
               "menu capture durations must fit the audio service");

static const char *TAG = "app_menu";

typedef enum {
    MENU_PAGE_SETTINGS = 0,
    MENU_PAGE_SOUND_PROFILES,
    MENU_PAGE_TESTING,
    MENU_PAGE_CLASSIFIER_TEST,
    MENU_PAGE_COUNT,
} menu_page_t;

typedef enum {
    MENU_VIEW_CLOSED = 0,
    MENU_VIEW_LIST,
    MENU_VIEW_REBOOT_INFO,
    MENU_VIEW_LIGHT_SENSOR,
    MENU_VIEW_BEEP_TEST,
    MENU_VIEW_DEVICE_INFO,
    MENU_VIEW_SOUND_PROMPT,
    MENU_VIEW_SOUND_RESULT,
    MENU_VIEW_PERIODIC_TEST,
} menu_view_t;

typedef enum {
    MENU_ACTION_NONE = 0,
    MENU_ACTION_RECORD_NOISE,
    MENU_ACTION_RECORD_WATER,
    MENU_ACTION_RECORD_NO_WATER,
    MENU_ACTION_TRAIN_CLASSIFIER,
    MENU_ACTION_TEST_MATCH,
    MENU_ACTION_RESET_CALIBRATION,
    MENU_ACTION_OPEN_PAGE,
    MENU_ACTION_OPEN_SUBMENU,
    MENU_ACTION_EXIT,
    MENU_ACTION_DEVICE_INFO,
    MENU_ACTION_REBOOT_INFO,
    MENU_ACTION_LIGHT_SENSOR,
    MENU_ACTION_BEEP_TEST,
    MENU_ACTION_PERIODIC_TEST,
} menu_action_t;

typedef struct {
    const char *label;
    menu_action_t action;
    menu_page_t target;
} menu_item_t;

typedef struct {
    const char *title;
    const menu_item_t *items;
    size_t count;
} menu_page_descriptor_t;

static const menu_item_t s_settings_items[] = {
    {"Sound profiles", MENU_ACTION_OPEN_SUBMENU, MENU_PAGE_SOUND_PROFILES},
    {"Testing", MENU_ACTION_OPEN_SUBMENU, MENU_PAGE_TESTING},
    {"Device info", MENU_ACTION_DEVICE_INFO, 0},
    {"Reboot / Recovery", MENU_ACTION_REBOOT_INFO, 0},
    {"Exit", MENU_ACTION_EXIT, 0},
};
static const menu_item_t s_sound_profile_items[] = {
    {"Quiet room recording", MENU_ACTION_RECORD_NOISE, 0},
    {"Running water recording", MENU_ACTION_RECORD_WATER, 0},
    {"Ambient recording", MENU_ACTION_RECORD_NO_WATER, 0},
    {"Train classifier", MENU_ACTION_TRAIN_CLASSIFIER, 0},
    {"Reset profiles", MENU_ACTION_RESET_CALIBRATION, 0},
    {"Back", MENU_ACTION_OPEN_PAGE, MENU_PAGE_SETTINGS},
};
static const menu_item_t s_testing_items[] = {
    {"Light sensor", MENU_ACTION_LIGHT_SENSOR, 0},
    {"Sound classifier", MENU_ACTION_OPEN_SUBMENU, MENU_PAGE_CLASSIFIER_TEST},
    {"Beep", MENU_ACTION_BEEP_TEST, 0},
    {"Back", MENU_ACTION_OPEN_PAGE, MENU_PAGE_SETTINGS},
};
static const menu_item_t s_classifier_test_items[] = {
    {"Run once", MENU_ACTION_TEST_MATCH, 0},
    {"Periodic test", MENU_ACTION_PERIODIC_TEST, 0},
    {"Back", MENU_ACTION_OPEN_PAGE, MENU_PAGE_TESTING},
};
static const menu_page_descriptor_t s_pages[MENU_PAGE_COUNT] = {
    [MENU_PAGE_SETTINGS] = {"Settings", s_settings_items,
                            ARRAY_SIZE(s_settings_items)},
    [MENU_PAGE_SOUND_PROFILES] = {"Sound profiles", s_sound_profile_items,
                                  ARRAY_SIZE(s_sound_profile_items)},
    [MENU_PAGE_TESTING] = {"Testing", s_testing_items,
                           ARRAY_SIZE(s_testing_items)},
    [MENU_PAGE_CLASSIFIER_TEST] = {"Sound classifier", s_classifier_test_items,
                                   ARRAY_SIZE(s_classifier_test_items)},
};

/* The renderer retains the pointer array until the next screen is shown. */
static const char *s_menu_labels[ARRAY_SIZE(s_sound_profile_items)];
_Static_assert(ARRAY_SIZE(s_settings_items) <= ARRAY_SIZE(s_menu_labels) &&
                   ARRAY_SIZE(s_testing_items) <= ARRAY_SIZE(s_menu_labels) &&
                   ARRAY_SIZE(s_classifier_test_items) <=
                       ARRAY_SIZE(s_menu_labels),
               "menu label storage must fit every page");

static menu_view_t s_view;
static menu_page_t s_active_menu_page;
static unsigned int s_menu_selection[MENU_PAGE_COUNT];
static unsigned int s_device_info_selection;
static menu_action_t s_pending_sound_action;
static TickType_t s_periodic_test_next_check;
static device_info_snapshot_t s_device_info;
static const char *s_device_info_items[DEVICE_INFO_ITEM_COUNT];

static void update_train_classifier_page(const char *status,
                                         const char *accuracy,
                                         bool open_screen);
static void show_train_classifier_page(void);
static const char *periodic_test_result(const sound_detection_result_t *match);

static void show_reboot_recovery_info(void)
{
    static const char *const reboot_lines[] = {
        "Hold ⏻ for 5 seconds",
        "to reboot",
    };
    static const char *const recovery_lines[] = {
        "Hold ⏻ while powering on",
        "to enter recovery",
    };
    const ui_display_info_section_t sections[] = {
        {"Reboot", reboot_lines,
         sizeof(reboot_lines) / sizeof(reboot_lines[0])},
        {"Recovery", recovery_lines,
         sizeof(recovery_lines) / sizeof(recovery_lines[0])},
    };
    (void)ui_display_show_sectioned_info("REBOOT / RECOVERY", sections,
                                         sizeof(sections) / sizeof(sections[0]),
                                         "⚙ BACK");
    s_view = MENU_VIEW_REBOOT_INFO;
}

static void show_light_sensor_page(void)
{
    light_sensor_reading_t reading;
    const esp_err_t err = light_sensor_read(&reading);
    light_sensor_config_t config;
    const esp_err_t config_err = light_sensor_get_config(&config);
    char light_on_line[32];
    char light_off_line[32];
    char average_line[32];
    char minimum_line[32];
    char maximum_line[32];
    if (config_err == ESP_OK && config.configured) {
        snprintf(light_on_line, sizeof(light_on_line), "LIGHT ON: %u",
                 (unsigned int)config.light_on_threshold_raw);
        snprintf(light_off_line, sizeof(light_off_line), "LIGHT OFF: %u",
                 (unsigned int)config.light_off_threshold_raw);
    } else if (config_err == ESP_OK) {
        snprintf(light_on_line, sizeof(light_on_line), "LIGHT ON: NOT SET");
        snprintf(light_off_line, sizeof(light_off_line), "LIGHT OFF: NOT SET");
    } else {
        snprintf(light_on_line, sizeof(light_on_line), "CONFIG UNAVAILABLE");
        light_off_line[0] = '\0';
    }

    if (err == ESP_OK) {
        snprintf(average_line, sizeof(average_line), "AVG: %u / 4095",
                 (unsigned int)reading.average_raw);
        snprintf(minimum_line, sizeof(minimum_line), "MIN: %u",
                 (unsigned int)reading.minimum_raw);
        snprintf(maximum_line, sizeof(maximum_line), "MAX: %u",
                 (unsigned int)reading.maximum_raw);
    } else {
        snprintf(average_line, sizeof(average_line), "READING UNAVAILABLE");
        minimum_line[0] = '\0';
        maximum_line[0] = '\0';
    }

    const char *const configuration_lines[] = {
        light_on_line,
        light_off_line,
    };
    const char *const testing_lines[] = {
        average_line,
        minimum_line,
        maximum_line,
    };
    const ui_display_info_section_t sections[] = {
        {"Configuration", configuration_lines,
         sizeof(configuration_lines) / sizeof(configuration_lines[0])},
        {"Testing", testing_lines,
         sizeof(testing_lines) / sizeof(testing_lines[0])},
    };
    const char *const live_lines[] = {
        light_on_line, light_off_line, average_line, minimum_line, maximum_line,
    };

    ESP_LOGI(TAG, "Light sensor diagnostic refreshed (status=%s)",
             esp_err_to_name(err));
    if (s_view == MENU_VIEW_LIGHT_SENSOR) {
        if (!ui_display_update_live_info(
                live_lines, sizeof(live_lines) / sizeof(live_lines[0]))) {
            (void)ui_display_show_live_sectioned_info(
                "LIGHT SENSOR", sections,
                sizeof(sections) / sizeof(sections[0]), "⏻ SAMPLE  ⚙ BACK");
        }
    } else {
        (void)ui_display_show_live_sectioned_info(
            "LIGHT SENSOR", sections, sizeof(sections) / sizeof(sections[0]),
            "⏻ SAMPLE  ⚙ BACK");
    }
    s_view = MENU_VIEW_LIGHT_SENSOR;
}

static void render_beep_test_page(const beep_config_t *config,
                                  const char *result, bool open_screen)
{
    char after_line[32];
    char count_line[32];
    char volume_line[32];
    if (config != NULL) {
        if (config->after_litres == 0U) {
            snprintf(after_line, sizeof(after_line), "AFTER: OFF");
        } else {
            snprintf(after_line, sizeof(after_line), "AFTER: %" PRIu32 " L",
                     config->after_litres);
        }
        snprintf(count_line, sizeof(count_line), "BEEP COUNT: %u",
                 (unsigned int)config->count);
        snprintf(volume_line, sizeof(volume_line), "VOLUME: %u%%",
                 (unsigned int)config->volume);
    } else {
        snprintf(after_line, sizeof(after_line), "SETTINGS UNAVAILABLE");
        count_line[0] = '\0';
        volume_line[0] = '\0';
    }

    const char *const settings_lines[] = {after_line, count_line, volume_line};
    const char *const result_lines[] = {result};
    const ui_display_info_section_t sections[] = {
        {"Current settings", settings_lines,
         sizeof(settings_lines) / sizeof(settings_lines[0])},
        {"Test result", result_lines,
         sizeof(result_lines) / sizeof(result_lines[0])},
    };
    const char *const live_lines[] = {
        after_line,
        count_line,
        volume_line,
        result,
    };

    s_view = MENU_VIEW_BEEP_TEST;
    if (open_screen) {
        (void)ui_display_show_live_sectioned_info(
            "BEEP", sections, sizeof(sections) / sizeof(sections[0]),
            "⏻ BEEP  ⚙ BACK");
    } else if (!ui_display_update_live_info(
                   live_lines, sizeof(live_lines) / sizeof(live_lines[0]))) {
        (void)ui_display_show_live_sectioned_info(
            "BEEP", sections, sizeof(sections) / sizeof(sections[0]),
            "⏻ BEEP  ⚙ BACK");
    }
}

static void open_beep_test_page(void)
{
    beep_config_t config;
    if (beep_config_get(&config) == ESP_OK) {
        render_beep_test_page(&config, "READY TO TEST", true);
    } else {
        render_beep_test_page(NULL, "SETTINGS READ ERROR", true);
    }
}

static void run_beep_test_on_page(void)
{
    beep_config_t config;
    if (beep_config_get(&config) != ESP_OK) {
        render_beep_test_page(NULL, "SETTINGS READ ERROR", false);
        return;
    }

    render_beep_test_page(&config, "PLAYING BEEP", false);
    if (config.volume == 0U) {
        render_beep_test_page(&config, "MUTED: VOLUME ZERO", false);
    } else if (audio_service_play(&config, AUDIO_SOUND_WATER_BEEPS) == ESP_OK) {
        render_beep_test_page(&config, "BEEP PLAYED", false);
    } else {
        render_beep_test_page(&config, "PLAYBACK FAILED", false);
    }
}

static void update_run_once_screen(const char *status, const char *details,
                                   bool open_screen)
{
    char recording_description[32];
    snprintf(recording_description, sizeof(recording_description),
             "RECORDS %g SEC AUDIO",
             SOUND_RUN_ONCE_CAPTURE_DURATION_MS / 1000.0);
    const char *const description_lines[] = {
        "MAKE WATER OR NON-WATER",
        "AMBIENT SOUNDS ALSO WORK",
        recording_description,
    };
    const char *const result_lines[] = {status, details};
    const ui_display_info_section_t sections[] = {
        {"Description", description_lines,
         sizeof(description_lines) / sizeof(description_lines[0])},
        {"Test result", result_lines,
         sizeof(result_lines) / sizeof(result_lines[0])},
    };
    const char *const live_lines[] = {
        description_lines[0],
        description_lines[1],
        description_lines[2],
        status,
        details,
    };

    if (open_screen) {
        (void)ui_display_show_live_sectioned_info(
            "Run once", sections, sizeof(sections) / sizeof(sections[0]),
            "⏻ TEST  ⚙ BACK");
    } else if (!ui_display_update_live_info(
                   live_lines, sizeof(live_lines) / sizeof(live_lines[0]))) {
        (void)ui_display_show_live_sectioned_info(
            "Run once", sections, sizeof(sections) / sizeof(sections[0]),
            "⏻ TEST  ⚙ BACK");
    }
}

static void update_sound_recording_screen(menu_action_t action,
                                          const char *result1,
                                          const char *result2,
                                          const char *result3, bool open_screen)
{
    const char *title = "SOUND RECORDING";
    const char *description1 = "";
    const char *description2 = "";
    const char *description3 = "";
    switch (action) {
    case MENU_ACTION_RECORD_NOISE:
        title = "QUIET ROOM";
        description1 = "KEEP QUIET DURING RECORDING";
        description2 = "NO TALKING OR RUNNING WATER";
        break;
    case MENU_ACTION_RECORD_WATER:
        title = "RUNNING WATER";
        description1 = "RUN SHOWER OR BATH";
        description2 = "RECORD AT DEVICE LOCATION";
        description3 = "10 TAKES; MORE REPLACE OLDEST";
        break;
    case MENU_ACTION_RECORD_NO_WATER:
        title = "AMBIENT";
        description1 = "RECORD AT DEVICE LOCATION";
        description2 = "TALK/TAPS/RUBS/SLIDING DOOR";
        description3 = "10 TAKES; MORE REPLACE OLDEST";
        break;
    case MENU_ACTION_TRAIN_CLASSIFIER:
        title = "TRAIN CLASSIFIER";
        description1 = "USE SAVED WATER + AMBIENT";
        description2 = "NO NEW AUDIO WILL BE RECORDED";
        break;
    default:
        return;
    }

    const char *const description_lines[] = {
        description1,
        description2,
        description3,
    };
    const size_t description_line_count = description3[0] != '\0' ? 3U : 2U;
    const char *const result_lines[] = {
        result1 != NULL ? result1 : "",
        result2 != NULL ? result2 : "",
        result3 != NULL ? result3 : "",
    };
    const ui_display_info_section_t sections[] = {
        {"Description", description_lines, description_line_count},
        {"Result", result_lines,
         sizeof(result_lines) / sizeof(result_lines[0])},
    };
    const char *live_lines[6];
    size_t live_line_count = 0;
    for (size_t index = 0; index < description_line_count; ++index) {
        live_lines[live_line_count++] = description_lines[index];
    }
    for (size_t index = 0; index < 3U; ++index) {
        live_lines[live_line_count++] = result_lines[index];
    }

    const char *footer = action == MENU_ACTION_TRAIN_CLASSIFIER
                             ? "⏻ TRAIN  ⚙ BACK"
                             : "⏻ RECORD  ⚙ BACK";
    if (open_screen) {
        (void)ui_display_show_live_sectioned_info_compact(
            title, sections, sizeof(sections) / sizeof(sections[0]), footer);
    } else if (!ui_display_update_live_info(live_lines, live_line_count)) {
        (void)ui_display_show_live_sectioned_info_compact(
            title, sections, sizeof(sections) / sizeof(sections[0]), footer);
    }
}

static void show_reset_profiles_screen(const char *result1, const char *result2,
                                       bool show_back_footer)
{
    static const char *const description_lines[] = {
        "CLEAR QUIET ROOM BASELINE",
        "CLEAR WATER + AMBIENT TAKES",
        "REMOVE TRAINED CLASSIFIER",
    };
    const char *const result_lines[] = {
        result1 != NULL ? result1 : "",
        result2 != NULL ? result2 : "",
    };
    const ui_display_info_section_t sections[] = {
        {"Description", description_lines,
         sizeof(description_lines) / sizeof(description_lines[0])},
        {"Result", result_lines,
         sizeof(result_lines) / sizeof(result_lines[0])},
    };

    (void)ui_display_show_sectioned_info(
        "RESET PROFILES", sections, sizeof(sections) / sizeof(sections[0]),
        show_back_footer ? "⚙ BACK" : "⏻ RESET  ⚙ BACK");
    s_view = show_back_footer ? MENU_VIEW_SOUND_RESULT : MENU_VIEW_SOUND_PROMPT;
}

static size_t sound_recording_take_capacity(void)
{
    const size_t windows_per_take =
        audio_service_window_count(SOUND_PROFILE_CAPTURE_DURATION_MS);
    return (SOUND_CLASS_EXAMPLE_COUNT + windows_per_take - 1U) /
           windows_per_take;
}

static size_t sound_recording_takes_for_examples(size_t example_count)
{
    const size_t windows_per_take =
        audio_service_window_count(SOUND_PROFILE_CAPTURE_DURATION_MS);
    const size_t completed_takes =
        example_count == 0U
            ? 0U
            : (example_count + windows_per_take - 1U) / windows_per_take;
    const size_t take_capacity = sound_recording_take_capacity();
    return completed_takes < take_capacity ? completed_takes : take_capacity;
}

static void format_sound_recording_progress(char *line, size_t line_size,
                                            sound_class_t sound_class)
{
    const sound_controller_status_t sound_status =
        sound_controller_get_status();
    const size_t total_takes = sound_recording_take_capacity();
    const size_t example_count = sound_status.example_count[sound_class];
    const size_t completed_takes =
        sound_recording_takes_for_examples(example_count);

    snprintf(line, line_size, "RECORDING %u OF %u",
             (unsigned int)completed_takes, (unsigned int)total_takes);
}

static void show_sound_prompt(menu_action_t action)
{
    if (action == MENU_ACTION_TEST_MATCH) {
        update_run_once_screen("RESULT: NOT TESTED", "SCORE: --", true);
        return;
    }

    if (action == MENU_ACTION_TRAIN_CLASSIFIER) {
        show_train_classifier_page();
        return;
    }

    if (action == MENU_ACTION_RECORD_NOISE ||
        action == MENU_ACTION_RECORD_WATER ||
        action == MENU_ACTION_RECORD_NO_WATER) {
        char progress_line[32];
        if (action == MENU_ACTION_RECORD_WATER) {
            format_sound_recording_progress(
                progress_line, sizeof(progress_line), SOUND_CLASS_WATER);
        } else if (action == MENU_ACTION_RECORD_NO_WATER) {
            format_sound_recording_progress(
                progress_line, sizeof(progress_line), SOUND_CLASS_NO_WATER);
        } else {
            snprintf(progress_line, sizeof(progress_line), "READY TO RECORD");
        }
        update_sound_recording_screen(action, progress_line, "", "", true);
        return;
    }

    if (action == MENU_ACTION_RESET_CALIBRATION) {
        show_reset_profiles_screen("PROFILES UNCHANGED", "PRESS PWR TO CONFIRM",
                                   false);
    }
}

static void update_train_classifier_page(const char *status,
                                         const char *accuracy, bool open_screen)
{
    const sound_controller_status_t sound_status =
        sound_controller_get_status();
    const size_t water_count = sound_status.example_count[SOUND_CLASS_WATER];
    const size_t ambient_count =
        sound_status.example_count[SOUND_CLASS_NO_WATER];
    const bool classifier_ready = sound_status.classifier_ready;
    char quiet_line[40];
    char gate_line[32];
    char water_line[32];
    char ambient_line[32];
    char classifier_line[32];
    char default_status[40];
    char default_accuracy[32];

    if (sound_status.noise_valid) {
        snprintf(quiet_line, sizeof(quiet_line), "QUIET: BASELINE %.1F DBFS",
                 sound_status.noise_floor_dbfs);
        snprintf(gate_line, sizeof(gate_line), "NOISE GATE: +%.0f DB",
                 (double)SOUND_NOISE_MARGIN_DB);
    } else {
        snprintf(quiet_line, sizeof(quiet_line), "QUIET: NOT RECORDED");
        snprintf(gate_line, sizeof(gate_line), "NOISE GATE: NOT SET");
    }
    snprintf(water_line, sizeof(water_line), "WATER: %u / %u TAKES",
             (unsigned int)sound_recording_takes_for_examples(water_count),
             (unsigned int)sound_recording_take_capacity());
    snprintf(ambient_line, sizeof(ambient_line), "AMBIENT: %u / %u TAKES",
             (unsigned int)sound_recording_takes_for_examples(ambient_count),
             (unsigned int)sound_recording_take_capacity());
    const bool samples_ready = sound_status.noise_valid &&
                               water_count >= SOUND_MIN_CLASS_EXAMPLES &&
                               ambient_count >= SOUND_MIN_CLASS_EXAMPLES;
    snprintf(classifier_line, sizeof(classifier_line), "CLASSIFIER: %s",
             classifier_ready
                 ? "READY"
                 : (samples_ready ? "NEEDS TRAINING" : "NEEDS MORE TAKES"));

    if (status == NULL) {
        if (!sound_status.noise_valid) {
            snprintf(default_status, sizeof(default_status),
                     "STATUS: RECORD QUIET ROOM");
        } else if (water_count < SOUND_MIN_CLASS_EXAMPLES ||
                   ambient_count < SOUND_MIN_CLASS_EXAMPLES) {
            snprintf(default_status, sizeof(default_status),
                     "STATUS: ADD REQUIRED TAKES");
        } else {
            snprintf(default_status, sizeof(default_status),
                     "STATUS: READY TO TRAIN");
        }
        status = default_status;
    }
    if (accuracy == NULL) {
        if (isfinite(sound_status.balanced_accuracy_percent)) {
            snprintf(default_accuracy, sizeof(default_accuracy),
                     "BALANCED ACC: %.1F%%",
                     (double)sound_status.balanced_accuracy_percent);
        } else if (classifier_ready) {
            snprintf(default_accuracy, sizeof(default_accuracy),
                     "BALANCED ACC: N/A");
        } else {
            snprintf(default_accuracy, sizeof(default_accuracy),
                     "BALANCED ACC: NOT RUN");
        }
        accuracy = default_accuracy;
    }

    const char *const lines[] = {
        quiet_line,      gate_line, water_line, ambient_line,
        classifier_line, status,    accuracy,
    };
    if (open_screen ||
        !ui_display_update_live_info(lines, sizeof(lines) / sizeof(lines[0]))) {
        (void)ui_display_show_live_info("TRAIN CLASSIFIER", lines,
                                        sizeof(lines) / sizeof(lines[0]),
                                        "⏻ TRAIN  ⚙ BACK");
    }
}

static void show_train_classifier_page(void)
{
    update_train_classifier_page(NULL, NULL, true);
}

static void update_periodic_test_screen(const char *result, const char *score,
                                        bool open_screen)
{
    static const char *const description_lines[] = {
        "LISTENS TO ROOM SOUND",
        "FOR 1 SEC EVERY 10 SEC",
    };
    const char *const result_lines[] = {result, score};
    const ui_display_info_section_t sections[] = {
        {"Description", description_lines,
         sizeof(description_lines) / sizeof(description_lines[0])},
        {"Test result", result_lines,
         sizeof(result_lines) / sizeof(result_lines[0])},
    };
    const char *const live_lines[] = {
        description_lines[0],
        description_lines[1],
        result,
        score,
    };

    if (open_screen) {
        (void)ui_display_show_live_sectioned_info(
            "Periodic test", sections, sizeof(sections) / sizeof(sections[0]),
            "⚙ BACK");
    } else if (!ui_display_update_live_info(
                   live_lines, sizeof(live_lines) / sizeof(live_lines[0]))) {
        (void)ui_display_show_live_sectioned_info(
            "Periodic test", sections, sizeof(sections) / sizeof(sections[0]),
            "⚙ BACK");
    }
}

static void run_periodic_sound_test(void)
{
    const TickType_t check_started_at = xTaskGetTickCount();
    sound_features_t features;
    sound_detection_result_t match;
    update_periodic_test_screen("RECORDING 1 SEC", "CHECKING SOUND", false);
    if (sound_controller_detect(SOUND_CONTROLLER_CHECK_DURATION_MS, &features,
                                &match) != ESP_OK) {
        ESP_LOGE(TAG, "Periodic sound test capture failed");
        update_periodic_test_screen("MICROPHONE ERROR", "CHECK SERIAL LOG",
                                    false);
        s_periodic_test_next_check =
            check_started_at + pdMS_TO_TICKS(SOUND_PERIODIC_TEST_INTERVAL_MS);
        return;
    }

    const char *classification = !match.classifier_ready
                                     ? "untrained"
                                     : (match.is_water ? "water" : "no-water");
    ESP_LOGI(TAG,
             "Periodic sound check: rms %.1f dBFS, noise_gate=%s, trained=%s, "
             "result=%s, water_score=%.3f",
             features.rms_dbfs, match.above_noise_gate ? "pass" : "below",
             match.classifier_ready ? "yes" : "no", classification,
             match.score);

    const char *result = periodic_test_result(&match);
    char score[32];
    if (match.classifier_ready) {
        snprintf(score, sizeof(score), "WATER SCORE: %u%%",
                 (unsigned int)(match.score * 100.0f + 0.5f));
    } else {
        snprintf(score, sizeof(score), "WATER SCORE: --");
    }
    update_periodic_test_screen(result, score, false);

    s_periodic_test_next_check =
        check_started_at + pdMS_TO_TICKS(SOUND_PERIODIC_TEST_INTERVAL_MS);
}

static void show_menu_page(menu_page_t page)
{
    const menu_page_descriptor_t *descriptor = &s_pages[page];
    for (size_t index = 0; index < descriptor->count; ++index) {
        s_menu_labels[index] = descriptor->items[index].label;
    }
    s_active_menu_page = page;
    s_view = MENU_VIEW_LIST;
    s_pending_sound_action = MENU_ACTION_NONE;
    (void)ui_display_show_menu(descriptor->title, s_menu_labels,
                               descriptor->count, s_menu_selection[page],
                               "⏻ SELECT  ⚙ UP/DOWN", NULL);
}

static void refresh_device_info(void)
{
    (void)device_info_read(&s_device_info);
    for (size_t index = 0; index < DEVICE_INFO_FIELD_COUNT; ++index) {
        s_device_info_items[index] = s_device_info.lines[index];
    }
    s_device_info_items[DEVICE_INFO_BACK_INDEX] = "BACK";
}

static void show_device_info_page(void)
{
    refresh_device_info();
    s_view = MENU_VIEW_DEVICE_INFO;
    s_device_info_selection = 0U;
    (void)ui_display_show_menu("Device info", s_device_info_items,
                               DEVICE_INFO_ITEM_COUNT, s_device_info_selection,
                               "⏻ UPDATE/SELECT  ⚙ UP/DOWN", NULL);
}

static const char *periodic_test_result(const sound_detection_result_t *match)
{
    const sound_controller_status_t status = sound_controller_get_status();
    if (!status.noise_valid) {
        return "COMPLETE SOUND PROFILE SETUP";
    }
    if (status.example_count[SOUND_CLASS_WATER] == 0U) {
        return "RECORD RUNNING WATER";
    }
    if (!status.classifier_ready) {
        return "ADD NO-WATER SAMPLES";
    }
    if (match->is_water) {
        return "WATER DETECTED";
    }
    return match->above_noise_gate ? "NO WATER DETECTED" : "QUIET ROOM";
}

static void execute_run_once(void)
{
    char capture_text[24];
    snprintf(capture_text, sizeof(capture_text), "%g SEC AUDIO",
             SOUND_RUN_ONCE_CAPTURE_DURATION_MS / 1000.0);
    update_run_once_screen("STATUS: RECORDING", capture_text, false);
    sound_features_t features;
    sound_detection_result_t match;
    if (sound_controller_detect(SOUND_RUN_ONCE_CAPTURE_DURATION_MS, &features,
                                &match) != ESP_OK) {
        ESP_LOGE(TAG, "Run Once microphone capture failed");
        update_run_once_screen("RESULT: MIC ERROR", "CAPTURE FAILED", false);
        return;
    }
    const sound_controller_status_t status = sound_controller_get_status();
    if (!status.noise_valid) {
        update_run_once_screen("RESULT: SETUP NEEDED",
                               "COMPLETE SOUND PROFILE SETUP", false);
    } else if (!match.above_noise_gate) {
        update_run_once_screen("RESULT: QUIET", "BELOW NOISE GATE", false);
    } else if (!match.classifier_ready) {
        update_run_once_screen("RESULT: MODEL NOT READY",
                               "ADD WATER + AMBIENT SAMPLES", false);
    } else {
        char score_text[32];
        snprintf(score_text, sizeof(score_text), "WATER SCORE: %u%%",
                 (unsigned int)(match.score * 100.0f + 0.5f));
        ESP_LOGI(TAG, "Classifier result: %s, water score %.3f",
                 match.is_water ? "WATER" : "NO WATER", match.score);
        update_run_once_screen(match.is_water ? "RESULT: WATER"
                                              : "RESULT: NO WATER",
                               score_text, false);
    }
}

static void execute_training(void)
{
    const sound_controller_status_t status = sound_controller_get_status();
    if (!status.noise_valid) {
        update_train_classifier_page("STATUS: RECORD QUIET ROOM",
                                     "BALANCED ACC: N/A", false);
        return;
    }
    if (status.example_count[SOUND_CLASS_WATER] < SOUND_MIN_CLASS_EXAMPLES ||
        status.example_count[SOUND_CLASS_NO_WATER] < SOUND_MIN_CLASS_EXAMPLES) {
        update_train_classifier_page("STATUS: ADD WATER + AMBIENT",
                                     "BALANCED ACC: N/A", false);
        return;
    }
    update_train_classifier_page("STATUS: TRAINING...",
                                 "BALANCED ACC: CALCULATING", false);
    sound_train_result_t result;
    const esp_err_t err = sound_controller_train(&result);
    if (result.status == SOUND_TRAIN_FAILED) {
        update_train_classifier_page("STATUS: TRAINING FAILED",
                                     "BALANCED ACC: N/A", false);
        return;
    }
    char accuracy_line[32];
    if (isfinite(result.balanced_accuracy_percent)) {
        snprintf(accuracy_line, sizeof(accuracy_line), "BALANCED ACC: %.1F%%",
                 (double)result.balanced_accuracy_percent);
    } else {
        snprintf(accuracy_line, sizeof(accuracy_line), "BALANCED ACC: N/A");
    }
    const char *message =
        result.status == SOUND_TRAIN_MODEL_SAVE_FAILED
            ? "STATUS: SAVE FAILED"
            : (err == ESP_OK ? "STATUS: TRAINING COMPLETE"
                             : "STATUS: ACCURACY SAVE FAILED");
    update_train_classifier_page(message, accuracy_line, false);
}

static void execute_recording(menu_action_t action)
{
    const sound_recording_t recording =
        action == MENU_ACTION_RECORD_NOISE
            ? SOUND_RECORD_QUIET
            : (action == MENU_ACTION_RECORD_WATER ? SOUND_RECORD_WATER
                                                  : SOUND_RECORD_AMBIENT);
    const sound_class_t class_id = action == MENU_ACTION_RECORD_WATER
                                       ? SOUND_CLASS_WATER
                                       : SOUND_CLASS_NO_WATER;
    update_sound_recording_screen(action, "CAPTURING AUDIO", "", "", false);
    if (recording != SOUND_RECORD_QUIET) {
        const sound_controller_status_t status = sound_controller_get_status();
        const size_t next_take =
            sound_recording_takes_for_examples(status.example_count[class_id]) +
            1U;
        const size_t capacity = sound_recording_take_capacity();
        ESP_LOGI(TAG, "Capturing %s take %u/%u for sound profile",
                 recording == SOUND_RECORD_WATER ? "water" : "no-water",
                 (unsigned int)(next_take < capacity ? next_take : capacity),
                 (unsigned int)capacity);
    }
    sound_record_result_t result;
    (void)sound_controller_record(recording, SOUND_PROFILE_CAPTURE_DURATION_MS,
                                  &result);
    switch (result.status) {
    case SOUND_RECORD_CAPTURE_FAILED:
        update_sound_recording_screen(action, "MIC ERROR", "CAPTURE FAILED",
                                      "CHECK AUDIO RAIL", false);
        return;
    case SOUND_RECORD_NEEDS_BASELINE:
        update_sound_recording_screen(action, "SETUP REQUIRED",
                                      "RECORD QUIET FIRST", "THEN RECORD WATER",
                                      false);
        return;
    case SOUND_RECORD_TOO_QUIET: {
        char value[32];
        snprintf(value, sizeof(value), "LEVEL %0.1F DBFS", result.rms_dbfs);
        update_sound_recording_screen(action, "WATER TOO QUIET", value,
                                      "CHECK MIC POSITION", false);
        return;
    }
    case SOUND_RECORD_NO_EXAMPLES:
        update_sound_recording_screen(
            action, "SAMPLE ERROR", "NO VALID SAMPLES",
            recording == SOUND_RECORD_WATER ? "RECORD WATER AGAIN"
                                            : "RECORD AGAIN",
            false);
        return;
    case SOUND_RECORD_SAVE_FAILED:
        update_sound_recording_screen(action, "SAVE ERROR",
                                      recording == SOUND_RECORD_QUIET
                                          ? "BASELINE IN RAM"
                                          : "SAMPLES IN RAM",
                                      "NVS WRITE FAILED", false);
        return;
    case SOUND_RECORD_SAVED:
        break;
    }
    if (recording == SOUND_RECORD_QUIET) {
        char value[32];
        char gate_line[32];
        ESP_LOGI(TAG, "Saved sound background baseline %.1f dBFS",
                 result.rms_dbfs);
        snprintf(value, sizeof(value), "BASELINE %0.1F DBFS", result.rms_dbfs);
        snprintf(gate_line, sizeof(gate_line), "NOISE GATE +%.0f DB",
                 (double)SOUND_NOISE_MARGIN_DB);
        update_sound_recording_screen(action, "BASELINE SAVED", value,
                                      gate_line, false);
    } else {
        const sound_controller_status_t status = sound_controller_get_status();
        ESP_LOGI(TAG,
                 "Saved %u one-second %s examples (%u/%u retained); training "
                 "pending",
                 (unsigned int)result.added_examples,
                 recording == SOUND_RECORD_WATER ? "water" : "no-water",
                 (unsigned int)status.example_count[class_id],
                 (unsigned int)SOUND_CLASS_EXAMPLE_COUNT);
        char progress_line[32];
        format_sound_recording_progress(progress_line, sizeof(progress_line),
                                        class_id);
        update_sound_recording_screen(action, progress_line, "SAMPLE SAVED",
                                      result.replaced_examples > 0U
                                          ? "OLDEST TAKE REPLACED"
                                          : "TRAIN WHEN READY",
                                      false);
    }
}

static void execute_pending_sound_action(void)
{
    switch (s_pending_sound_action) {
    case MENU_ACTION_TEST_MATCH:
        execute_run_once();
        break;
    case MENU_ACTION_TRAIN_CLASSIFIER:
        execute_training();
        break;
    case MENU_ACTION_RESET_CALIBRATION: {
        s_pending_sound_action = MENU_ACTION_NONE;
        const esp_err_t err = sound_controller_reset();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not clear sound calibration: %s",
                     esp_err_to_name(err));
            show_reset_profiles_screen("RESET FAILED", "CALIBRATION KEPT",
                                       true);
        } else {
            ESP_LOGI(TAG,
                     "Cleared sound baseline, class samples, and classifier");
            show_reset_profiles_screen("RESET COMPLETE", "RECORD NEW PROFILES",
                                       true);
        }
        break;
    }
    case MENU_ACTION_RECORD_NOISE:
    case MENU_ACTION_RECORD_WATER:
    case MENU_ACTION_RECORD_NO_WATER:
        execute_recording(s_pending_sound_action);
        break;
    default:
        break;
    }
}

static app_menu_request_t select_menu_item(void)
{
    const menu_item_t *item = &s_pages[s_active_menu_page]
                                   .items[s_menu_selection[s_active_menu_page]];
    switch (item->action) {
    case MENU_ACTION_OPEN_SUBMENU:
        s_menu_selection[item->target] = 0U;
        show_menu_page(item->target);
        break;
    case MENU_ACTION_OPEN_PAGE:
        show_menu_page(item->target);
        break;
    case MENU_ACTION_EXIT:
        return APP_MENU_REQUEST_EXIT;
    case MENU_ACTION_DEVICE_INFO:
        show_device_info_page();
        break;
    case MENU_ACTION_REBOOT_INFO:
        show_reboot_recovery_info();
        break;
    case MENU_ACTION_LIGHT_SENSOR:
        show_light_sensor_page();
        break;
    case MENU_ACTION_BEEP_TEST:
        open_beep_test_page();
        break;
    case MENU_ACTION_PERIODIC_TEST:
        s_view = MENU_VIEW_PERIODIC_TEST;
        s_periodic_test_next_check =
            xTaskGetTickCount() +
            pdMS_TO_TICKS(SOUND_PERIODIC_TEST_START_DELAY_MS);
        ESP_LOGI(TAG, "Started awake periodic sound test: 1 second capture "
                      "every 10 seconds; deep sleep is not used");
        update_periodic_test_screen("WAITING FOR SAMPLE", "WATER SCORE: --",
                                    true);
        break;
    default:
        s_pending_sound_action = item->action;
        s_view = MENU_VIEW_SOUND_PROMPT;
        show_sound_prompt(s_pending_sound_action);
        break;
    }
    return APP_MENU_REQUEST_NONE;
}

void app_menu_open(void) { show_menu_page(MENU_PAGE_SETTINGS); }

void app_menu_show_current_page(void)
{
    if (app_menu_is_open()) {
        show_menu_page(s_active_menu_page);
    }
}

void app_menu_close(void)
{
    s_view = MENU_VIEW_CLOSED;
    s_pending_sound_action = MENU_ACTION_NONE;
}

bool app_menu_is_open(void) { return s_view != MENU_VIEW_CLOSED; }

app_menu_request_t app_menu_handle_button(app_menu_button_t button)
{
    if (!app_menu_is_open()) {
        return APP_MENU_REQUEST_NONE;
    }
    if (button == APP_MENU_BUTTON_BOOT) {
        if (s_view == MENU_VIEW_LIST) {
            const size_t count = s_pages[s_active_menu_page].count;
            s_menu_selection[s_active_menu_page] =
                (s_menu_selection[s_active_menu_page] + 1U) % count;
            (void)ui_display_set_menu_selection(
                s_menu_selection[s_active_menu_page]);
        } else if (s_view == MENU_VIEW_DEVICE_INFO) {
            s_device_info_selection =
                (s_device_info_selection + 1U) % DEVICE_INFO_ITEM_COUNT;
            (void)ui_display_set_menu_selection(s_device_info_selection);
        } else {
            if (s_view == MENU_VIEW_PERIODIC_TEST) {
                ESP_LOGI(TAG, "Stopped periodic sound test with BOOT button");
            }
            show_menu_page(s_active_menu_page);
        }
    } else if (button == APP_MENU_BUTTON_POWER) {
        switch (s_view) {
        case MENU_VIEW_LIST:
            return select_menu_item();
        case MENU_VIEW_LIGHT_SENSOR:
            show_light_sensor_page();
            break;
        case MENU_VIEW_BEEP_TEST:
            run_beep_test_on_page();
            break;
        case MENU_VIEW_DEVICE_INFO:
            if (s_device_info_selection == DEVICE_INFO_BACK_INDEX) {
                show_menu_page(s_active_menu_page);
            } else {
                refresh_device_info();
                (void)ui_display_update_menu_items(s_device_info_items,
                                                   DEVICE_INFO_ITEM_COUNT);
            }
            break;
        case MENU_VIEW_SOUND_PROMPT:
            execute_pending_sound_action();
            break;
        case MENU_VIEW_SOUND_RESULT:
        case MENU_VIEW_REBOOT_INFO:
            show_menu_page(s_active_menu_page);
            break;
        default:
            break;
        }
    }
    return APP_MENU_REQUEST_NONE;
}

void app_menu_poll(TickType_t now)
{
    if (s_view == MENU_VIEW_PERIODIC_TEST &&
        (int32_t)(now - s_periodic_test_next_check) >= 0) {
        run_periodic_sound_test();
    }
}

bool app_menu_get_deadline(TickType_t *deadline)
{
    if (deadline == NULL || s_view != MENU_VIEW_PERIODIC_TEST) {
        return false;
    }
    *deadline = s_periodic_test_next_check;
    return true;
}
