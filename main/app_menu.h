#pragma once

#include <stdbool.h>

#include "freertos/FreeRTOS.h"

typedef enum {
    APP_MENU_BUTTON_BOOT = 0,
    APP_MENU_BUTTON_POWER,
} app_menu_button_t;

typedef enum {
    APP_MENU_REQUEST_NONE = 0,
    APP_MENU_REQUEST_EXIT,
    APP_MENU_REQUEST_RECOVERY,
    APP_MENU_REQUEST_REBOOT,
    APP_MENU_REQUEST_SHUTDOWN,
} app_menu_request_t;

/** Open Settings. Selections persist per menu; entering a submenu starts at 0.
 *  The menu starts closed. All calls run on the application task after display
 *  and service initialization. Rendering, capture, playback, training, and
 *  persistence can block; no worker task or hardware ownership is introduced.
 */
void app_menu_open(void);
/** If open, restore the current menu list after an application-owned overlay.
 */
void app_menu_show_current_page(void);
/** Close and cancel periodic diagnostics without rendering another screen. */
void app_menu_close(void);
/** Whether a menu or diagnostic page is active. While true, the application
 *  suppresses dashboard updates and pauses sound checks/automatic session end.
 *  Meter tracking remains the application's responsibility.
 */
bool app_menu_is_open(void);
/** Handle a debounced short press. Closed menus return NONE without action.
 *  Exit and power actions leave the menu open until the application handles
 *  the request. The menu never resets the CPU or switches off power itself.
 */
app_menu_request_t app_menu_handle_button(app_menu_button_t button);
/** Run periodic diagnostics when due. Call once per application-loop pass. */
void app_menu_poll(TickType_t now);
/** Return the next diagnostic deadline, or false when no work is scheduled.
 *  A false result leaves output unchanged; NULL returns false.
 */
bool app_menu_get_deadline(TickType_t *deadline);
