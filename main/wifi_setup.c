#include "wifi_setup.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "device_config.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "wifi_setup";

#define WIFI_NVS_NAMESPACE "network"
#define WIFI_NVS_SSID_KEY "ssid"
#define WIFI_NVS_PASSWORD_KEY "password"
#define WIFI_NVS_BEACON_KEY "beacon"
#define WIFI_BEACON_CACHE_VERSION 1U
#define WIFI_LISTEN_INTERVAL_SECONDS 2U
#define HOME_SSID_MAX 32
#define HOME_PASSWORD_MAX 64
#define SETUP_SSID_PREFIX "SHOWER-"
#define SETUP_SSID_MAC_SUFFIX_LEN 6
#define SETUP_PASSWORD_LEN 16

static const char SETUP_ALPHABET[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

typedef struct {
    uint32_t version;
    uint16_t interval_tu;
    uint16_t reserved;
    uint32_t interval_us;
    uint8_t bssid[6];
} wifi_beacon_cache_t;

static bool s_initialized;
static bool s_setup_ap_active;
static bool s_station_enabled;
static bool s_station_connected;
static wifi_setup_power_mode_t s_power_mode = WIFI_SETUP_POWER_MODE_RESPONSIVE;
static portMUX_TYPE s_beacon_lock = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_beacon_calibration_task;
static bool s_beacon_capture_pending;
static bool s_beacon_capture_complete;
static bool s_beacon_interval_valid;
static bool s_reconfigure_pending;
static uint16_t s_station_configured_listen_interval;
static uint16_t s_ap_beacon_interval_tu;
static uint32_t s_ap_beacon_interval_us;
static uint16_t s_captured_beacon_interval_tu;
static uint32_t s_captured_beacon_interval_us;
static uint8_t s_beacon_capture_count;
static uint64_t s_first_beacon_tsf_us;
static uint64_t s_last_beacon_tsf_us;
static uint8_t s_connected_bssid[6];
static uint8_t s_beacon_interval_bssid[6];
static uint8_t s_captured_beacon_bssid[6];
static char s_station_ip[16];
static char s_home_ssid[HOME_SSID_MAX + 1];
static char s_home_password[HOME_PASSWORD_MAX + 1];
static esp_netif_t *s_ap_netif;
static esp_netif_t *s_station_netif;

static esp_err_t save_beacon_interval_cache(uint16_t interval_tu,
                                            uint32_t interval_us,
                                            const uint8_t bssid[6]);

static uint16_t station_listen_interval(void)
{
    uint32_t beacon_interval_us;
    portENTER_CRITICAL(&s_beacon_lock);
    beacon_interval_us = s_ap_beacon_interval_us;
    portEXIT_CRITICAL(&s_beacon_lock);

    if (beacon_interval_us == 0) {
        /* Listen every beacon until the connected AP's interval is captured. */
        return 1;
    }

    const uint64_t target_interval_us =
        (uint64_t)WIFI_LISTEN_INTERVAL_SECONDS * 1000000ULL;
    uint64_t beacon_count =
        (target_interval_us + beacon_interval_us - 1ULL) / beacon_interval_us;
    if (beacon_count == 0) {
        beacon_count = 1;
    } else if (beacon_count > UINT16_MAX) {
        beacon_count = UINT16_MAX;
    }
    return (uint16_t)beacon_count;
}

static uint16_t station_beacon_inactive_time_seconds(void)
{
    uint32_t beacon_interval_us;
    portENTER_CRITICAL(&s_beacon_lock);
    beacon_interval_us = s_ap_beacon_interval_us;
    portEXIT_CRITICAL(&s_beacon_lock);

    if (beacon_interval_us == 0U) {
        /* Until the AP interval is measured, retain ESP-IDF's 6-second
         * station default. The initial listen interval is only one beacon. */
        return 6U;
    }

    const uint64_t listen_period_us =
        (uint64_t)station_listen_interval() * beacon_interval_us;
    uint64_t inactive_time_seconds =
        (listen_period_us + 999999ULL) / 1000000ULL + 1ULL;
    /* Allow the scheduled beacon to arrive before declaring the AP absent. */
    if (inactive_time_seconds < 6ULL) {
        inactive_time_seconds = 6ULL;
    } else if (inactive_time_seconds > UINT16_MAX) {
        inactive_time_seconds = UINT16_MAX;
    }
    return (uint16_t)inactive_time_seconds;
}

static uint64_t read_le_u64(const uint8_t *data)
{
    uint64_t value = 0;
    for (unsigned index = 0; index < 8; ++index) {
        value |= (uint64_t)data[index] << (index * 8U);
    }
    return value;
}

static void beacon_promiscuous_rx_callback(void *buffer,
                                           wifi_promiscuous_pkt_type_t type)
{
    if (buffer == NULL || type != WIFI_PKT_MGMT) {
        return;
    }

    const wifi_promiscuous_pkt_t *packet = buffer;
    const uint8_t *frame = packet->payload;
    if (packet->rx_ctrl.sig_len < 34 || (frame[0] & 0xFCU) != 0x80U) {
        return;
    }

    uint8_t connected_bssid[sizeof(s_connected_bssid)];
    bool capture_pending;
    bool capture_complete;
    portENTER_CRITICAL(&s_beacon_lock);
    memcpy(connected_bssid, s_connected_bssid, sizeof(connected_bssid));
    capture_pending = s_beacon_capture_pending;
    capture_complete = s_beacon_capture_complete;
    portEXIT_CRITICAL(&s_beacon_lock);

    if (!capture_pending || capture_complete ||
        memcmp(frame + 10, connected_bssid, sizeof(connected_bssid)) != 0) {
        return;
    }

    const uint16_t beacon_interval_tu =
        (uint16_t)frame[32] | ((uint16_t)frame[33] << 8);
    if (beacon_interval_tu == 0) {
        return;
    }
    const uint64_t beacon_tsf_us = read_le_u64(frame + 24);
    const uint32_t advertised_interval_us =
        (uint32_t)beacon_interval_tu * 1024U;

    portENTER_CRITICAL(&s_beacon_lock);
    if (s_beacon_capture_pending && !s_beacon_capture_complete &&
        memcmp(frame + 10, s_connected_bssid, sizeof(s_connected_bssid)) == 0) {
        if (s_beacon_capture_count == 0) {
            s_captured_beacon_interval_tu = beacon_interval_tu;
            s_captured_beacon_interval_us = advertised_interval_us;
            s_first_beacon_tsf_us = beacon_tsf_us;
            s_last_beacon_tsf_us = beacon_tsf_us;
            memcpy(s_captured_beacon_bssid, frame + 10,
                   sizeof(s_captured_beacon_bssid));
            s_beacon_capture_count = 1;
        } else {
            const uint64_t expected_interval_us =
                (uint64_t)s_captured_beacon_interval_tu * 1024ULL;
            const uint64_t timing_tolerance_us = expected_interval_us / 20ULL;
            const uint64_t measured_step_us =
                beacon_tsf_us > s_last_beacon_tsf_us
                    ? beacon_tsf_us - s_last_beacon_tsf_us
                    : 0;
            const bool same_interval =
                s_captured_beacon_interval_tu == beacon_interval_tu;
            const bool consecutive_beacon =
                measured_step_us >=
                    expected_interval_us - timing_tolerance_us &&
                measured_step_us <= expected_interval_us + timing_tolerance_us;
            if (same_interval && consecutive_beacon) {
                s_last_beacon_tsf_us = beacon_tsf_us;
                ++s_beacon_capture_count;
                if (s_beacon_capture_count >= 10) {
                    const uint64_t elapsed_us =
                        s_last_beacon_tsf_us - s_first_beacon_tsf_us;
                    s_captured_beacon_interval_us =
                        (uint32_t)((elapsed_us + 4ULL) / 9ULL);
                }
            } else {
                /* Restart so the eventual 10 samples are consecutive and agree.
                 */
                s_captured_beacon_interval_tu = beacon_interval_tu;
                s_captured_beacon_interval_us = advertised_interval_us;
                s_first_beacon_tsf_us = beacon_tsf_us;
                s_last_beacon_tsf_us = beacon_tsf_us;
                s_beacon_capture_count = 1;
            }
        }
        s_beacon_capture_complete = s_beacon_capture_count >= 10;
    }
    const bool captured = s_beacon_capture_complete;
    TaskHandle_t calibration_task = s_beacon_calibration_task;
    portEXIT_CRITICAL(&s_beacon_lock);

    if (captured && calibration_task != NULL) {
        xTaskNotifyGive(calibration_task);
    }
}

static void beacon_calibration_task(void *arg)
{
    (void)arg;
    while (true) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        uint16_t beacon_interval_tu = 0;
        uint32_t beacon_interval_us = 0;
        uint8_t beacon_bssid[sizeof(s_beacon_interval_bssid)];
        bool cache_changed = false;
        bool reconfigure_after_capture = false;
        portENTER_CRITICAL(&s_beacon_lock);
        const bool capture_pending = s_beacon_capture_pending;
        bool capture_complete = s_beacon_capture_complete;
        bool measured = capture_complete;
        if (measured) {
            beacon_interval_tu = s_captured_beacon_interval_tu;
            beacon_interval_us = s_captured_beacon_interval_us;
            memcpy(beacon_bssid, s_captured_beacon_bssid, sizeof(beacon_bssid));
        }
        portEXIT_CRITICAL(&s_beacon_lock);

        if (capture_pending && !capture_complete) {
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
            portENTER_CRITICAL(&s_beacon_lock);
            capture_complete = s_beacon_capture_complete;
            measured = capture_complete;
            if (measured) {
                beacon_interval_tu = s_captured_beacon_interval_tu;
                beacon_interval_us = s_captured_beacon_interval_us;
                memcpy(beacon_bssid, s_captured_beacon_bssid,
                       sizeof(beacon_bssid));
            } else if (s_beacon_capture_pending) {
                /* Keep the station operational if beacon capture is
                 * unavailable. */
                beacon_interval_tu = 100;
                beacon_interval_us = 102400U;
                memcpy(beacon_bssid, s_connected_bssid, sizeof(beacon_bssid));
            }
            portEXIT_CRITICAL(&s_beacon_lock);
        }
        portENTER_CRITICAL(&s_beacon_lock);
        s_beacon_capture_pending = false;
        s_beacon_capture_complete = false;
        s_beacon_capture_count = 0;
        if (beacon_interval_tu != 0) {
            cache_changed = !s_beacon_interval_valid ||
                            s_ap_beacon_interval_tu != beacon_interval_tu ||
                            s_ap_beacon_interval_us != beacon_interval_us ||
                            memcmp(s_beacon_interval_bssid, beacon_bssid,
                                   sizeof(s_beacon_interval_bssid)) != 0;
            s_ap_beacon_interval_tu = beacon_interval_tu;
            s_ap_beacon_interval_us = beacon_interval_us;
            memcpy(s_beacon_interval_bssid, beacon_bssid,
                   sizeof(s_beacon_interval_bssid));
            s_beacon_interval_valid = true;
            reconfigure_after_capture =
                s_power_mode == WIFI_SETUP_POWER_MODE_LOW_POWER;
            s_reconfigure_pending = reconfigure_after_capture;
        }
        portEXIT_CRITICAL(&s_beacon_lock);

        if (beacon_interval_tu == 0) {
            continue;
        }

        if (measured && cache_changed) {
            const esp_err_t cache_err = save_beacon_interval_cache(
                beacon_interval_tu, beacon_interval_us, beacon_bssid);
            if (cache_err != ESP_OK) {
                ESP_LOGW(TAG, "Could not cache AP beacon interval: %s",
                         esp_err_to_name(cache_err));
            }
        }

        const uint16_t listen_interval = station_listen_interval();
        if (s_power_mode == WIFI_SETUP_POWER_MODE_RESPONSIVE) {
            uint16_t configured_listen_interval;
            portENTER_CRITICAL(&s_beacon_lock);
            configured_listen_interval = s_station_configured_listen_interval;
            portEXIT_CRITICAL(&s_beacon_lock);
            reconfigure_after_capture =
                listen_interval != configured_listen_interval;
            if (reconfigure_after_capture) {
                portENTER_CRITICAL(&s_beacon_lock);
                s_reconfigure_pending = true;
                portEXIT_CRITICAL(&s_beacon_lock);
            }
        }
        if (measured) {
            ESP_LOGI(
                TAG,
                "AP beacon interval=%u TU; measured period=%" PRIu32
                " us over 9 beacon gaps; listen interval=%u beacons for ~%u s",
                (unsigned)beacon_interval_tu, beacon_interval_us,
                (unsigned)listen_interval,
                (unsigned)WIFI_LISTEN_INTERVAL_SECONDS);
        } else {
            ESP_LOGW(
                TAG,
                "AP beacon capture timed out before 10 consecutive beacons; "
                "using 100 TU fallback and listen interval=%u beacons",
                (unsigned)listen_interval);
        }

        (void)esp_wifi_set_promiscuous(false);
        if (!s_station_enabled) {
            portENTER_CRITICAL(&s_beacon_lock);
            s_reconfigure_pending = false;
            portEXIT_CRITICAL(&s_beacon_lock);
            continue;
        }
        if (s_power_mode == WIFI_SETUP_POWER_MODE_RESPONSIVE) {
            /* Avoid interrupting active connections unless calibration changed
             * the listen interval configured for this association. */
            if (!reconfigure_after_capture) {
                continue;
            }
        }

        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK) {
            portENTER_CRITICAL(&s_beacon_lock);
            s_reconfigure_pending = false;
            portEXIT_CRITICAL(&s_beacon_lock);
            ESP_LOGW(TAG, "Could not reconnect with AP beacon interval: %s",
                     esp_err_to_name(err));
        }
    }
}

static void start_beacon_interval_capture(const uint8_t bssid[6])
{
    bool known_interval;
    const bool refresh_interval =
        s_power_mode == WIFI_SETUP_POWER_MODE_RESPONSIVE;
    portENTER_CRITICAL(&s_beacon_lock);
    memcpy(s_connected_bssid, bssid, sizeof(s_connected_bssid));
    known_interval =
        s_beacon_interval_valid && memcmp(s_beacon_interval_bssid, bssid,
                                          sizeof(s_beacon_interval_bssid)) == 0;
    s_beacon_capture_pending = !known_interval || refresh_interval;
    s_beacon_capture_complete = false;
    s_beacon_capture_count = 0;
    s_captured_beacon_interval_tu = 0;
    s_captured_beacon_interval_us = 0;
    s_first_beacon_tsf_us = 0;
    s_last_beacon_tsf_us = 0;
    portEXIT_CRITICAL(&s_beacon_lock);

    if ((known_interval && !refresh_interval) ||
        s_beacon_calibration_task == NULL) {
        return;
    }

    esp_err_t err = esp_wifi_set_promiscuous(true);
    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_beacon_lock);
        s_captured_beacon_interval_tu = 100;
        memcpy(s_captured_beacon_bssid, bssid, sizeof(s_captured_beacon_bssid));
        portEXIT_CRITICAL(&s_beacon_lock);
        ESP_LOGW(TAG, "Could not start AP beacon capture: %s",
                 esp_err_to_name(err));
    }
    if (s_beacon_calibration_task != NULL) {
        xTaskNotifyGive(s_beacon_calibration_task);
    }
}

static esp_err_t configure_station(void);

static bool valid_home_credentials(const char *ssid, const char *password)
{
    const size_t ssid_length = strnlen(ssid, HOME_SSID_MAX + 1);
    const size_t password_length = strnlen(password, HOME_PASSWORD_MAX + 1);
    return ssid_length > 0 && ssid_length <= HOME_SSID_MAX &&
           (password_length == 0 ||
            (password_length >= 8 && password_length <= 63));
}

static void load_beacon_interval_cache(void)
{
    /* Load before association so deep-sleep wakes can use the measured interval
     * immediately. */
    nvs_handle_t storage;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READONLY, &storage);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not open Wi-Fi settings for beacon cache: %s",
                 esp_err_to_name(err));
        return;
    }

    wifi_beacon_cache_t cache = {0};
    size_t cache_size = sizeof(cache);
    err = nvs_get_blob(storage, WIFI_NVS_BEACON_KEY, &cache, &cache_size);
    nvs_close(storage);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return;
    }
    if (err != ESP_OK || cache_size != sizeof(cache) ||
        cache.version != WIFI_BEACON_CACHE_VERSION || cache.interval_tu == 0U ||
        cache.interval_us == 0U) {
        ESP_LOGW(TAG, "Ignoring invalid cached AP beacon interval");
        return;
    }

    portENTER_CRITICAL(&s_beacon_lock);
    s_ap_beacon_interval_tu = cache.interval_tu;
    s_ap_beacon_interval_us = cache.interval_us;
    memcpy(s_beacon_interval_bssid, cache.bssid,
           sizeof(s_beacon_interval_bssid));
    s_beacon_interval_valid = true;
    portEXIT_CRITICAL(&s_beacon_lock);
    ESP_LOGI(TAG, "Loaded cached AP beacon interval=%u TU",
             (unsigned)cache.interval_tu);
}

static esp_err_t save_beacon_interval_cache(uint16_t interval_tu,
                                            uint32_t interval_us,
                                            const uint8_t bssid[6])
{
    wifi_beacon_cache_t cache;
    memset(&cache, 0, sizeof(cache));
    cache.version = WIFI_BEACON_CACHE_VERSION;
    cache.interval_tu = interval_tu;
    cache.interval_us = interval_us;
    memcpy(cache.bssid, bssid, sizeof(cache.bssid));

    nvs_handle_t storage;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(storage, WIFI_NVS_BEACON_KEY, &cache, sizeof(cache));
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    return err;
}

static esp_err_t load_home_credentials(bool *found)
{
    *found = false;
    nvs_handle_t storage;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READONLY, &storage);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    size_t ssid_size = sizeof(s_home_ssid);
    size_t password_size = sizeof(s_home_password);
    esp_err_t ssid_err =
        nvs_get_str(storage, WIFI_NVS_SSID_KEY, s_home_ssid, &ssid_size);
    esp_err_t password_err = nvs_get_str(storage, WIFI_NVS_PASSWORD_KEY,
                                         s_home_password, &password_size);
    nvs_close(storage);

    if (ssid_err == ESP_ERR_NVS_NOT_FOUND ||
        password_err == ESP_ERR_NVS_NOT_FOUND) {
        s_home_ssid[0] = '\0';
        s_home_password[0] = '\0';
        return ESP_OK;
    }
    if (ssid_err != ESP_OK) {
        return ssid_err;
    }
    if (password_err != ESP_OK) {
        return password_err;
    }
    *found = valid_home_credentials(s_home_ssid, s_home_password);
    if (!*found) {
        ESP_LOGW(TAG, "Saved Wi-Fi credentials are invalid; opening setup AP");
        s_home_ssid[0] = '\0';
        s_home_password[0] = '\0';
    }
    return ESP_OK;
}

static esp_err_t generate_setup_credentials(char *ssid, size_t ssid_size,
                                            char *password,
                                            size_t password_size)
{
    if (ssid_size < sizeof(SETUP_SSID_PREFIX) + SETUP_SSID_MAC_SUFFIX_LEN ||
        password_size < SETUP_PASSWORD_LEN + 1U) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t mac[6];
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    if (err != ESP_OK) {
        return err;
    }

    const int written =
        snprintf(ssid, ssid_size, SETUP_SSID_PREFIX "%02X%02X%02X", mac[3],
                 mac[4], mac[5]);
    if (written < 0 || (size_t)written >= ssid_size) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t random_bytes[SETUP_PASSWORD_LEN];
    esp_fill_random(random_bytes, sizeof(random_bytes));
    for (size_t index = 0; index < SETUP_PASSWORD_LEN; ++index) {
        password[index] = SETUP_ALPHABET[random_bytes[index] & 0x1fU];
    }
    password[SETUP_PASSWORD_LEN] = '\0';
    return ESP_OK;
}

esp_err_t wifi_setup_set_device_name(const char *device_name)
{
    if (s_station_netif == NULL)
        return ESP_ERR_INVALID_STATE;
    char hostname[DEVICE_HOSTNAME_SIZE];
    esp_err_t err =
        device_config_format_hostname(device_name, hostname, sizeof(hostname));
    if (err == ESP_OK)
        err = esp_netif_set_hostname(s_station_netif, hostname);
    if (err == ESP_OK)
        ESP_LOGI(TAG, "Station DHCP hostname='%s'", hostname);
    return err;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
        const wifi_event_sta_connected_t *connected = event_data;
        if (connected != NULL && s_station_enabled && !s_setup_ap_active) {
            start_beacon_interval_capture(connected->bssid);
        }
    } else if (event_base == WIFI_EVENT &&
               event_id == WIFI_EVENT_STA_BEACON_TIMEOUT) {
        ESP_LOGW(TAG, "AP beacon timeout; checking whether Wi-Fi probe "
                      "recovery causes the current spikes");
    } else if (event_base == WIFI_EVENT &&
               event_id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *disconnected = event_data;
        s_station_connected = false;
        s_station_ip[0] = '\0';
        bool reconfigure_for_beacon_interval;
        portENTER_CRITICAL(&s_beacon_lock);
        reconfigure_for_beacon_interval = s_reconfigure_pending;
        s_reconfigure_pending = false;
        portEXIT_CRITICAL(&s_beacon_lock);

        if (reconfigure_for_beacon_interval && s_station_enabled) {
            ESP_LOGI(TAG, "Reconnecting with measured AP beacon interval");
            esp_err_t err = configure_station();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Could not apply AP beacon interval: %s",
                         esp_err_to_name(err));
            }
        } else if (s_station_enabled && s_home_ssid[0] != '\0') {
            const unsigned reason =
                disconnected != NULL ? disconnected->reason : 0U;
            const int rssi = disconnected != NULL ? disconnected->rssi : 0;
            ESP_LOGW(TAG,
                     "Disconnected from home Wi-Fi (reason=%u, RSSI=%d dBm); "
                     "retrying",
                     reason, rssi);
            esp_err_t err = esp_wifi_connect();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Reconnect request failed: %s",
                         esp_err_to_name(err));
            }
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = event_data;
        if (!s_station_enabled) {
            return;
        }
        s_station_connected = true;
        esp_ip4addr_ntoa(&event->ip_info.ip, s_station_ip,
                         sizeof(s_station_ip));
        ESP_LOGI(TAG, "Connected to home Wi-Fi; configuration at http://%s/",
                 s_station_ip);
    }
}

static esp_err_t configure_station(void)
{
    wifi_config_t station_config = {0};
    memcpy(station_config.sta.ssid, s_home_ssid, strlen(s_home_ssid));
    memcpy(station_config.sta.password, s_home_password,
           strlen(s_home_password));
    station_config.sta.threshold.authmode = WIFI_AUTH_OPEN;
    station_config.sta.listen_interval = station_listen_interval();
    uint16_t beacon_interval_tu;
    bool beacon_interval_valid;
    portENTER_CRITICAL(&s_beacon_lock);
    beacon_interval_tu = s_ap_beacon_interval_tu;
    beacon_interval_valid = s_beacon_interval_valid;
    portEXIT_CRITICAL(&s_beacon_lock);
    if (beacon_interval_valid) {
        ESP_LOGI(TAG,
                 "Station listen interval=%u AP beacons (beacon interval=%u "
                 "TU; target=%u s)",
                 (unsigned)station_config.sta.listen_interval,
                 (unsigned)beacon_interval_tu,
                 (unsigned)WIFI_LISTEN_INTERVAL_SECONDS);
    } else {
        ESP_LOGI(
            TAG,
            "Station listen interval=1 beacon while measuring AP interval");
    }
    esp_err_t err =
        esp_wifi_set_mode(s_setup_ap_active ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    const uint16_t beacon_inactive_time_seconds =
        station_beacon_inactive_time_seconds();
    if (err == ESP_OK) {
        err = esp_wifi_set_inactive_time(WIFI_IF_STA,
                                         beacon_inactive_time_seconds);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not set station beacon timeout to %u s: %s",
                     (unsigned)beacon_inactive_time_seconds,
                     esp_err_to_name(err));
        } else {
            ESP_LOGI(
                TAG,
                "Station beacon timeout=%u s for a %u-beacon listen interval",
                (unsigned)beacon_inactive_time_seconds,
                (unsigned)station_config.sta.listen_interval);
        }
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &station_config);
        if (err == ESP_OK) {
            portENTER_CRITICAL(&s_beacon_lock);
            s_station_configured_listen_interval =
                station_config.sta.listen_interval;
            portEXIT_CRITICAL(&s_beacon_lock);
        }
    }
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    return err;
}

static esp_err_t configure_station_power_save(void)
{
    if (s_beacon_calibration_task == NULL) {
        esp_err_t err =
            esp_wifi_set_promiscuous_rx_cb(beacon_promiscuous_rx_callback);
        if (err != ESP_OK) {
            return err;
        }
        const wifi_promiscuous_filter_t beacon_filter = {
            .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT,
        };
        err = esp_wifi_set_promiscuous_filter(&beacon_filter);
        if (err != ESP_OK) {
            return err;
        }
        if (xTaskCreate(beacon_calibration_task, "wifi_beacon", 3072, NULL, 5,
                        &s_beacon_calibration_task) != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
    }

    const esp_err_t err = esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi max modem power save; beacon listen target=%u s",
                 (unsigned)WIFI_LISTEN_INTERVAL_SECONDS);
    }
    return err;
}

static esp_err_t configure_setup_ap_address(void)
{
    esp_netif_ip_info_t ip_info;
    esp_err_t err = esp_netif_get_ip_info(s_ap_netif, &ip_info);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_netif_str_to_ip4(WIFI_SETUP_AP_IPV4, &ip_info.ip);
    if (err != ESP_OK) {
        return err;
    }
    ip_info.gw = ip_info.ip;

    err = esp_netif_dhcps_stop(s_ap_netif);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_netif_set_ip_info(s_ap_netif, &ip_info);
    /* Rearm DHCP so ESP-NETIF starts it when the AP comes up. */
    const esp_err_t start_err = esp_netif_dhcps_start(s_ap_netif);
    return err != ESP_OK ? err : start_err;
}

static void advertise_captive_portal_uri(void)
{
    esp_err_t err = esp_netif_dhcps_stop(s_ap_netif);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not stop DHCP server to set portal URI: %s",
                 esp_err_to_name(err));
        return;
    }

    const esp_err_t option_err = esp_netif_dhcps_option(
        s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI,
        (void *)WIFI_SETUP_PORTAL_URI, sizeof(WIFI_SETUP_PORTAL_URI) - 1U);
    const esp_err_t start_err = esp_netif_dhcps_start(s_ap_netif);
    if (start_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not restart DHCP server: %s",
                 esp_err_to_name(start_err));
        return;
    }
    if (option_err == ESP_OK) {
        ESP_LOGI(TAG, "Advertising setup portal URI through DHCP option 114");
    } else {
        ESP_LOGW(TAG,
                 "DHCP portal URI option unavailable: %s; DNS redirect remains "
                 "enabled",
                 esp_err_to_name(option_err));
    }
}

esp_err_t wifi_setup_start(bool force_setup_ap,
                           wifi_setup_power_mode_t power_mode,
                           const char *device_name, bool *setup_mode,
                           char *setup_ssid, size_t setup_ssid_size,
                           char *setup_password, size_t setup_password_size)
{
    if (setup_mode == NULL || setup_ssid == NULL || setup_password == NULL ||
        setup_ssid_size == 0 || setup_password_size == 0 || s_initialized ||
        (power_mode != WIFI_SETUP_POWER_MODE_RESPONSIVE &&
         power_mode != WIFI_SETUP_POWER_MODE_LOW_POWER)) {
        return ESP_ERR_INVALID_ARG;
    }
    s_power_mode = power_mode;

    *setup_mode = false;
    setup_ssid[0] = '\0';
    setup_password[0] = '\0';

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    bool have_home_credentials = false;
    err = load_home_credentials(&have_home_credentials);
    if (err != ESP_OK) {
        return err;
    }
    load_beacon_interval_cache();

    const bool start_setup_ap = force_setup_ap || !have_home_credentials;
    if (start_setup_ap) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (s_ap_netif == NULL) {
            return ESP_ERR_NO_MEM;
        }
        err = configure_setup_ap_address();
        if (err != ESP_OK) {
            return err;
        }
    }

    /* The station interface is required in both saved-network and recovery
     * modes. Without it, STA can associate at the 802.11 layer but cannot get
     * an IP address or provide a netif for mDNS and MQTT. */
    s_station_netif = esp_netif_create_default_wifi_sta();
    if (s_station_netif == NULL) {
        return ESP_ERR_NO_MEM;
    }
    err = wifi_setup_set_device_name(device_name);
    if (err != ESP_OK)
        return err;

    wifi_init_config_t wifi_config = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi_config);
    if (err != ESP_OK) {
        return err;
    }
    if (!start_setup_ap) {
        err = configure_station_power_save();
        if (err != ESP_OK) {
            return err;
        }
    }
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                     wifi_event_handler, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     wifi_event_handler, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        return err;
    }

    if (!start_setup_ap) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err != ESP_OK) {
            return err;
        }
        err = esp_wifi_start();
        if (err != ESP_OK) {
            return err;
        }
        s_station_enabled = true;
        err = configure_station();
        if (err != ESP_OK) {
            return err;
        }
        ESP_LOGI(TAG, "Joining saved home Wi-Fi SSID '%s'", s_home_ssid);
    } else {
        if (setup_ssid_size <
                sizeof(SETUP_SSID_PREFIX) + SETUP_SSID_MAC_SUFFIX_LEN ||
            setup_password_size < SETUP_PASSWORD_LEN + 1U) {
            return ESP_ERR_INVALID_SIZE;
        }

        /* Start Wi-Fi without an active interface so esp_fill_random() can
         * use Wi-Fi entropy before the per-device setup password is created. */
        err = esp_wifi_set_mode(WIFI_MODE_NULL);
        if (err != ESP_OK) {
            return err;
        }
        err = esp_wifi_start();
        if (err != ESP_OK) {
            return err;
        }
        err = generate_setup_credentials(setup_ssid, setup_ssid_size,
                                         setup_password, setup_password_size);
        if (err != ESP_OK) {
            return err;
        }
        err = esp_wifi_stop();
        if (err != ESP_OK) {
            return err;
        }
        wifi_config_t ap_config = {0};
        memcpy(ap_config.ap.ssid, setup_ssid, strlen(setup_ssid));
        memcpy(ap_config.ap.password, setup_password, strlen(setup_password));
        ap_config.ap.ssid_len = strlen(setup_ssid);
        ap_config.ap.channel = 1;
        ap_config.ap.max_connection = 2;
        ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
        err = esp_wifi_set_mode(WIFI_MODE_AP);
        if (err != ESP_OK) {
            return err;
        }
        /* Apply the WPA2 credentials before starting/beaconing the AP. */
        err = esp_wifi_set_config(WIFI_IF_AP, &ap_config);
        if (err != ESP_OK) {
            return err;
        }
        err = esp_wifi_start();
        if (err != ESP_OK) {
            return err;
        }
        advertise_captive_portal_uri();
        s_setup_ap_active = true;
        *setup_mode = true;
        ESP_LOGI(TAG,
                 "Setup AP ready; SSID='%s' (password shown on e-paper) "
                 "URL=%s",
                 setup_ssid, WIFI_SETUP_PORTAL_URI);
    }

    s_initialized = true;
    return ESP_OK;
}

esp_err_t wifi_setup_save_home_credentials(const char *ssid,
                                           const char *password,
                                           bool clear_password)
{
    if (!s_initialized || ssid == NULL || password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *effective_ssid = ssid[0] != '\0' ? ssid : s_home_ssid;
    const char *effective_password =
        clear_password ? ""
                       : (password[0] != '\0' ? password : s_home_password);
    if (!valid_home_credentials(effective_ssid, effective_password)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_station_enabled && strcmp(effective_ssid, s_home_ssid) == 0 &&
        strcmp(effective_password, s_home_password) == 0) {
        ESP_LOGI(TAG,
                 "Home Wi-Fi credentials unchanged; keeping station state");
        return ESP_OK;
    }

    nvs_handle_t storage;
    esp_err_t err = nvs_open(WIFI_NVS_NAMESPACE, NVS_READWRITE, &storage);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(storage, WIFI_NVS_SSID_KEY, effective_ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(storage, WIFI_NVS_PASSWORD_KEY, effective_password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(storage);
    }
    nvs_close(storage);
    if (err != ESP_OK) {
        return err;
    }

    if (ssid[0] != '\0') {
        strlcpy(s_home_ssid, ssid, sizeof(s_home_ssid));
    }
    if (clear_password) {
        s_home_password[0] = '\0';
    } else if (password[0] != '\0') {
        strlcpy(s_home_password, password, sizeof(s_home_password));
    }
    s_station_enabled = true;
    err = configure_station();
    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "Wi-Fi credentials saved but connection could not start: %s",
                 esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Home Wi-Fi credentials saved; station connection started");
    return ESP_OK;
}

esp_err_t wifi_setup_finish_setup(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_setup_ap_active) {
        return ESP_OK;
    }

    const bool have_home_credentials = s_home_ssid[0] != '\0';
    if (have_home_credentials) {
        /* Prepare the station while the recovery AP is still available. */
        if (!s_station_enabled) {
            s_station_enabled = true;
            const esp_err_t err = configure_station();
            if (err != ESP_OK) {
                s_station_enabled = false;
                return err;
            }
        }
        const esp_err_t err = configure_station_power_save();
        if (err != ESP_OK) {
            return err;
        }
    }

    const esp_err_t err = esp_wifi_set_mode(
        have_home_credentials ? WIFI_MODE_STA : WIFI_MODE_NULL);
    if (err != ESP_OK) {
        return err;
    }
    s_setup_ap_active = false;

    if (have_home_credentials) {
        /* A connection made during setup skipped beacon capture. */
        wifi_ap_record_t access_point;
        if (esp_wifi_sta_get_ap_info(&access_point) == ESP_OK) {
            start_beacon_interval_capture(access_point.bssid);
        }
        ESP_LOGI(TAG, "Setup AP stopped; active station mode enabled");
    } else {
        s_station_enabled = false;
        s_station_connected = false;
        s_station_ip[0] = '\0';
        ESP_LOGI(TAG,
                 "Setup AP stopped; active mode has no saved Wi-Fi network");
    }
    return ESP_OK;
}

void wifi_setup_get_status(wifi_setup_status_t *status)
{
    if (status == NULL) {
        return;
    }
    status->setup_ap_active = s_setup_ap_active;
    status->station_connected = s_station_connected;
    status->ssid_set = s_home_ssid[0] != '\0';
    status->password_set = s_home_password[0] != '\0';
    strlcpy(status->station_ip, s_station_ip, sizeof(status->station_ip));
}
