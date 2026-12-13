#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "esp_err.h"

typedef enum {
    TIMEZONE_CONFIG_UTC = 0,
    TIMEZONE_CONFIG_UK,
    TIMEZONE_CONFIG_CENTRAL_EUROPE,
    TIMEZONE_CONFIG_EASTERN_EUROPE,
    TIMEZONE_CONFIG_US_EASTERN,
    TIMEZONE_CONFIG_US_CENTRAL,
    TIMEZONE_CONFIG_US_MOUNTAIN,
    TIMEZONE_CONFIG_US_PACIFIC,
    TIMEZONE_CONFIG_AUSTRALIA_EASTERN,
    TIMEZONE_CONFIG_NEW_ZEALAND,
    TIMEZONE_CONFIG_INDIA,
    TIMEZONE_CONFIG_JAPAN,
    TIMEZONE_CONFIG_ZONE_COUNT,
} timezone_config_zone_t;

/** Load saved zone, or UK by default, and apply it to the C runtime. */
esp_err_t timezone_config_init(void);
/** Copy the active zone; requires a successful init. */
esp_err_t timezone_config_get(timezone_config_zone_t *zone);
/** Apply and persist a zone; restore the previous zone if persistence fails. */
esp_err_t timezone_config_save(timezone_config_zone_t zone);
/** Static display name, or "Unknown" for an invalid zone. */
const char *timezone_config_zone_name(timezone_config_zone_t zone);
/** Format in the active local zone as "DD Mon YYYY  HH:MM".
 *  Requires init. Returns false on invalid output or insufficient space.
 */
bool timezone_config_format_datetime(time_t timestamp, char *output,
                                     size_t output_size);
/** Format as "DD Mon HH:MM", with the same requirements as the long form. */
bool timezone_config_format_short_datetime(time_t timestamp, char *output,
                                           size_t output_size);
