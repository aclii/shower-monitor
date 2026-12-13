#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define BEEP_AFTER_LITRES_MAX 1000000U
#define BEEP_COUNT_MIN 1U
#define BEEP_COUNT_MAX 5U
#define BEEP_VOLUME_MAX 100U

typedef struct {
    uint32_t after_litres; /* 0 disables volume-based reminders. */
    uint8_t count;
    uint8_t volume; /* 0-100 percent. */
    bool session_start_chime_enabled;
    bool session_end_chime_enabled;
} beep_config_t;

/** Load saved settings or defaults. Call after NVS initialization. */
esp_err_t beep_config_init(void);
/** Copy the active settings; requires a successful init. */
esp_err_t beep_config_get(beep_config_t *config);
/** Validate, commit, then publish new settings to readers. */
esp_err_t beep_config_save(const beep_config_t *config);
