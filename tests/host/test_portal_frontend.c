#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "portal_frontend.h"
#include "device_config.h"
#include "app_identity.h"
#include "ui_theme_config.h"
#include "esp_app_desc.h"

struct httpd_req {
    char body[2048];
    size_t length;
    const char *type;
    const char *encoding;
    const char *cache;
    bool finished;
    unsigned chunks;
    unsigned fail_chunk;
};

static httpd_uri_t s_routes[PORTAL_FRONTEND_URI_COUNT];
static unsigned s_registered;
static unsigned s_fail_registration;
static ui_theme_t s_theme = UI_THEME_DARK;
static esp_err_t s_theme_error;
static esp_app_desc_t s_image = {.version = "1.2.3"};
static char s_location[DEVICE_LOCATION_SIZE];

esp_err_t device_config_get(device_config_t *config)
{
    if (config == NULL)
        return ESP_ERR_INVALID_ARG;
    memset(config, 0, sizeof(*config));
    snprintf(config->location, sizeof(config->location), "%s", s_location);
    return ESP_OK;
}

esp_err_t device_config_get_name(const char *override, char *name,
                                 size_t capacity)
{
    if (name == NULL || capacity == 0U)
        return ESP_ERR_INVALID_ARG;
    (void) override;
    const int length = snprintf(name, capacity, "%s%s%s", APP_DISPLAY_NAME,
                                s_location[0] != '\0' ? " - " : "", s_location);
    return length >= 0 && (size_t)length < capacity ? ESP_OK
                                                    : ESP_ERR_INVALID_SIZE;
}

const esp_app_desc_t *esp_app_get_description(void) { return &s_image; }

esp_err_t ui_theme_config_get(ui_theme_t *theme)
{
    if (s_theme_error == ESP_OK) {
        *theme = s_theme;
    }
    return s_theme_error;
}

const char *ui_theme_config_name(ui_theme_t theme)
{
    return theme == UI_THEME_DARK ? "dark" : "light";
}

esp_err_t httpd_register_uri_handler(httpd_handle_t server,
                                     const httpd_uri_t *route)
{
    assert(server != NULL);
    if (s_fail_registration == s_registered + 1U) {
        return ESP_ERR_NO_MEM;
    }
    assert(s_registered < PORTAL_FRONTEND_URI_COUNT);
    s_routes[s_registered++] = *route;
    return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t *request, const char *type)
{
    request->type = type;
    return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t *request, const char *name,
                             const char *value)
{
    if (strcmp(name, "Content-Encoding") == 0) {
        request->encoding = value;
    } else if (strcmp(name, "Cache-Control") == 0) {
        request->cache = value;
    }
    return ESP_OK;
}

esp_err_t httpd_resp_send_chunk(httpd_req_t *request, const char *data,
                                ptrdiff_t length)
{
    if (++request->chunks == request->fail_chunk) {
        return ESP_FAIL;
    }
    assert(length >= 0);
    assert(request->length + (size_t)length < sizeof(request->body));
    if (length > 0) {
        memcpy(request->body + request->length, data, (size_t)length);
        request->length += (size_t)length;
    } else {
        request->finished = true;
    }
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *request, const char *data,
                          ptrdiff_t length)
{
    request->finished = true;
    return httpd_resp_send_chunk(request, data, length);
}

esp_err_t httpd_resp_send_err(httpd_req_t *request, httpd_err_code_t code,
                              const char *message)
{
    (void)request;
    (void)code;
    (void)message;
    assert(false);
    return ESP_FAIL;
}

static esp_err_t get(const char *path, httpd_req_t *request)
{
    for (unsigned index = 0; index < s_registered; ++index) {
        if (strcmp(path, s_routes[index].uri) == 0) {
            return s_routes[index].handler(request);
        }
    }
    assert(false);
    return ESP_FAIL;
}

int main(void)
{
    assert(portal_frontend_register(NULL) == ESP_ERR_INVALID_ARG);
    s_fail_registration = 3;
    assert(portal_frontend_register((void *)1) == ESP_ERR_NO_MEM);
    assert(s_registered == 2);
    s_registered = 0;
    s_fail_registration = 0;
    assert(portal_frontend_register((void *)1) == ESP_OK);

    httpd_req_t page = {0};
    assert(get("/", &page) == ESP_OK);
    assert(page.finished);
    assert(strstr(page.body, "<html data-theme=\"dark\">") != NULL);
    assert(strstr(page.body, "\"version\":\"1.2.3\"") != NULL);
    assert(strstr(page.body, "\"mqtt_host\":\"homeassistant.local\"") != NULL);
    assert(strstr(page.body, "\"mqtt_port\":1883") != NULL);
    assert(strstr(page.body, "\"location\":\"\"") != NULL);
    assert(strstr(page.body, "\"location_max_bytes\":30") != NULL);
    assert(strcmp(page.cache, "no-store") == 0);

    strcpy(s_location, "Ground floor");
    httpd_req_t located = {0};
    assert(get("/api/portal", &located) == ESP_OK);
    assert(strstr(located.body, "\"location\":\"Ground floor\"") != NULL);
    assert(strstr(located.body,
                  "\"ha_device_name\":\"Shower Monitor - Ground floor\"") !=
           NULL);
    strcpy(s_location, "</script>\"\\&");

    /* App metadata must not close the bootstrap script or corrupt its JSON. */
    strcpy(s_image.version, "</script>\"\\\n&");
    httpd_req_t escaped = {0};
    assert(get("/", &escaped) == ESP_OK);
    assert(strstr(escaped.body,
                  "\\u003c/script\\u003e\\u0022\\u005c\\u000a\\u0026") != NULL);
    assert(strstr(escaped.body, "\\u003c/script\\u003e\\u0022\\u005c\\u0026") !=
           NULL);
    assert(strstr(escaped.body, "</script>") ==
           escaped.body + escaped.length - strlen("</script></html>"));

    s_theme_error = ESP_FAIL;
    httpd_req_t metadata = {0};
    assert(get("/api/portal", &metadata) == ESP_OK);
    assert(strcmp(metadata.type, "application/json") == 0);
    assert(strstr(metadata.body, "\"theme\":\"light\"") != NULL);

    httpd_req_t interrupted = {.fail_chunk = 3};
    assert(get("/", &interrupted) == ESP_FAIL);
    assert(interrupted.chunks == 3);
    assert(!interrupted.finished);

    const char *assets[] = {"/app.js", "/app.css"};
    for (unsigned index = 0; index < 2; ++index) {
        httpd_req_t asset = {0};
        assert(get(assets[index], &asset) == ESP_OK);
        assert(strcmp(asset.encoding, "gzip") == 0);
        assert(strcmp(asset.cache, "no-cache") == 0);
        assert(asset.length == 4);
        assert((unsigned char)asset.body[0] == 0x1f);
        assert((unsigned char)asset.body[1] == 0x8b);
    }
    puts("Portal streaming, bootstrap escaping, cache headers and failures "
         "passed");
    return 0;
}
