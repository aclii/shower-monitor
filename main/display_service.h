#pragma once

#include "ui_display.h"

/** Initialize SPI, SSD1681, and LVGL once on the application task.
 *  Require non-NULL ssid, password, and dashboard. Hardware setup failures are
 *  fatal. Show the recovery screen or initial dashboard through LVGL and its
 *  shared refresh path. Return false for invalid arguments or failed LVGL
 *  initialization; leave panel power off if LVGL cannot initialize. A failed
 *  startup refresh is logged and still returns true when LVGL is available.
 *  All later UI operations and reboot must run on this task. Panel handles
 *  remain private.
 */
bool display_service_init(bool setup_mode, const char *ssid,
                          const char *password,
                          const ui_display_dashboard_t *dashboard);
/** Display the reboot countdown, power down the panel, then restart. */
void display_service_reboot(void);
