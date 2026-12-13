#pragma once

#include "esp_err.h"

typedef enum {
    UI_THEME_LIGHT = 0,
    UI_THEME_DARK,
} ui_theme_t;

typedef void (*ui_theme_change_callback_t)(void *context);

/** Load the saved theme, or light by default. Call after NVS initialization. */
esp_err_t ui_theme_config_init(void);
/** Copy the saved theme into non-NULL output; requires successful init. */
esp_err_t ui_theme_config_get(ui_theme_t *theme);
/** Validate and commit a theme before publishing it to readers.
 *  Requires init. Failure preserves the previous theme and sends no callback.
 *  After a change, call the registered callback outside the settings lock on
 *  the saving task. The callback must notify the application task, without
 *  blocking or accessing LVGL.
 */
esp_err_t ui_theme_config_save(ui_theme_t theme);
/** Register a change callback, or NULL to unregister. Requires init.
 *  Register once before serving configuration requests; context must remain
 *  valid while a save can invoke the callback.
 */
esp_err_t
ui_theme_config_set_change_callback(ui_theme_change_callback_t callback,
                                    void *context);
/** Static portal value: "light", "dark", or "unknown" for an invalid theme. */
const char *ui_theme_config_name(ui_theme_t theme);
