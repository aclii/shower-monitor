#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/** Assert the battery power latch and keep it active during automatic light
 *  sleep. Call immediately after releasing deep-sleep GPIO holds, before other
 *  peripheral initialization. Returns the first GPIO error to the caller.
 */
esp_err_t low_power_init_battery_latch(void);

/* Keep the board's active-low LED on while the main application is awake. */
esp_err_t low_power_init_awake_indicator(void);

/* Start the light-gate ULP with calibrated thresholds, hysteresis, and
 * interval. */
/* Preserve the previous hysteresis state when initial_light_state_valid is
 * true. */
esp_err_t low_power_start_light_monitor(
    uint16_t light_off_raw, uint16_t light_on_raw, uint16_t initial_raw,
    bool initial_light_state_valid, bool initial_light_on,
    uint32_t wake_interval_seconds, uint8_t hysteresis_percent);

/* Stop the ULP and release its ADC/GPIO resources before normal operation. */
void low_power_stop_light_monitor(void);

/* Enter deep sleep with ULP sampling and only the PWR button as button wake. */
esp_err_t low_power_enter_light_standby(void);

typedef struct {
    uint16_t last_raw;
    bool light_on;
} low_power_light_state_t;

/* Read the light state needed to preserve hysteresis when re-arming the ULP. */
void low_power_get_light_state(low_power_light_state_t *state);
