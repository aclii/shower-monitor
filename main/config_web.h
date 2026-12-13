#pragma once

#include "esp_err.h"

/** Start HTTP on the available Wi-Fi interfaces, including home Wi-Fi.
 *  Also start captive DNS when the recovery AP is active. Safe to repeat;
 *  a repeated call retries optional DNS startup without restarting HTTP.
 *  Initialize Wi-Fi and configuration modules first; call on the application
 *  task. HTTP remains available across the recovery-to-active transition.
 */
esp_err_t config_web_start(void);

/** Stop captive DNS before disabling the recovery AP; keep HTTP running.
 *  Call on the application task. Safe to repeat.
 */
void config_web_stop_captive_dns(void);

/* Stop HTTP and captive DNS on the application task. Safe to repeat. */
esp_err_t config_web_stop(void);
