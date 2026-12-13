#include "beep_config.h"

#include <stdbool.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings_store.h"

#define BEEP_DEFAULT_AFTER_LITRES 10U
#define BEEP_DEFAULT_COUNT 2U
#define BEEP_DEFAULT_VOLUME 80U
#define BEEP_SETTINGS_KEY "beep"

static const char *TAG = "beep_config";
static const beep_config_t s_default_config = {
    .after_litres = BEEP_DEFAULT_AFTER_LITRES,
    .count = BEEP_DEFAULT_COUNT,
    .volume = BEEP_DEFAULT_VOLUME,
    .session_start_chime_enabled = true,
    .session_end_chime_enabled = true,
};
static beep_config_t s_config;
static SemaphoreHandle_t s_mutex;
static bool s_initialized;

static bool config_is_valid(const beep_config_t *config)
{
    return config != NULL && config->after_litres <= BEEP_AFTER_LITRES_MAX &&
           config->count >= BEEP_COUNT_MIN && config->count <= BEEP_COUNT_MAX &&
           config->volume <= BEEP_VOLUME_MAX;
}

esp_err_t beep_config_init(void)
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
    const esp_err_t err = settings_store_read_u64(BEEP_SETTINGS_KEY, &record);
    if (err == ESP_OK) {
        const beep_config_t loaded = {
            .after_litres = (uint32_t)record,
            .count = (uint8_t)(record >> 32),
            .volume = (uint8_t)(record >> 40),
            .session_start_chime_enabled = ((record >> 48) & 1U) != 0U,
            .session_end_chime_enabled = ((record >> 49) & 1U) != 0U,
        };
        if ((record >> 50) == 0U && config_is_valid(&loaded)) {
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

esp_err_t beep_config_get(beep_config_t *config)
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

esp_err_t beep_config_save(const beep_config_t *config)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!config_is_valid(config)) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const uint64_t record =
        (uint64_t)config->after_litres | ((uint64_t)config->count << 32) |
        ((uint64_t)config->volume << 40) |
        ((uint64_t)config->session_start_chime_enabled << 48) |
        ((uint64_t)config->session_end_chime_enabled << 49);
    const esp_err_t err = settings_store_write_u64(BEEP_SETTINGS_KEY, record);
    if (err == ESP_OK) {
        s_config = *config;
        ESP_LOGI(TAG,
                 "Saved beep settings: every %u L, %u beep(s), volume %u, "
                 "session chimes start=%s end=%s",
                 (unsigned)config->after_litres, (unsigned)config->count,
                 (unsigned)config->volume,
                 config->session_start_chime_enabled ? "on" : "off",
                 config->session_end_chime_enabled ? "on" : "off");
    }
    xSemaphoreGive(s_mutex);
    return err;
}
