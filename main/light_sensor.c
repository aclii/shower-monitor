#include "light_sensor.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>

#include "adc1_reader.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "settings_store.h"

#define LIGHT_SENSOR_SAMPLE_COUNT 8U
#define LIGHT_SENSOR_SETTLE_MS 20U
#define LIGHT_SENSOR_SETTINGS_KEY "light"

static const char *TAG = "light_sensor";
static bool s_initialized;
static light_sensor_config_t s_config;
static SemaphoreHandle_t s_mutex;
static bool s_light_state_valid;
static bool s_light_on;

/* Match the ULP's switching boundaries; keep the last state inside the band. */
static void update_light_state(uint16_t raw)
{
    if (!s_config.configured) {
        s_light_state_valid = false;
        s_light_on = false;
        return;
    }
    const uint32_t off = s_config.light_off_threshold_raw;
    const uint32_t on = s_config.light_on_threshold_raw;
    const bool on_when_high = on > off;
    const uint32_t low = on_when_high ? off : on;
    const uint32_t high = on_when_high ? on : off;
    const uint32_t span = high - low;
    const uint32_t low_threshold =
        low + (span * (50U - s_config.hysteresis_percent) + 50U) / 100U;
    const uint32_t high_threshold =
        low + (span * (50U + s_config.hysteresis_percent) + 50U) / 100U;

    if (!s_light_state_valid) {
        const uint32_t midpoint = (low + high) / 2U;
        s_light_on = on_when_high ? raw > midpoint : raw < midpoint;
    } else if (on_when_high) {
        s_light_on = s_light_on ? raw > low_threshold : raw >= high_threshold;
    } else {
        s_light_on = s_light_on ? raw < high_threshold : raw <= low_threshold;
    }
    s_light_state_valid = true;
}

static esp_err_t load_config(light_sensor_config_t *config)
{
    *config = (light_sensor_config_t){
        .wake_interval_seconds = LIGHT_SENSOR_WAKE_INTERVAL_DEFAULT_SECONDS,
        .hysteresis_percent = LIGHT_SENSOR_HYSTERESIS_DEFAULT_PERCENT,
    };

    uint64_t record = 0;
    esp_err_t err = settings_store_read_u64(LIGHT_SENSOR_SETTINGS_KEY, &record);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    const light_sensor_config_t loaded = {
        .configured = true,
        .light_off_threshold_raw = record & 0xfffU,
        .light_on_threshold_raw = (record >> 12) & 0xfffU,
        .wake_interval_seconds = (record >> 24) & 0xfffU,
        .hysteresis_percent = (record >> 36) & 0x3fU,
    };
    if ((record >> 42) != 0U ||
        loaded.light_off_threshold_raw == loaded.light_on_threshold_raw ||
        loaded.wake_interval_seconds < LIGHT_SENSOR_WAKE_INTERVAL_MIN_SECONDS ||
        loaded.wake_interval_seconds > LIGHT_SENSOR_WAKE_INTERVAL_MAX_SECONDS ||
        loaded.hysteresis_percent < LIGHT_SENSOR_HYSTERESIS_MIN_PERCENT ||
        loaded.hysteresis_percent > LIGHT_SENSOR_HYSTERESIS_MAX_PERCENT) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    *config = loaded;
    return ESP_OK;
}

esp_err_t light_sensor_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    int adc_gpio;
    esp_err_t err = adc_oneshot_channel_to_io(
        ADC_UNIT_1, BOARD_LIGHT_SENSOR_ADC_CHANNEL, &adc_gpio);
    if (err != ESP_OK) {
        return err;
    }

    const gpio_config_t power_config = {
        .pin_bit_mask = 1ULL << BOARD_LIGHT_SENSOR_POWER_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&power_config);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_set_level(BOARD_LIGHT_SENSOR_POWER_GPIO, 0);
    if (err != ESP_OK) {
        return err;
    }
    err = adc1_reader_configure_channel(BOARD_LIGHT_SENSOR_ADC_CHANNEL);
    if (err != ESP_OK) {
        return err;
    }
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    light_sensor_config_t loaded_config;
    err = load_config(&loaded_config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG,
                 "Saved light thresholds are invalid (%s); configure them in "
                 "the portal",
                 esp_err_to_name(err));
        const uint32_t wake_interval_seconds =
            loaded_config.wake_interval_seconds;
        const uint8_t hysteresis_percent = loaded_config.hysteresis_percent;
        loaded_config = (light_sensor_config_t){
            .wake_interval_seconds = wake_interval_seconds,
            .hysteresis_percent = hysteresis_percent,
        };
    }
    s_config = loaded_config;

    s_initialized = true;
    ESP_LOGI(TAG,
             "Light sensor ready: switched supply on GPIO%d, ADC on "
             "(GPIO%d/ADC1_CH%d), "
             "thresholds=%s",
             (int)BOARD_LIGHT_SENSOR_POWER_GPIO, adc_gpio,
             (int)BOARD_LIGHT_SENSOR_ADC_CHANNEL,
             s_config.configured ? "configured" : "not configured");
    return ESP_OK;
}

esp_err_t light_sensor_get_config(light_sensor_config_t *config)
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

esp_err_t light_sensor_set_config(uint16_t light_off_raw, uint16_t light_on_raw,
                                  uint8_t hysteresis_percent,
                                  uint32_t wake_interval_seconds)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (light_off_raw > 4095U || light_on_raw > 4095U ||
        light_off_raw == light_on_raw ||
        hysteresis_percent < LIGHT_SENSOR_HYSTERESIS_MIN_PERCENT ||
        hysteresis_percent > LIGHT_SENSOR_HYSTERESIS_MAX_PERCENT ||
        wake_interval_seconds < LIGHT_SENSOR_WAKE_INTERVAL_MIN_SECONDS ||
        wake_interval_seconds > LIGHT_SENSOR_WAKE_INTERVAL_MAX_SECONDS) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const uint64_t record = (uint64_t)light_off_raw |
                            ((uint64_t)light_on_raw << 12) |
                            ((uint64_t)wake_interval_seconds << 24) |
                            ((uint64_t)hysteresis_percent << 36);
    const esp_err_t err =
        settings_store_write_u64(LIGHT_SENSOR_SETTINGS_KEY, record);
    if (err != ESP_OK) {
        xSemaphoreGive(s_mutex);
        return err;
    }

    if (!s_config.configured ||
        s_config.light_off_threshold_raw != light_off_raw ||
        s_config.light_on_threshold_raw != light_on_raw ||
        s_config.hysteresis_percent != hysteresis_percent) {
        s_light_state_valid = false;
    }
    s_config.configured = true;
    s_config.light_off_threshold_raw = light_off_raw;
    s_config.light_on_threshold_raw = light_on_raw;
    s_config.wake_interval_seconds = wake_interval_seconds;
    s_config.hysteresis_percent = hysteresis_percent;
    ESP_LOGI(TAG,
             "Saved room-light config: off=%u on=%u hysteresis=%u%% "
             "wake interval=%" PRIu32 " s",
             light_off_raw, light_on_raw, (unsigned)hysteresis_percent,
             wake_interval_seconds);
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t light_sensor_read(light_sensor_reading_t *reading)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (reading == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    esp_err_t err = gpio_set_level(BOARD_LIGHT_SENSOR_POWER_GPIO, 1);
    if (err != ESP_OK) {
        xSemaphoreGive(s_mutex);
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(LIGHT_SENSOR_SETTLE_MS));

    uint32_t sum = 0;
    uint16_t minimum = UINT16_MAX;
    uint16_t maximum = 0;
    for (unsigned int index = 0; index < LIGHT_SENSOR_SAMPLE_COUNT; ++index) {
        int raw = 0;
        err = adc1_reader_read_raw(BOARD_LIGHT_SENSOR_ADC_CHANNEL, &raw);
        if (err != ESP_OK) {
            break;
        }
        if (raw < 0 || raw > 4095) {
            err = ESP_ERR_INVALID_RESPONSE;
            break;
        }

        const uint16_t sample = (uint16_t)raw;
        sum += sample;
        if (sample < minimum) {
            minimum = sample;
        }
        if (sample > maximum) {
            maximum = sample;
        }
        if (index + 1U < LIGHT_SENSOR_SAMPLE_COUNT) {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }

    const esp_err_t power_off_err =
        gpio_set_level(BOARD_LIGHT_SENSOR_POWER_GPIO, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Light sensor ADC read failed: %s", esp_err_to_name(err));
        xSemaphoreGive(s_mutex);
        return err;
    }
    if (power_off_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not switch photoresistor divider off: %s",
                 esp_err_to_name(power_off_err));
        xSemaphoreGive(s_mutex);
        return power_off_err;
    }

    reading->average_raw = (uint16_t)((sum + LIGHT_SENSOR_SAMPLE_COUNT / 2U) /
                                      LIGHT_SENSOR_SAMPLE_COUNT);
    reading->minimum_raw = minimum;
    reading->maximum_raw = maximum;
    update_light_state(reading->average_raw);
    reading->light_state_valid = s_light_state_valid;
    reading->light_on = s_light_on;
    ESP_LOGI(TAG,
             "Light sensor raw ADC1_CH%d: avg=%u min=%u max=%u; GPIO%d off",
             (int)BOARD_LIGHT_SENSOR_ADC_CHANNEL, reading->average_raw,
             reading->minimum_raw, reading->maximum_raw,
             (int)BOARD_LIGHT_SENSOR_POWER_GPIO);
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}
