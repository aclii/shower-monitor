#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define LIGHT_SENSOR_WAKE_INTERVAL_MIN_SECONDS 10U
#define LIGHT_SENSOR_WAKE_INTERVAL_DEFAULT_SECONDS 30U
#define LIGHT_SENSOR_WAKE_INTERVAL_MAX_SECONDS 3600U
#define LIGHT_SENSOR_HYSTERESIS_MIN_PERCENT 5U
#define LIGHT_SENSOR_HYSTERESIS_DEFAULT_PERCENT 15U
#define LIGHT_SENSOR_HYSTERESIS_MAX_PERCENT 50U

typedef struct {
    uint16_t average_raw;
    uint16_t minimum_raw;
    uint16_t maximum_raw;
    bool light_state_valid;
    bool light_on;
} light_sensor_reading_t;

typedef struct {
    bool configured;
    uint16_t light_off_threshold_raw;
    uint16_t light_on_threshold_raw;
    uint32_t wake_interval_seconds;
    uint8_t hysteresis_percent;
} light_sensor_config_t;

/** Configure the switched divider and load saved settings after NVS init.
 *  Leaves the divider unpowered. Repeated calls are safe.
 */
esp_err_t light_sensor_init(void);

/** Power the divider briefly, average ADC1 samples, then switch it off.
 *  Requires init; serializes measurements and configuration with a mutex.
 *  Output is updated only when the full measurement succeeds. With calibration,
 *  light_state_valid is true and light_on follows the standby thresholds and
 *  hysteresis, retaining state between reads. The first reading uses the
 *  calibrated midpoint; changing endpoints or hysteresis resets that state.
 *  Without calibration, light_state_valid is false.
 */
esp_err_t light_sensor_read(light_sensor_reading_t *reading);

/** Copy NVS-backed thresholds and wake interval. Requires init and valid
 * output. Missing calibration is reported through configured=false.
 */
esp_err_t light_sensor_get_config(light_sensor_config_t *config);

/** Validate and commit thresholds, hysteresis, and ULP interval, then update
 *  the cached configuration. Requires init; a failed commit keeps prior values.
 */
esp_err_t light_sensor_set_config(uint16_t light_off_raw, uint16_t light_on_raw,
                                  uint8_t hysteresis_percent,
                                  uint32_t wake_interval_seconds);
