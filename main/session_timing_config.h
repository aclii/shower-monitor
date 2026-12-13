#pragma once

#include <stdint.h>

#include "esp_err.h"

#define SESSION_METER_CHECK_INTERVAL_MIN_SECONDS 1U
#define SESSION_METER_CHECK_INTERVAL_MAX_SECONDS 60U
#define SESSION_METER_CHECK_INTERVAL_DEFAULT_SECONDS 15U
#define SESSION_SOUND_CHECK_INTERVAL_MIN_SECONDS 2U
#define SESSION_SOUND_CHECK_INTERVAL_MAX_SECONDS 60U
#define SESSION_SOUND_CHECK_INTERVAL_DEFAULT_SECONDS 15U
#define SESSION_QUIET_CHECKS_MIN 1U
#define SESSION_QUIET_CHECKS_MAX 10U
#define SESSION_QUIET_CHECKS_DEFAULT 4U
#define SESSION_METER_IDLE_TIMEOUT_MIN_SECONDS 10U
#define SESSION_METER_IDLE_TIMEOUT_MAX_SECONDS 3600U
#define SESSION_METER_IDLE_TIMEOUT_DEFAULT_SECONDS 60U

typedef struct {
    uint32_t meter_check_interval_seconds;
    uint32_t sound_check_interval_seconds;
    uint32_t quiet_checks_to_end;
    uint32_t meter_idle_timeout_seconds;
} session_timing_config_t;

/** Load saved timing or defaults. Call after NVS initialization. */
esp_err_t session_timing_config_init(void);
/** Copy current timing; requires a successful init. */
esp_err_t session_timing_config_get(session_timing_config_t *config);
/** Copy factory defaults without reading NVS; initialization is not required.
 */
esp_err_t session_timing_config_get_defaults(session_timing_config_t *config);
/** Validate, commit, then publish new timing to readers. */
esp_err_t session_timing_config_save(const session_timing_config_t *config);
