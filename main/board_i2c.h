#pragma once

#include "driver/i2c_master.h"
#include "esp_err.h"

/** Board device addresses in 7-bit format for ESP-IDF I2C bus APIs. */
#define BOARD_ES8311_I2C_ADDRESS 0x18U
#define BOARD_PCF85063_I2C_ADDRESS 0x51U
#define BOARD_SHTC3_I2C_ADDRESS 0x70U

/** esp_codec_dev expects the ES8311 address in shifted 8-bit format. */
#define BOARD_ES8311_I2C_ADDRESS_8BIT (BOARD_ES8311_I2C_ADDRESS << 1)

/** Enable the optional pull-up supply without starting any I2C traffic.
 *  Call after active_power_init() with the bus idle. Repeated calls are safe.
 *  Returns the GPIO error on failure. Unmodified boards require no action.
 */
esp_err_t board_i2c_enable_pullups(void);

/** Create the shared I2C0 bus and probe the expected board devices.
 *  Call from the application task after enabling the audio power rail.
 *  Repeated calls reuse the bus and skip probing. Bus creation errors are
 *  returned; missing devices are logged without failing initialization.
 *  With switched pull-ups enabled, requires active_power_init() first and
 *  restores the GPIO supply high before any bus operation, including on reuse.
 */
esp_err_t board_i2c_init(void);

/** Prepare the optional GPIO-powered pull-ups for deep sleep.
 *  Call on the application task after all I2C operations finish. Requires
 *  successful initialization. With switched pull-ups enabled, holds their
 *  supply low; the sleep owner must enable global GPIO deep-sleep hold.
 *  Returns GPIO errors and attempts to restore the awake state on failure.
 *  Call board_i2c_init() before resuming I2C use. Unmodified boards need no
 *  pull-up transition. Repeated calls are safe.
 */
esp_err_t board_i2c_prepare_standby(void);

/** Borrow the shared bus, or return NULL before successful initialization.
 *  The module owns the bus for the application lifetime; callers must not
 *  delete it. Pass the handle to device drivers after board_i2c_init().
 */
i2c_master_bus_handle_t board_i2c_get_bus(void);
