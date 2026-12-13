#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/** Register the PCF85063 on the shared bus. Call with the audio rail enabled.
 *  All operations except the internal SNTP callback run on the application
 * task.
 */
esp_err_t clock_service_init(i2c_master_bus_handle_t bus);
/** Seed system UTC from a valid hardware clock. Rail must be enabled. */
void clock_service_seed_system_time(void);
/** Format hardware UTC in the selected timezone. Rail must be enabled.
 *  Returns false and writes a displayable status if the clock is unavailable.
 */
bool clock_service_format(char *output, size_t output_size);
/** Start SNTP once; notify this task when hardware RTC needs an update. */
void clock_service_start_sync(TaskHandle_t notify_task);
/** Apply pending SNTP time to RTC, temporarily enabling its shared rail. */
void clock_service_poll(void);
