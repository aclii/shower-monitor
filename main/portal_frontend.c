#include "portal_frontend.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_identity.h"
#include "device_config.h"
#include "ui_theme_config.h"
#include "water_meter.h"
#include "esp_app_desc.h"

#define PORTAL_METADATA_SIZE 1536U

extern const uint8_t
    portal_prefix_start[] __asm__("_binary_portal_prefix_html_start");
extern const uint8_t
    portal_prefix_end[] __asm__("_binary_portal_prefix_html_end");
extern const uint8_t
    portal_middle_start[] __asm__("_binary_portal_middle_html_start");
extern const uint8_t
    portal_middle_end[] __asm__("_binary_portal_middle_html_end");
extern const uint8_t
    portal_suffix_start[] __asm__("_binary_portal_suffix_html_start");
extern const uint8_t
    portal_suffix_end[] __asm__("_binary_portal_suffix_html_end");
extern const uint8_t portal_js_start[] __asm__("_binary_app_js_gz_start");
extern const uint8_t portal_js_end[] __asm__("_binary_app_js_gz_end");
extern const uint8_t portal_css_start[] __asm__("_binary_app_css_gz_start");
extern const uint8_t portal_css_end[] __asm__("_binary_app_css_gz_end");

/* Linker boundary symbols describe one flash range, not C array objects. */
static size_t asset_size(const uint8_t *start, const uint8_t *end)
{
    return (uintptr_t)end - (uintptr_t)start;
}

/* The JSON is also embedded in a script element. Escape HTML delimiters as
 * well as JSON characters so image metadata cannot terminate the element. */
static bool escape_bootstrap_string(const char *input, char *output,
                                    size_t capacity)
{
    size_t written = 0;
    for (const unsigned char *cursor = (const unsigned char *)input;
         *cursor != '\0'; ++cursor) {
        if (*cursor < 0x20 || *cursor == '"' || *cursor == '\\' ||
            *cursor == '<' || *cursor == '>' || *cursor == '&') {
            if (written + 6U >= capacity) {
                return false;
            }
            snprintf(output + written, capacity - written, "\\u%04x",
                     (unsigned)*cursor);
            written += 6U;
        } else {
            if (written + 1U >= capacity) {
                return false;
            }
            output[written++] = (char)*cursor;
        }
    }
    output[written] = '\0';
    return true;
}

static int format_bootstrap(char *response, size_t capacity, const char *theme)
{
    const esp_app_desc_t *image = esp_app_get_description();
    char name[sizeof(APP_DISPLAY_NAME) * 6U];
    char version[sizeof(image->version) * 6U];
    char host[sizeof(WATER_METER_DEFAULT_HOST) * 6U];
    device_config_t config;
    char default_name[DEVICE_NAME_SIZE];
    char location[DEVICE_LOCATION_SIZE * 6U];
    char escaped_default_name[DEVICE_NAME_SIZE * 6U];
    if (device_config_get(&config) != ESP_OK ||
        device_config_get_name(NULL, default_name, sizeof(default_name)) !=
            ESP_OK ||
        !escape_bootstrap_string(config.location, location, sizeof(location)) ||
        !escape_bootstrap_string(default_name, escaped_default_name,
                                 sizeof(escaped_default_name))) {
        return -1;
    }
    if (!escape_bootstrap_string(APP_DISPLAY_NAME, name, sizeof(name)) ||
        !escape_bootstrap_string(image->version, version, sizeof(version)) ||
        !escape_bootstrap_string(WATER_METER_DEFAULT_HOST, host,
                                 sizeof(host))) {
        return -1;
    }
    return snprintf(response, capacity,
                    "{\"name\":\"%s\",\"version\":\"%s\",\"theme\":\"%s\","
                    "\"location\":\"%s\",\"location_max_bytes\":%u,"
                    "\"defaults\":{\"mqtt_host\":\"%s\",\"mqtt_port\":%u,"
                    "\"ha_device_name\":\"%s\"}}",
                    name, version, theme, location,
                    (unsigned)(DEVICE_LOCATION_SIZE - 1U), host,
                    (unsigned)WATER_METER_DEFAULT_PORT, escaped_default_name);
}

static const char *current_theme(void)
{
    ui_theme_t theme = UI_THEME_LIGHT;
    (void)ui_theme_config_get(&theme);
    return ui_theme_config_name(theme);
}

static esp_err_t index_handler(httpd_req_t *request)
{
    const char *theme = current_theme();
    char bootstrap[PORTAL_METADATA_SIZE];
    const int length = format_bootstrap(bootstrap, sizeof(bootstrap), theme);
    if (length < 0 || (size_t)length >= sizeof(bootstrap)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not load device information");
    }
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    const struct {
        const uint8_t *data;
        size_t length;
    } chunks[] = {
        {portal_prefix_start,
         asset_size(portal_prefix_start, portal_prefix_end)},
        {(const uint8_t *)theme, strlen(theme)},
        {portal_middle_start,
         asset_size(portal_middle_start, portal_middle_end)},
        {(const uint8_t *)bootstrap, (size_t)length},
        {portal_suffix_start,
         asset_size(portal_suffix_start, portal_suffix_end)},
    };
    for (size_t index = 0; index < sizeof(chunks) / sizeof(chunks[0]);
         ++index) {
        const esp_err_t err = httpd_resp_send_chunk(
            request, (const char *)chunks[index].data, chunks[index].length);
        if (err != ESP_OK) {
            return err;
        }
    }
    return httpd_resp_send_chunk(request, NULL, 0);
}

esp_err_t portal_frontend_send_metadata(httpd_req_t *request)
{
    char response[PORTAL_METADATA_SIZE];
    const int length =
        format_bootstrap(response, sizeof(response), current_theme());
    if (length < 0 || (size_t)length >= sizeof(response)) {
        return httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "Could not load device information");
    }
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, response, length);
}

static esp_err_t script_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "application/javascript; charset=utf-8");
    httpd_resp_set_hdr(request, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(request, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(request, (const char *)portal_js_start,
                           asset_size(portal_js_start, portal_js_end));
}

static esp_err_t stylesheet_handler(httpd_req_t *request)
{
    httpd_resp_set_type(request, "text/css; charset=utf-8");
    httpd_resp_set_hdr(request, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(request, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(request, (const char *)portal_css_start,
                           asset_size(portal_css_start, portal_css_end));
}

esp_err_t portal_frontend_register(httpd_handle_t server)
{
    if (server == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    static const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = index_handler},
        {.uri = "/api/portal",
         .method = HTTP_GET,
         .handler = portal_frontend_send_metadata},
        {.uri = "/app.js", .method = HTTP_GET, .handler = script_handler},
        {.uri = "/app.css", .method = HTTP_GET, .handler = stylesheet_handler},
    };
    _Static_assert(sizeof(routes) / sizeof(routes[0]) ==
                       PORTAL_FRONTEND_URI_COUNT,
                   "Update the HTTP URI budget when frontend routes change");
    for (size_t index = 0; index < PORTAL_FRONTEND_URI_COUNT; ++index) {
        const esp_err_t err =
            httpd_register_uri_handler(server, &routes[index]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}
