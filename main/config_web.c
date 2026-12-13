#include "config_web.h"

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_identity.h"
#include "battery_monitor.h"
#include "beep_config.h"
#include "device_config.h"
#include "last_session.h"
#include "light_sensor.h"
#include "portal_frontend.h"
#include "session_timing_config.h"
#include "timezone_config.h"
#include "ui_theme_config.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "dns_server.h"
#include "wifi_setup.h"
#include "water_meter.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "config_web";
static httpd_handle_t s_server;
static bool s_captive_dns_started;

#define FIRMWARE_UPLOAD_CHUNK_SIZE 2048U

static esp_err_t receive_beep_config(httpd_req_t *request,
                                     beep_config_t *config);
static esp_err_t receive_session_timing_config(httpd_req_t *request,
                                               session_timing_config_t *config);
static esp_err_t parse_bounded_uint(const char *text, uint32_t maximum,
                                    uint32_t *value);
static esp_err_t save_location_handler(httpd_req_t *request);

static esp_err_t send_json_error(httpd_req_t *request, const char *message,
                                 const char *status)
{
    static const struct {
        const char *code;
        const char *description;
    } errors[] = {
        {"invalid_location",
         "Use a shorter location without control characters."},
        {"location_save_failed", "Could not save the location. Try again."},
        {"last_session_read_failed",
         "Could not load the last water session. Try again."},
        {"battery_read_failed",
         "Could not read the battery voltage. Try again."},
        {"invalid_meter_reading",
         "Enter the multimeter reading in mV, from 2500 to 5000."},
        {"reading_out_of_range",
         "The battery reading or correction is out of range. Check the "
         "multimeter reading and try again."},
        {"calibration_save_failed",
         "Could not save the battery correction. Try again."},
        {"light_read_failed", "Could not read the light sensor. Check its "
                              "connection and try again."},
        {"light_config_read_failed",
         "Could not load light settings. Reload the page."},
        {"invalid_light_settings",
         "Enter different light-off and light-on thresholds, hysteresis from 5 "
         "to 50%, and an interval from 10 to 3600 seconds."},
        {"light_config_save_failed",
         "Could not save light settings. Try again."},
        {"invalid_wifi_fields",
         "Check Network name and Wi-Fi password. A new password must contain "
         "8 to 63 bytes. Use Clear saved password for an open network."},
        {"invalid_wifi_credentials",
         "Enter a Network name of up to 32 bytes and a Wi-Fi password of 8 to "
         "63 bytes, or select an open network."},
        {"wifi_save_failed", "Could not save or connect to Home Wi-Fi. Check "
                             "the network settings and try again."},
        {"invalid_meter_fields",
         "Check the Home Assistant fields. Port must be a whole number from 1 "
         "to 65535, or blank for 1883."},
        {"invalid_meter_settings",
         "Check MQTT broker host and topic fields. Use a hostname or IP "
         "without a URL scheme; topics cannot contain spaces."},
        {"meter_save_failed",
         "Could not save Home Assistant settings. Try again."},
        {"beep_config_read_failed",
         "Could not load beep settings. Reload the page."},
        {"invalid_beep_settings",
         "Check the litres threshold, number of beeps, and volume against "
         "their displayed ranges."},
        {"beep_save_failed", "Could not save beep settings. Try again."},
        {"session_timing_read_failed",
         "Could not load session timing. Reload the page."},
        {"invalid_session_timing",
         "Check each session timing value against its displayed range."},
        {"session_timing_save_failed",
         "Could not save session timing. Try again."},
        {"timezone_read_failed",
         "Could not load the time zone. Reload the page."},
        {"invalid_timezone", "Select a time zone from the list."},
        {"timezone_save_failed", "Could not save the time zone. Try again."},
        {"ui_theme_read_failed",
         "Could not load the UI theme. Reload the page."},
        {"ui_theme_response_failed",
         "Could not load the UI theme. Reload the page."},
        {"invalid_ui_theme", "Select Light or Dark for the UI theme."},
        {"ui_theme_save_failed", "Could not save the UI theme. Try again."},
        {"ota_partition_unavailable",
         "No firmware update slot is available. Use the initial USB "
         "installation procedure."},
        {"empty_firmware_file", "Choose a firmware.bin file to install."},
        {"firmware_too_large",
         "The firmware image is too large. Choose firmware.bin rather than "
         "firmware-initial.bin."},
        {"could_not_start_update",
         "Could not start the firmware update. Try again."},
        {"firmware_upload_interrupted",
         "The upload was interrupted. Keep the device powered and retry."},
        {"firmware_write_failed",
         "Could not write the firmware. Try the upload again."},
        {"invalid_firmware_image",
         "The file is not a valid firmware image. Choose firmware.bin from "
         "a " APP_DISPLAY_NAME " release."},
        {"wrong_firmware_project",
         "Choose firmware.bin from a " APP_DISPLAY_NAME " release."},
        {"could_not_select_firmware",
         "Could not activate the new firmware. Try again."},
    };
    const char *description =
        "The request failed. Check the settings and try again.";
    for (size_t index = 0; index < sizeof(errors) / sizeof(errors[0]);
         ++index) {
        if (strcmp(message, errors[index].code) == 0) {
            description = errors[index].description;
            break;
        }
    }
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, "application/json");
    char response[256];
    int length =
        snprintf(response, sizeof(response),
                 "{\"error\":\"%s\",\"message\":\"%s\"}", message, description);
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "response formatting failed");
    }
    return httpd_resp_send(request, response, length);
}

static bool json_escape_value(const char *source, char *destination,
                              size_t destination_size)
{
    size_t written = 0;
    for (const unsigned char *cursor = (const unsigned char *)source;
         *cursor != '\0'; ++cursor) {
        if (*cursor == '"' || *cursor == '\\') {
            if (written + 2 >= destination_size)
                return false;
            destination[written++] = '\\';
            destination[written++] = (char)*cursor;
        } else if (*cursor < 0x20) {
            if (written + 6 >= destination_size)
                return false;
            int count =
                snprintf(destination + written, destination_size - written,
                         "\\u%04x", *cursor);
            if (count != 6)
                return false;
            written += 6;
        } else {
            if (written + 1 >= destination_size)
                return false;
            destination[written++] = (char)*cursor;
        }
    }
    destination[written] = '\0';
    return true;
}

static esp_err_t captive_not_found_handler(httpd_req_t *request,
                                           httpd_err_code_t error)
{
    (void)error;
    wifi_setup_status_t wifi_status;
    wifi_setup_get_status(&wifi_status);
    if (!wifi_status.setup_ap_active) {
        return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "Not found");
    }
    httpd_resp_set_status(request, "303 See Other");
    httpd_resp_set_hdr(request, "Location", WIFI_SETUP_PORTAL_URI);
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    /* The body helps some OS captive-network checks detect the portal. */
    return httpd_resp_send(request, "Redirecting to setup",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t battery_handler(httpd_req_t *request)
{
    uint32_t uncorrected_mv = 0;
    esp_err_t err = battery_monitor_read_voltage_mv(false, &uncorrected_mv);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Battery status read failed: %s", esp_err_to_name(err));
        return send_json_error(request, "battery_read_failed",
                               "500 Internal Server Error");
    }

    const uint32_t gain_ppm = battery_monitor_get_gain_ppm();
    const uint32_t corrected_mv =
        (uint32_t)(((uint64_t)uncorrected_mv * gain_ppm + 500000U) / 1000000U);
    const uint8_t percent = battery_monitor_estimate_percent(corrected_mv);
    char response[128];
    int length =
        snprintf(response, sizeof(response),
                 "{\"uncorrected_mv\":%" PRIu32 ",\"corrected_mv\":%" PRIu32
                 ",\"gain_ppm\":%" PRIu32 ",\"percent\":%u}",
                 uncorrected_mv, corrected_mv, gain_ppm, (unsigned)percent);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t light_reading_handler(httpd_req_t *request)
{
    light_sensor_reading_t reading;
    esp_err_t err = light_sensor_read(&reading);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Light sensor status read failed: %s",
                 esp_err_to_name(err));
        return send_json_error(request, "light_read_failed",
                               "500 Internal Server Error");
    }

    char response[128];
    int length = snprintf(
        response, sizeof(response),
        "{\"average_raw\":%u,\"minimum_raw\":%u,\"maximum_raw\":%u,"
        "\"light_on\":%s}",
        (unsigned)reading.average_raw, (unsigned)reading.minimum_raw,
        (unsigned)reading.maximum_raw,
        reading.light_state_valid ? (reading.light_on ? "true" : "false")
                                  : "null");
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "light reading response formatting failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t light_config_handler(httpd_req_t *request)
{
    light_sensor_config_t config;
    esp_err_t err = light_sensor_get_config(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Light sensor configuration read failed: %s",
                 esp_err_to_name(err));
        return send_json_error(request, "light_config_read_failed",
                               "500 Internal Server Error");
    }

    char response[192];
    int length = snprintf(
        response, sizeof(response),
        "{\"configured\":%s,\"light_off_threshold_raw\":%u,"
        "\"light_on_threshold_raw\":%u,\"wake_interval_seconds\":%" PRIu32 ","
        "\"hysteresis_percent\":%u}",
        config.configured ? "true" : "false",
        (unsigned)config.light_off_threshold_raw,
        (unsigned)config.light_on_threshold_raw, config.wake_interval_seconds,
        (unsigned)config.hysteresis_percent);
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(
            request, HTTPD_500_INTERNAL_SERVER_ERROR,
            "light configuration response formatting failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t network_handler(httpd_req_t *request)
{
    wifi_setup_status_t status;
    wifi_setup_get_status(&status);
    char response[192];
    int length =
        snprintf(response, sizeof(response),
                 "{\"setup_ap_active\":%s,\"station_connected\":%s,"
                 "\"ssid_set\":%s,\"password_set\":%s,"
                 "\"station_ip\":\"%s\"}",
                 status.setup_ap_active ? "true" : "false",
                 status.station_connected ? "true" : "false",
                 status.ssid_set ? "true" : "false",
                 status.password_set ? "true" : "false", status.station_ip);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t beep_config_handler(httpd_req_t *request)
{
    beep_config_t config;
    esp_err_t err = beep_config_get(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Beep settings read failed: %s", esp_err_to_name(err));
        return send_json_error(request, "beep_config_read_failed",
                               "500 Internal Server Error");
    }

    char response[256];
    int length = snprintf(
        response, sizeof(response),
        "{\"after_litres\":%" PRIu32 ",\"count\":%u,\"volume\":%u,"
        "\"session_start_chime\":%s,\"session_end_chime\":%s}",
        config.after_litres, (unsigned)config.count, (unsigned)config.volume,
        config.session_start_chime_enabled ? "true" : "false",
        config.session_end_chime_enabled ? "true" : "false");
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "beep settings response formatting failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t session_timing_config_handler(httpd_req_t *request)
{
    session_timing_config_t config;
    session_timing_config_t defaults;
    esp_err_t err = session_timing_config_get(&config);
    if (err == ESP_OK) {
        err = session_timing_config_get_defaults(&defaults);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Session timing read failed: %s", esp_err_to_name(err));
        return send_json_error(request, "session_timing_read_failed",
                               "500 Internal Server Error");
    }

    char response[384];
    int length = snprintf(
        response, sizeof(response),
        "{\"meter_check_interval_seconds\":%" PRIu32 ","
        "\"sound_check_interval_seconds\":%" PRIu32 ","
        "\"quiet_checks_to_end\":%" PRIu32 ","
        "\"meter_idle_timeout_seconds\":%" PRIu32 ","
        "\"defaults\":{\"meter_check_interval_seconds\":%" PRIu32 ","
        "\"sound_check_interval_seconds\":%" PRIu32 ","
        "\"quiet_checks_to_end\":%" PRIu32 ","
        "\"meter_idle_timeout_seconds\":%" PRIu32 "}}",
        config.meter_check_interval_seconds,
        config.sound_check_interval_seconds, config.quiet_checks_to_end,
        config.meter_idle_timeout_seconds,
        defaults.meter_check_interval_seconds,
        defaults.sound_check_interval_seconds, defaults.quiet_checks_to_end,
        defaults.meter_idle_timeout_seconds);
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "session timing response formatting failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t timezone_config_handler(httpd_req_t *request)
{
    timezone_config_zone_t zone;
    const esp_err_t err = timezone_config_get(&zone);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Time zone read failed: %s", esp_err_to_name(err));
        return send_json_error(request, "timezone_read_failed",
                               "500 Internal Server Error");
    }
    char response[256];
    int length = snprintf(response, sizeof(response),
                          "{\"zone\":%u,\"zones\":[", (unsigned int)zone);
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return send_json_error(request, "timezone_read_failed",
                               "500 Internal Server Error");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    esp_err_t send_err = httpd_resp_send_chunk(request, response, length);
    for (unsigned int index = 0U;
         send_err == ESP_OK && index < TIMEZONE_CONFIG_ZONE_COUNT; ++index) {
        char name[128];
        if (!json_escape_value(
                timezone_config_zone_name((timezone_config_zone_t)index), name,
                sizeof(name))) {
            return ESP_FAIL;
        }
        length = snprintf(response, sizeof(response),
                          "%s{\"id\":%u,\"name\":\"%s\"}",
                          index == 0U ? "" : ",", index, name);
        if (length < 0 || (size_t)length >= sizeof(response)) {
            return ESP_FAIL;
        }
        send_err = httpd_resp_send_chunk(request, response, length);
    }
    if (send_err == ESP_OK) {
        send_err = httpd_resp_send_chunk(request, "]}", 2);
    }
    if (send_err == ESP_OK) {
        send_err = httpd_resp_send_chunk(request, NULL, 0);
    }
    return send_err;
}

static esp_err_t ui_theme_handler(httpd_req_t *request)
{
    ui_theme_t theme;
    const esp_err_t err = ui_theme_config_get(&theme);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UI theme read failed: %s", esp_err_to_name(err));
        return send_json_error(request, "ui_theme_read_failed",
                               "500 Internal Server Error");
    }
    char response[32];
    const int length =
        snprintf(response, sizeof(response), "{\"theme\":\"%s\"}",
                 ui_theme_config_name(theme));
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return send_json_error(request, "ui_theme_response_failed",
                               "500 Internal Server Error");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t save_ui_theme_handler(httpd_req_t *request)
{
    char body[sizeof("theme=light")];
    if (request->content_len < sizeof("theme=dark") - 1U ||
        request->content_len >= sizeof(body)) {
        return send_json_error(request, "invalid_ui_theme", "400 Bad Request");
    }
    size_t received = 0U;
    while (received < request->content_len) {
        const int chunk = httpd_req_recv(request, body + received,
                                         request->content_len - received);
        if (chunk <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    if (memchr(body, '\0', received) != NULL) {
        return send_json_error(request, "invalid_ui_theme", "400 Bad Request");
    }
    body[received] = '\0';
    ui_theme_t theme;
    if (strcmp(body, "theme=light") == 0) {
        theme = UI_THEME_LIGHT;
    } else if (strcmp(body, "theme=dark") == 0) {
        theme = UI_THEME_DARK;
    } else {
        return send_json_error(request, "invalid_ui_theme", "400 Bad Request");
    }
    const esp_err_t err = ui_theme_config_save(theme);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "UI theme save failed: %s", esp_err_to_name(err));
        return send_json_error(request, "ui_theme_save_failed",
                               "500 Internal Server Error");
    }
    return ui_theme_handler(request);
}

static esp_err_t save_timezone_config_handler(httpd_req_t *request)
{
    if (request->content_len < 6U || request->content_len > 16U) {
        return send_json_error(request, "invalid_timezone", "400 Bad Request");
    }
    char body[17];
    size_t received = 0U;
    while (received < request->content_len) {
        const int chunk = httpd_req_recv(request, body + received,
                                         request->content_len - received);
        if (chunk <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    body[received] = '\0';
    if (strncmp(body, "zone=", 5U) != 0 || strchr(body, '&') != NULL) {
        return send_json_error(request, "invalid_timezone", "400 Bad Request");
    }
    uint32_t parsed_zone = 0U;
    const esp_err_t parse_err = parse_bounded_uint(
        body + 5U, TIMEZONE_CONFIG_ZONE_COUNT - 1U, &parsed_zone);
    if (parse_err != ESP_OK) {
        return send_json_error(request, "invalid_timezone", "400 Bad Request");
    }
    const esp_err_t err =
        timezone_config_save((timezone_config_zone_t)parsed_zone);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Time zone save failed: %s", esp_err_to_name(err));
        return send_json_error(request, "timezone_save_failed",
                               "500 Internal Server Error");
    }
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request,
                           "{\"message\":\"Time zone saved; local time and "
                           "daylight saving rules are active.\"}",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t save_beep_config_handler(httpd_req_t *request)
{
    beep_config_t config;
    esp_err_t err = receive_beep_config(request, &config);
    if (err != ESP_OK) {
        return send_json_error(request, "invalid_beep_settings",
                               "400 Bad Request");
    }
    err = beep_config_save(&config);
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        ESP_LOGW(TAG, "Beep settings rejected: %s", esp_err_to_name(err));
        return send_json_error(
            request, invalid ? "invalid_beep_settings" : "beep_save_failed",
            invalid ? "400 Bad Request" : "500 Internal Server Error");
    }

    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request,
                           "{\"message\":\"Beep settings saved in NVS.\"}",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t save_session_timing_config_handler(httpd_req_t *request)
{
    session_timing_config_t config;
    esp_err_t err = receive_session_timing_config(request, &config);
    if (err != ESP_OK) {
        return send_json_error(request, "invalid_session_timing",
                               "400 Bad Request");
    }
    err = session_timing_config_save(&config);
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        ESP_LOGW(TAG, "Session timing settings rejected: %s",
                 esp_err_to_name(err));
        return send_json_error(
            request,
            invalid ? "invalid_session_timing" : "session_timing_save_failed",
            invalid ? "400 Bad Request" : "500 Internal Server Error");
    }

    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request,
                           "{\"message\":\"Session timings saved in NVS; they "
                           "apply to the next water session.\"}",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t last_session_handler(httpd_req_t *request)
{
    last_session_t session;
    const esp_err_t err = last_session_load(&session);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Last session read failed: %s", esp_err_to_name(err));
        return send_json_error(request, "last_session_read_failed",
                               "500 Internal Server Error");
    }

    char completed_at[40];
    char date_json[48] = "null";
    if (session.valid && session.time_valid &&
        timezone_config_format_datetime((time_t)session.epoch_seconds,
                                        completed_at, sizeof(completed_at))) {
        /* The fixed date format contains only date/time characters. */
        snprintf(date_json, sizeof(date_json), "\"%s\"", completed_at);
    }
    char duration_json[16] = "null";
    if (session.valid && session.duration_valid) {
        snprintf(duration_json, sizeof(duration_json), "%" PRIu32,
                 session.duration_seconds);
    }
    char litres_json[16] = "null";
    if (session.valid) {
        snprintf(litres_json, sizeof(litres_json), "%" PRIu32, session.litres);
    }

    char response[192];
    const int length = snprintf(response, sizeof(response),
                                "{\"have_session\":%s,\"completed_at\":%s,"
                                "\"duration_seconds\":%s,\"litres\":%s}",
                                session.valid ? "true" : "false", date_json,
                                duration_json, litres_json);
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "last session response formatting failed");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t meter_status_handler(httpd_req_t *request)
{
    water_meter_status_t status;
    water_meter_get_status(&status);
    char response[256];
    int length;
    if (status.have_reading) {
        length = snprintf(
            response, sizeof(response),
            "{\"configured\":%s,\"connected\":%s,\"subscribed\":%s,"
            "\"have_reading\":true,\"total_litres\":%.3f,"
            "\"reading_age_seconds\":%" PRIu32 ",\"last_error\":\"%s\"}",
            status.configured ? "true" : "false",
            status.connected ? "true" : "false",
            status.subscribed ? "true" : "false", status.total_litres,
            status.reading_age_seconds, status.last_error);
    } else {
        length =
            snprintf(response, sizeof(response),
                     "{\"configured\":%s,\"connected\":%s,\"subscribed\":%s,"
                     "\"have_reading\":false,\"total_litres\":null,"
                     "\"reading_age_seconds\":null,\"last_error\":\"%s\"}",
                     status.configured ? "true" : "false",
                     status.connected ? "true" : "false",
                     status.subscribed ? "true" : "false", status.last_error);
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t meter_config_handler(httpd_req_t *request)
{
    water_meter_config_t config;
    water_meter_get_config(&config);
    char host[WATER_METER_HOST_SIZE * 2];
    char topic[WATER_METER_TOPIC_SIZE * 2];
    char session_topic[WATER_METER_SESSION_TOPIC_SIZE * 2];
    char ha_device_name[WATER_METER_HA_DEVICE_NAME_SIZE * 2];
    char username[WATER_METER_USERNAME_SIZE * 2];
    char value_key[WATER_METER_VALUE_KEY_SIZE * 2];
    if (!json_escape_value(config.host, host, sizeof(host)) ||
        !json_escape_value(config.topic, topic, sizeof(topic)) ||
        !json_escape_value(config.session_topic, session_topic,
                           sizeof(session_topic)) ||
        !json_escape_value(config.ha_device_name, ha_device_name,
                           sizeof(ha_device_name)) ||
        !json_escape_value(config.username, username, sizeof(username)) ||
        !json_escape_value(config.value_key, value_key, sizeof(value_key))) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "could not encode Home Assistant settings");
    }
    char response[1600];
    int length = snprintf(
        response, sizeof(response),
        "{\"host\":\"%s\",\"port\":%u,\"topic\":\"%s\","
        "\"session_topic\":\"%s\",\"ha_device_name\":\"%s\","
        "\"value_key\":\"%s\","
        "\"username\":\"%s\","
        "\"password_set\":%s,\"unit\":\"%s\"}",
        host, (unsigned)config.port, topic, session_topic, ha_device_name,
        value_key, username, config.password[0] != '\0' ? "true" : "false",
        config.configured_unit == WATER_METER_UNIT_CUBIC_METRES ? "m3" : "L");
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(
            request, HTTPD_500_INTERNAL_SERVER_ERROR,
            "Home Assistant settings response too large");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t receive_meter_voltage(httpd_req_t *request,
                                       uint32_t *meter_voltage_mv)
{
    if (request->content_len == 0 || request->content_len > 64) {
        return ESP_ERR_INVALID_SIZE;
    }

    char body[65];
    size_t received = 0;
    while (received < request->content_len) {
        int chunk = httpd_req_recv(request, body + received,
                                   request->content_len - received);
        if (chunk <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    body[received] = '\0';

    static const char key[] = "meter_mv=";
    if (strncmp(body, key, sizeof(key) - 1U) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    char *value = body + sizeof(key) - 1U;
    if (*value == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    for (const char *digit = value; *digit != '\0'; ++digit) {
        if (*digit < '0' || *digit > '9') {
            return ESP_ERR_INVALID_ARG;
        }
    }
    errno = 0;
    char *end = NULL;
    unsigned long parsed = strtoul(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed > UINT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    *meter_voltage_mv = (uint32_t)parsed;
    return ESP_OK;
}

static int hex_digit_value(char digit)
{
    if (digit >= '0' && digit <= '9') {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f') {
        return digit - 'a' + 10;
    }
    if (digit >= 'A' && digit <= 'F') {
        return digit - 'A' + 10;
    }
    return -1;
}

static esp_err_t decode_form_component(const char *source, size_t source_length,
                                       char *destination,
                                       size_t destination_size)
{
    size_t written = 0;
    for (size_t index = 0; index < source_length; ++index) {
        char value = source[index];
        if (value == '+') {
            value = ' ';
        } else if (value == '%') {
            if (index + 2 >= source_length) {
                return ESP_ERR_INVALID_ARG;
            }
            const int high = hex_digit_value(source[index + 1]);
            const int low = hex_digit_value(source[index + 2]);
            if (high < 0 || low < 0) {
                return ESP_ERR_INVALID_ARG;
            }
            value = (char)((high << 4) | low);
            index += 2;
        }
        if (value == '\0' || written + 1 >= destination_size) {
            return ESP_ERR_INVALID_SIZE;
        }
        destination[written++] = value;
    }
    destination[written] = '\0';
    return ESP_OK;
}

static void update_station_device_name(void)
{
    water_meter_config_t meter_config = {0};
    water_meter_get_config(&meter_config);
    char name[DEVICE_NAME_SIZE];
    esp_err_t err =
        device_config_get_name(meter_config.ha_device_name, name, sizeof(name));
    if (err == ESP_OK)
        err = wifi_setup_set_device_name(name);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Network name update failed; restart to apply: %s",
                 esp_err_to_name(err));
    }
}

static esp_err_t save_location_handler(httpd_req_t *request)
{
    static const char prefix[] = "location=";
    char body[sizeof(prefix) + (DEVICE_LOCATION_SIZE - 1U) * 3U];
    if (request->content_len < sizeof(prefix) - 1U ||
        request->content_len >= sizeof(body)) {
        return send_json_error(request, "invalid_location", "400 Bad Request");
    }
    size_t received = 0U;
    while (received < request->content_len) {
        const int chunk = httpd_req_recv(request, body + received,
                                         request->content_len - received);
        if (chunk <= 0)
            return ESP_FAIL;
        received += (size_t)chunk;
    }
    if (memcmp(body, prefix, sizeof(prefix) - 1U) != 0 ||
        memchr(body, '&', received) != NULL ||
        memchr(body, '\0', received) != NULL) {
        return send_json_error(request, "invalid_location", "400 Bad Request");
    }
    device_config_t config = {0};
    esp_err_t err = decode_form_component(
        body + sizeof(prefix) - 1U, received - (sizeof(prefix) - 1U),
        config.location, sizeof(config.location));
    if (err != ESP_OK) {
        return send_json_error(request, "invalid_location", "400 Bad Request");
    }
    err = device_config_save(&config);
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        return send_json_error(
            request, invalid ? "invalid_location" : "location_save_failed",
            invalid ? "400 Bad Request" : "500 Internal Server Error");
    }
    update_station_device_name();
    water_meter_refresh_discovery();
    return portal_frontend_send_metadata(request);
}

static esp_err_t receive_home_wifi_credentials(httpd_req_t *request, char *ssid,
                                               size_t ssid_size, char *password,
                                               size_t password_size,
                                               bool *clear_password)
{
    if (request->content_len == 0 || request->content_len > 320) {
        return ESP_ERR_INVALID_SIZE;
    }
    char body[321];
    size_t received = 0;
    while (received < request->content_len) {
        int chunk = httpd_req_recv(request, body + received,
                                   request->content_len - received);
        if (chunk <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    body[received] = '\0';

    bool ssid_seen = false;
    bool password_seen = false;
    bool clear_seen = false;
    char clear_text[2] = "0";
    char *pair = body;
    char *body_end = body + received;
    while (pair < body_end) {
        char *pair_end = memchr(pair, '&', body_end - pair);
        if (pair_end == NULL) {
            pair_end = body_end;
        }
        char *equals = memchr(pair, '=', pair_end - pair);
        if (equals == NULL) {
            return ESP_ERR_INVALID_ARG;
        }
        const size_t key_length = (size_t)(equals - pair);
        const char *value = equals + 1;
        const size_t value_length = (size_t)(pair_end - value);
        esp_err_t err = ESP_OK;
        if (key_length == 4 && memcmp(pair, "ssid", 4) == 0) {
            if (ssid_seen) {
                return ESP_ERR_INVALID_ARG;
            }
            ssid_seen = true;
            err = decode_form_component(value, value_length, ssid, ssid_size);
        } else if (key_length == 8 && memcmp(pair, "password", 8) == 0) {
            if (password_seen) {
                return ESP_ERR_INVALID_ARG;
            }
            password_seen = true;
            err = decode_form_component(value, value_length, password,
                                        password_size);
        } else if (key_length == 14 &&
                   memcmp(pair, "clear_password", 14) == 0) {
            if (clear_seen) {
                return ESP_ERR_INVALID_ARG;
            }
            clear_seen = true;
            err = decode_form_component(value, value_length, clear_text,
                                        sizeof(clear_text));
        } else {
            return ESP_ERR_INVALID_ARG;
        }
        if (err != ESP_OK) {
            return err;
        }
        pair = pair_end + 1;
    }
    if (!ssid_seen || !password_seen ||
        (strcmp(clear_text, "0") != 0 && strcmp(clear_text, "1") != 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    *clear_password = strcmp(clear_text, "1") == 0;
    return ESP_OK;
}

static esp_err_t parse_meter_config_body(char *body, size_t received,
                                         water_meter_config_t *config,
                                         bool *clear_password)
{
    char saved_password[WATER_METER_PASSWORD_SIZE];
    water_meter_get_config(config);
    strlcpy(saved_password, config->password, sizeof(saved_password));
    config->host[0] = '\0';
    config->topic[0] = '\0';
    config->username[0] = '\0';
    config->password[0] = '\0';
    config->value_key[0] = '\0';
    char port_text[6] = {0};
    char unit_text[8] = {0};
    char clear_text[2] = {0};
    bool value_key_seen = false;
    bool host_seen = false, port_seen = false, topic_seen = false;
    bool session_topic_seen = false;
    bool ha_device_name_seen = false;
    bool username_seen = false, password_seen = false, unit_seen = false;
    bool clear_seen = false;

    char *pair = body;
    char *body_end = body + received;
    while (pair < body_end) {
        char *pair_end = memchr(pair, '&', body_end - pair);
        if (pair_end == NULL)
            pair_end = body_end;
        char *equals = memchr(pair, '=', pair_end - pair);
        if (equals == NULL)
            return ESP_ERR_INVALID_ARG;
        size_t key_length = (size_t)(equals - pair);
        const char *value = equals + 1;
        size_t value_length = (size_t)(pair_end - value);
        char *destination = NULL;
        size_t destination_size = 0;
        bool *seen = NULL;
        if (key_length == 4 && memcmp(pair, "host", 4) == 0) {
            destination = config->host;
            destination_size = sizeof(config->host);
            seen = &host_seen;
        } else if (key_length == 4 && memcmp(pair, "port", 4) == 0) {
            destination = port_text;
            destination_size = sizeof(port_text);
            seen = &port_seen;
        } else if (key_length == 5 && memcmp(pair, "topic", 5) == 0) {
            destination = config->topic;
            destination_size = sizeof(config->topic);
            seen = &topic_seen;
        } else if (key_length == 13 && memcmp(pair, "session_topic", 13) == 0) {
            destination = config->session_topic;
            destination_size = sizeof(config->session_topic);
            seen = &session_topic_seen;
        } else if (key_length == 14 &&
                   memcmp(pair, "ha_device_name", 14) == 0) {
            destination = config->ha_device_name;
            destination_size = sizeof(config->ha_device_name);
            seen = &ha_device_name_seen;
        } else if (key_length == 9 && memcmp(pair, "value_key", 9) == 0) {
            destination = config->value_key;
            destination_size = sizeof(config->value_key);
            seen = &value_key_seen;
        } else if (key_length == 8 && memcmp(pair, "username", 8) == 0) {
            destination = config->username;
            destination_size = sizeof(config->username);
            seen = &username_seen;
        } else if (key_length == 8 && memcmp(pair, "password", 8) == 0) {
            destination = config->password;
            destination_size = sizeof(config->password);
            seen = &password_seen;
        } else if (key_length == 4 && memcmp(pair, "unit", 4) == 0) {
            destination = unit_text;
            destination_size = sizeof(unit_text);
            seen = &unit_seen;
        } else if (key_length == 14 &&
                   memcmp(pair, "clear_password", 14) == 0) {
            destination = clear_text;
            destination_size = sizeof(clear_text);
            seen = &clear_seen;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
        if (*seen)
            return ESP_ERR_INVALID_ARG;
        *seen = true;
        esp_err_t err = decode_form_component(value, value_length, destination,
                                              destination_size);
        if (err != ESP_OK)
            return err;
        pair = pair_end + 1;
    }

    if (!host_seen || !port_seen || !topic_seen || !username_seen ||
        !password_seen || !clear_seen) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->host[0] == '\0') {
        strlcpy(config->host, WATER_METER_DEFAULT_HOST, sizeof(config->host));
    }
    if (port_text[0] == '\0') {
        config->port = WATER_METER_DEFAULT_PORT;
    } else {
        for (const char *digit = port_text; *digit != '\0'; ++digit) {
            if (*digit < '0' || *digit > '9')
                return ESP_ERR_INVALID_ARG;
        }
        errno = 0;
        char *end = NULL;
        unsigned long port = strtoul(port_text, &end, 10);
        if (errno != 0 || end == port_text || *end != '\0' || port == 0 ||
            port > UINT16_MAX) {
            return ESP_ERR_INVALID_ARG;
        }
        config->port = (uint16_t)port;
    }
    if (unit_seen) {
        if (strcmp(unit_text, "L") == 0) {
            config->configured_unit = WATER_METER_UNIT_LITRES;
        } else if (strcmp(unit_text, "m3") == 0) {
            config->configured_unit = WATER_METER_UNIT_CUBIC_METRES;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if ((strcmp(clear_text, "0") != 0) && (strcmp(clear_text, "1") != 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    *clear_password = strcmp(clear_text, "1") == 0;
    if (*clear_password) {
        config->password[0] = '\0';
    } else if (config->password[0] == '\0') {
        strlcpy(config->password, saved_password, sizeof(config->password));
    }
    return ESP_OK;
}

static esp_err_t receive_meter_config(httpd_req_t *request,
                                      water_meter_config_t *config,
                                      bool *clear_password)
{
    if (request->content_len == 0 || request->content_len > 2048) {
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t body_size = request->content_len + 1U;
    char *body = malloc(body_size);
    if (body == NULL) {
        return ESP_ERR_NO_MEM;
    }

    size_t received = 0;
    while (received < request->content_len) {
        int chunk = httpd_req_recv(request, body + received,
                                   request->content_len - received);
        if (chunk <= 0) {
            free(body);
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    body[received] = '\0';
    const esp_err_t err =
        parse_meter_config_body(body, received, config, clear_password);
    free(body);
    return err;
}

static esp_err_t parse_light_threshold(const char *text, uint16_t *threshold)
{
    if (text[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    for (const char *digit = text; *digit != '\0'; ++digit) {
        if (*digit < '0' || *digit > '9') {
            return ESP_ERR_INVALID_ARG;
        }
    }
    errno = 0;
    char *end = NULL;
    unsigned long value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value > 4095UL) {
        return ESP_ERR_INVALID_ARG;
    }
    *threshold = (uint16_t)value;
    return ESP_OK;
}

static esp_err_t parse_bounded_uint(const char *text, uint32_t maximum,
                                    uint32_t *value)
{
    if (text == NULL || text[0] == '\0' || value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    for (const char *digit = text; *digit != '\0'; ++digit) {
        if (*digit < '0' || *digit > '9') {
            return ESP_ERR_INVALID_ARG;
        }
    }
    errno = 0;
    char *end = NULL;
    unsigned long parsed = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed > maximum) {
        return ESP_ERR_INVALID_ARG;
    }
    *value = (uint32_t)parsed;
    return ESP_OK;
}

static esp_err_t receive_beep_config(httpd_req_t *request,
                                     beep_config_t *config)
{
    if (request->content_len == 0 || request->content_len > 192) {
        return ESP_ERR_INVALID_SIZE;
    }
    char body[193];
    size_t received = 0;
    while (received < request->content_len) {
        int chunk = httpd_req_recv(request, body + received,
                                   request->content_len - received);
        if (chunk <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    body[received] = '\0';

    char after_litres_text[12] = {0};
    char count_text[4] = {0};
    char volume_text[4] = {0};
    char session_start_chime_text[2] = {0};
    char session_end_chime_text[2] = {0};
    bool after_litres_seen = false;
    bool count_seen = false;
    bool volume_seen = false;
    bool session_start_chime_seen = false;
    bool session_end_chime_seen = false;
    char *pair = body;
    char *body_end = body + received;
    while (pair < body_end) {
        char *pair_end = memchr(pair, '&', body_end - pair);
        if (pair_end == NULL) {
            pair_end = body_end;
        }
        char *equals = memchr(pair, '=', pair_end - pair);
        if (equals == NULL) {
            return ESP_ERR_INVALID_ARG;
        }
        const size_t key_length = (size_t)(equals - pair);
        char *destination = NULL;
        size_t destination_size = 0;
        bool *seen = NULL;
        if (key_length == 12 && memcmp(pair, "after_litres", 12) == 0) {
            destination = after_litres_text;
            destination_size = sizeof(after_litres_text);
            seen = &after_litres_seen;
        } else if (key_length == 5 && memcmp(pair, "count", 5) == 0) {
            destination = count_text;
            destination_size = sizeof(count_text);
            seen = &count_seen;
        } else if (key_length == 6 && memcmp(pair, "volume", 6) == 0) {
            destination = volume_text;
            destination_size = sizeof(volume_text);
            seen = &volume_seen;
        } else if (key_length == sizeof("session_start_chime") - 1U &&
                   memcmp(pair, "session_start_chime", key_length) == 0) {
            destination = session_start_chime_text;
            destination_size = sizeof(session_start_chime_text);
            seen = &session_start_chime_seen;
        } else if (key_length == sizeof("session_end_chime") - 1U &&
                   memcmp(pair, "session_end_chime", key_length) == 0) {
            destination = session_end_chime_text;
            destination_size = sizeof(session_end_chime_text);
            seen = &session_end_chime_seen;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
        if (*seen) {
            return ESP_ERR_INVALID_ARG;
        }
        *seen = true;
        esp_err_t err =
            decode_form_component(equals + 1, (size_t)(pair_end - equals - 1),
                                  destination, destination_size);
        if (err != ESP_OK) {
            return err;
        }
        pair = pair_end + 1;
    }
    if (!after_litres_seen || !count_seen || !volume_seen ||
        !session_start_chime_seen || !session_end_chime_seen) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t after_litres = 0;
    uint32_t count = 0;
    uint32_t volume = 0;
    uint32_t session_start_chime = 0;
    uint32_t session_end_chime = 0;
    esp_err_t err = parse_bounded_uint(after_litres_text, BEEP_AFTER_LITRES_MAX,
                                       &after_litres);
    if (err == ESP_OK) {
        err = parse_bounded_uint(count_text, BEEP_COUNT_MAX, &count);
    }
    if (err == ESP_OK && count < BEEP_COUNT_MIN) {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK) {
        err = parse_bounded_uint(volume_text, BEEP_VOLUME_MAX, &volume);
    }
    if (err == ESP_OK) {
        err = parse_bounded_uint(session_start_chime_text, 1U,
                                 &session_start_chime);
    }
    if (err == ESP_OK) {
        err =
            parse_bounded_uint(session_end_chime_text, 1U, &session_end_chime);
    }
    if (err != ESP_OK) {
        return err;
    }
    config->after_litres = after_litres;
    config->count = (uint8_t)count;
    config->volume = (uint8_t)volume;
    config->session_start_chime_enabled = session_start_chime != 0U;
    config->session_end_chime_enabled = session_end_chime != 0U;
    return ESP_OK;
}

static esp_err_t receive_session_timing_config(httpd_req_t *request,
                                               session_timing_config_t *config)
{
    if (request == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (request->content_len == 0 || request->content_len > 192) {
        return ESP_ERR_INVALID_SIZE;
    }
    char body[193];
    size_t received = 0;
    while (received < request->content_len) {
        int chunk = httpd_req_recv(request, body + received,
                                   request->content_len - received);
        if (chunk <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    body[received] = '\0';

    char meter_interval_text[4] = {0};
    char sound_interval_text[4] = {0};
    char quiet_checks_text[4] = {0};
    char meter_idle_timeout_text[5] = {0};
    bool meter_interval_seen = false;
    bool sound_interval_seen = false;
    bool quiet_checks_seen = false;
    bool meter_idle_timeout_seen = false;
    char *pair = body;
    char *body_end = body + received;
    while (pair < body_end) {
        char *pair_end = memchr(pair, '&', body_end - pair);
        if (pair_end == NULL) {
            pair_end = body_end;
        }
        char *equals = memchr(pair, '=', pair_end - pair);
        if (equals == NULL) {
            return ESP_ERR_INVALID_ARG;
        }
        const size_t key_length = (size_t)(equals - pair);
        char *destination = NULL;
        size_t destination_size = 0;
        bool *seen = NULL;
        if (key_length == sizeof("meter_check_interval_seconds") - 1U &&
            memcmp(pair, "meter_check_interval_seconds", key_length) == 0) {
            destination = meter_interval_text;
            destination_size = sizeof(meter_interval_text);
            seen = &meter_interval_seen;
        } else if (key_length == sizeof("sound_check_interval_seconds") - 1U &&
                   memcmp(pair, "sound_check_interval_seconds", key_length) ==
                       0) {
            destination = sound_interval_text;
            destination_size = sizeof(sound_interval_text);
            seen = &sound_interval_seen;
        } else if (key_length == sizeof("quiet_checks_to_end") - 1U &&
                   memcmp(pair, "quiet_checks_to_end", key_length) == 0) {
            destination = quiet_checks_text;
            destination_size = sizeof(quiet_checks_text);
            seen = &quiet_checks_seen;
        } else if (key_length == sizeof("meter_idle_timeout_seconds") - 1U &&
                   memcmp(pair, "meter_idle_timeout_seconds", key_length) ==
                       0) {
            destination = meter_idle_timeout_text;
            destination_size = sizeof(meter_idle_timeout_text);
            seen = &meter_idle_timeout_seen;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
        if (*seen) {
            return ESP_ERR_INVALID_ARG;
        }
        *seen = true;
        esp_err_t err =
            decode_form_component(equals + 1, (size_t)(pair_end - equals - 1),
                                  destination, destination_size);
        if (err != ESP_OK) {
            return err;
        }
        pair = pair_end + 1;
    }
    if (!meter_interval_seen || !sound_interval_seen || !quiet_checks_seen ||
        !meter_idle_timeout_seen) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = session_timing_config_get_defaults(config);
    if (err != ESP_OK) {
        return err;
    }
    if (meter_interval_text[0] != '\0') {
        err = parse_bounded_uint(meter_interval_text,
                                 SESSION_METER_CHECK_INTERVAL_MAX_SECONDS,
                                 &config->meter_check_interval_seconds);
    }
    if (err == ESP_OK && config->meter_check_interval_seconds <
                             SESSION_METER_CHECK_INTERVAL_MIN_SECONDS) {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK && sound_interval_text[0] != '\0') {
        err = parse_bounded_uint(sound_interval_text,
                                 SESSION_SOUND_CHECK_INTERVAL_MAX_SECONDS,
                                 &config->sound_check_interval_seconds);
    }
    if (err == ESP_OK && config->sound_check_interval_seconds <
                             SESSION_SOUND_CHECK_INTERVAL_MIN_SECONDS) {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK && quiet_checks_text[0] != '\0') {
        err = parse_bounded_uint(quiet_checks_text, SESSION_QUIET_CHECKS_MAX,
                                 &config->quiet_checks_to_end);
    }
    if (err == ESP_OK &&
        config->quiet_checks_to_end < SESSION_QUIET_CHECKS_MIN) {
        err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK && meter_idle_timeout_text[0] != '\0') {
        err = parse_bounded_uint(meter_idle_timeout_text,
                                 SESSION_METER_IDLE_TIMEOUT_MAX_SECONDS,
                                 &config->meter_idle_timeout_seconds);
    }
    if (err == ESP_OK && config->meter_idle_timeout_seconds <
                             SESSION_METER_IDLE_TIMEOUT_MIN_SECONDS) {
        err = ESP_ERR_INVALID_ARG;
    }
    return err;
}

static esp_err_t receive_light_config(httpd_req_t *request,
                                      uint16_t *light_off_raw,
                                      uint16_t *light_on_raw,
                                      uint8_t *hysteresis_percent,
                                      uint32_t *wake_interval_seconds)
{
    if (request->content_len == 0 || request->content_len > 96) {
        return ESP_ERR_INVALID_SIZE;
    }
    char body[97];
    size_t received = 0;
    while (received < request->content_len) {
        int chunk = httpd_req_recv(request, body + received,
                                   request->content_len - received);
        if (chunk <= 0) {
            return ESP_FAIL;
        }
        received += (size_t)chunk;
    }
    body[received] = '\0';

    char off_text[5] = {0};
    char on_text[5] = {0};
    char hysteresis_text[4] = {0};
    char interval_text[11] = {0};
    bool off_seen = false;
    bool on_seen = false;
    bool hysteresis_seen = false;
    bool interval_seen = false;
    char *pair = body;
    char *body_end = body + received;
    while (pair < body_end) {
        char *pair_end = memchr(pair, '&', body_end - pair);
        if (pair_end == NULL) {
            pair_end = body_end;
        }
        char *equals = memchr(pair, '=', pair_end - pair);
        if (equals == NULL) {
            return ESP_ERR_INVALID_ARG;
        }
        const size_t key_length = (size_t)(equals - pair);
        char *destination = NULL;
        size_t destination_size = 0;
        bool *seen = NULL;
        if (key_length == 7 && memcmp(pair, "off_raw", 7) == 0) {
            destination = off_text;
            destination_size = sizeof(off_text);
            seen = &off_seen;
        } else if (key_length == 6 && memcmp(pair, "on_raw", 6) == 0) {
            destination = on_text;
            destination_size = sizeof(on_text);
            seen = &on_seen;
        } else if (key_length == sizeof("hysteresis_percent") - 1U &&
                   memcmp(pair, "hysteresis_percent",
                          sizeof("hysteresis_percent") - 1U) == 0) {
            destination = hysteresis_text;
            destination_size = sizeof(hysteresis_text);
            seen = &hysteresis_seen;
        } else if (key_length == sizeof("wake_interval_seconds") - 1U &&
                   memcmp(pair, "wake_interval_seconds",
                          sizeof("wake_interval_seconds") - 1U) == 0) {
            destination = interval_text;
            destination_size = sizeof(interval_text);
            seen = &interval_seen;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
        if (*seen) {
            return ESP_ERR_INVALID_ARG;
        }
        *seen = true;
        esp_err_t err =
            decode_form_component(equals + 1, (size_t)(pair_end - equals - 1),
                                  destination, destination_size);
        if (err != ESP_OK) {
            return err;
        }
        pair = pair_end + 1;
    }
    if (!off_seen || !on_seen || !hysteresis_seen || !interval_seen) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = parse_light_threshold(off_text, light_off_raw);
    if (err == ESP_OK) {
        err = parse_light_threshold(on_text, light_on_raw);
    }
    if (err == ESP_OK) {
        uint32_t parsed_hysteresis = 0U;
        err = parse_bounded_uint(hysteresis_text,
                                 LIGHT_SENSOR_HYSTERESIS_MAX_PERCENT,
                                 &parsed_hysteresis);
        if (err == ESP_OK &&
            parsed_hysteresis < LIGHT_SENSOR_HYSTERESIS_MIN_PERCENT) {
            err = ESP_ERR_INVALID_ARG;
        }
        if (err == ESP_OK) {
            *hysteresis_percent = (uint8_t)parsed_hysteresis;
        }
    }
    if (err == ESP_OK) {
        err = parse_bounded_uint(interval_text,
                                 LIGHT_SENSOR_WAKE_INTERVAL_MAX_SECONDS,
                                 wake_interval_seconds);
    }
    if (err == ESP_OK &&
        *wake_interval_seconds < LIGHT_SENSOR_WAKE_INTERVAL_MIN_SECONDS) {
        err = ESP_ERR_INVALID_ARG;
    }
    return err;
}

static esp_err_t save_light_config_handler(httpd_req_t *request)
{
    uint16_t light_off_raw = 0;
    uint16_t light_on_raw = 0;
    uint8_t hysteresis_percent = 0U;
    uint32_t wake_interval_seconds = 0U;
    esp_err_t err =
        receive_light_config(request, &light_off_raw, &light_on_raw,
                             &hysteresis_percent, &wake_interval_seconds);
    if (err != ESP_OK) {
        return send_json_error(request, "invalid_light_settings",
                               "400 Bad Request");
    }

    err = light_sensor_set_config(light_off_raw, light_on_raw,
                                  hysteresis_percent, wake_interval_seconds);
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        ESP_LOGW(TAG, "Light settings rejected: %s", esp_err_to_name(err));
        return send_json_error(
            request,
            invalid ? "invalid_light_settings" : "light_config_save_failed",
            invalid ? "400 Bad Request" : "500 Internal Server Error");
    }

    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request,
                           "{\"message\":\"Light settings saved in NVS; new "
                           "thresholds, hysteresis, and interval apply the "
                           "next time light standby is armed.\"}",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t save_wifi_handler(httpd_req_t *request)
{
    char ssid[33];
    char password[64];
    bool clear_password = false;
    esp_err_t err =
        receive_home_wifi_credentials(request, ssid, sizeof(ssid), password,
                                      sizeof(password), &clear_password);
    if (err != ESP_OK) {
        return send_json_error(request, "invalid_wifi_fields",
                               "400 Bad Request");
    }
    err = wifi_setup_save_home_credentials(ssid, password, clear_password);
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        ESP_LOGW(TAG, "Home Wi-Fi configuration failed: %s",
                 esp_err_to_name(err));
        return send_json_error(
            request, invalid ? "invalid_wifi_credentials" : "wifi_save_failed",
            invalid ? "400 Bad Request" : "500 Internal Server Error");
    }

    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request,
                           "{\"message\":\"Home Wi-Fi settings saved.\"}",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t save_meter_config_handler(httpd_req_t *request)
{
    water_meter_config_t config;
    bool clear_password = false;
    esp_err_t err = receive_meter_config(request, &config, &clear_password);
    if (err != ESP_OK) {
        return send_json_error(request, "invalid_meter_fields",
                               "400 Bad Request");
    }

    err = water_meter_save_config(&config);
    if (err != ESP_OK) {
        const bool invalid = err == ESP_ERR_INVALID_ARG;
        ESP_LOGW(TAG, "Home Assistant settings rejected: %s",
                 esp_err_to_name(err));
        return send_json_error(
            request, invalid ? "invalid_meter_settings" : "meter_save_failed",
            invalid ? "400 Bad Request" : "500 Internal Server Error");
    }

    update_station_device_name();
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request,
                           "{\"message\":\"Home Assistant settings saved.\"}",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t calibrate_handler(httpd_req_t *request)
{
    uint32_t meter_voltage_mv = 0;
    esp_err_t err = receive_meter_voltage(request, &meter_voltage_mv);
    if (err != ESP_OK) {
        return send_json_error(request, "invalid_meter_reading",
                               "400 Bad Request");
    }

    uint32_t measured_mv = 0;
    uint32_t corrected_mv = 0;
    uint32_t gain_ppm = 0;
    err = battery_monitor_calibrate(meter_voltage_mv, &measured_mv,
                                    &corrected_mv, &gain_ppm);
    if (err != ESP_OK) {
        const bool invalid =
            err == ESP_ERR_INVALID_ARG || err == ESP_ERR_INVALID_RESPONSE;
        ESP_LOGW(TAG, "Battery calibration rejected: %s", esp_err_to_name(err));
        return send_json_error(
            request,
            invalid ? "reading_out_of_range" : "calibration_save_failed",
            invalid ? "400 Bad Request" : "500 Internal Server Error");
    }

    char response[128];
    int length =
        snprintf(response, sizeof(response),
                 "{\"measured_mv\":%" PRIu32 ",\"meter_mv\":%" PRIu32
                 ",\"corrected_mv\":%" PRIu32 ",\"gain_ppm\":%" PRIu32 "}",
                 measured_mv, meter_voltage_mv, corrected_mv, gain_ppm);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, response, length);
}

static esp_err_t reset_calibration_handler(httpd_req_t *request)
{
    esp_err_t err = battery_monitor_reset_calibration();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not reset battery calibration: %s",
                 esp_err_to_name(err));
        return send_json_error(request, "calibration_save_failed",
                               "500 Internal Server Error");
    }
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_send(request, "{\"gain_ppm\":1000000}",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t firmware_upload_handler(httpd_req_t *request)
{
    const esp_partition_t *update_partition =
        esp_ota_get_next_update_partition(NULL);
    if (update_partition == NULL) {
        return send_json_error(request, "ota_partition_unavailable",
                               "503 Service Unavailable");
    }
    if (request->content_len == 0U) {
        return send_json_error(request, "empty_firmware_file",
                               "400 Bad Request");
    }
    if (request->content_len > update_partition->size) {
        return send_json_error(request, "firmware_too_large",
                               "413 Payload Too Large");
    }

    esp_ota_handle_t update_handle = 0;
    esp_err_t err =
        esp_ota_begin(update_partition, request->content_len, &update_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start firmware update: %s",
                 esp_err_to_name(err));
        return send_json_error(request, "could_not_start_update",
                               "500 Internal Server Error");
    }

    uint8_t buffer[FIRMWARE_UPLOAD_CHUNK_SIZE];
    size_t received = 0U;
    while (received < request->content_len) {
        const size_t remaining = request->content_len - received;
        const size_t chunk_size =
            remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        const int chunk = httpd_req_recv(request, (char *)buffer, chunk_size);
        if (chunk <= 0) {
            esp_ota_abort(update_handle);
            ESP_LOGE(TAG, "Firmware upload interrupted at %u of %u bytes",
                     (unsigned)received, (unsigned)request->content_len);
            return send_json_error(request, "firmware_upload_interrupted",
                                   "400 Bad Request");
        }

        err = esp_ota_write(update_handle, buffer, (size_t)chunk);
        if (err != ESP_OK) {
            esp_ota_abort(update_handle);
            ESP_LOGE(TAG, "Could not write firmware image: %s",
                     esp_err_to_name(err));
            return send_json_error(request, "firmware_write_failed",
                                   "500 Internal Server Error");
        }
        received += (size_t)chunk;
    }

    err = esp_ota_end(update_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Firmware image validation failed: %s",
                 esp_err_to_name(err));
        return send_json_error(request, "invalid_firmware_image",
                               "400 Bad Request");
    }

    esp_app_desc_t app_description = {0};
    err = esp_ota_get_partition_description(update_partition, &app_description);
    if (err != ESP_OK || strcmp(app_description.project_name,
                                esp_app_get_description()->project_name) != 0) {
        ESP_LOGE(TAG,
                 "Uploaded image is not a " APP_DISPLAY_NAME " firmware image");
        return send_json_error(request, "wrong_firmware_project",
                               "400 Bad Request");
    }

    err = esp_ota_set_boot_partition(update_partition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not select firmware partition: %s",
                 esp_err_to_name(err));
        return send_json_error(request, "could_not_select_firmware",
                               "500 Internal Server Error");
    }

    ESP_LOGI(TAG, "Firmware upload complete (%u bytes); restarting",
             (unsigned)received);
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    err = httpd_resp_send(request,
                          "{\"message\":\"Firmware installed. Restarting…\"}",
                          HTTPD_RESP_USE_STRLEN);
    vTaskDelay(pdMS_TO_TICKS(700));
    esp_restart();
    return err;
}

static const httpd_uri_t s_routes[] = {
    {.uri = "/api/device/location",
     .method = HTTP_POST,
     .handler = save_location_handler},
    {.uri = "/api/battery", .method = HTTP_GET, .handler = battery_handler},
    {.uri = "/api/battery/calibrate",
     .method = HTTP_POST,
     .handler = calibrate_handler},
    {.uri = "/api/battery/reset",
     .method = HTTP_POST,
     .handler = reset_calibration_handler},
    {.uri = "/api/light", .method = HTTP_GET, .handler = light_reading_handler},
    {.uri = "/api/light/config",
     .method = HTTP_GET,
     .handler = light_config_handler},
    {.uri = "/api/light/config",
     .method = HTTP_POST,
     .handler = save_light_config_handler},
    {.uri = "/api/network", .method = HTTP_GET, .handler = network_handler},
    {.uri = "/api/wifi", .method = HTTP_POST, .handler = save_wifi_handler},
    {.uri = "/api/session/last",
     .method = HTTP_GET,
     .handler = last_session_handler},
    {.uri = "/api/beep/config",
     .method = HTTP_GET,
     .handler = beep_config_handler},
    {.uri = "/api/beep/config",
     .method = HTTP_POST,
     .handler = save_beep_config_handler},
    {.uri = "/api/session/timing",
     .method = HTTP_GET,
     .handler = session_timing_config_handler},
    {.uri = "/api/session/timing",
     .method = HTTP_POST,
     .handler = save_session_timing_config_handler},
    {.uri = "/api/timezone",
     .method = HTTP_GET,
     .handler = timezone_config_handler},
    {.uri = "/api/timezone",
     .method = HTTP_POST,
     .handler = save_timezone_config_handler},
    {.uri = "/api/ui/theme", .method = HTTP_GET, .handler = ui_theme_handler},
    {.uri = "/api/ui/theme",
     .method = HTTP_POST,
     .handler = save_ui_theme_handler},
    {.uri = "/api/meter/status",
     .method = HTTP_GET,
     .handler = meter_status_handler},
    {.uri = "/api/meter/config",
     .method = HTTP_GET,
     .handler = meter_config_handler},
    {.uri = "/api/meter/config",
     .method = HTTP_POST,
     .handler = save_meter_config_handler},
    {.uri = "/api/firmware",
     .method = HTTP_POST,
     .handler = firmware_upload_handler},
};

static void start_captive_dns(void)
{
    if (s_captive_dns_started) {
        return;
    }
    esp_netif_t *ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    esp_netif_ip_info_t ap_ip_info;
    if (ap_netif == NULL ||
        esp_netif_get_ip_info(ap_netif, &ap_ip_info) != ESP_OK) {
        ESP_LOGW(TAG,
                 "Could not read setup AP address; captive DNS is unavailable");
        return;
    }
    const esp_err_t err = dns_server_start(&ap_ip_info.ip);
    if (err == ESP_OK) {
        s_captive_dns_started = true;
    } else {
        ESP_LOGW(TAG, "Could not start captive DNS responder: %s",
                 esp_err_to_name(err));
    }
}

static esp_err_t start_http_server(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    /* Budget six browser connections plus HTTPD's three internal sockets.
     * Leave room in the shared lwIP pool for captive DNS and MQTT. */
    config.max_open_sockets = 6;
    config.lru_purge_enable = true;
    config.max_uri_handlers =
        sizeof(s_routes) / sizeof(s_routes[0]) + PORTAL_FRONTEND_URI_COUNT;
    config.stack_size = 8192;
    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        return err;
    }
    err = portal_frontend_register(s_server);
    if (err != ESP_OK) {
        httpd_stop(s_server);
        s_server = NULL;
        return err;
    }
    for (size_t index = 0; index < sizeof(s_routes) / sizeof(s_routes[0]);
         ++index) {
        err = httpd_register_uri_handler(s_server, &s_routes[index]);
        if (err != ESP_OK) {
            httpd_stop(s_server);
            s_server = NULL;
            return err;
        }
    }

    /* DNS redirection causes expected requests for non-portal hosts and
     * paths. */
    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);

    err = httpd_register_err_handler(s_server, HTTPD_404_NOT_FOUND,
                                     captive_not_found_handler);
    if (err != ESP_OK) {
        httpd_stop(s_server);
        s_server = NULL;
        return err;
    }

    ESP_LOGI(TAG, "Configuration page listening on HTTP port 80");
    return ESP_OK;
}

esp_err_t config_web_start(void)
{
    if (s_server == NULL) {
        const esp_err_t err = start_http_server();
        if (err != ESP_OK) {
            return err;
        }
    }
    wifi_setup_status_t wifi_status;
    wifi_setup_get_status(&wifi_status);
    if (wifi_status.setup_ap_active) {
        start_captive_dns();
    }
    return ESP_OK;
}

void config_web_stop_captive_dns(void)
{
    if (s_captive_dns_started) {
        dns_server_stop();
        s_captive_dns_started = false;
    }
}

esp_err_t config_web_stop(void)
{
    if (s_server != NULL) {
        const esp_err_t err = httpd_stop(s_server);
        if (err != ESP_OK) {
            return err;
        }
        s_server = NULL;
    }
    config_web_stop_captive_dns();
    return ESP_OK;
}
