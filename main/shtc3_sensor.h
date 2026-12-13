#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"

typedef struct {
    float temperature_c;
    float relative_humidity_percent;
} shtc3_reading_t;

/** Probe and attach the SHTC3 to the caller-owned shared I2C bus.
 *  Initialize once before reads; the bus must outlive this module.
 */
esp_err_t shtc3_sensor_init(i2c_master_bus_handle_t bus);
/** Perform a blocking measurement with CRC validation, then return to sleep.
 *  Serialize calls on the application task. Returns ESP_ERR_INVALID_STATE
 *  before init and propagates I2C/CRC errors. A sleep-command failure may be
 *  returned after the output has received a valid measurement.
 */
esp_err_t shtc3_sensor_read(shtc3_reading_t *reading);
/** Enable the shared audio rail, wait for settling, measure, then disable it.
 *  Call on the application task after init, serialized with audio and RTC work.
 *  Return power-on or measurement errors; rail shutdown errors are logged.
 */
esp_err_t shtc3_sensor_read_powered(shtc3_reading_t *reading);
