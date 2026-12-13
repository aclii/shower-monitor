#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

/** Setup AP IPv4 address and the portal URI derived from it. */
#define WIFI_SETUP_AP_IPV4 "192.168.4.1"
#define WIFI_SETUP_PORTAL_URI "http://" WIFI_SETUP_AP_IPV4 "/"

typedef struct {
    bool setup_ap_active;
    bool station_connected;
    bool ssid_set;
    bool password_set;
    char station_ip[16];
} wifi_setup_status_t;

typedef enum {
    WIFI_SETUP_POWER_MODE_RESPONSIVE = 0,
    WIFI_SETUP_POWER_MODE_LOW_POWER,
} wifi_setup_power_mode_t;

/* Start setup AP or join saved Wi-Fi using the selected station power mode. */
esp_err_t wifi_setup_start(bool force_setup_ap,
                           wifi_setup_power_mode_t power_mode,
                           const char *device_name, bool *setup_mode,
                           char *setup_ssid, size_t setup_ssid_size,
                           char *setup_password, size_t setup_password_size);

/** Save changed home Wi-Fi credentials and begin a station connection attempt.
 *  Empty fields retain saved values; clear_password explicitly selects an open
 *  network. Unchanged credentials preserve an enabled station's connection.
 *  Requires wifi_setup_start(). Invalid credentials leave saved settings
 * intact.
 */
esp_err_t wifi_setup_save_home_credentials(const char *ssid,
                                           const char *password,
                                           bool clear_password);

/** Update the station DHCP hostname without disconnecting Wi-Fi. Requires
 *  startup; the router sees the new name on a later DHCP connection or restart.
 *  Pass the resolved device name, including its default location suffix.
 */
esp_err_t wifi_setup_set_device_name(const char *device_name);

/** Disable the setup AP and enable station power saving for active mode.
 *  Preserve an existing home connection, or start one using saved credentials.
 *  With no saved credentials, disable both Wi-Fi interfaces. Call from the
 *  application task after stopping captive DNS. HTTP may remain running for
 *  home Wi-Fi access. Repeated calls are safe. On failure the setup AP remains
 *  available so captive DNS can be restored.
 */
esp_err_t wifi_setup_finish_setup(void);

/** Copy AP/station status and saved credential presence, without exposing
 * values. NULL is ignored; fields may change during network events, so callers
 * must not use this snapshot for synchronization.
 */
void wifi_setup_get_status(wifi_setup_status_t *status);
