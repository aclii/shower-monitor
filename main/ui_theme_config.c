#include "ui_theme_config.h"

#include <stdbool.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "settings_store.h"

#define UI_THEME_SETTINGS_KEY "ui_theme"

static const char *TAG = "ui_theme_config";
static ui_theme_t s_theme = UI_THEME_LIGHT;
static SemaphoreHandle_t s_mutex;
static bool s_initialized;
static ui_theme_change_callback_t s_change_callback;
static void *s_change_context;

static bool theme_is_valid(ui_theme_t theme)
{
    return theme == UI_THEME_LIGHT || theme == UI_THEME_DARK;
}

esp_err_t ui_theme_config_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    uint64_t record = UI_THEME_LIGHT;
    const esp_err_t err =
        settings_store_read_u64(UI_THEME_SETTINGS_KEY, &record);
    if (err == ESP_OK && record <= UI_THEME_DARK) {
        s_theme = (ui_theme_t)record;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "Saved theme invalid or unreadable; using light theme");
    }
    s_initialized = true;
    return ESP_OK;
}

esp_err_t ui_theme_config_get(ui_theme_t *theme)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (theme == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *theme = s_theme;
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t ui_theme_config_save(ui_theme_t theme)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!theme_is_valid(theme)) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const esp_err_t err =
        settings_store_write_u64(UI_THEME_SETTINGS_KEY, (uint64_t)theme);
    ui_theme_change_callback_t callback = NULL;
    void *context = NULL;
    if (err == ESP_OK && theme != s_theme) {
        s_theme = theme;
        callback = s_change_callback;
        context = s_change_context;
        ESP_LOGI(TAG, "UI theme set to %s", ui_theme_config_name(theme));
    }
    xSemaphoreGive(s_mutex);
    if (callback != NULL) {
        callback(context);
    }
    return err;
}

esp_err_t
ui_theme_config_set_change_callback(ui_theme_change_callback_t callback,
                                    void *context)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_change_callback = callback;
    s_change_context = context;
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

const char *ui_theme_config_name(ui_theme_t theme)
{
    switch (theme) {
    case UI_THEME_LIGHT:
        return "light";
    case UI_THEME_DARK:
        return "dark";
    default:
        return "unknown";
    }
}
