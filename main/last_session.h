#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/** Last completed shower. Missing or invalid optional fields are cleared. */
typedef struct {
    uint64_t epoch_seconds;
    uint32_t litres;
    uint32_t duration_seconds;
    bool valid;
    bool time_valid;
    bool duration_valid;
} last_session_t;

/** Read the last session. Clears output first, including on read failures.
 *  An absent record returns ESP_OK with valid=false. */
esp_err_t last_session_load(last_session_t *session);

/** Persist a completed session in whole litres, using a valid current clock.
 *  The output is updated only after the NVS commit succeeds.
 */
esp_err_t last_session_save(uint32_t litres, uint32_t duration_seconds,
                            last_session_t *session);
