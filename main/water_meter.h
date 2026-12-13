#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define WATER_METER_HOST_SIZE 128
#define WATER_METER_TOPIC_SIZE 192
#define WATER_METER_USERNAME_SIZE 64
#define WATER_METER_PASSWORD_SIZE 64
#define WATER_METER_VALUE_KEY_SIZE 48
#define WATER_METER_SESSION_TOPIC_SIZE 192
#define WATER_METER_HA_DEVICE_NAME_SIZE 48
#define WATER_METER_DEFAULT_HOST "homeassistant.local"
#define WATER_METER_DEFAULT_PORT 1883U

typedef enum {
    WATER_METER_UNIT_LITRES = 0,
    WATER_METER_UNIT_CUBIC_METRES = 1,
} water_meter_unit_t;

typedef struct {
    char host[WATER_METER_HOST_SIZE];
    uint16_t port;
    char topic[WATER_METER_TOPIC_SIZE];
    char username[WATER_METER_USERNAME_SIZE];
    char password[WATER_METER_PASSWORD_SIZE];
    char value_key[WATER_METER_VALUE_KEY_SIZE];
    char session_topic[WATER_METER_SESSION_TOPIC_SIZE];
    char ha_device_name[WATER_METER_HA_DEVICE_NAME_SIZE];
    water_meter_unit_t configured_unit;
} water_meter_config_t;

typedef struct {
    uint32_t litres; /* Completed session volume, rounded to whole litres. */
    uint32_t duration_seconds;
    bool temperature_valid;
    float temperature_c;
    bool humidity_valid;
    float humidity_percent;
    bool battery_percent_valid;
    uint8_t battery_percent;
    bool wifi_rssi_valid;
    int8_t wifi_rssi_dbm;
} water_meter_session_metrics_t;

typedef struct {
    bool configured;
    bool connected;
    bool subscribed;
    bool have_reading;
    uint32_t reading_sequence;
    double
        total_litres; /* Keep source fractions for session delta calculation. */
    uint32_t reading_age_seconds;
    char last_error[32];
} water_meter_status_t;

typedef void (*water_meter_reading_callback_t)(void *context);

/** Load saved settings and create the MQTT worker, waiting for network startup.
 *  Initialize NVS first and call once on the application task. Call
 *  water_meter_start() after starting Wi-Fi.
 */
esp_err_t water_meter_init(void);

/** Monitor Wi-Fi and start MQTT when the station has an IP address.
 *  Call after init and Wi-Fi startup on the application task. Checks current
 *  connectivity and registers event handlers for the application lifetime.
 *  Repeated calls are safe. Returns event-registration errors to the caller.
 */
esp_err_t water_meter_start(void);

/** Validate and commit settings, then reconnect asynchronously. Requires init.
 *  A failed commit leaves the active configuration unchanged.
 */
esp_err_t water_meter_save_config(const water_meter_config_t *config);

/** Queue current Home Assistant discovery when connected, using the current
 *  location for the default name. Safe before init or while disconnected;
 *  a later connection publishes the latest name. Does not reconnect MQTT or
 *  clear meter readings. Call from the settings task, outside MQTT callbacks.
 */
void water_meter_refresh_discovery(void);

/** Register a callback after a complete reading is stored. NULL unregisters.
 *  Runs in MQTT context: notify the application task without blocking.
 */
esp_err_t
water_meter_set_reading_callback(water_meter_reading_callback_t callback,
                                 void *context);

/** Persist and publish the latest session summary; waits briefly for MQTT
 *  PUBACK. Requires init. A publish failure may follow successful persistence.
 */
esp_err_t water_meter_publish_session_metrics(
    const water_meter_session_metrics_t *metrics);

/** Copy a configuration snapshot. Before init or for NULL, leaves output alone.
 */
void water_meter_get_config(water_meter_config_t *config);
/** Copy a status snapshot, with the same output rules as get_config(). */
void water_meter_get_status(water_meter_status_t *status);
