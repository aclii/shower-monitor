#include <stdint.h>

#include "board_pins.h"
#include "ulp_riscv_adc_ulp_core.h"
#include "ulp_riscv_gpio.h"
#include "ulp_riscv_utils.h"

#define LIGHT_SETTLE_US 20000U
#define LIGHT_SAMPLE_INTERVAL_US 2000U
#define LIGHT_SAMPLES 8U

/* These globals are shared with the HP application through RTC slow memory. */
volatile uint32_t light_low_threshold;
volatile uint32_t light_high_threshold;
volatile uint32_t light_on_when_high;
volatile uint32_t light_state;
volatile uint32_t light_initial_run_pending;
volatile uint32_t light_last_raw;

int main(void)
{
    /* Defer the immediate startup invocation to the configured timer. */
    if (light_initial_run_pending != 0U) {
        light_initial_run_pending = 0U;
        return 0;
    }

    ulp_riscv_gpio_init(BOARD_LIGHT_SENSOR_POWER_GPIO);
    ulp_riscv_gpio_output_enable(BOARD_LIGHT_SENSOR_POWER_GPIO);
    ulp_riscv_gpio_output_level(BOARD_LIGHT_SENSOR_POWER_GPIO, 1U);
    ulp_riscv_delay_us(LIGHT_SETTLE_US);

    /* Discard the first conversion after switching the divider on. */
    (void)ulp_riscv_adc_read_channel(ADC_UNIT_1,
                                     BOARD_LIGHT_SENSOR_ADC_CHANNEL);
    ulp_riscv_delay_us(LIGHT_SAMPLE_INTERVAL_US);

    uint32_t sum = 0U;
    uint32_t valid_samples = 0U;
    for (uint32_t index = 0U; index < LIGHT_SAMPLES; ++index) {
        const int32_t raw = ulp_riscv_adc_read_channel(
            ADC_UNIT_1, BOARD_LIGHT_SENSOR_ADC_CHANNEL);
        if (raw >= 0 && raw <= 4095) {
            sum += (uint32_t)raw;
            ++valid_samples;
        }
        if (index + 1U < LIGHT_SAMPLES) {
            ulp_riscv_delay_us(LIGHT_SAMPLE_INTERVAL_US);
        }
    }
    ulp_riscv_gpio_output_level(BOARD_LIGHT_SENSOR_POWER_GPIO, 0U);

    if (valid_samples == 0U) {
        return 0;
    }

    const uint32_t raw = (sum + valid_samples / 2U) / valid_samples;
    light_last_raw = raw;

    uint32_t light_on = 0U;
    if (light_on_when_high != 0U) {
        if (light_state != 0U) {
            light_on = raw > light_low_threshold;
        } else {
            light_on = raw >= light_high_threshold;
        }
    } else if (light_state != 0U) {
        light_on = raw < light_high_threshold;
    } else {
        light_on = raw <= light_low_threshold;
    }

    if (light_on != 0U) {
        light_state = 1U;
        ulp_riscv_wakeup_main_processor();
    } else {
        light_state = 0U;
    }
    return 0;
}
