#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "adc1_reader.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "light_sensor.h"
#include "settings_store.h"

static bool saved;
static uint64_t record;
static int sample_raw;
static esp_err_t sample_error;
static esp_err_t power_off_error;
static esp_err_t store_error;

esp_err_t settings_store_read_u64(const char *key, uint64_t *value)
{
    assert(key && strcmp(key, "light") == 0);
    if (!saved) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *value = record;
    return ESP_OK;
}

esp_err_t settings_store_write_u64(const char *key, uint64_t value)
{
    assert(key && strcmp(key, "light") == 0);
    if (store_error != ESP_OK) {
        return store_error;
    }
    saved = true;
    record = value;
    return ESP_OK;
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    assert(config->pin_bit_mask ==
           (UINT64_C(1) << BOARD_LIGHT_SENSOR_POWER_GPIO));
    return ESP_OK;
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    assert(pin == BOARD_LIGHT_SENSOR_POWER_GPIO && level <= 1);
    return level == 0 ? power_off_error : ESP_OK;
}

esp_err_t adc_oneshot_channel_to_io(adc_unit_t unit, adc_channel_t channel,
                                    int *gpio)
{
    assert(unit == ADC_UNIT_1 && channel == BOARD_LIGHT_SENSOR_ADC_CHANNEL);
    *gpio = 1;
    return ESP_OK;
}

esp_err_t adc1_reader_configure_channel(adc_channel_t channel)
{
    assert(channel == BOARD_LIGHT_SENSOR_ADC_CHANNEL);
    return ESP_OK;
}

esp_err_t adc1_reader_read_raw(adc_channel_t channel, int *raw)
{
    assert(channel == BOARD_LIGHT_SENSOR_ADC_CHANNEL);
    if (sample_error == ESP_OK) {
        *raw = sample_raw;
    }
    return sample_error;
}

void vTaskDelay(unsigned ticks) { (void)ticks; }

static void check_defaults(void)
{
    light_sensor_config_t config;
    assert(light_sensor_get_config(&config) == ESP_OK);
    assert(!config.configured && config.light_off_threshold_raw == 0 &&
           config.light_on_threshold_raw == 0);
    assert(config.wake_interval_seconds ==
           LIGHT_SENSOR_WAKE_INTERVAL_DEFAULT_SECONDS);
    assert(config.hysteresis_percent ==
           LIGHT_SENSOR_HYSTERESIS_DEFAULT_PERCENT);
}

static void check_state(int raw, bool expected)
{
    sample_raw = raw;
    light_sensor_reading_t reading;
    const esp_err_t err = light_sensor_read(&reading);
    assert(err == ESP_OK);
    assert(reading.average_raw == raw && reading.minimum_raw == raw &&
           reading.maximum_raw == raw);
    assert(reading.light_state_valid);
    assert(reading.light_on == expected);
}

static void check_light_state(void)
{
    assert(light_sensor_set_config(100, 1100, 15, 30) == ESP_OK);
    check_state(600, false); /* Initialize at midpoint, then hold in band. */
    check_state(749, false);
    check_state(750, true);
    check_state(600, true);
    check_state(451, true);
    check_state(450, false);
    check_state(600, false);

    assert(light_sensor_set_config(1100, 100, 15, 30) == ESP_OK);
    check_state(600, false);
    check_state(451, false);
    check_state(450, true);
    check_state(600, true);
    check_state(749, true);
    check_state(750, false);

    /* Match integer rounding and both supported hysteresis extremes. */
    assert(light_sensor_set_config(100, 1101, 15, 30) == ESP_OK);
    check_state(600, false);
    check_state(750, false);
    check_state(751, true);
    check_state(451, true);
    check_state(450, false);
    assert(light_sensor_set_config(100, 1100, 50, 30) == ESP_OK);
    check_state(600, false);
    check_state(1099, false);
    check_state(1100, true);
    check_state(101, true);
    check_state(100, false);
    assert(light_sensor_set_config(100, 1100, 5, 30) == ESP_OK);
    check_state(600, false);
    check_state(649, false);
    check_state(650, true);
    check_state(551, true);
    check_state(550, false);

    assert(light_sensor_set_config(100, 1100, 15, 30) == ESP_OK);
    check_state(800, true);
    store_error = ESP_FAIL;
    assert(light_sensor_set_config(1100, 100, 15, 30) == ESP_FAIL);
    store_error = ESP_OK;
    check_state(600, true); /* Failed saves must not reset the state. */
    assert(light_sensor_set_config(100, 1100, 15, 60) == ESP_OK);
    check_state(600, true); /* Interval changes keep the hysteresis history. */

    const light_sensor_reading_t original = {
        .average_raw = 123, .minimum_raw = 122, .maximum_raw = 124};
    light_sensor_reading_t failed = original;
    sample_raw = 100;
    sample_error = ESP_FAIL;
    assert(light_sensor_read(&failed) == ESP_FAIL);
    assert(memcmp(&failed, &original, sizeof(failed)) == 0);
    sample_error = ESP_OK;
    check_state(600, true);
    sample_raw = 100;
    power_off_error = ESP_FAIL;
    assert(light_sensor_read(&failed) == ESP_FAIL);
    assert(memcmp(&failed, &original, sizeof(failed)) == 0);
    power_off_error = ESP_OK;
    check_state(600, true);

    assert(light_sensor_set_config(100, 1100, 20, 60) == ESP_OK);
    check_state(600, false); /* A new hysteresis band resets the state. */
    check_state(800, true);
    assert(light_sensor_set_config(200, 1200, 20, 60) == ESP_OK);
    check_state(700, false); /* New calibration resets the state too. */
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    light_sensor_config_t config;
    assert(light_sensor_get_config(&config) == ESP_ERR_INVALID_STATE);
    if (strcmp(argv[1], "saved") == 0) {
        saved = true;
        record = UINT64_C(123) | (UINT64_C(987) << 12) | (UINT64_C(600) << 24) |
                 (UINT64_C(20) << 36);
    }
    assert(light_sensor_init() == ESP_OK);
    assert(light_sensor_get_config(&config) == ESP_OK);
    assert(config.configured == saved);
    if (saved) {
        assert(config.light_off_threshold_raw == 123 &&
               config.light_on_threshold_raw == 987);
        assert(config.wake_interval_seconds == 600 &&
               config.hysteresis_percent == 20);
    } else {
        check_defaults();
        light_sensor_reading_t reading;
        assert(light_sensor_read(&reading) == ESP_OK);
        assert(!reading.light_state_valid);
    }
    assert(light_sensor_set_config(10, 700, 25, 120) == ESP_OK && saved);
    assert(light_sensor_get_config(&config) == ESP_OK && config.configured);
    assert(config.light_off_threshold_raw == 10 &&
           config.light_on_threshold_raw == 700);
    assert(config.hysteresis_percent == 25 &&
           config.wake_interval_seconds == 120);
    assert(light_sensor_set_config(800, 100, 15, 10) == ESP_OK && saved);
    assert(light_sensor_get_config(&config) == ESP_OK && config.configured);
    assert(config.light_off_threshold_raw == 800 &&
           config.light_on_threshold_raw == 100);
    check_light_state();
    puts("Light configuration and state checks passed");
    return 0;
}
