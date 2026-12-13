#pragma once

#include <stddef.h>

#include "esp_err.h"

/* The product name, separator, and location fit the existing HA name limit. */
#define DEVICE_LOCATION_SIZE 31U
#define DEVICE_NAME_SIZE 48U
#define DEVICE_HOSTNAME_SIZE 33U

typedef struct {
    char location[DEVICE_LOCATION_SIZE];
} device_config_t;

/** Load the optional location after NVS initialization. Missing or invalid
 *  records use an empty location. Call once before starting network services.
 */
esp_err_t device_config_init(void);
/** Copy a configuration snapshot. Requires init and a non-NULL output. */
esp_err_t device_config_get(device_config_t *config);
/** Trim surrounding spaces, validate UTF-8 text, and persist before publishing.
 *  An empty location clears the label. Requires init; failures preserve the
 *  active configuration. Unchanged values do not write flash.
 */
esp_err_t device_config_save(const device_config_t *config);
/** Resolve an explicit name, or the product name with the saved location.
 *  NULL/empty overrides use the default. Requires init; output includes NUL
 *  and must fit in capacity. Does not change the saved Home Assistant name.
 */
esp_err_t device_config_get_name(const char *override, char *name,
                                 size_t capacity);
/** Make one lowercase ASCII DHCP label, with punctuation collapsed to hyphens.
 *  Truncates to 32 characters, matching the station hostname limit. Empty or
 *  non-ASCII-only names use the product hostname. No initialization required.
 *  Output capacity must be at least DEVICE_HOSTNAME_SIZE.
 */
esp_err_t device_config_format_hostname(const char *name, char *hostname,
                                        size_t capacity);
