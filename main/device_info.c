#include "device_info.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "battery_monitor.h"
#include "board_pins.h"
#include "clock_service.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "shtc3_sensor.h"
#include "water_meter.h"
#include "wifi_setup.h"

#define DEVICE_INFO_RTC_SETTLE_MS 30U

static void resolve_broker_ip(const char *host, bool network_connected,
                              char *ip_text, size_t ip_text_size)
{
    if (host == NULL || host[0] == '\0') {
        strlcpy(ip_text, "Not configured", ip_text_size);
        return;
    }

    char lookup_host[WATER_METER_HOST_SIZE];
    strlcpy(lookup_host, host, sizeof(lookup_host));
    const size_t host_length = strlen(lookup_host);
    if (host_length > 2U && lookup_host[0] == '[' &&
        lookup_host[host_length - 1U] == ']') {
        lookup_host[host_length - 1U] = '\0';
        memmove(lookup_host, lookup_host + 1, host_length - 1U);
    }

    struct addrinfo hints = {0};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *addresses = NULL;
    const bool numeric_ipv4 =
        inet_pton(AF_INET, lookup_host, &(struct in_addr){0}) == 1;
#if CONFIG_LWIP_IPV6
    const bool numeric_ipv6 =
        inet_pton(AF_INET6, lookup_host, &(struct in6_addr){0}) == 1;
#else
    const bool numeric_ipv6 = false;
#endif
    if ((!network_connected && !numeric_ipv4 && !numeric_ipv6) ||
        getaddrinfo(lookup_host, NULL, &hints, &addresses) != 0 ||
        addresses == NULL) {
        if (addresses != NULL) {
            freeaddrinfo(addresses);
        }
        strlcpy(ip_text, "Unavailable", ip_text_size);
        return;
    }

    const void *address = NULL;
    if (addresses->ai_family == AF_INET) {
        address = &((const struct sockaddr_in *)addresses->ai_addr)->sin_addr;
#if CONFIG_LWIP_IPV6
    } else if (addresses->ai_family == AF_INET6) {
        address = &((const struct sockaddr_in6 *)addresses->ai_addr)->sin6_addr;
#endif
    }

    if (address == NULL || inet_ntop(addresses->ai_family, address, ip_text,
                                     (socklen_t)ip_text_size) == NULL) {
        strlcpy(ip_text, "Unavailable", ip_text_size);
    }
    freeaddrinfo(addresses);
}

esp_err_t device_info_read(device_info_snapshot_t *snapshot)
{
    if (snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    snprintf(snapshot->lines[0], DEVICE_INFO_LINE_SIZE, "FIRMWARE: %s",
             esp_app_get_description()->version);

    char rtc_value[32];
    (void)gpio_set_level(BOARD_AUDIO_POWER_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(DEVICE_INFO_RTC_SETTLE_MS));
    (void)clock_service_format(rtc_value, sizeof(rtc_value));
    (void)gpio_set_level(BOARD_AUDIO_POWER_GPIO, 1);
    snprintf(snapshot->lines[1], DEVICE_INFO_LINE_SIZE, "DATE: %s", rtc_value);

    uint32_t battery_mv = 0;
    if (battery_monitor_read_voltage_mv(true, &battery_mv) == ESP_OK) {
        snprintf(snapshot->lines[2], DEVICE_INFO_LINE_SIZE,
                 "BATTERY: %" PRIu32 " mV", battery_mv);
        snprintf(snapshot->lines[3], DEVICE_INFO_LINE_SIZE, "BATTERY %%: %u%%",
                 (unsigned int)battery_monitor_estimate_percent(battery_mv));
    } else {
        snprintf(snapshot->lines[2], DEVICE_INFO_LINE_SIZE,
                 "BATTERY: Unavailable");
        snprintf(snapshot->lines[3], DEVICE_INFO_LINE_SIZE, "BATTERY %%: N/A");
    }

    wifi_setup_status_t wifi_status;
    wifi_setup_get_status(&wifi_status);
    wifi_ap_record_t access_point;
    if (wifi_status.station_connected &&
        esp_wifi_sta_get_ap_info(&access_point) == ESP_OK) {
        snprintf(snapshot->lines[6], DEVICE_INFO_LINE_SIZE, "WIFI RSSI: %d dBm",
                 (int)access_point.rssi);
    } else {
        snprintf(snapshot->lines[6], DEVICE_INFO_LINE_SIZE, "WIFI RSSI: %s",
                 wifi_status.setup_ap_active ? "Setup AP" : "Disconnected");
    }

    uint8_t mac[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) {
        snprintf(snapshot->lines[7], DEVICE_INFO_LINE_SIZE,
                 "WIFI MAC: %02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1],
                 mac[2], mac[3], mac[4], mac[5]);
    } else {
        snprintf(snapshot->lines[7], DEVICE_INFO_LINE_SIZE,
                 "WIFI MAC: Unavailable");
    }
    snprintf(snapshot->lines[8], DEVICE_INFO_LINE_SIZE, "WIFI IP: %s",
             wifi_status.station_connected && wifi_status.station_ip[0] != '\0'
                 ? wifi_status.station_ip
                 : "Not connected");

    shtc3_reading_t room_reading;
    if (shtc3_sensor_read_powered(&room_reading) == ESP_OK) {
        snprintf(snapshot->lines[4], DEVICE_INFO_LINE_SIZE,
                 "TEMPERATURE: %.1f C", room_reading.temperature_c);
        snprintf(snapshot->lines[5], DEVICE_INFO_LINE_SIZE,
                 "HUMIDITY: %.1f%% RH", room_reading.relative_humidity_percent);
    } else {
        snprintf(snapshot->lines[4], DEVICE_INFO_LINE_SIZE,
                 "TEMPERATURE: Unavailable");
        snprintf(snapshot->lines[5], DEVICE_INFO_LINE_SIZE,
                 "HUMIDITY: Unavailable");
    }

    water_meter_config_t meter_config = {0};
    water_meter_get_config(&meter_config);
#if CONFIG_LWIP_IPV6
    char ha_ip[INET6_ADDRSTRLEN];
#else
    char ha_ip[INET_ADDRSTRLEN];
#endif
    resolve_broker_ip(meter_config.host, wifi_status.station_connected, ha_ip,
                      sizeof(ha_ip));
    snprintf(snapshot->lines[9], DEVICE_INFO_LINE_SIZE, "HA IP: %s", ha_ip);

    water_meter_status_t meter_status = {0};
    water_meter_get_status(&meter_status);
    const char *mqtt_state =
        !meter_status.configured
            ? "Not configured"
            : (meter_status.subscribed
                   ? "Subscribed"
                   : (meter_status.connected ? "Connecting" : "Offline"));
    if (meter_status.last_error[0] != '\0') {
        mqtt_state = "Error";
    }
    snprintf(snapshot->lines[10], DEVICE_INFO_LINE_SIZE, "MQTT: %s",
             mqtt_state);

    if (meter_status.have_reading) {
        snprintf(snapshot->lines[11], DEVICE_INFO_LINE_SIZE, "METER: %.0f L",
                 meter_status.total_litres);
        snprintf(snapshot->lines[12], DEVICE_INFO_LINE_SIZE,
                 "METER UPDATE: %" PRIu32 " SEC AGO",
                 meter_status.reading_age_seconds);
    } else {
        snprintf(snapshot->lines[11], DEVICE_INFO_LINE_SIZE,
                 "METER: No reading");
        snprintf(snapshot->lines[12], DEVICE_INFO_LINE_SIZE,
                 "METER UPDATE: N/A");
    }
    return ESP_OK;
}
