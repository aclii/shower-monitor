#include "water_meter.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "app_identity.h"
#include "device_config.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "water_meter";

#define WATER_METER_NVS_NAMESPACE "water_meter"
#define WATER_METER_PAYLOAD_SIZE 1024
#define WATER_METER_RETRY_MS 5000
#define WATER_METER_START_TASK_STACK 6144
#define WATER_METER_SESSION_STATE_SIZE 512
#define WATER_METER_PUBLISH_ACK_TIMEOUT_MS 5000
#define WATER_METER_PUBLISH_ACK_BIT BIT0
#define WATER_METER_HA_DISCOVERY_PREFIX "homeassistant"
#define WATER_METER_HA_DISCOVERY_PAYLOAD_SIZE 1200U

_Static_assert(WATER_METER_HA_DEVICE_NAME_SIZE >= DEVICE_NAME_SIZE,
               "Home Assistant must fit the default location-based name");

static water_meter_config_t s_config;
static water_meter_status_t s_status;
static SemaphoreHandle_t s_state_mutex;
static SemaphoreHandle_t s_reconfigure_mutex;
static TaskHandle_t s_start_task;
static EventGroupHandle_t s_publish_events;
static esp_mqtt_client_handle_t s_client;
static char s_payload[WATER_METER_PAYLOAD_SIZE + 1];
static char s_session_state[WATER_METER_SESSION_STATE_SIZE];
static size_t s_payload_received;
static size_t s_payload_expected;
static bool s_payload_active;
static bool s_network_ready;
static bool s_network_events_registered;
static bool s_initialized;
static uint32_t s_last_reading_ms;
static uint32_t s_reading_sequence;
static water_meter_reading_callback_t s_reading_callback;
static void *s_reading_callback_context;
static int s_waiting_publish_message_id = -1;
static int s_last_published_message_id = -1;

static void set_error(const char *error)
{
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    strlcpy(s_status.last_error, error, sizeof(s_status.last_error));
    xSemaphoreGive(s_state_mutex);
}

static bool valid_host(const char *host)
{
    if (host == NULL || host[0] == '\0' ||
        strlen(host) >= WATER_METER_HOST_SIZE) {
        return false;
    }
    for (const unsigned char *cursor = (const unsigned char *)host;
         *cursor != '\0'; ++cursor) {
        if (!isalnum(*cursor) && *cursor != '.' && *cursor != '-' &&
            *cursor != ':' && *cursor != '[' && *cursor != ']') {
            return false;
        }
    }
    return true;
}

static bool valid_topic(const char *topic)
{
    if (topic == NULL || topic[0] == '\0' ||
        strlen(topic) >= WATER_METER_TOPIC_SIZE) {
        return false;
    }
    for (const unsigned char *cursor = (const unsigned char *)topic;
         *cursor != '\0'; ++cursor) {
        if (iscntrl(*cursor) || isspace(*cursor)) {
            return false;
        }
    }
    return true;
}

static bool valid_publish_topic(const char *topic)
{
    return valid_topic(topic) && strchr(topic, '+') == NULL &&
           strchr(topic, '#') == NULL;
}

static bool valid_value_key(const char *key)
{
    if (key == NULL || strnlen(key, WATER_METER_VALUE_KEY_SIZE) >=
                           WATER_METER_VALUE_KEY_SIZE) {
        return false;
    }
    for (const unsigned char *cursor = (const unsigned char *)key;
         *cursor != '\0'; ++cursor) {
        if (iscntrl(*cursor) || *cursor == '"' || *cursor == '\\') {
            return false;
        }
    }
    return true;
}

static bool valid_ha_device_name(const char *name)
{
    if (name == NULL || strnlen(name, WATER_METER_HA_DEVICE_NAME_SIZE) >=
                            WATER_METER_HA_DEVICE_NAME_SIZE) {
        return false;
    }
    for (const unsigned char *cursor = (const unsigned char *)name;
         *cursor != '\0'; ++cursor) {
        if (iscntrl(*cursor)) {
            return false;
        }
    }
    return true;
}

static esp_err_t validate_config(const water_meter_config_t *config)
{
    if (config == NULL || config->port == 0 ||
        (config->configured_unit != WATER_METER_UNIT_LITRES &&
         config->configured_unit != WATER_METER_UNIT_CUBIC_METRES) ||
        strnlen(config->host, sizeof(config->host)) >= sizeof(config->host) ||
        strnlen(config->topic, sizeof(config->topic)) >=
            sizeof(config->topic) ||
        strnlen(config->username, sizeof(config->username)) >=
            sizeof(config->username) ||
        strnlen(config->password, sizeof(config->password)) >=
            sizeof(config->password) ||
        strnlen(config->value_key, sizeof(config->value_key)) >=
            sizeof(config->value_key) ||
        strnlen(config->session_topic, sizeof(config->session_topic)) >=
            sizeof(config->session_topic) ||
        strnlen(config->ha_device_name, sizeof(config->ha_device_name)) >=
            sizeof(config->ha_device_name)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!valid_value_key(config->value_key) ||
        !valid_ha_device_name(config->ha_device_name)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->session_topic[0] != '\0' &&
        !valid_publish_topic(config->session_topic)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (config->host[0] == '\0') {
        return config->topic[0] == '\0' ? ESP_OK : ESP_ERR_INVALID_ARG;
    }
    if (!valid_host(config->host)) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Keep broker credentials editable before a state topic is selected. */
    if (config->topic[0] == '\0') {
        return ESP_OK;
    }
    return valid_topic(config->topic) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t get_optional_string(nvs_handle_t storage, const char *key,
                                     char *value, size_t value_size)
{
    size_t required = value_size;
    esp_err_t err = nvs_get_str(storage, key, value, &required);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        value[0] = '\0';
        return ESP_OK;
    }
    return err;
}

static esp_err_t load_config(water_meter_config_t *config)
{
    memset(config, 0, sizeof(*config));
    config->port = WATER_METER_DEFAULT_PORT;
    config->configured_unit = WATER_METER_UNIT_LITRES;

    nvs_handle_t storage;
    esp_err_t err = nvs_open(WATER_METER_NVS_NAMESPACE, NVS_READONLY, &storage);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    err = get_optional_string(storage, "host", config->host,
                              sizeof(config->host));
    if (err == ESP_OK) {
        err = nvs_get_u16(storage, "port", &config->port);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            config->port = WATER_METER_DEFAULT_PORT;
            err = ESP_OK;
        }
    }
    if (err == ESP_OK) {
        err = get_optional_string(storage, "topic", config->topic,
                                  sizeof(config->topic));
    }
    if (err == ESP_OK) {
        err = get_optional_string(storage, "value_key", config->value_key,
                                  sizeof(config->value_key));
    }
    if (err == ESP_OK) {
        err =
            get_optional_string(storage, "session_topic", config->session_topic,
                                sizeof(config->session_topic));
    }
    if (err == ESP_OK) {
        err = get_optional_string(storage, "ha_device_name",
                                  config->ha_device_name,
                                  sizeof(config->ha_device_name));
    }
    if (err == ESP_OK) {
        err = get_optional_string(storage, "user", config->username,
                                  sizeof(config->username));
    }
    if (err == ESP_OK) {
        err = get_optional_string(storage, "pass", config->password,
                                  sizeof(config->password));
    }
    if (err == ESP_OK) {
        uint8_t unit = WATER_METER_UNIT_LITRES;
        esp_err_t unit_err = nvs_get_u8(storage, "unit", &unit);
        if (unit_err != ESP_OK && unit_err != ESP_ERR_NVS_NOT_FOUND) {
            err = unit_err;
        } else if (unit <= WATER_METER_UNIT_CUBIC_METRES) {
            config->configured_unit = (water_meter_unit_t)unit;
        }
    }
    nvs_close(storage);
    return err;
}

static esp_err_t persist_config(const water_meter_config_t *config)
{
    nvs_handle_t storage;
    esp_err_t err =
        nvs_open(WATER_METER_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_str(storage, "host", config->host);
    if (err == ESP_OK)
        err = nvs_set_u16(storage, "port", config->port);
    if (err == ESP_OK)
        err = nvs_set_str(storage, "topic", config->topic);
    if (err == ESP_OK)
        err = nvs_set_str(storage, "value_key", config->value_key);
    if (err == ESP_OK)
        err = nvs_set_str(storage, "session_topic", config->session_topic);
    if (err == ESP_OK)
        err = nvs_set_str(storage, "ha_device_name", config->ha_device_name);
    if (err == ESP_OK)
        err = nvs_set_str(storage, "user", config->username);
    if (err == ESP_OK)
        err = nvs_set_str(storage, "pass", config->password);
    if (err == ESP_OK)
        err = nvs_set_u8(storage, "unit", (uint8_t)config->configured_unit);
    if (err == ESP_OK)
        err = nvs_commit(storage);
    nvs_close(storage);
    return err;
}

static void load_saved_session_state(void)
{
    nvs_handle_t storage;
    esp_err_t err = nvs_open(WATER_METER_NVS_NAMESPACE, NVS_READONLY, &storage);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not open saved session metrics: %s",
                 esp_err_to_name(err));
        return;
    }

    size_t required = sizeof(s_session_state);
    err = nvs_get_str(storage, "session_state", s_session_state, &required);
    nvs_close(storage);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        s_session_state[0] = '\0';
        ESP_LOGW(TAG, "Could not load saved session metrics: %s",
                 esp_err_to_name(err));
    }
}

static esp_err_t persist_session_state(const char *state)
{
    nvs_handle_t storage;
    esp_err_t err =
        nvs_open(WATER_METER_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(storage, "session_state", state);
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    return err;
}

static bool format_session_state(const water_meter_session_metrics_t *metrics,
                                 char *state, size_t state_size)
{
    if (metrics == NULL || state == NULL || state_size == 0 ||
        (metrics->temperature_valid && (!isfinite(metrics->temperature_c) ||
                                        metrics->temperature_c < -40.0f ||
                                        metrics->temperature_c > 125.0f)) ||
        (metrics->humidity_valid && (!isfinite(metrics->humidity_percent) ||
                                     metrics->humidity_percent < 0.0f ||
                                     metrics->humidity_percent > 100.0f)) ||
        (metrics->battery_percent_valid && metrics->battery_percent > 100U) ||
        (metrics->wifi_rssi_valid &&
         (metrics->wifi_rssi_dbm < -127 || metrics->wifi_rssi_dbm > 0))) {
        return false;
    }

    char temperature[24] = "null";
    char humidity[24] = "null";
    char battery_percent[8] = "null";
    char wifi_rssi[8] = "null";
    if (metrics->temperature_valid) {
        (void)snprintf(temperature, sizeof(temperature), "%.1f",
                       metrics->temperature_c);
    }
    if (metrics->humidity_valid) {
        (void)snprintf(humidity, sizeof(humidity), "%.1f",
                       metrics->humidity_percent);
    }
    if (metrics->battery_percent_valid) {
        (void)snprintf(battery_percent, sizeof(battery_percent), "%u",
                       (unsigned int)metrics->battery_percent);
    }
    if (metrics->wifi_rssi_valid) {
        (void)snprintf(wifi_rssi, sizeof(wifi_rssi), "%d",
                       (int)metrics->wifi_rssi_dbm);
    }

    const int length =
        snprintf(state, state_size,
                 "{\"litres\":%" PRIu32 ",\"duration_seconds\":%" PRIu32
                 ",\"temperature_c\":%s,\"humidity_percent\":%s,"
                 "\"battery_percent\":%s,\"wifi_rssi_dbm\":%s}",
                 metrics->litres, metrics->duration_seconds, temperature,
                 humidity, battery_percent, wifi_rssi);
    return length >= 0 && (size_t)length < state_size;
}

static bool json_escape_string(const char *input, char *output,
                               size_t output_size)
{
    size_t written = 0;
    for (const unsigned char *cursor = (const unsigned char *)input;
         *cursor != '\0'; ++cursor) {
        if (*cursor == '"' || *cursor == '\\') {
            if (written + 2U >= output_size) {
                return false;
            }
            output[written++] = '\\';
        } else if (*cursor < 0x20U) {
            if (written + 6U >= output_size) {
                return false;
            }
            const int length = snprintf(output + written, output_size - written,
                                        "\\u%04x", (unsigned)*cursor);
            if (length != 6) {
                return false;
            }
            written += 6U;
            continue;
        } else if (written + 1U >= output_size) {
            return false;
        }
        output[written++] = (char)*cursor;
    }
    if (written >= output_size) {
        return false;
    }
    output[written] = '\0';
    return true;
}

typedef struct {
    const char *object_id;
    const char *name;
    const char *value_template;
    const char *unit;
    const char *device_class;
} ha_session_sensor_t;

static const ha_session_sensor_t s_ha_session_sensors[] = {
    {"session_litres", "Last session litres", "{{ value_json.litres }}", "L",
     ""},
    {"session_duration", "Last session duration",
     "{{ value_json.duration_seconds }}", "s", "duration"},
    {"session_temperature", "Last session temperature",
     "{{ value_json.temperature_c if value_json.temperature_c is not none else "
     "'unknown' }}",
     "°C", "temperature"},
    {"session_humidity", "Last session humidity",
     "{{ value_json.humidity_percent if value_json.humidity_percent is not "
     "none else 'unknown' }}",
     "%", "humidity"},
    {"session_battery", "Last session battery charge",
     "{{ value_json.battery_percent if value_json.battery_percent is not none "
     "else 'unknown' }}",
     "%", "battery"},
    {"session_wifi_rssi", "Last session Wi-Fi RSSI",
     "{{ value_json.wifi_rssi_dbm if value_json.wifi_rssi_dbm is not none else "
     "'unknown' }}",
     "dBm", "signal_strength"},
};

static void publish_discovery_configs(esp_mqtt_client_handle_t client,
                                      const char *session_topic,
                                      const char *configured_device_name)
{
    uint8_t mac[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) != ESP_OK) {
        ESP_LOGW(TAG, "Could not read Wi-Fi MAC for MQTT discovery");
        return;
    }

    /* Keep discovery IDs stable across product-name changes. */
    char device_id[40];
    (void)snprintf(device_id, sizeof(device_id),
                   "shower_meter_%02x%02x%02x%02x%02x%02x", mac[0], mac[1],
                   mac[2], mac[3], mac[4], mac[5]);

    char device_name[DEVICE_NAME_SIZE];
    if (device_config_get_name(configured_device_name, device_name,
                               sizeof(device_name)) != ESP_OK) {
        ESP_LOGW(TAG, "Could not resolve Home Assistant device name");
        return;
    }
    if (session_topic[0] != '\0') {
        ESP_LOGI(TAG, "Publishing Home Assistant discovery for '%s' on %s",
                 device_name, session_topic);
    }
    char escaped_device_name[WATER_METER_HA_DEVICE_NAME_SIZE * 2];
    if (!json_escape_string(device_name, escaped_device_name,
                            sizeof(escaped_device_name))) {
        ESP_LOGW(TAG, "Could not encode Home Assistant device name");
        return;
    }

    char escaped_state_topic[WATER_METER_SESSION_TOPIC_SIZE * 2];
    if (session_topic[0] != '\0' &&
        !json_escape_string(session_topic, escaped_state_topic,
                            sizeof(escaped_state_topic))) {
        ESP_LOGW(TAG, "Could not encode MQTT session topic for discovery");
        return;
    }

    char configuration_url_field[sizeof(
        ",\"configuration_url\":\"http://255.255.255.255/\"")] = "";
    esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip_info;
    if (station != NULL && esp_netif_is_netif_up(station) &&
        esp_netif_get_ip_info(station, &ip_info) == ESP_OK &&
        ip_info.ip.addr != 0U) {
        (void)snprintf(configuration_url_field, sizeof(configuration_url_field),
                       ",\"configuration_url\":\"http://" IPSTR "/\"",
                       IP2STR(&ip_info.ip));
    }

    for (size_t index = 0;
         index < sizeof(s_ha_session_sensors) / sizeof(s_ha_session_sensors[0]);
         ++index) {
        const ha_session_sensor_t *sensor = &s_ha_session_sensors[index];
        char discovery_topic[128];
        const int topic_length =
            snprintf(discovery_topic, sizeof(discovery_topic),
                     WATER_METER_HA_DISCOVERY_PREFIX "/sensor/%s/%s/config",
                     device_id, sensor->object_id);
        if (topic_length < 0 ||
            (size_t)topic_length >= sizeof(discovery_topic)) {
            ESP_LOGW(TAG, "MQTT discovery topic is too long");
            continue;
        }

        if (session_topic[0] == '\0') {
            if (esp_mqtt_client_enqueue(client, discovery_topic, NULL, 0, 1, 1,
                                        true) < 0) {
                ESP_LOGW(TAG, "Could not clear MQTT discovery for %s",
                         sensor->object_id);
            }
            continue;
        }

        char device_class_field[48] = "";
        if (sensor->device_class[0] != '\0') {
            const int length =
                snprintf(device_class_field, sizeof(device_class_field),
                         "\"device_class\":\"%s\",", sensor->device_class);
            if (length < 0 || (size_t)length >= sizeof(device_class_field)) {
                ESP_LOGW(TAG, "MQTT device class is too long for %s",
                         sensor->object_id);
                continue;
            }
        }

        char payload[WATER_METER_HA_DISCOVERY_PAYLOAD_SIZE];
        const int payload_length = snprintf(
            payload, sizeof(payload),
            "{\"name\":\"%s\",\"unique_id\":\"%s_%s\","
            "\"state_topic\":\"%s\",\"value_template\":\"%s\","
            "\"unit_of_measurement\":\"%s\",%s"
            "\"state_class\":\"measurement\",\"device\":{"
            "\"identifiers\":[\"%s\"],\"name\":\"%s\","
            "\"manufacturer\":\"Aclii\","
            "\"model\":\"ESP32-S3 " APP_DISPLAY_NAME "\","
            "\"sw_version\":\"%s\","
            "\"connections\":[[\"mac\",\"%02X:%02X:%02X:%02X:%02X:%02X\"]]%s}}",
            sensor->name, device_id, sensor->object_id, escaped_state_topic,
            sensor->value_template, sensor->unit, device_class_field, device_id,
            escaped_device_name, esp_app_get_description()->version, mac[0],
            mac[1], mac[2], mac[3], mac[4], mac[5], configuration_url_field);
        if (payload_length < 0 || (size_t)payload_length >= sizeof(payload)) {
            ESP_LOGW(TAG, "MQTT discovery payload is too long for %s",
                     sensor->object_id);
            continue;
        }
        if (esp_mqtt_client_enqueue(client, discovery_topic, payload,
                                    payload_length, 1, 1, true) < 0) {
            ESP_LOGW(TAG, "Could not publish MQTT discovery for %s",
                     sensor->object_id);
        }
    }
}

static void publish_saved_session_state(esp_mqtt_client_handle_t client,
                                        const char *session_topic,
                                        const char *state)
{
    if (session_topic[0] == '\0' || state[0] == '\0') {
        return;
    }
    const int message_id =
        esp_mqtt_client_enqueue(client, session_topic, state, 0, 1, 1, true);
    if (message_id < 0) {
        ESP_LOGW(TAG, "Could not republish saved session metrics");
    }
}

static const char *skip_space(const char *text)
{
    while (*text != '\0' && isspace((unsigned char)*text)) {
        ++text;
    }
    return text;
}

static const char *find_json_value(const char *json, const char *key)
{
    char quoted_key[WATER_METER_VALUE_KEY_SIZE + 2];
    int length = snprintf(quoted_key, sizeof(quoted_key), "\"%s\"", key);
    if (length < 0 || (size_t)length >= sizeof(quoted_key)) {
        return NULL;
    }
    const char *match = strstr(json, quoted_key);
    if (match == NULL) {
        return NULL;
    }
    const char *separator = skip_space(match + length);
    if (*separator++ != ':') {
        return NULL;
    }
    return skip_space(separator);
}

static bool parse_number(const char *value, double *number,
                         const char **end_out)
{
    bool quoted = *value == '"';
    if (quoted) {
        ++value;
    }
    char *end = NULL;
    double parsed = strtod(value, &end);
    if (end == value || !isfinite(parsed) || parsed < 0.0) {
        return false;
    }
    if (quoted) {
        if (*end != '"') {
            return false;
        }
        ++end;
    } else {
        end = (char *)skip_space(end);
        if (*end != '\0' && *end != ',' && *end != '}') {
            return false;
        }
    }
    *number = parsed;
    if (end_out != NULL) {
        *end_out = end;
    }
    return true;
}

static bool parse_json_string(const char *value, char *output,
                              size_t output_size)
{
    if (*value != '"' || output_size == 0) {
        return false;
    }
    size_t written = 0;
    ++value;
    while (*value != '\0' && *value != '"') {
        unsigned char ch = (unsigned char)*value++;
        if (ch == '\\') {
            ch = (unsigned char)*value++;
            if (ch == '\0')
                return false;
            if (ch == 'u') {
                unsigned codepoint = 0;
                for (int digit = 0; digit < 4; ++digit) {
                    unsigned char hex = (unsigned char)*value++;
                    if (!isxdigit(hex))
                        return false;
                    codepoint <<= 4;
                    codepoint |=
                        (hex <= '9') ? hex - '0' : ((hex | 0x20) - 'a' + 10U);
                }
                if (codepoint == 0x00b3) {
                    if (written + 2 >= output_size)
                        return false;
                    output[written++] = (char)0xc2;
                    output[written++] = (char)0xb3;
                    continue;
                }
                if (codepoint > 0x7f || codepoint < 0x20)
                    return false;
                ch = (unsigned char)codepoint;
            } else if (ch == '"' || ch == '\\' || ch == '/') {
                /* Keep the decoded character. */
            } else if (ch == 'b') {
                ch = '\b';
            } else if (ch == 'f') {
                ch = '\f';
            } else if (ch == 'n') {
                ch = '\n';
            } else if (ch == 'r') {
                ch = '\r';
            } else if (ch == 't') {
                ch = '\t';
            } else {
                return false;
            }
        }
        if (written + 1 >= output_size)
            return false;
        output[written++] = (char)ch;
    }
    if (*value != '"') {
        return false;
    }
    output[written] = '\0';
    return true;
}

static bool unit_to_litres(const char *unit, water_meter_unit_t configured_unit,
                           double total, double *total_litres)
{
    if (unit == NULL || unit[0] == '\0') {
        *total_litres = configured_unit == WATER_METER_UNIT_CUBIC_METRES
                            ? total * 1000.0
                            : total;
        return isfinite(*total_litres);
    }
    if (strcasecmp(unit, "l") == 0 || strcasecmp(unit, "liter") == 0 ||
        strcasecmp(unit, "liters") == 0 || strcasecmp(unit, "litre") == 0 ||
        strcasecmp(unit, "litres") == 0) {
        *total_litres = total;
        return true;
    }
    if (strcmp(unit, "m3") == 0 || strcmp(unit, "m^3") == 0 ||
        strcmp(unit, "m³") == 0 || strcasecmp(unit, "cubic meter") == 0 ||
        strcasecmp(unit, "cubic meters") == 0 ||
        strcasecmp(unit, "cubic metre") == 0 ||
        strcasecmp(unit, "cubic metres") == 0) {
        *total_litres = total * 1000.0;
        return isfinite(*total_litres);
    }
    return false;
}

static bool parse_meter_payload(const char *payload, double *litres)
{
    const char *value = skip_space(payload);
    double total = 0.0;
    char unit[24] = {0};
    char value_key[WATER_METER_VALUE_KEY_SIZE];
    water_meter_unit_t configured_unit;

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    strlcpy(value_key, s_config.value_key, sizeof(value_key));
    configured_unit = s_config.configured_unit;
    xSemaphoreGive(s_state_mutex);

    if (*value == '{') {
        const char *total_value = value_key[0] != '\0'
                                      ? find_json_value(value, value_key)
                                      : find_json_value(value, "total");
        if (value_key[0] == '\0' && total_value == NULL) {
            total_value = find_json_value(value, "current_reading");
        }
        if (value_key[0] == '\0' && total_value == NULL) {
            total_value = find_json_value(value, "state");
        }
        if (value_key[0] == '\0' && total_value == NULL) {
            total_value = find_json_value(value, "value");
        }
        if (total_value == NULL || !parse_number(total_value, &total, NULL)) {
            return false;
        }
        const char *unit_value = find_json_value(value, "unit");
        if (unit_value == NULL)
            unit_value = find_json_value(value, "unit_of_measurement");
        if (unit_value != NULL &&
            !parse_json_string(unit_value, unit, sizeof(unit))) {
            return false;
        }
    } else {
        const char *number_end = NULL;
        if (!parse_number(value, &total, &number_end) ||
            *skip_space(number_end) != '\0') {
            return false;
        }
    }

    const char *unit_name =
        unit[0] != '\0'
            ? unit
            : (configured_unit == WATER_METER_UNIT_CUBIC_METRES ? "m3" : "L");
    const water_meter_unit_t source_unit =
        unit[0] == '\0' ? configured_unit : WATER_METER_UNIT_LITRES;
    bool converted = unit_to_litres(unit_name, source_unit, total, litres);
    return converted && isfinite(*litres) && *litres <= 1.0e12;
}

static void store_reading(double litres)
{
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_status.have_reading = true;
    s_status.reading_sequence = ++s_reading_sequence;
    s_status.total_litres = litres;
    s_status.last_error[0] = '\0';
    s_last_reading_ms = esp_log_timestamp();
    water_meter_reading_callback_t callback = s_reading_callback;
    void *callback_context = s_reading_callback_context;
    xSemaphoreGive(s_state_mutex);
    ESP_LOGI(TAG, "Received cumulative meter reading: %.3f L", litres);
    if (callback != NULL) {
        callback(callback_context);
    }
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)event_base;
    if (event_data == NULL) {
        return;
    }
    esp_mqtt_event_handle_t event = event_data;
    if (event_id == MQTT_EVENT_CONNECTED) {
        char topic[WATER_METER_TOPIC_SIZE];
        char session_topic[WATER_METER_SESSION_TOPIC_SIZE];
        char device_name[WATER_METER_HA_DEVICE_NAME_SIZE];
        char session_state[WATER_METER_SESSION_STATE_SIZE];
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_status.connected = true;
        s_status.subscribed = false;
        s_status.last_error[0] = '\0';
        strlcpy(topic, s_config.topic, sizeof(topic));
        strlcpy(session_topic, s_config.session_topic, sizeof(session_topic));
        strlcpy(device_name, s_config.ha_device_name, sizeof(device_name));
        strlcpy(session_state, s_session_state, sizeof(session_state));
        xSemaphoreGive(s_state_mutex);
        int message_id = esp_mqtt_client_subscribe(event->client, topic, 1);
        if (message_id < 0) {
            ESP_LOGW(TAG, "MQTT subscription request failed");
            set_error("subscribe_failed");
        } else {
            ESP_LOGI(TAG, "Connected to MQTT broker; subscribing to configured "
                          "meter topic");
        }
        publish_discovery_configs(event->client, session_topic, device_name);
        publish_saved_session_state(event->client, session_topic,
                                    session_state);
    } else if (event_id == MQTT_EVENT_SUBSCRIBED) {
        const bool rejected =
            event->error_handle != NULL &&
            event->error_handle->error_type == MQTT_ERROR_TYPE_SUBSCRIBE_FAILED;
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_status.subscribed = !rejected;
        strlcpy(s_status.last_error, rejected ? "subscribe_failed" : "",
                sizeof(s_status.last_error));
        xSemaphoreGive(s_state_mutex);
        if (rejected) {
            ESP_LOGW(TAG, "Broker rejected the meter topic subscription");
        } else {
            ESP_LOGI(TAG, "Subscribed to Home Assistant meter topic");
        }
    } else if (event_id == MQTT_EVENT_DISCONNECTED) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_status.connected = false;
        s_status.subscribed = false;
        xSemaphoreGive(s_state_mutex);
        ESP_LOGW(TAG, "Disconnected from MQTT broker; client will reconnect");
    } else if (event_id == MQTT_EVENT_ERROR) {
        const esp_mqtt_error_codes_t *error = event->error_handle;
        const char *code = "broker_error";
        if (error != NULL &&
            error->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
            switch (error->connect_return_code) {
            case MQTT_CONNECTION_REFUSE_BAD_USERNAME:
                code = "authentication_failed";
                break;
            case MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED:
                code = "not_authorized";
                break;
            case MQTT_CONNECTION_REFUSE_SERVER_UNAVAILABLE:
                code = "broker_unavailable";
                break;
            default:
                code = "connection_refused";
                break;
            }
        } else if (error != NULL &&
                   error->error_type == MQTT_ERROR_TYPE_SUBSCRIBE_FAILED) {
            code = "subscribe_failed";
        }
        set_error(code);
        ESP_LOGW(TAG, "MQTT error: %s", code);
    } else if (event_id == MQTT_EVENT_PUBLISHED) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_last_published_message_id = event->msg_id;
        const bool publish_waiting =
            s_waiting_publish_message_id == event->msg_id;
        xSemaphoreGive(s_state_mutex);
        if (publish_waiting && s_publish_events != NULL) {
            xEventGroupSetBits(s_publish_events, WATER_METER_PUBLISH_ACK_BIT);
        }
    } else if (event_id == MQTT_EVENT_DATA) {
        const size_t data_length =
            event->data_len > 0 ? (size_t)event->data_len : 0;
        if (event->current_data_offset == 0) {
            s_payload_active = true;
            s_payload_received = 0;
            s_payload_expected = event->total_data_len > 0
                                     ? (size_t)event->total_data_len
                                     : data_length;
            if (event->topic == NULL || event->topic_len <= 0 ||
                s_payload_expected > WATER_METER_PAYLOAD_SIZE) {
                s_payload_active = false;
                set_error("invalid_payload");
                return;
            }
        }
        if (!s_payload_active || event->current_data_offset < 0 ||
            (size_t)event->current_data_offset != s_payload_received ||
            data_length == 0 || event->data == NULL ||
            data_length > WATER_METER_PAYLOAD_SIZE - s_payload_received) {
            s_payload_active = false;
            set_error("invalid_payload");
            return;
        }
        memcpy(s_payload + s_payload_received, event->data, data_length);
        s_payload_received += data_length;
        if (s_payload_received == s_payload_expected) {
            s_payload[s_payload_received] = '\0';
            s_payload_active = false;
            double litres = 0.0;
            if (parse_meter_payload(s_payload, &litres)) {
                store_reading(litres);
            } else {
                set_error("invalid_payload_or_unit");
                ESP_LOGW(
                    TAG,
                    "Ignoring malformed meter payload or unsupported unit");
            }
        }
    }
}

static void stop_client(void)
{
    if (s_client == NULL) {
        return;
    }
    esp_err_t err = esp_mqtt_client_stop(s_client);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "MQTT stop returned %s", esp_err_to_name(err));
    }
    err = esp_mqtt_client_destroy(s_client);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "MQTT destroy returned %s", esp_err_to_name(err));
    }
    s_client = NULL;
}

static esp_err_t start_client(void)
{
    if (s_config.host[0] == '\0' || s_config.topic[0] == '\0') {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        memset(&s_status, 0, sizeof(s_status));
        strlcpy(s_status.last_error, "not_configured",
                sizeof(s_status.last_error));
        xSemaphoreGive(s_state_mutex);
        return ESP_OK;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    s_status.configured = true;
    strlcpy(s_status.last_error, "connecting", sizeof(s_status.last_error));
    xSemaphoreGive(s_state_mutex);

    const esp_mqtt_client_config_t client_config = {
        /* ESP-IDF lwIP resolves .local through its configured mDNS DNS query
         * path; keep the original hostname so address changes need no cache. */
        .broker.address.hostname = s_config.host,
        .broker.address.port = s_config.port,
        .broker.address.transport = MQTT_TRANSPORT_OVER_TCP,
        .credentials.username =
            s_config.username[0] != '\0' ? s_config.username : NULL,
        .credentials.authentication.password =
            s_config.password[0] != '\0' ? s_config.password : NULL,
        .network.reconnect_timeout_ms = 5000,
    };
    s_client = esp_mqtt_client_init(&client_config);
    if (s_client == NULL) {
        set_error("client_init_failed");
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID,
                                                   mqtt_event_handler, NULL);
    if (err == ESP_OK) {
        err = esp_mqtt_client_start(s_client);
    }
    if (err != ESP_OK) {
        stop_client();
        set_error("client_start_failed");
    }
    return err;
}

static void connection_start_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            xSemaphoreTake(s_reconfigure_mutex, portMAX_DELAY);
            const bool configured =
                s_config.host[0] != '\0' && s_config.topic[0] != '\0';
            xSemaphoreTake(s_state_mutex, portMAX_DELAY);
            const bool network_ready = s_network_ready;
            xSemaphoreGive(s_state_mutex);
            esp_err_t err = ESP_OK;
            if (configured && network_ready && s_client == NULL) {
                err = start_client();
            }
            const bool client_started = s_client != NULL;
            xSemaphoreGive(s_reconfigure_mutex);

            if (!configured || client_started || !network_ready) {
                break;
            }
            if (err != ESP_OK) {
                ESP_LOGI(TAG,
                         "Will retry broker resolution/connection in %u ms",
                         (unsigned)WATER_METER_RETRY_MS);
            }
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(WATER_METER_RETRY_MS));
        }
    }
}

esp_err_t water_meter_init(void)
{
    if (s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    s_state_mutex = xSemaphoreCreateMutex();
    s_reconfigure_mutex = xSemaphoreCreateMutex();
    s_publish_events = xEventGroupCreate();
    if (s_state_mutex == NULL || s_reconfigure_mutex == NULL ||
        s_publish_events == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = load_config(&s_config);
    if (err != ESP_OK || validate_config(&s_config) != ESP_OK) {
        ESP_LOGW(
            TAG,
            "Saved water meter settings are invalid; starting unconfigured");
        memset(&s_config, 0, sizeof(s_config));
        s_config.port = WATER_METER_DEFAULT_PORT;
        s_config.configured_unit = WATER_METER_UNIT_LITRES;
    }
    load_saved_session_state();
    memset(&s_status, 0, sizeof(s_status));
    s_status.configured = s_config.host[0] != '\0' && s_config.topic[0] != '\0';
    strlcpy(s_status.last_error,
            s_status.configured ? "waiting_for_network" : "not_configured",
            sizeof(s_status.last_error));
    s_initialized = true;
    if (xTaskCreate(connection_start_task, "water_meter_start",
                    WATER_METER_START_TASK_STACK, NULL, 4,
                    &s_start_task) != pdPASS) {
        s_initialized = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void update_network_state(void)
{
    /* Read and apply connectivity under the same lock so startup cannot
     * overwrite a newer event callback's state with an old snapshot. */
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    esp_netif_t *station = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip_info;
    const bool ready = station != NULL && esp_netif_is_netif_up(station) &&
                       esp_netif_get_ip_info(station, &ip_info) == ESP_OK &&
                       ip_info.ip.addr != 0U;
    s_network_ready = ready;
    if (s_status.configured && !s_status.connected) {
        strlcpy(s_status.last_error,
                ready ? "connecting" : "waiting_for_network",
                sizeof(s_status.last_error));
    }
    xSemaphoreGive(s_state_mutex);

    if (s_start_task != NULL) {
        xTaskNotifyGive(s_start_task);
    }
}

static void network_event_handler(void *arg, esp_event_base_t event_base,
                                  int32_t event_id, void *event_data)
{
    (void)arg;
    (void)event_base;
    (void)event_id;
    (void)event_data;
    update_network_state();
}

esp_err_t water_meter_start(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_network_events_registered) {
        return ESP_OK;
    }

    esp_err_t err = esp_event_handler_register(
        WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, network_event_handler, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     network_event_handler, NULL);
    if (err != ESP_OK) {
        (void)esp_event_handler_unregister(
            WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, network_event_handler);
        return err;
    }
    s_network_events_registered = true;
    update_network_state();
    return ESP_OK;
}

esp_err_t water_meter_save_config(const water_meter_config_t *config)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = validate_config(config);
    if (err != ESP_OK) {
        return err;
    }

    xSemaphoreTake(s_reconfigure_mutex, portMAX_DELAY);
    err = persist_config(config);
    if (err == ESP_OK) {
        stop_client();
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_config = *config;
        s_status.have_reading = false;
        s_status.total_litres = 0.0;
        memset(&s_status, 0, sizeof(s_status));
        s_status.configured =
            config->host[0] != '\0' && config->topic[0] != '\0';
        strlcpy(s_status.last_error,
                s_status.configured
                    ? (s_network_ready ? "connecting" : "waiting_for_network")
                    : "not_configured",
                sizeof(s_status.last_error));
        xSemaphoreGive(s_state_mutex);
        xTaskNotifyGive(s_start_task);
        ESP_LOGI(TAG, "Saved Home Assistant session topic: %s",
                 config->session_topic[0] != '\0' ? config->session_topic
                                                  : "disabled");
    }
    xSemaphoreGive(s_reconfigure_mutex);
    return err;
}

void water_meter_refresh_discovery(void)
{
    if (!s_initialized)
        return;
    xSemaphoreTake(s_reconfigure_mutex, portMAX_DELAY);
    char session_topic[WATER_METER_SESSION_TOPIC_SIZE];
    char device_name[WATER_METER_HA_DEVICE_NAME_SIZE];
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    const bool connected = s_status.connected;
    esp_mqtt_client_handle_t client = s_client;
    strlcpy(session_topic, s_config.session_topic, sizeof(session_topic));
    strlcpy(device_name, s_config.ha_device_name, sizeof(device_name));
    xSemaphoreGive(s_state_mutex);
    if (connected && client != NULL) {
        publish_discovery_configs(client, session_topic, device_name);
    }
    xSemaphoreGive(s_reconfigure_mutex);
}

esp_err_t
water_meter_set_reading_callback(water_meter_reading_callback_t callback,
                                 void *context)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_reading_callback = callback;
    s_reading_callback_context = context;
    xSemaphoreGive(s_state_mutex);
    return ESP_OK;
}

esp_err_t water_meter_publish_session_metrics(
    const water_meter_session_metrics_t *metrics)
{
    if (!s_initialized || metrics == NULL || s_publish_events == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    char state[WATER_METER_SESSION_STATE_SIZE];
    if (!format_session_state(metrics, state, sizeof(state))) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_reconfigure_mutex, portMAX_DELAY);
    esp_err_t err = persist_session_state(state);
    if (err != ESP_OK) {
        xSemaphoreGive(s_reconfigure_mutex);
        ESP_LOGW(TAG, "Could not persist session metrics: %s",
                 esp_err_to_name(err));
        return err;
    }

    char session_topic[WATER_METER_SESSION_TOPIC_SIZE];
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    strlcpy(s_session_state, state, sizeof(s_session_state));
    strlcpy(session_topic, s_config.session_topic, sizeof(session_topic));
    const bool connected = s_status.connected;
    esp_mqtt_client_handle_t client = s_client;
    xSemaphoreGive(s_state_mutex);

    if (session_topic[0] == '\0') {
        xSemaphoreGive(s_reconfigure_mutex);
        ESP_LOGI(TAG,
                 "Session metrics saved; MQTT session topic is not configured");
        return ESP_OK;
    }
    if (!connected || client == NULL) {
        xSemaphoreGive(s_reconfigure_mutex);
        ESP_LOGW(TAG,
                 "Session metrics saved for publishing after MQTT reconnect");
        return ESP_ERR_INVALID_STATE;
    }

    xEventGroupClearBits(s_publish_events, WATER_METER_PUBLISH_ACK_BIT);
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_waiting_publish_message_id = -2;
    s_last_published_message_id = -1;
    xSemaphoreGive(s_state_mutex);

    const int message_id =
        esp_mqtt_client_enqueue(client, session_topic, state, 0, 1, 1, true);
    if (message_id < 0) {
        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        s_waiting_publish_message_id = -1;
        xSemaphoreGive(s_state_mutex);
        xSemaphoreGive(s_reconfigure_mutex);
        ESP_LOGW(TAG, "Could not queue session metrics for MQTT publish (%d)",
                 message_id);
        return ESP_FAIL;
    }

    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_waiting_publish_message_id = message_id;
    const bool already_published = s_last_published_message_id == message_id;
    xSemaphoreGive(s_state_mutex);
    if (already_published) {
        xEventGroupSetBits(s_publish_events, WATER_METER_PUBLISH_ACK_BIT);
    }

    const EventBits_t events = xEventGroupWaitBits(
        s_publish_events, WATER_METER_PUBLISH_ACK_BIT, pdTRUE, pdTRUE,
        pdMS_TO_TICKS(WATER_METER_PUBLISH_ACK_TIMEOUT_MS));
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_waiting_publish_message_id = -1;
    xSemaphoreGive(s_state_mutex);
    xSemaphoreGive(s_reconfigure_mutex);

    if ((events & WATER_METER_PUBLISH_ACK_BIT) == 0) {
        ESP_LOGW(
            TAG,
            "Timed out waiting for MQTT acknowledgement of session metrics");
        return ESP_ERR_TIMEOUT;
    }
    ESP_LOGI(TAG, "Published retained Home Assistant session metrics");
    return ESP_OK;
}

void water_meter_get_config(water_meter_config_t *config)
{
    if (config == NULL || !s_initialized) {
        return;
    }
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    *config = s_config;
    xSemaphoreGive(s_state_mutex);
}

void water_meter_get_status(water_meter_status_t *status)
{
    if (status == NULL || !s_initialized) {
        return;
    }
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    *status = s_status;
    status->reading_sequence = s_reading_sequence;
    if (status->have_reading) {
        status->reading_age_seconds =
            (esp_log_timestamp() - s_last_reading_ms) / 1000U;
    }
    xSemaphoreGive(s_state_mutex);
}
