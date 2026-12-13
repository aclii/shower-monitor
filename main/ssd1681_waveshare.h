#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"

/** Start a full update using the Waveshare LUT and selected RAM inversion.
 *  Use BW inversion for the light theme and RW inversion for the dark theme.
 *  Drive the light border with LUT1 and the dark border at fixed VSH1.
 *  Serialized application-task access is required. The first SPI failure is
 *  returned.
 */
esp_err_t
ssd1681_waveshare_start_full_refresh(esp_lcd_panel_handle_t panel,
                                     esp_lcd_panel_io_handle_t panel_io,
                                     bool invert_colors);
esp_err_t
ssd1681_waveshare_activate_full_refresh(esp_lcd_panel_io_handle_t panel_io,
                                        bool invert_colors);
bool ssd1681_waveshare_wait_refresh(gpio_num_t busy_pin, TickType_t timeout);

/** Reset and prepare a partial update with the same image-inversion policy as
 *  the full update. Keep the border at high impedance and reapply polarity
 *  after reset; return false on any failure.
 */
bool ssd1681_waveshare_partial_begin(esp_lcd_panel_handle_t panel,
                                     esp_lcd_panel_io_handle_t panel_io,
                                     gpio_num_t busy_pin, bool invert_colors);
esp_err_t ssd1681_waveshare_partial_write(esp_lcd_panel_handle_t panel,
                                          int x_start, int y_start, int width,
                                          int height, const uint8_t *bitmap);
bool ssd1681_waveshare_partial_end(esp_lcd_panel_io_handle_t panel_io,
                                   gpio_num_t busy_pin);
