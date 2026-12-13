#include "device_config.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_identity.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings_store.h"

#define DEVICE_LOCATION_KEY "location"

_Static_assert(sizeof(APP_DISPLAY_NAME " - ") + DEVICE_LOCATION_SIZE - 1U <=
                   DEVICE_NAME_SIZE,
               "Device name must fit the product name and location");

static const char *TAG = "device_config";
static device_config_t s_config;
static SemaphoreHandle_t s_mutex;
static bool s_initialized;

static bool valid_text(const char *text, size_t length)
{
    for (size_t index = 0U; index < length;) {
        const uint8_t first = (uint8_t)text[index++];
        uint32_t codepoint = first;
        size_t remaining = 0U;
        uint32_t minimum = 0U;
        if (first >= 0xc2U && first <= 0xdfU) {
            codepoint = first & 0x1fU;
            remaining = 1U;
            minimum = 0x80U;
        } else if (first >= 0xe0U && first <= 0xefU) {
            codepoint = first & 0x0fU;
            remaining = 2U;
            minimum = 0x800U;
        } else if (first >= 0xf0U && first <= 0xf4U) {
            codepoint = first & 0x07U;
            remaining = 3U;
            minimum = 0x10000U;
        } else if (first >= 0x80U) {
            return false;
        }
        if (remaining > length - index)
            return false;
        for (size_t byte = 0U; byte < remaining; ++byte) {
            const uint8_t next = (uint8_t)text[index++];
            if ((next & 0xc0U) != 0x80U)
                return false;
            codepoint = (codepoint << 6U) | (next & 0x3fU);
        }
        if (codepoint < minimum || codepoint > 0x10ffffU ||
            (codepoint >= 0xd800U && codepoint <= 0xdfffU) ||
            codepoint < 0x20U || (codepoint >= 0x7fU && codepoint <= 0x9fU)) {
            return false;
        }
    }
    return true;
}

static bool normalize(const device_config_t *input, device_config_t *output)
{
    if (input == NULL)
        return false;
    size_t end = strnlen(input->location, sizeof(input->location));
    if (end == sizeof(input->location) || !valid_text(input->location, end)) {
        return false;
    }
    size_t start = 0U;
    while (start < end && input->location[start] == ' ')
        ++start;
    while (end > start && input->location[end - 1U] == ' ')
        --end;
    memset(output, 0, sizeof(*output));
    memcpy(output->location, input->location + start, end - start);
    return true;
}

esp_err_t device_config_init(void)
{
    if (s_initialized)
        return ESP_OK;
    if (s_mutex == NULL)
        s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL)
        return ESP_ERR_NO_MEM;
    device_config_t saved = {0};
    const esp_err_t err = settings_store_read_blob(
        SETTINGS_STORE_NAMESPACE, DEVICE_LOCATION_KEY, &saved, sizeof(saved));
    if ((err != ESP_OK || !normalize(&saved, &s_config)) &&
        err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG,
                 "Saved location invalid or unreadable; using no location");
    }
    s_initialized = true;
    return ESP_OK;
}

esp_err_t device_config_get(device_config_t *config)
{
    if (!s_initialized)
        return ESP_ERR_INVALID_STATE;
    if (config == NULL)
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *config = s_config;
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t device_config_save(const device_config_t *config)
{
    if (!s_initialized)
        return ESP_ERR_INVALID_STATE;
    device_config_t normalized;
    if (!normalize(config, &normalized))
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    esp_err_t err = ESP_OK;
    if (memcmp(&s_config, &normalized, sizeof(normalized)) != 0) {
        err = settings_store_write_blob(SETTINGS_STORE_NAMESPACE,
                                        DEVICE_LOCATION_KEY, &normalized,
                                        sizeof(normalized));
        if (err == ESP_OK)
            s_config = normalized;
    }
    xSemaphoreGive(s_mutex);
    return err;
}

esp_err_t device_config_get_name(const char *override, char *name,
                                 size_t capacity)
{
    if (name == NULL || capacity == 0U)
        return ESP_ERR_INVALID_ARG;
    device_config_t config;
    const esp_err_t err = device_config_get(&config);
    if (err != ESP_OK)
        return err;
    int length;
    if (override != NULL && override[0] != '\0') {
        length = snprintf(name, capacity, "%s", override);
    } else {
        length =
            snprintf(name, capacity, "%s%s%s", APP_DISPLAY_NAME,
                     config.location[0] != '\0' ? " - " : "", config.location);
    }
    return length >= 0 && (size_t)length < capacity ? ESP_OK
                                                    : ESP_ERR_INVALID_SIZE;
}

esp_err_t device_config_format_hostname(const char *name, char *hostname,
                                        size_t capacity)
{
    if (hostname == NULL || capacity < DEVICE_HOSTNAME_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *source = name != NULL ? name : "";
    size_t written = 0U;
    bool separator_pending = false;
    for (const unsigned char *cursor = (const unsigned char *)source;
         *cursor != '\0' && written < DEVICE_HOSTNAME_SIZE - 1U; ++cursor) {
        unsigned char character = *cursor;
        const bool letter = (character >= 'A' && character <= 'Z') ||
                            (character >= 'a' && character <= 'z');
        if (letter || (character >= '0' && character <= '9')) {
            if (separator_pending && written < DEVICE_HOSTNAME_SIZE - 2U) {
                hostname[written++] = '-';
            }
            if (character >= 'A' && character <= 'Z')
                character += 'a' - 'A';
            hostname[written++] = (char)character;
            separator_pending = false;
        } else if (written > 0U) {
            separator_pending = true;
        }
    }
    if (written == 0U) {
        (void)snprintf(hostname, capacity, "%s", APP_DEFAULT_HOSTNAME);
    } else {
        hostname[written] = '\0';
    }
    return ESP_OK;
}
