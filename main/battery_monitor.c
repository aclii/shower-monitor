#include "battery_monitor.h"

#include <stdbool.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>

#include "adc1_reader.h"
#include "board_pins.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings_store.h"

static const char *TAG = "battery_monitor";

#define BATTERY_DIVIDER_RATIO 2U
#define BATTERY_SAMPLE_COUNT 16U
#define BATTERY_GAIN_DEFAULT_PPM 1000000U
#define BATTERY_GAIN_MIN_PPM 800000U
#define BATTERY_GAIN_MAX_PPM 1200000U
#define BATTERY_CAL_MIN_MV 2500U
#define BATTERY_CAL_MAX_MV 5000U
#define BATTERY_GAIN_SETTINGS_KEY "battery_gain"

typedef struct {
    uint16_t voltage_mv;
    uint8_t percent;
} battery_soc_point_t;

/* Generic 1S Li-ion open-circuit voltage curve; this is an estimate, not a
 * gauge. */
static const battery_soc_point_t s_soc_curve[] = {
    {3000, 0},  {3300, 1},  {3500, 5},  {3600, 10}, {3700, 20},
    {3750, 30}, {3800, 40}, {3850, 50}, {3900, 60}, {3950, 70},
    {4000, 80}, {4050, 85}, {4100, 90}, {4150, 95}, {4200, 100},
};

static adc_cali_handle_t s_adc_calibration;
static uint32_t s_gain_ppm = BATTERY_GAIN_DEFAULT_PPM;
static bool s_initialized;

static esp_err_t save_gain(uint32_t gain_ppm)
{
    return settings_store_write_u64(BATTERY_GAIN_SETTINGS_KEY, gain_ppm);
}

esp_err_t battery_monitor_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    esp_err_t err = adc1_reader_init();
    if (err != ESP_OK) {
        goto fail;
    }

    err = adc1_reader_configure_channel(BOARD_BATTERY_ADC_CHANNEL);
    if (err != ESP_OK) {
        goto fail;
    }

    const adc_cali_curve_fitting_config_t calibration_config = {
        .unit_id = ADC_UNIT_1,
        .chan = BOARD_BATTERY_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    err = adc_cali_create_scheme_curve_fitting(&calibration_config,
                                               &s_adc_calibration);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ESP-IDF ADC calibration is required: %s",
                 esp_err_to_name(err));
        goto fail;
    }

    uint64_t stored_gain_ppm = BATTERY_GAIN_DEFAULT_PPM;
    err = settings_store_read_u64(BATTERY_GAIN_SETTINGS_KEY, &stored_gain_ppm);
    if (err == ESP_OK && stored_gain_ppm >= BATTERY_GAIN_MIN_PPM &&
        stored_gain_ppm <= BATTERY_GAIN_MAX_PPM) {
        s_gain_ppm = (uint32_t)stored_gain_ppm;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(
            TAG,
            "Battery calibration invalid or unreadable; using default gain");
    }

    s_initialized = true;
    ESP_LOGI(TAG, "Battery monitor ready; user gain=%" PRIu32 " ppm",
             s_gain_ppm);
    return ESP_OK;

fail:
    if (s_adc_calibration != NULL) {
        adc_cali_delete_scheme_curve_fitting(s_adc_calibration);
        s_adc_calibration = NULL;
    }
    (void)adc1_reader_deinit();
    return err;
}

esp_err_t battery_monitor_read_voltage_mv(bool apply_user_gain,
                                          uint32_t *voltage_mv)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (voltage_mv == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = ESP_OK;
    uint64_t voltage_sum_mv = 0;
    for (unsigned int sample = 0; sample < BATTERY_SAMPLE_COUNT; ++sample) {
        int raw = 0;
        int pin_voltage_mv = 0;
        err = adc1_reader_read_raw(BOARD_BATTERY_ADC_CHANNEL, &raw);
        if (err == ESP_OK) {
            err = adc_cali_raw_to_voltage(s_adc_calibration, raw,
                                          &pin_voltage_mv);
        }
        if (err != ESP_OK) {
            break;
        }
        voltage_sum_mv += (uint32_t)pin_voltage_mv;
        vTaskDelay(pdMS_TO_TICKS(2));
    }

    if (err != ESP_OK) {
        return err;
    }

    const uint64_t uncorrected_mv =
        ((voltage_sum_mv + (BATTERY_SAMPLE_COUNT / 2U)) /
         BATTERY_SAMPLE_COUNT) *
        BATTERY_DIVIDER_RATIO;
    const uint64_t gain_ppm =
        apply_user_gain ? s_gain_ppm : BATTERY_GAIN_DEFAULT_PPM;
    *voltage_mv = (uint32_t)((uncorrected_mv * gain_ppm + 500000U) / 1000000U);
    return ESP_OK;
}

void battery_monitor_log_diagnostics(void)
{
    uint32_t measured_mv = 0;
    const esp_err_t err = battery_monitor_read_voltage_mv(false, &measured_mv);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Battery voltage read failed: %s", esp_err_to_name(err));
        return;
    }

    const uint32_t gain_ppm = battery_monitor_get_gain_ppm();
    const uint32_t corrected_mv =
        (uint32_t)(((uint64_t)measured_mv * gain_ppm + 500000U) / 1000000U);
    ESP_LOGI(TAG,
             "Battery average: uncorrected=%" PRIu32 " mV corrected=%" PRIu32
             " mV gain=%" PRIu32 " ppm",
             measured_mv, corrected_mv, gain_ppm);
}

uint8_t battery_monitor_estimate_percent(uint32_t voltage_mv)
{
    const size_t point_count = sizeof(s_soc_curve) / sizeof(s_soc_curve[0]);
    if (voltage_mv <= s_soc_curve[0].voltage_mv) {
        return s_soc_curve[0].percent;
    }
    if (voltage_mv >= s_soc_curve[point_count - 1U].voltage_mv) {
        return s_soc_curve[point_count - 1U].percent;
    }

    for (size_t index = 1; index < point_count; ++index) {
        const battery_soc_point_t *upper = &s_soc_curve[index];
        if (voltage_mv <= upper->voltage_mv) {
            const battery_soc_point_t *lower = &s_soc_curve[index - 1U];
            const uint32_t voltage_span = upper->voltage_mv - lower->voltage_mv;
            const uint32_t percent_span = upper->percent - lower->percent;
            const uint32_t voltage_offset = voltage_mv - lower->voltage_mv;
            return (uint8_t)(lower->percent + (voltage_offset * percent_span +
                                               voltage_span / 2U) /
                                                  voltage_span);
        }
    }

    return 100;
}

esp_err_t battery_monitor_calibrate(uint32_t meter_voltage_mv,
                                    uint32_t *measured_voltage_mv,
                                    uint32_t *corrected_voltage_mv,
                                    uint32_t *gain_ppm)
{
    if (meter_voltage_mv < BATTERY_CAL_MIN_MV ||
        meter_voltage_mv > BATTERY_CAL_MAX_MV) {
        return ESP_ERR_INVALID_ARG;
    }

    uint32_t measured_mv = 0;
    esp_err_t err = battery_monitor_read_voltage_mv(false, &measured_mv);
    if (err != ESP_OK) {
        return err;
    }
    if (measured_mv < BATTERY_CAL_MIN_MV || measured_mv > BATTERY_CAL_MAX_MV) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    const uint64_t calculated_gain_ppm =
        ((uint64_t)meter_voltage_mv * 1000000U + (measured_mv / 2U)) /
        measured_mv;
    if (calculated_gain_ppm < BATTERY_GAIN_MIN_PPM ||
        calculated_gain_ppm > BATTERY_GAIN_MAX_PPM) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint32_t new_gain_ppm = (uint32_t)calculated_gain_ppm;
    err = save_gain(new_gain_ppm);
    if (err != ESP_OK) {
        return err;
    }

    s_gain_ppm = new_gain_ppm;
    if (measured_voltage_mv != NULL) {
        *measured_voltage_mv = measured_mv;
    }
    if (corrected_voltage_mv != NULL) {
        *corrected_voltage_mv =
            (uint32_t)(((uint64_t)measured_mv * new_gain_ppm + 500000U) /
                       1000000U);
    }
    if (gain_ppm != NULL) {
        *gain_ppm = new_gain_ppm;
    }
    ESP_LOGI(TAG,
             "Battery calibration saved: ADC=%" PRIu32 " mV, meter=%" PRIu32
             " mV, gain=%" PRIu32 " ppm",
             measured_mv, meter_voltage_mv, new_gain_ppm);
    return ESP_OK;
}

esp_err_t battery_monitor_reset_calibration(void)
{
    esp_err_t err = save_gain(BATTERY_GAIN_DEFAULT_PPM);
    if (err == ESP_OK) {
        s_gain_ppm = BATTERY_GAIN_DEFAULT_PPM;
    }
    return err;
}

uint32_t battery_monitor_get_gain_ppm(void) { return s_gain_ppm; }
