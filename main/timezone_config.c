#include "timezone_config.h"

#include <stdlib.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings_store.h"

#define TIMEZONE_SETTINGS_KEY "timezone"

typedef struct {
    const char *name;
    const char *posix_rule;
} timezone_entry_t;

static const char *TAG = "timezone_config";
static const timezone_entry_t s_zones[TIMEZONE_CONFIG_ZONE_COUNT] = {
    [TIMEZONE_CONFIG_UTC] = {"UTC", "UTC0"},
    [TIMEZONE_CONFIG_UK] = {"United Kingdom (GMT/BST)",
                            "GMT0BST,M3.5.0/1,M10.5.0/2"},
    [TIMEZONE_CONFIG_CENTRAL_EUROPE] = {"Central Europe (CET/CEST)",
                                        "CET-1CEST,M3.5.0/2,M10.5.0/3"},
    [TIMEZONE_CONFIG_EASTERN_EUROPE] = {"Eastern Europe (EET/EEST)",
                                        "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    [TIMEZONE_CONFIG_US_EASTERN] = {"US Eastern", "EST5EDT,M3.2.0/2,M11.1.0/2"},
    [TIMEZONE_CONFIG_US_CENTRAL] = {"US Central", "CST6CDT,M3.2.0/2,M11.1.0/2"},
    [TIMEZONE_CONFIG_US_MOUNTAIN] = {"US Mountain",
                                     "MST7MDT,M3.2.0/2,M11.1.0/2"},
    [TIMEZONE_CONFIG_US_PACIFIC] = {"US Pacific", "PST8PDT,M3.2.0/2,M11.1.0/2"},
    [TIMEZONE_CONFIG_AUSTRALIA_EASTERN] = {"Australia Eastern (AEST/AEDT)",
                                           "AEST-10AEDT-11,M10.1.0/2,M4.1.0/3"},
    [TIMEZONE_CONFIG_NEW_ZEALAND] = {"New Zealand (NZST/NZDT)",
                                     "NZST-12NZDT-13,M9.5.0/2,M4.1.0/3"},
    [TIMEZONE_CONFIG_INDIA] = {"India (IST)", "IST-5:30"},
    [TIMEZONE_CONFIG_JAPAN] = {"Japan (JST)", "JST-9"},
};

static timezone_config_zone_t s_zone = TIMEZONE_CONFIG_UK;
static SemaphoreHandle_t s_mutex;
static bool s_initialized;

static bool zone_is_valid(timezone_config_zone_t zone)
{
    return (unsigned int)zone < TIMEZONE_CONFIG_ZONE_COUNT;
}

static esp_err_t apply_zone(timezone_config_zone_t zone)
{
    if (!zone_is_valid(zone)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (setenv("TZ", s_zones[zone].posix_rule, 1) != 0) {
        ESP_LOGE(TAG, "Could not set TZ to %s", s_zones[zone].name);
        return ESP_FAIL;
    }
    tzset();
    s_zone = zone;
    ESP_LOGI(TAG, "Local timezone set to %s", s_zones[zone].name);
    return ESP_OK;
}

esp_err_t timezone_config_init(void)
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

    timezone_config_zone_t zone = TIMEZONE_CONFIG_UK;
    uint64_t saved_zone = TIMEZONE_CONFIG_UK;
    esp_err_t err = settings_store_read_u64(TIMEZONE_SETTINGS_KEY, &saved_zone);
    if (err == ESP_OK && saved_zone < TIMEZONE_CONFIG_ZONE_COUNT) {
        zone = (timezone_config_zone_t)saved_zone;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Saved timezone invalid or unreadable; using UK time");
    }

    err = apply_zone(zone);
    if (err != ESP_OK) {
        (void)apply_zone(TIMEZONE_CONFIG_UTC);
    }
    s_initialized = true;
    return err;
}

esp_err_t timezone_config_get(timezone_config_zone_t *zone)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (zone == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *zone = s_zone;
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t timezone_config_save(timezone_config_zone_t zone)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!zone_is_valid(zone)) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const timezone_config_zone_t previous_zone = s_zone;
    esp_err_t err = apply_zone(zone);
    if (err == ESP_OK) {
        err = settings_store_write_u64(TIMEZONE_SETTINGS_KEY, (uint64_t)zone);
        if (err != ESP_OK) {
            (void)apply_zone(previous_zone);
        }
    }
    xSemaphoreGive(s_mutex);
    return err;
}

const char *timezone_config_zone_name(timezone_config_zone_t zone)
{
    return zone_is_valid(zone) ? s_zones[zone].name : "Unknown";
}

static bool format_datetime(time_t timestamp, const char *format, char *output,
                            size_t output_size)
{
    if (output == NULL || output_size == 0U || !s_initialized) {
        return false;
    }
    output[0] = '\0';
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    struct tm local_time;
    const bool converted =
        localtime_r(&timestamp, &local_time) != NULL &&
        strftime(output, output_size, format, &local_time) > 0U;
    xSemaphoreGive(s_mutex);
    if (!converted) {
        output[0] = '\0';
    }
    return converted;
}

bool timezone_config_format_datetime(time_t timestamp, char *output,
                                     size_t output_size)
{
    return format_datetime(timestamp, "%d %b %Y  %H:%M", output, output_size);
}

bool timezone_config_format_short_datetime(time_t timestamp, char *output,
                                           size_t output_size)
{
    return format_datetime(timestamp, "%d %b %H:%M", output, output_size);
}
