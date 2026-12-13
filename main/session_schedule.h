#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

/** Application-owned periodic deadlines. No tasks, callbacks, or I/O. */
typedef struct {
    TickType_t meter_interval;
    TickType_t sound_interval;
    TickType_t next_meter_check_at;
    TickType_t next_sound_check_at;
} session_schedule_t;

typedef struct {
    bool meter_check;
    bool sound_check;
} session_schedule_due_t;

/** Start both periods from now. Intervals must be in [1, INT32_MAX] ticks.
 *  Invalid arguments leave the schedule unchanged. Serialize all access on
 *  the application task; initialize before polling or reading deadlines.
 */
esp_err_t session_schedule_init(session_schedule_t *schedule, TickType_t now,
                                TickType_t meter_interval,
                                TickType_t sound_interval);

/** Consume due checks and advance along the original cadence, skipping missed
 *  periods without requesting catch-up work. Extra polls do not shift
 * deadlines. While sound is paused, defer it by one interval; meter checks
 * continue. Poll at least once per INT32_MAX ticks. NULL returns no checks.
 */
session_schedule_due_t session_schedule_poll(session_schedule_t *schedule,
                                             TickType_t now, bool sound_paused);
