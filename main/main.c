#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "active_power.h"
#include "app_menu.h"
#include "audio_service.h"
#include "battery_monitor.h"
#include "beep_config.h"
#include "board_i2c.h"
#include "board_pins.h"
#include "clock_service.h"
#include "config_web.h"
#include "device_config.h"
#include "display_service.h"
#include "last_session.h"
#include "light_sensor.h"
#include "low_power.h"
#include "session_schedule.h"
#include "session_timing_config.h"
#include "session_tracker.h"
#include "shtc3_sensor.h"
#include "sound_controller.h"
#include "timezone_config.h"
#include "ui_display.h"
#include "ui_theme_config.h"
#include "water_meter.h"
#include "wifi_setup.h"

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_attr.h"
#include "esp_chip_info.h"
#include "esp_err.h"
#include "esp_ota_ops.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_sleep.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "soc/soc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BUTTON_DEBOUNCE_MS 40U
#define RECOVERY_BOOT_MAGIC 0x52454356U

static const char *TAG = "shower_monitor";

static TaskHandle_t s_main_loop_task;
static volatile bool s_boot_button_irq_pending;
static volatile bool s_power_button_irq_pending;

static bool s_recovery_screen_open;
static bool s_recovery_power_lock_held;
static bool s_power_error_open;
static bool s_session_active;
static session_tracker_t s_session_tracker;
static last_session_t s_last_session;
static bool s_water_wake_detected;
static unsigned int s_session_quiet_checks;
static uint32_t s_session_beep_threshold_index;
static TickType_t s_session_started_at;
static TickType_t s_session_last_meter_increase_at;
static session_schedule_t s_session_schedule;
static session_timing_config_t s_active_session_timing = {
    .meter_check_interval_seconds =
        SESSION_METER_CHECK_INTERVAL_DEFAULT_SECONDS,
    .sound_check_interval_seconds =
        SESSION_SOUND_CHECK_INTERVAL_DEFAULT_SECONDS,
    .quiet_checks_to_end = SESSION_QUIET_CHECKS_DEFAULT,
    .meter_idle_timeout_seconds = SESSION_METER_IDLE_TIMEOUT_DEFAULT_SECONDS,
};
static uint32_t s_app_wakeup_causes;
/* One software restart only. Keep this outside NVS so a power loss cannot
 * leave recovery enabled on subsequent boots. */
static RTC_NOINIT_ATTR volatile uint32_t s_recovery_boot_request;

static bool refresh_dashboard(bool wake_up_action);

static void notify_main_loop(void *context)
{
    (void)context;
    /* Coalesce the initial meter reading and theme changes into task work. */
    if (s_main_loop_task != NULL) {
        xTaskNotifyGive(s_main_loop_task);
    }
}

static bool play_session_chime(bool session_starting)
{
    beep_config_t config;
    if (beep_config_get(&config) != ESP_OK) {
        ESP_LOGW(TAG, "Could not read settings for session chime");
        return false;
    }
    const bool enabled = session_starting ? config.session_start_chime_enabled
                                          : config.session_end_chime_enabled;
    if (!enabled) {
        return true;
    }
    return audio_service_play(&config, session_starting
                                           ? AUDIO_SOUND_SESSION_START
                                           : AUDIO_SOUND_SESSION_END) == ESP_OK;
}

static void configure_buttons(void)
{
    (void)rtc_gpio_deinit(BOARD_BUTTON_BOOT_GPIO);
    (void)rtc_gpio_deinit(BOARD_BUTTON_POWER_GPIO);
    gpio_config_t button_config = {
        .pin_bit_mask = (1ULL << BOARD_BUTTON_BOOT_GPIO) |
                        (1ULL << BOARD_BUTTON_POWER_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&button_config));
}

static void notify_main_loop_from_button_isr(void *arg)
{
    const gpio_num_t pin = (gpio_num_t)(intptr_t)arg;
    /* GPIO wakeup is level-triggered on ESP32-S3. Disable the pin's
     * interrupt immediately so a held button cannot retrigger the ISR
     * continuously while the main loop debounces it and rearms the opposite
     * level. */
    (void)gpio_intr_disable(pin);
    if (pin == BOARD_BUTTON_BOOT_GPIO) {
        s_boot_button_irq_pending = true;
    } else if (pin == BOARD_BUTTON_POWER_GPIO) {
        s_power_button_irq_pending = true;
    }

    if (s_main_loop_task == NULL) {
        return;
    }

    BaseType_t higher_priority_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_main_loop_task, &higher_priority_task_woken);
    if (higher_priority_task_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static void read_dashboard_connectivity(ui_display_dashboard_t *dashboard)
{
    dashboard->wifi_connected = false;
    dashboard->wifi_rssi = -100;

    wifi_setup_status_t wifi_status;
    wifi_setup_get_status(&wifi_status);
    wifi_ap_record_t access_point;
    if (wifi_status.station_connected &&
        esp_wifi_sta_get_ap_info(&access_point) == ESP_OK) {
        dashboard->wifi_connected = true;
        dashboard->wifi_rssi = (int8_t)access_point.rssi;
    }
}

static uint8_t exit_criteria_indicator_count(uint64_t remaining, uint64_t total)
{
    if (total == 0U || remaining == 0U) {
        return 0U;
    }
    if (remaining > total) {
        remaining = total;
    }
    return (uint8_t)((remaining * 4U + total - 1U) / total);
}

static uint8_t session_quiet_indicator_count(void)
{
    if (!s_session_active) {
        return 0U;
    }

    const uint32_t total = s_active_session_timing.quiet_checks_to_end;
    const uint32_t remaining =
        s_session_quiet_checks >= total ? 0U : total - s_session_quiet_checks;
    return exit_criteria_indicator_count(remaining, total);
}

static uint8_t session_meter_indicator_count(void)
{
    if (!s_session_active) {
        return 0U;
    }

    const TickType_t timeout = pdMS_TO_TICKS(
        s_active_session_timing.meter_idle_timeout_seconds * 1000U);
    const TickType_t elapsed =
        (TickType_t)(xTaskGetTickCount() - s_session_last_meter_increase_at);
    const TickType_t remaining = elapsed >= timeout ? 0U : timeout - elapsed;
    return exit_criteria_indicator_count(remaining, timeout);
}

static uint32_t current_session_elapsed_seconds(void)
{
    if (!s_session_active) {
        return 0U;
    }
    const TickType_t elapsed_ticks =
        (TickType_t)(xTaskGetTickCount() - s_session_started_at);
    return (uint32_t)(elapsed_ticks / configTICK_RATE_HZ);
}

static bool dashboard_updates_suppressed(void)
{
    return s_recovery_screen_open || s_power_error_open || app_menu_is_open();
}

static ui_display_dashboard_t make_dashboard(bool wake_up_action)
{
    const sound_detection_result_t match =
        sound_controller_get_last_detection();
    const ui_classifier_state_t classifier_state =
        match.classifier_ready && match.above_noise_gate
            ? (match.is_water ? UI_CLASSIFIER_WATER : UI_CLASSIFIER_NO_WATER)
            : UI_CLASSIFIER_UNKNOWN;
    ui_display_dashboard_t dashboard = {
        .classifier_state = classifier_state,
        .consumption_valid = s_session_active ? s_session_tracker.baseline_valid
                                              : s_last_session.valid,
        .session_active = s_session_active,
        .session_elapsed_seconds = current_session_elapsed_seconds(),
        .session_quiet_indicator_count = session_quiet_indicator_count(),
        .session_meter_indicator_count = session_meter_indicator_count(),
        .wake_up_action = wake_up_action,
        .litres = s_session_active
                      ? session_tracker_get_litres(&s_session_tracker)
                      : s_last_session.litres,
        .last_session_time_valid = s_last_session.time_valid,
        .last_session_epoch = (int64_t)s_last_session.epoch_seconds,
        .last_session_duration_valid = s_last_session.duration_valid,
        .last_session_duration_seconds = s_last_session.duration_seconds,
    };
    read_dashboard_connectivity(&dashboard);
    dashboard.battery_voltage_valid =
        battery_monitor_read_voltage_mv(true, &dashboard.battery_mv) == ESP_OK;
    return dashboard;
}

static bool leave_recovery_mode(void)
{
    if (!s_recovery_power_lock_held) {
        return true;
    }
    config_web_stop_captive_dns();
    const esp_err_t err = wifi_setup_finish_setup();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not leave recovery Wi-Fi mode: %s",
                 esp_err_to_name(err));
        const esp_err_t restart_err = config_web_start();
        if (restart_err != ESP_OK) {
            ESP_LOGE(TAG, "Could not restore captive DNS: %s",
                     esp_err_to_name(restart_err));
        }
        return false;
    }
    active_power_release();
    s_recovery_power_lock_held = false;
    return true;
}

static bool refresh_dashboard(bool wake_up_action)
{
    if (!leave_recovery_mode()) {
        return false;
    }
    const ui_display_dashboard_t dashboard = make_dashboard(wake_up_action);
    const bool refreshed = ui_display_show_dashboard(&dashboard);
    if (refreshed) {
        s_recovery_screen_open = false;
    }
    return refreshed;
}

static bool update_dashboard_live(void)
{
    if (dashboard_updates_suppressed()) {
        return true;
    }
    const ui_display_dashboard_t dashboard = make_dashboard(false);
    return ui_display_update_dashboard(&dashboard);
}

static void initialize_water_session(void)
{
    session_timing_config_t configured_timing;
    if (session_timing_config_get(&configured_timing) == ESP_OK) {
        s_active_session_timing = configured_timing;
    }
    s_session_active = true;
    session_tracker_reset(&s_session_tracker);
    s_session_quiet_checks = 0U;
    s_session_beep_threshold_index = 0U;
    s_session_started_at = xTaskGetTickCount();
    s_session_last_meter_increase_at = s_session_started_at;
    ESP_ERROR_CHECK(session_schedule_init(
        &s_session_schedule, s_session_started_at,
        pdMS_TO_TICKS(s_active_session_timing.meter_check_interval_seconds *
                      1000U),
        pdMS_TO_TICKS(s_active_session_timing.sound_check_interval_seconds *
                      1000U)));
    ESP_LOGI(TAG,
             "Water session started; waiting for first MQTT meter reading");
    (void)play_session_chime(true);
}

static void enter_light_standby(void);

static void publish_water_session_metrics(uint32_t litres,
                                          uint32_t duration_seconds)
{
    water_meter_session_metrics_t metrics = {
        .litres = litres,
        .duration_seconds = duration_seconds,
    };

    shtc3_reading_t room_reading;
    if (shtc3_sensor_read_powered(&room_reading) == ESP_OK) {
        metrics.temperature_valid = true;
        metrics.temperature_c = room_reading.temperature_c;
        metrics.humidity_valid = true;
        metrics.humidity_percent = room_reading.relative_humidity_percent;
    }

    uint32_t battery_mv = 0U;
    if (battery_monitor_read_voltage_mv(true, &battery_mv) == ESP_OK) {
        metrics.battery_percent_valid = true;
        metrics.battery_percent = battery_monitor_estimate_percent(battery_mv);
    }

    wifi_setup_status_t wifi_status;
    wifi_setup_get_status(&wifi_status);
    wifi_ap_record_t access_point;
    if (wifi_status.station_connected &&
        esp_wifi_sta_get_ap_info(&access_point) == ESP_OK) {
        metrics.wifi_rssi_valid = true;
        metrics.wifi_rssi_dbm = (int8_t)access_point.rssi;
    }

    const esp_err_t err = water_meter_publish_session_metrics(&metrics);
    if (err != ESP_OK) {
        ESP_LOGW(TAG,
                 "Session metrics saved but MQTT publish did not complete: %s",
                 esp_err_to_name(err));
    }
}

static session_tracker_event_t read_session_meter(TickType_t now)
{
    water_meter_status_t meter_status = {0};
    water_meter_get_status(&meter_status);
    const session_tracker_event_t event =
        meter_status.have_reading
            ? session_tracker_update(&s_session_tracker,
                                     meter_status.reading_sequence,
                                     meter_status.total_litres)
            : SESSION_TRACKER_IGNORED;
    if (event == SESSION_TRACKER_BASELINE ||
        event == SESSION_TRACKER_INCREASE) {
        s_session_last_meter_increase_at = now;
    }
    if (event == SESSION_TRACKER_BASELINE) {
        /* Subsequent readings stay cached until the next scheduled check. */
        (void)water_meter_set_reading_callback(NULL, NULL);
    } else if (event == SESSION_TRACKER_COUNTER_RESET) {
        ESP_LOGW(TAG,
                 "Meter counter decreased; preserving session consumption");
    }
    return event;
}

static void complete_water_session(bool save_reading)
{
    if (!s_session_active) {
        return;
    }
    const TickType_t session_ended_at = xTaskGetTickCount();
    const TickType_t elapsed_ticks =
        (TickType_t)(session_ended_at - s_session_started_at);
    const uint32_t duration_seconds =
        (uint32_t)(elapsed_ticks / configTICK_RATE_HZ);
    if (save_reading) {
        /* Include consumption received since the last scheduled check. */
        (void)read_session_meter(session_ended_at);
    }
    (void)water_meter_set_reading_callback(NULL, NULL);
    (void)play_session_chime(false);
    if (save_reading && s_session_tracker.baseline_valid) {
        const uint32_t litres = session_tracker_get_litres(&s_session_tracker);
        const esp_err_t err =
            last_session_save(litres, duration_seconds, &s_last_session);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not save last session: %s",
                     esp_err_to_name(err));
        }
        publish_water_session_metrics(litres, duration_seconds);
        ESP_LOGI(TAG, "Water session ended at %" PRIu32 " L", litres);
    } else {
        ESP_LOGW(TAG, "Water session ended without a valid meter baseline");
    }
    s_session_active = false;
    s_session_tracker.baseline_valid = false;
}

static void finish_session_and_enter_standby(bool save_reading)
{
    complete_water_session(save_reading);
    update_dashboard_live();
    enter_light_standby();
}

static void poll_water_session(void)
{
    if (!s_session_active) {
        return;
    }

    const TickType_t now = xTaskGetTickCount();
    const session_schedule_due_t due =
        session_schedule_poll(&s_session_schedule, now, app_menu_is_open());
    session_tracker_event_t meter_event = SESSION_TRACKER_IGNORED;
    if (!s_session_tracker.baseline_valid || due.meter_check) {
        /* Capture the baseline promptly without shifting or refreshing the
         * periodic display schedule. */
        meter_event = read_session_meter(now);
    }
    if (meter_event == SESSION_TRACKER_INCREASE) {
        beep_config_t beep_config;
        if (beep_config_get(&beep_config) == ESP_OK &&
            beep_config.after_litres > 0U) {
            const uint32_t displayed_litres =
                session_tracker_get_litres(&s_session_tracker);
            const uint32_t threshold_index =
                displayed_litres / beep_config.after_litres;
            if (threshold_index > s_session_beep_threshold_index) {
                s_session_beep_threshold_index = threshold_index;
                if (beep_config.volume > 0U) {
                    (void)audio_service_play(&beep_config,
                                             AUDIO_SOUND_WATER_BEEPS);
                }
            }
        }
    }

    if (due.sound_check) {
        sound_features_t features;
        sound_detection_result_t match;
        if (sound_controller_detect(SOUND_CONTROLLER_CHECK_DURATION_MS,
                                    &features, &match) == ESP_OK) {
            if (match.classifier_ready &&
                (!match.above_noise_gate || !match.is_water)) {
                if (s_session_quiet_checks <
                    s_active_session_timing.quiet_checks_to_end) {
                    s_session_quiet_checks++;
                }
            } else {
                s_session_quiet_checks = 0U;
            }
            ESP_LOGI(TAG,
                     "Session sound check: %s (water score %.3f), quiet=%u/%u",
                     !match.classifier_ready
                         ? "untrained"
                         : (!match.above_noise_gate
                                ? "quiet"
                                : (match.is_water ? "water" : "no water")),
                     match.score, s_session_quiet_checks,
                     s_active_session_timing.quiet_checks_to_end);
        } else {
            ESP_LOGW(TAG,
                     "Session sound capture failed; retaining active session");
            s_session_quiet_checks = 0U;
        }
    }

    const bool sound_quiet_timeout =
        s_session_quiet_checks >= s_active_session_timing.quiet_checks_to_end;
    /* Check idleness after sampling so a cached increase cannot end a session.
     * Detection may be delayed by up to one meter-check interval. */
    const bool meter_idle_timeout =
        due.meter_check &&
        (TickType_t)(now - s_session_last_meter_increase_at) >=
            pdMS_TO_TICKS(s_active_session_timing.meter_idle_timeout_seconds *
                          1000U);
    if (!app_menu_is_open() && (sound_quiet_timeout || meter_idle_timeout)) {
        ESP_LOGI(TAG, "Ending water session: sound quiet=%s, meter idle=%s",
                 sound_quiet_timeout ? "yes" : "no",
                 meter_idle_timeout ? "yes" : "no");
        finish_session_and_enter_standby(s_session_tracker.baseline_valid);
    } else if (due.meter_check || due.sound_check) {
        /* Elapsed time and exit indicators advance even if MQTT is silent
         * or repeats the same value. Coincident checks share one refresh. */
        update_dashboard_live();
    }
}

static void show_power_error(const char *title, const char *reason,
                             const char *action_first_line,
                             const char *action_second_line)
{
    const char *const lines[] = {
        reason,
        "",
        action_first_line,
        action_second_line,
    };
    s_power_error_open = true;
    if (!ui_display_show_info(title, lines, sizeof(lines) / sizeof(lines[0]),
                              "⏻ BACK  ⚙ SETTINGS")) {
        ESP_LOGW(TAG, "Could not display power error");
    }
}

static void show_standby_error(const char *reason,
                               const char *action_first_line,
                               const char *action_second_line)
{
    show_power_error("STANDBY BLOCKED", reason, action_first_line,
                     action_second_line);
}

static bool standby_requirements_ready(bool require_meter)
{
    light_sensor_config_t light_config = {0};
    const esp_err_t err = light_sensor_get_config(&light_config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Standby unavailable: could not read light settings: %s",
                 esp_err_to_name(err));
        show_standby_error("Light settings unavailable.",
                           "Restart the device and",
                           "check the light settings.");
        return false;
    }
    if (!light_config.configured) {
        ESP_LOGW(TAG, "Standby unavailable: configure light thresholds first");
        show_standby_error("Light thresholds are not set.",
                           "Open the web portal and",
                           "calibrate the light sensor.");
        return false;
    }
    const sound_controller_status_t sound_status =
        sound_controller_get_status();
    if (!sound_status.noise_valid || !sound_status.classifier_ready) {
        ESP_LOGW(TAG, "Standby unavailable: complete sound setup first");
        show_standby_error("Sound setup is incomplete.",
                           "Use Settings > Sound profiles",
                           "to record and train sounds.");
        return false;
    }
    if (require_meter) {
        water_meter_status_t meter_status;
        water_meter_get_status(&meter_status);
        if (!meter_status.configured) {
            ESP_LOGW(TAG,
                     "Standby unavailable: configure the MQTT meter first");
            show_standby_error("MQTT meter is not configured.",
                               "Open the web portal and",
                               "save the meter settings.");
            return false;
        }
    }
    return true;
}

static void enter_light_standby(void)
{
    if (!standby_requirements_ready(false)) {
        ESP_LOGW(
            TAG,
            "Could not re-arm ULP light monitor: configuration is incomplete");
        return;
    }

    light_sensor_config_t light_config = {0};
    light_sensor_reading_t light_reading;
    esp_err_t err = light_sensor_get_config(&light_config);
    if (err == ESP_OK) {
        err = light_sensor_read(&light_reading);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not read light sensor before standby: %s",
                 esp_err_to_name(err));
        show_standby_error("Light sensor read failed.",
                           "Use Settings > Testing >",
                           "Light sensor to check it.");
        return;
    }
    if (!refresh_dashboard(true)) {
        ESP_LOGW(TAG, "Could not refresh the dashboard before deep sleep");
    }
    err = low_power_start_light_monitor(light_config.light_off_threshold_raw,
                                        light_config.light_on_threshold_raw,
                                        light_reading.average_raw, false, false,
                                        light_config.wake_interval_seconds,
                                        light_config.hysteresis_percent);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not arm ULP light monitor: %s",
                 esp_err_to_name(err));
        show_standby_error("Standby monitor failed.", "Restart the device and",
                           "try entering standby again.");
        return;
    }

    ui_display_power_down();
    err = low_power_enter_light_standby();
    ESP_LOGE(TAG, "Deep sleep entry returned unexpectedly: %s",
             esp_err_to_name(err));
    low_power_stop_light_monitor();
    configure_buttons();
    show_standby_error("Could not enter standby.", "Restart the device and",
                       "try entering standby again.");
}

static esp_err_t
rearm_light_monitor_after_ulp_wake(const low_power_light_state_t *light_state)
{
    if (light_state == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Reclaim ADC1 to load the light configuration, then hand it back to ULP.
     */
    low_power_stop_light_monitor();

    esp_err_t err = light_sensor_init();
    light_sensor_config_t light_config = {0};
    if (err == ESP_OK) {
        err = light_sensor_get_config(&light_config);
    }
    if (err == ESP_OK && !light_config.configured) {
        err = ESP_ERR_INVALID_STATE;
    }
    if (err == ESP_OK) {
        err = low_power_start_light_monitor(
            light_config.light_off_threshold_raw,
            light_config.light_on_threshold_raw, light_state->last_raw, true,
            light_state->light_on, light_config.wake_interval_seconds,
            light_config.hysteresis_percent);
    }
    return err;
}

static void open_settings_menu(void)
{
    s_power_error_open = false;
    app_menu_open();
}

static void handle_boot_short_press(void)
{
    if (s_recovery_screen_open) {
        return;
    }
    if (s_power_error_open || !app_menu_is_open()) {
        open_settings_menu();
    } else {
        (void)app_menu_handle_button(APP_MENU_BUTTON_BOOT);
    }
}

static void handle_menu_request(app_menu_request_t request)
{
    if (request == APP_MENU_REQUEST_NONE) {
        return;
    }
    if (request == APP_MENU_REQUEST_EXIT) {
        app_menu_close();
        (void)refresh_dashboard(false);
        return;
    }

    /* Drain any portal writes before saving the session and switching off
     * or restarting. Keep the menu available if the server cannot stop. */
    const esp_err_t err = config_web_stop();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not stop configuration portal: %s",
                 esp_err_to_name(err));
        show_power_error("POWER BLOCKED", "Portal could not stop.",
                         "Finish any web updates", "and try again.");
        return;
    }
    complete_water_session(true);

    if (request == APP_MENU_REQUEST_RECOVERY) {
        ui_display_power_down();
        s_recovery_boot_request = RECOVERY_BOOT_MAGIC;
        esp_restart();
    }
    if (request == APP_MENU_REQUEST_REBOOT) {
        display_service_reboot();
    }
    if (request == APP_MENU_REQUEST_SHUTDOWN) {
        if (!ui_display_show_power_off()) {
            ESP_LOGW(TAG, "Could not refresh the power-off screen");
        }
        ui_display_power_down();
        /* A second press during refresh can keep battery power on and
         * immediately wake the board again on USB. */
        active_power_acquire();
        while (gpio_get_level(BOARD_BUTTON_POWER_GPIO) == 0) {
            vTaskDelay(pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS));
        }
        const esp_err_t shutdown_err = low_power_shutdown();
        active_power_release();
        ESP_LOGE(TAG, "Shutdown failed: %s; restarting",
                 esp_err_to_name(shutdown_err));
        esp_restart();
    }
}

static void handle_power_short_press(void)
{
    if (s_recovery_screen_open) {
        if (refresh_dashboard(false)) {
            ESP_LOGI(TAG, "Left recovery screen; active mode ready");
        } else {
            ESP_LOGW(TAG, "Could not display active mode dashboard");
        }
        return;
    }
    if (s_power_error_open) {
        if (app_menu_is_open()) {
            app_menu_show_current_page();
            s_power_error_open = false;
        } else if (refresh_dashboard(false)) {
            s_power_error_open = false;
        }
        return;
    }
    if (app_menu_is_open()) {
        handle_menu_request(app_menu_handle_button(APP_MENU_BUTTON_POWER));
        return;
    }
    if (s_session_active) {
        finish_session_and_enter_standby(true);
    } else if (standby_requirements_ready(true)) {
        enter_light_standby();
    }
}

static void consider_loop_deadline(TickType_t now, TickType_t deadline,
                                   TickType_t *wait_ticks)
{
    const TickType_t remaining = deadline - now;
    if ((int32_t)remaining <= 0) {
        *wait_ticks = 0;
    } else if (remaining < *wait_ticks) {
        *wait_ticks = remaining;
    }
}

static void run_application_loop(void)
{
    s_main_loop_task = xTaskGetCurrentTaskHandle();
    int stable_boot = gpio_get_level(BOARD_BUTTON_BOOT_GPIO);
    int stable_power = gpio_get_level(BOARD_BUTTON_POWER_GPIO);
    ESP_ERROR_CHECK(gpio_wakeup_enable(BOARD_BUTTON_BOOT_GPIO,
                                       stable_boot == 0 ? GPIO_INTR_HIGH_LEVEL
                                                        : GPIO_INTR_LOW_LEVEL));
    ESP_ERROR_CHECK(gpio_wakeup_enable(
        BOARD_BUTTON_POWER_GPIO,
        stable_power == 0 ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL));
    ESP_ERROR_CHECK(gpio_isr_handler_add(
        BOARD_BUTTON_BOOT_GPIO, notify_main_loop_from_button_isr,
        (void *)(intptr_t)BOARD_BUTTON_BOOT_GPIO));
    ESP_ERROR_CHECK(gpio_isr_handler_add(
        BOARD_BUTTON_POWER_GPIO, notify_main_loop_from_button_isr,
        (void *)(intptr_t)BOARD_BUTTON_POWER_GPIO));
    ESP_ERROR_CHECK(esp_sleep_enable_gpio_wakeup());

    int candidate_boot = stable_boot;
    int candidate_power = stable_power;
    TickType_t boot_candidate_since = xTaskGetTickCount();
    TickType_t power_candidate_since = boot_candidate_since;
    TickType_t boot_pressed_at = boot_candidate_since;
    TickType_t power_pressed_at = boot_candidate_since;
    /* Ignore BOOT presses begun in recovery, including a release after PWR
     * has switched to active mode. */
    bool boot_press_active = stable_boot == 0 && !s_recovery_screen_open;
    /* Consume a PWR press already used to wake the CPU or enter recovery.
     * Releasing it after startup must not trigger a second screen action. */
    const bool woke_from_power_button =
        (s_app_wakeup_causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) != 0U;
    bool power_press_active =
        stable_power == 0 && !woke_from_power_button && !s_recovery_screen_open;
    bool power_long_press_handled = false;
    wifi_setup_status_t initial_wifi_status;
    wifi_setup_get_status(&initial_wifi_status);
    if (!initial_wifi_status.setup_ap_active) {
        ESP_LOGI(TAG, "Press BOOT to open Settings");
    }
    water_meter_status_t initial_meter_status;
    water_meter_get_status(&initial_meter_status);
    if (!initial_wifi_status.setup_ap_active) {
        if (initial_meter_status.configured) {
            ESP_LOGI(TAG, "Station remains associated in modem power save "
                          "while awaiting meter updates");
        } else if (s_water_wake_detected) {
            ESP_LOGI(
                TAG,
                "ULP-woken session keeps Wi-Fi associated (meter unavailable)");
        } else {
            ESP_LOGI(
                TAG,
                "Wi-Fi remains associated in modem sleep (meter unavailable)");
        }
    }

    while (true) {
        const TickType_t now = xTaskGetTickCount();
        const int boot = gpio_get_level(BOARD_BUTTON_BOOT_GPIO);
        const int power = gpio_get_level(BOARD_BUTTON_POWER_GPIO);

        /* gpio_wakeup_enable() selects a level interrupt, not an independent
         * wake-only condition. The ISR masks each pin until the task samples
         * it, then safely rearms for the opposite level. */
        if (s_boot_button_irq_pending) {
            s_boot_button_irq_pending = false;
            ESP_ERROR_CHECK(gpio_wakeup_enable(
                BOARD_BUTTON_BOOT_GPIO,
                boot == 0 ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL));
            ESP_ERROR_CHECK(gpio_intr_enable(BOARD_BUTTON_BOOT_GPIO));
        }
        if (s_power_button_irq_pending) {
            s_power_button_irq_pending = false;
            ESP_ERROR_CHECK(gpio_wakeup_enable(
                BOARD_BUTTON_POWER_GPIO,
                power == 0 ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL));
            ESP_ERROR_CHECK(gpio_intr_enable(BOARD_BUTTON_POWER_GPIO));
        }

        if (boot != candidate_boot) {
            candidate_boot = boot;
            boot_candidate_since = now;
        }
        if (power != candidate_power) {
            candidate_power = power;
            power_candidate_since = now;
        }

        if (candidate_boot != stable_boot &&
            (TickType_t)(now - boot_candidate_since) >=
                pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS)) {
            stable_boot = candidate_boot;
            ESP_LOGI(TAG, "BOOT button %s",
                     stable_boot == 0 ? "pressed" : "released");
            if (stable_boot == 0) {
                boot_press_active = !s_recovery_screen_open;
                boot_pressed_at = now;
            } else if (boot_press_active &&
                       (TickType_t)(now - boot_pressed_at) >=
                           pdMS_TO_TICKS(50)) {
                boot_press_active = false;
                handle_boot_short_press();
            }
        }

        if (candidate_power != stable_power &&
            (TickType_t)(now - power_candidate_since) >=
                pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS)) {
            stable_power = candidate_power;
            ESP_LOGI(TAG, "PWR button %s",
                     stable_power == 0 ? "pressed" : "released");
            if (stable_power == 0) {
                power_press_active = true;
                power_long_press_handled = false;
                power_pressed_at = now;
            } else if (power_press_active) {
                const TickType_t held_time = now - power_pressed_at;
                power_press_active = false;
                if (!power_long_press_handled &&
                    held_time >= pdMS_TO_TICKS(50)) {
                    handle_power_short_press();
                }
            }
        }

        if (power_press_active && stable_power == 0 &&
            !power_long_press_handled &&
            (TickType_t)(now - power_pressed_at) >= pdMS_TO_TICKS(5000)) {
            power_long_press_handled = true;
            display_service_reboot();
        }
        clock_service_poll();
        if (!ui_display_apply_theme()) {
            ESP_LOGW(TAG, "Could not apply the saved UI theme");
        }
        app_menu_poll(now);
        if (s_session_active) {
            poll_water_session();
        }

        const TickType_t wait_started_at = xTaskGetTickCount();
        TickType_t wait_ticks = portMAX_DELAY;
        if (candidate_boot != stable_boot) {
            consider_loop_deadline(wait_started_at,
                                   boot_candidate_since +
                                       pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS),
                                   &wait_ticks);
        }
        if (candidate_power != stable_power) {
            consider_loop_deadline(wait_started_at,
                                   power_candidate_since +
                                       pdMS_TO_TICKS(BUTTON_DEBOUNCE_MS),
                                   &wait_ticks);
        }
        if (power_press_active && stable_power == 0 &&
            !power_long_press_handled) {
            consider_loop_deadline(wait_started_at,
                                   power_pressed_at + pdMS_TO_TICKS(5000),
                                   &wait_ticks);
        }
        TickType_t menu_deadline;
        if (app_menu_get_deadline(&menu_deadline)) {
            consider_loop_deadline(wait_started_at, menu_deadline, &wait_ticks);
        }
        if (s_session_active) {
            consider_loop_deadline(wait_started_at,
                                   s_session_schedule.next_meter_check_at,
                                   &wait_ticks);
            if (!app_menu_is_open()) {
                consider_loop_deadline(wait_started_at,
                                       s_session_schedule.next_sound_check_at,
                                       &wait_ticks);
            }
        }
        if (wait_ticks == 0) {
            continue;
        }

        (void)ulTaskNotifyTake(pdTRUE, wait_ticks);
    }
}

void app_main(void)
{
    /* On battery, PWR supplies power only until the latch takes over. */
    ESP_ERROR_CHECK(low_power_init_battery_latch());
    const bool recovery_requested =
        esp_reset_reason() == ESP_RST_SW &&
        s_recovery_boot_request == RECOVERY_BOOT_MAGIC;
    s_recovery_boot_request = 0;

    /* Keep the RTC and system clock in UTC. The configured timezone is only
     * used when formatting times for display. */
    setenv("TZ", "UTC0", 1);
    tzset();

    s_app_wakeup_causes = esp_sleep_get_wakeup_causes();

    gpio_deep_sleep_hold_dis();
    (void)gpio_hold_dis(BOARD_LIGHT_SENSOR_POWER_GPIO);
    (void)gpio_hold_dis(BOARD_DISPLAY_POWER_GPIO);
    (void)gpio_hold_dis(BOARD_AUDIO_POWER_GPIO);
    ESP_ERROR_CHECK(low_power_init_awake_indicator());
    active_power_init();
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    ESP_LOGI(TAG, "Board bring-up firmware started");
    ESP_LOGI(TAG, "ESP-IDF %s, target %s", esp_get_idf_version(),
             CONFIG_IDF_TARGET);
    ESP_LOGI(TAG, "ESP32-S3 cores: %d, silicon revision: %d", chip_info.cores,
             chip_info.revision);
    ESP_LOGI(TAG, "Reset reason: %d", esp_reset_reason());

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES ||
        nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);
    ESP_ERROR_CHECK(device_config_init());

    const esp_err_t theme_err = ui_theme_config_init();
    if (theme_err == ESP_OK) {
        ESP_ERROR_CHECK(
            ui_theme_config_set_change_callback(notify_main_loop, NULL));
    } else {
        ESP_LOGW(TAG, "UI theme initialization failed: %s; using light theme",
                 esp_err_to_name(theme_err));
    }

    const esp_err_t beep_config_err = beep_config_init();
    if (beep_config_err != ESP_OK) {
        ESP_LOGW(TAG, "Beep settings initialization failed: %s",
                 esp_err_to_name(beep_config_err));
    }

    const esp_err_t timezone_err = timezone_config_init();
    if (timezone_err != ESP_OK) {
        ESP_LOGW(TAG, "Time zone configuration failed: %s; using UTC",
                 esp_err_to_name(timezone_err));
    }

    const esp_err_t session_timing_err = session_timing_config_init();
    if (session_timing_err != ESP_OK) {
        ESP_LOGW(TAG, "Session timing configuration initialization failed: %s",
                 esp_err_to_name(session_timing_err));
    }
    const esp_err_t last_session_err = last_session_load(&s_last_session);
    if (last_session_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not load last session: %s",
                 esp_err_to_name(last_session_err));
    }

    (void)sound_controller_init();

    if ((s_app_wakeup_causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) != 0U) {
        low_power_stop_light_monitor();
        ESP_LOGI(TAG, "Button woke device from light standby");
    } else if ((s_app_wakeup_causes & BIT(ESP_SLEEP_WAKEUP_ULP)) != 0U) {
        low_power_light_state_t light_state;
        low_power_get_light_state(&light_state);

        ESP_ERROR_CHECK(audio_service_init_power());
        ESP_ERROR_CHECK(board_i2c_init());
        ESP_ERROR_CHECK(audio_service_init(board_i2c_get_bus()));
        sound_features_t features;
        bool water_detected = false;
        sound_detection_result_t match;
        if (sound_controller_detect(SOUND_CONTROLLER_CHECK_DURATION_MS,
                                    &features, &match) == ESP_OK) {
            water_detected = sound_controller_get_status().noise_valid &&
                             match.classifier_ready && match.above_noise_gate &&
                             match.is_water;
            ESP_LOGI(TAG,
                     "ULP sound check: rms=%.1f dBFS, gate=%s, model=%s, "
                     "water=%s, score=%.3f",
                     features.rms_dbfs,
                     match.above_noise_gate ? "pass" : "quiet",
                     match.classifier_ready ? "ready" : "not ready",
                     water_detected ? "yes" : "no", match.score);
        } else {
            ESP_LOGW(TAG, "ULP wake sound capture failed");
        }

        if (water_detected) {
            s_water_wake_detected = true;
            low_power_stop_light_monitor();
            initialize_water_session();
        } else {
            esp_err_t sleep_err =
                rearm_light_monitor_after_ulp_wake(&light_state);
            if (sleep_err == ESP_OK) {
                sleep_err = low_power_enter_light_standby();
            }
            if (sleep_err != ESP_OK) {
                ESP_LOGE(TAG, "Could not reset/re-arm ULP standby: %s",
                         esp_err_to_name(sleep_err));
                low_power_stop_light_monitor();
            }
        }
    }

    ESP_ERROR_CHECK(battery_monitor_init());
    const esp_err_t light_sensor_err = light_sensor_init();
    if (light_sensor_err != ESP_OK) {
        ESP_LOGW(TAG, "Light sensor initialization failed: %s",
                 esp_err_to_name(light_sensor_err));
    }
    configure_buttons();
    /* Holding the non-strapping PWR button during reset opens Wi-Fi recovery.
     */
    vTaskDelay(pdMS_TO_TICKS(50));
    const bool force_setup_ap =
        recovery_requested ||
        (gpio_get_level(BOARD_BUTTON_POWER_GPIO) == 0 &&
         (s_app_wakeup_causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) == 0U);
    if (force_setup_ap) {
        ESP_LOGI(TAG, "Opening Wi-Fi setup mode by %s",
                 recovery_requested ? "menu request" : "PWR button");
    }

    bool setup_mode = false;
    char setup_ssid[32];
    char setup_password[32];
    session_timing_config_t wifi_timing;
    ESP_ERROR_CHECK(session_timing_config_get(&wifi_timing));
    s_active_session_timing = wifi_timing;
    const wifi_setup_power_mode_t wifi_power_mode =
        (s_app_wakeup_causes & BIT(ESP_SLEEP_WAKEUP_ULP)) != 0U
            ? WIFI_SETUP_POWER_MODE_LOW_POWER
            : WIFI_SETUP_POWER_MODE_RESPONSIVE;
    ESP_ERROR_CHECK(water_meter_init());
    water_meter_config_t meter_config = {0};
    water_meter_get_config(&meter_config);
    char device_name[DEVICE_NAME_SIZE];
    ESP_ERROR_CHECK(device_config_get_name(meter_config.ha_device_name,
                                           device_name, sizeof(device_name)));
    ESP_ERROR_CHECK(wifi_setup_start(
        force_setup_ap, wifi_power_mode, device_name, &setup_mode, setup_ssid,
        sizeof(setup_ssid), setup_password, sizeof(setup_password)));
    if (setup_mode) {
        /* ESP32-S3 AP mode cannot use station modem-sleep coordination. Keep
         * the setup portal responsive instead of entering automatic sleep. */
        active_power_acquire();
        s_recovery_power_lock_held = true;
        ESP_LOGI(TAG, "Setup AP active; keeping CPU awake for portal access");
    }
    water_meter_status_t initial_meter_status;
    water_meter_get_status(&initial_meter_status);
    if (s_water_wake_detected && !initial_meter_status.configured) {
        ESP_LOGW(TAG, "Water sound detected but MQTT meter is not configured; "
                      "session tracking disabled");
        s_session_active = false;
    }
    if (s_session_active) {
        /* Wake promptly for the baseline, then use the meter-check deadline. */
        ESP_ERROR_CHECK(
            water_meter_set_reading_callback(notify_main_loop, NULL));
    }
    ESP_ERROR_CHECK(water_meter_start());
    ESP_ERROR_CHECK(config_web_start());
    if (setup_mode) {
        ESP_LOGI(TAG, "Configuration portal ready at %s",
                 WIFI_SETUP_PORTAL_URI);
    } else {
        ESP_LOGI(TAG, "Starting in active mode; configuration portal uses "
                      "the home Wi-Fi address");
    }

    ESP_ERROR_CHECK(audio_service_init_power());
    ESP_ERROR_CHECK(board_i2c_init());
    ESP_ERROR_CHECK(audio_service_init(board_i2c_get_bus()));
    if (clock_service_init(board_i2c_get_bus()) != ESP_OK) {
        ESP_LOGW(TAG, "RTC driver could not initialize");
    }
    const esp_err_t sensor_init_err = shtc3_sensor_init(board_i2c_get_bus());
    if (sensor_init_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not initialize SHTC3: %s",
                 esp_err_to_name(sensor_init_err));
    } else {
        ESP_LOGI(TAG, "SHTC3 driver ready at 0x%02x",
                 (unsigned int)BOARD_SHTC3_I2C_ADDRESS);
    }
    clock_service_seed_system_time();
    clock_service_start_sync(s_main_loop_task);
    ESP_ERROR_CHECK(audio_service_power_down());
    const ui_display_dashboard_t initial_dashboard = make_dashboard(false);
    s_recovery_screen_open = setup_mode;
    const bool ui_initialized = display_service_init(
        setup_mode, setup_ssid, setup_password, &initial_dashboard);
    if (!ui_initialized) {
        ESP_LOGW(
            TAG,
            "LVGL UI initialization failed; menu screens will be unavailable");
    }
    battery_monitor_log_diagnostics();
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    const esp_partition_t *running_partition = esp_ota_get_running_partition();
    esp_ota_img_states_t running_image_state;
    if (running_partition != NULL &&
        esp_ota_get_state_partition(running_partition, &running_image_state) ==
            ESP_OK &&
        running_image_state == ESP_OTA_IMG_PENDING_VERIFY) {
        const esp_err_t confirm_err = esp_ota_mark_app_valid_cancel_rollback();
        if (confirm_err == ESP_OK) {
            ESP_LOGI(TAG, "OTA image passed startup; rollback cancelled");
        } else {
            ESP_LOGE(TAG, "Could not confirm OTA image: %s",
                     esp_err_to_name(confirm_err));
        }
    }
#endif
    run_application_loop();
}
