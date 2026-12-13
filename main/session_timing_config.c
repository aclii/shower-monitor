#include "session_timing_config.h"

#include <inttypes.h>
#include <stdbool.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings_store.h"

#define SESSION_TIMING_SETTINGS_KEY "timing"

static const char *TAG = "session_timing";
static const session_timing_config_t s_default_config = {
    .meter_check_interval_seconds =
        SESSION_METER_CHECK_INTERVAL_DEFAULT_SECONDS,
    .sound_check_interval_seconds =
        SESSION_SOUND_CHECK_INTERVAL_DEFAULT_SECONDS,
    .quiet_checks_to_end = SESSION_QUIET_CHECKS_DEFAULT,
    .meter_idle_timeout_seconds = SESSION_METER_IDLE_TIMEOUT_DEFAULT_SECONDS,
};
static session_timing_config_t s_config;
static SemaphoreHandle_t s_mutex;
static bool s_initialized;

static bool config_is_valid(const session_timing_config_t *config)
{
    return config != NULL &&
           config->meter_check_interval_seconds >=
               SESSION_METER_CHECK_INTERVAL_MIN_SECONDS &&
           config->meter_check_interval_seconds <=
               SESSION_METER_CHECK_INTERVAL_MAX_SECONDS &&
           config->sound_check_interval_seconds >=
               SESSION_SOUND_CHECK_INTERVAL_MIN_SECONDS &&
           config->sound_check_interval_seconds <=
               SESSION_SOUND_CHECK_INTERVAL_MAX_SECONDS &&
           config->quiet_checks_to_end >= SESSION_QUIET_CHECKS_MIN &&
           config->quiet_checks_to_end <= SESSION_QUIET_CHECKS_MAX &&
           config->meter_idle_timeout_seconds >=
               SESSION_METER_IDLE_TIMEOUT_MIN_SECONDS &&
           config->meter_idle_timeout_seconds <=
               SESSION_METER_IDLE_TIMEOUT_MAX_SECONDS;
}

esp_err_t session_timing_config_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    s_config = s_default_config;
    uint64_t record = 0;
    const esp_err_t err =
        settings_store_read_u64(SESSION_TIMING_SETTINGS_KEY, &record);
    if (err == ESP_OK) {
        const session_timing_config_t loaded = {
            .meter_check_interval_seconds = (uint16_t)record,
            .sound_check_interval_seconds = (uint16_t)(record >> 16),
            .quiet_checks_to_end = (uint16_t)(record >> 32),
            .meter_idle_timeout_seconds = (uint16_t)(record >> 48),
        };
        if (config_is_valid(&loaded)) {
            s_config = loaded;
        } else {
            ESP_LOGW(TAG, "Invalid saved settings; using defaults");
        }
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Could not load settings (%s); using defaults",
                 esp_err_to_name(err));
    }
    s_initialized = true;
    return ESP_OK;
}

esp_err_t session_timing_config_get(session_timing_config_t *config)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *config = s_config;
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t session_timing_config_get_defaults(session_timing_config_t *config)
{
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *config = s_default_config;
    return ESP_OK;
}

esp_err_t session_timing_config_save(const session_timing_config_t *config)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!config_is_valid(config)) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const uint64_t record =
        (uint64_t)config->meter_check_interval_seconds |
        ((uint64_t)config->sound_check_interval_seconds << 16) |
        ((uint64_t)config->quiet_checks_to_end << 32) |
        ((uint64_t)config->meter_idle_timeout_seconds << 48);
    const esp_err_t err =
        settings_store_write_u64(SESSION_TIMING_SETTINGS_KEY, record);
    if (err == ESP_OK) {
        s_config = *config;
        ESP_LOGI(TAG,
                 "Saved session timings: meter check %" PRIu32
                 " s, sound check %" PRIu32 " s, quiet checks %" PRIu32
                 ", meter idle %" PRIu32 " s",
                 config->meter_check_interval_seconds,
                 config->sound_check_interval_seconds,
                 config->quiet_checks_to_end,
                 config->meter_idle_timeout_seconds);
    }
    xSemaphoreGive(s_mutex);
    return err;
}
