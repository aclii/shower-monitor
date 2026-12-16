#include "low_power.h"

#include <stdbool.h>
#include <inttypes.h>
#include <stdint.h>

#include "adc1_reader.h"
#include "audio_service.h"
#include "board_i2c.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "light_sensor.h"
#include "soc/rtc.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"
#include "ulp_adc.h"
#include "ulp_riscv.h"
#include "ulp_shower_light.h"

extern const uint8_t
    ulp_shower_light_bin_start[] asm("_binary_ulp_shower_light_bin_start");
extern const uint8_t
    ulp_shower_light_bin_end[] asm("_binary_ulp_shower_light_bin_end");

#define ULP_LIGHT_ADC_ATTEN ADC_ATTEN_DB_12

static const char *TAG = "low_power";
static bool s_ulp_adc_initialized;

esp_err_t low_power_init_battery_latch(void)
{
    const gpio_config_t latch_config = {
        .pin_bit_mask = 1ULL << BOARD_BATTERY_POWER_LATCH_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    /* Preload high before enabling the output on cold boot. Releasing the
     * hold on wake caused a brief low pulse on BAT_Control, even with the
     * output preloaded. Keep the pad held until intentional shutdown. */
    esp_err_t err = gpio_set_level(BOARD_BATTERY_POWER_LATCH_GPIO, 1);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_config(&latch_config);
    if (err != ESP_OK) {
        return err;
    }
    /* Automatic light sleep isolates GPIOs unless their sleep select is
     * disabled. Keep BAT_Control asserted while the main CPU idles between
     * events. */
    err = gpio_sleep_sel_dis(BOARD_BATTERY_POWER_LATCH_GPIO);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_hold_en(BOARD_BATTERY_POWER_LATCH_GPIO);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "Battery power latch asserted on GPIO%d",
             (int)BOARD_BATTERY_POWER_LATCH_GPIO);
    return ESP_OK;
}

esp_err_t low_power_release_battery_latch(void)
{
    /* Stage the low level while the pad still drives high. Releasing the
     * hold applies it and may immediately remove power. */
    esp_err_t err = gpio_set_level(BOARD_BATTERY_POWER_LATCH_GPIO, 0);
    if (err != ESP_OK) {
        return err;
    }
    return gpio_hold_dis(BOARD_BATTERY_POWER_LATCH_GPIO);
}

esp_err_t low_power_init_awake_indicator(void)
{
    esp_err_t err = gpio_hold_dis(BOARD_AWAKE_LED_GPIO);
    if (err != ESP_OK) {
        return err;
    }

    const gpio_config_t led_config = {
        .pin_bit_mask = 1ULL << BOARD_AWAKE_LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&led_config);
    if (err != ESP_OK) {
        return err;
    }
    err = gpio_sleep_sel_dis(BOARD_AWAKE_LED_GPIO);
    if (err != ESP_OK) {
        return err;
    }

    /* The board's green LED is active low. */
    return gpio_set_level(BOARD_AWAKE_LED_GPIO, 0);
}

static void restore_main_adc(void)
{
    if (adc1_reader_init() != ESP_OK) {
        ESP_LOGE(TAG,
                 "Could not restore ADC1 oneshot unit after ULP setup failure");
        return;
    }
    (void)adc1_reader_configure_channel(BOARD_LIGHT_SENSOR_ADC_CHANNEL);
    (void)adc1_reader_configure_channel(BOARD_BATTERY_ADC_CHANNEL);
}

static void release_ulp_adc(void)
{
    if (!s_ulp_adc_initialized) {
        return;
    }

    const esp_err_t err = ulp_adc_deinit();
    if (err == ESP_OK) {
        s_ulp_adc_initialized = false;
    } else {
        ESP_LOGW(TAG, "Could not release ULP ADC: %s", esp_err_to_name(err));
    }
}

esp_err_t low_power_start_light_monitor(
    uint16_t light_off_raw, uint16_t light_on_raw, uint16_t initial_raw,
    bool initial_light_state_valid, bool initial_light_on,
    uint32_t wake_interval_seconds, uint8_t hysteresis_percent)
{
    if (light_off_raw > 4095U || light_on_raw > 4095U || initial_raw > 4095U ||
        light_off_raw == light_on_raw ||
        hysteresis_percent < LIGHT_SENSOR_HYSTERESIS_MIN_PERCENT ||
        hysteresis_percent > LIGHT_SENSOR_HYSTERESIS_MAX_PERCENT ||
        wake_interval_seconds < LIGHT_SENSOR_WAKE_INTERVAL_MIN_SECONDS ||
        wake_interval_seconds > LIGHT_SENSOR_WAKE_INTERVAL_MAX_SECONDS ||
        (uint64_t)wake_interval_seconds * 1000000ULL > UINT32_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint32_t sample_period_us = wake_interval_seconds * 1000000U;

    const esp_err_t adc_release_err = adc1_reader_deinit();
    if (adc_release_err != ESP_OK) {
        return adc_release_err;
    }

    const esp_err_t rtc_gpio_err = rtc_gpio_init(BOARD_LIGHT_SENSOR_POWER_GPIO);
    if (rtc_gpio_err != ESP_OK) {
        restore_main_adc();
        return rtc_gpio_err;
    }
    esp_err_t err = rtc_gpio_set_direction(BOARD_LIGHT_SENSOR_POWER_GPIO,
                                           RTC_GPIO_MODE_OUTPUT_ONLY);
    if (err == ESP_OK) {
        err = rtc_gpio_set_level(BOARD_LIGHT_SENSOR_POWER_GPIO, 0);
    }
    if (err != ESP_OK) {
        (void)rtc_gpio_deinit(BOARD_LIGHT_SENSOR_POWER_GPIO);
        restore_main_adc();
        return err;
    }

    const ulp_adc_cfg_t adc_config = {
        .adc_n = ADC_UNIT_1,
        .channel = BOARD_LIGHT_SENSOR_ADC_CHANNEL,
        .atten = ULP_LIGHT_ADC_ATTEN,
        .width = ADC_BITWIDTH_12,
        .ulp_mode = ADC_ULP_MODE_RISCV,
    };
    err = ulp_adc_init(&adc_config);
    if (err != ESP_OK) {
        (void)rtc_gpio_deinit(BOARD_LIGHT_SENSOR_POWER_GPIO);
        restore_main_adc();
        return err;
    }
    s_ulp_adc_initialized = true;

    /* Both symbols delimit the same linker-embedded ULP image. */
    err =
        ulp_riscv_load_binary(ulp_shower_light_bin_start,
                              (size_t)((uintptr_t)ulp_shower_light_bin_end -
                                       (uintptr_t)ulp_shower_light_bin_start));
    if (err != ESP_OK) {
        release_ulp_adc();
        (void)rtc_gpio_deinit(BOARD_LIGHT_SENSOR_POWER_GPIO);
        restore_main_adc();
        return err;
    }

    const uint32_t low_endpoint =
        light_off_raw < light_on_raw ? light_off_raw : light_on_raw;
    const uint32_t high_endpoint =
        light_off_raw > light_on_raw ? light_off_raw : light_on_raw;
    const uint32_t span = high_endpoint - low_endpoint;
    const uint32_t midpoint = (low_endpoint + high_endpoint) / 2U;
    const uint32_t low_threshold =
        low_endpoint + (span * (50U - hysteresis_percent) + 50U) / 100U;
    const uint32_t high_threshold =
        low_endpoint + (span * (50U + hysteresis_percent) + 50U) / 100U;

    const bool light_on_when_high = light_on_raw > light_off_raw;
    ulp_light_low_threshold = low_threshold;
    ulp_light_high_threshold = high_threshold;
    ulp_light_on_when_high = light_on_when_high ? 1U : 0U;
    /* ULP runs once immediately on start; defer its first sample to the timer.
     */
    ulp_light_initial_run_pending = 1U;
    ulp_light_state =
        initial_light_state_valid
            ? (initial_light_on ? 1U : 0U)
            : (light_on_when_high ? (initial_raw > midpoint ? 1U : 0U)
                                  : (initial_raw < midpoint ? 1U : 0U));
    ulp_light_last_raw = initial_raw;

    err = ulp_set_wakeup_period(0, sample_period_us);
    if (err != ESP_OK) {
        release_ulp_adc();
        (void)rtc_gpio_deinit(BOARD_LIGHT_SENSOR_POWER_GPIO);
        restore_main_adc();
        return err;
    }
    err = ulp_riscv_run();
    if (err != ESP_OK) {
        release_ulp_adc();
        (void)rtc_gpio_deinit(BOARD_LIGHT_SENSOR_POWER_GPIO);
        restore_main_adc();
        return err;
    }

    const uint32_t timer_cycles = REG_GET_FIELD(
        RTC_CNTL_ULP_CP_TIMER_1_REG, RTC_CNTL_ULP_CP_TIMER_SLP_CYCLE);
    const uint32_t slow_clk_period = rtc_clk_cal(CLK_CAL_RTC_SLOW, 100);
    const uint64_t timer_period_us =
        rtc_time_slowclk_to_us(timer_cycles, slow_clk_period);
    ESP_LOGI(TAG,
             "ULP light monitor armed: off=%u on=%u hysteresis=%u%% "
             "thresholds=[%" PRIu32 ", %" PRIu32
             "], initial=%u (%s), requested=%u ms, timer=%" PRIu64
             " ms (%" PRIu32 " RTC ticks)",
             (unsigned)light_off_raw, (unsigned)light_on_raw,
             (unsigned)hysteresis_percent, (uint32_t)ulp_light_low_threshold,
             (uint32_t)ulp_light_high_threshold, (unsigned)initial_raw,
             ulp_light_state != 0U ? "on" : "off", sample_period_us / 1000U,
             timer_period_us / 1000U, timer_cycles);
    return ESP_OK;
}

void low_power_stop_light_monitor(void)
{
    ulp_riscv_halt();
    release_ulp_adc();
    (void)rtc_gpio_set_level(BOARD_LIGHT_SENSOR_POWER_GPIO, 0);
    (void)rtc_gpio_deinit(BOARD_LIGHT_SENSOR_POWER_GPIO);
    restore_main_adc();
}

static esp_err_t prepare_deep_sleep(bool enable_light_wake)
{
    const uint64_t button_mask = 1ULL << BOARD_BUTTON_POWER_GPIO;

    /* Drop automatic light sleep's timer and GPIO wake sources. Both modes
     * wake on PWR, but only standby should wake on a light reading. */
    esp_err_t err = esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (err != ESP_OK)
        return err;

    err = rtc_gpio_init(BOARD_BUTTON_POWER_GPIO);
    if (err != ESP_OK)
        return err;
    err = rtc_gpio_set_direction(BOARD_BUTTON_POWER_GPIO,
                                 RTC_GPIO_MODE_INPUT_ONLY);
    if (err != ESP_OK)
        return err;
    err = rtc_gpio_pullup_en(BOARD_BUTTON_POWER_GPIO);
    if (err != ESP_OK)
        return err;
    err = rtc_gpio_pulldown_dis(BOARD_BUTTON_POWER_GPIO);
    if (err != ESP_OK)
        return err;

    err = esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    if (err != ESP_OK)
        return err;
    if (enable_light_wake) {
        err = esp_sleep_enable_ulp_wakeup();
        if (err != ESP_OK)
            return err;
    }
    err = esp_sleep_enable_ext1_wakeup_io(button_mask, ESP_EXT1_WAKEUP_ANY_LOW);
    if (err != ESP_OK)
        return err;

#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    err = audio_service_power_down();
    if (err != ESP_OK)
        return err;
#endif

    err = gpio_set_level(BOARD_AWAKE_LED_GPIO, 1);
    if (err != ESP_OK)
        return err;
    err = gpio_hold_en(BOARD_AWAKE_LED_GPIO);
    if (err != ESP_OK) {
        (void)gpio_set_level(BOARD_AWAKE_LED_GPIO, 0);
        return err;
    }

    /* The application has finished all I2C work. On modified boards, the
     * existing resistors now pull the bus low from a retained GPIO supply. */
    err = board_i2c_prepare_standby();
    if (err != ESP_OK) {
        (void)gpio_hold_dis(BOARD_AWAKE_LED_GPIO);
        (void)gpio_set_level(BOARD_AWAKE_LED_GPIO, 0);
        return err;
    }

    gpio_deep_sleep_hold_en();
    return ESP_OK;
}

esp_err_t low_power_enter_light_standby(void)
{
    const esp_err_t err = prepare_deep_sleep(true);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG,
             "Entering deep sleep; GPIO%d awake LED off, ULP watches "
             "ADC1_CH%d and PWR/GPIO%d is the button wake source",
             (int)BOARD_AWAKE_LED_GPIO, (int)BOARD_LIGHT_SENSOR_ADC_CHANNEL,
             (int)BOARD_BUTTON_POWER_GPIO);
    esp_deep_sleep_start();
}

esp_err_t low_power_shutdown(void)
{
    const esp_err_t err = prepare_deep_sleep(false);
    if (err != ESP_OK) {
        return err;
    }

    ESP_LOGI(TAG,
             "Releasing battery latch; PWR wake only if USB supplies power");
    const esp_err_t release_err = low_power_release_battery_latch();
    if (release_err != ESP_OK) {
        return release_err;
    }
    /* USB can supply VSYS independently of BAT_Control. */
    esp_deep_sleep_start();
}

void low_power_get_light_state(low_power_light_state_t *state)
{
    if (state != NULL) {
        state->last_raw = (uint16_t)ulp_light_last_raw;
        state->light_on = ulp_light_state != 0U;
    }
}
