#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"

typedef enum {
    UI_CLASSIFIER_UNKNOWN = 0,
    UI_CLASSIFIER_NO_WATER,
    UI_CLASSIFIER_WATER,
} ui_classifier_state_t;

typedef struct {
    bool wifi_connected;
    int8_t wifi_rssi;
    bool battery_voltage_valid;
    uint32_t battery_mv;
    ui_classifier_state_t classifier_state;
    bool consumption_valid;
    bool session_active;
    uint32_t session_elapsed_seconds;
    uint8_t session_quiet_indicator_count;
    uint8_t session_meter_indicator_count;
    bool wake_up_action;
    uint32_t litres;
    bool last_session_time_valid;
    int64_t last_session_epoch;
    bool last_session_duration_valid;
    uint32_t last_session_duration_seconds;
} ui_display_dashboard_t;

typedef struct {
    const char *heading;
    const char *const *lines;
    size_t line_count;
} ui_display_info_section_t;

bool ui_display_init(esp_lcd_panel_handle_t panel,
                     esp_lcd_panel_io_handle_t panel_io, gpio_num_t power_pin,
                     gpio_num_t busy_pin);
/** Apply the saved UI theme on the application task after initialization.
 *  Preserve the current screen and force a full refresh only when the theme
 *  changes. A failed refresh returns false and is retried on the next call.
 */
bool ui_display_apply_theme(void);
/** Show recovery Wi-Fi credentials, QR code, portal address, and ACTIVE MODE.
 *  Call after initialization on the application task with non-NULL strings.
 *  Copy text into LVGL objects; callers retain ownership of the input strings.
 *  Use manual credential labels if QR generation fails. The shared full refresh
 *  powers down the panel on success. Return false on invalid input, missing
 *  initialization, or a failed refresh.
 */
bool ui_display_show_recovery(const char *ssid, const char *password,
                              const char *ip_address);
bool ui_display_show_lines(const char *title, const char *const lines[],
                           size_t line_count, const char *footer);
bool ui_display_show_info(const char *title, const char *const lines[],
                          size_t line_count, const char *footer);
bool ui_display_show_live_info(const char *title, const char *const lines[],
                               size_t line_count, const char *footer);
bool ui_display_update_live_info(const char *const lines[], size_t line_count);
bool ui_display_show_sectioned_info(const char *title,
                                    const ui_display_info_section_t sections[],
                                    size_t section_count, const char *footer);
bool ui_display_show_live_sectioned_info(
    const char *title, const ui_display_info_section_t sections[],
    size_t section_count, const char *footer);
bool ui_display_show_live_sectioned_info_compact(
    const char *title, const ui_display_info_section_t sections[],
    size_t section_count, const char *footer);
bool ui_display_show_dashboard(const ui_display_dashboard_t *dashboard);
bool ui_display_update_dashboard(const ui_display_dashboard_t *dashboard);
/** Leave a power-on hint on the e-paper after shutdown. */
bool ui_display_show_power_off(void);
/** Show the reboot screen with a single 0-9 digit in the 10x font.
 *  Call after initialization on the application task. The initial frame uses a
 *  full refresh and leaves the panel awake for subsequent digit updates.
 *  Return false for invalid input, missing initialization, or a failed refresh.
 */
bool ui_display_show_reboot_countdown(unsigned int seconds_remaining);
/** Update only the countdown label through the shared LVGL refresh path.
 *  Require the reboot screen to be active and seconds_remaining to be 0-9.
 *  Call ui_display_power_down() after the countdown or a refresh failure.
 */
bool ui_display_update_reboot_countdown(unsigned int seconds_remaining);
void ui_display_power_down(void);
bool ui_display_show_menu(const char *title, const char *const items[],
                          size_t item_count, unsigned int selected,
                          const char *footer, const char *hint);
bool ui_display_update_menu_items(const char *const items[], size_t item_count);
/** Render a controller-selected row through the existing partial refresh path.
 *  Call on the application task with an active menu and an in-range selection.
 *  Return false for invalid state/input or a refresh failure.
 */
bool ui_display_set_menu_selection(unsigned int selected);
