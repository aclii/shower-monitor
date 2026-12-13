#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/** Initialize ADC, voltage calibration, and saved user gain before use.
 *  Repeated calls are safe. GPIO17 is the board power latch, not a divider
 * switch.
 */
esp_err_t battery_monitor_init(void);

/** Return the average battery voltage in mV, with or without saved correction.
 *  Requires init and a non-NULL output; propagates ADC errors.
 */
esp_err_t battery_monitor_read_voltage_mv(bool apply_user_gain,
                                          uint32_t *voltage_mv);

/** Sample and log uncorrected/corrected voltage and the current user gain.
 *  Requires init. Blocks for ADC averaging; logs any measurement failure.
 */
void battery_monitor_log_diagnostics(void);

/** Return a rough state-of-charge estimate for a single-cell Li-ion battery. */
uint8_t battery_monitor_estimate_percent(uint32_t voltage_mv);

/** Sample a fresh uncorrected voltage and persist a one-point gain to NVS.
 *  Requires init. Optional outputs are updated only after successful commit.
 */
esp_err_t battery_monitor_calibrate(uint32_t meter_voltage_mv,
                                    uint32_t *measured_voltage_mv,
                                    uint32_t *corrected_voltage_mv,
                                    uint32_t *gain_ppm);

/** Persist the default 1.0 gain; retain the active gain if the commit fails. */
esp_err_t battery_monitor_reset_calibration(void);

/** Current user correction in parts per million; 1000000 means unity gain. */
uint32_t battery_monitor_get_gain_ppm(void);
