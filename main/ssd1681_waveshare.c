#include "ssd1681_waveshare.h"

#include "esp_lcd_panel_ssd1681.h"
#include "esp_lcd_ssd1681_commands.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "ssd1681_waveshare_1in54_lut.h"

#define SSD1681_WAVESHARE_LUT_DATA_SIZE 153U
#define SSD1681_WAVESHARE_FULL_REFRESH_MODE 0xFFU
#define SSD1681_WAVESHARE_PARTIAL_REFRESH_MODE 0xCCU
#define SSD1681_WAVESHARE_BORDER_LIGHT 0x01U
/* Fix VBD at VSH1 during the full refresh instead of following a LUT. */
#define SSD1681_WAVESHARE_BORDER_DARK 0x50U
#define SSD1681_WAVESHARE_BORDER_HIGH_IMPEDANCE 0xC0U
#define SSD1681_WAVESHARE_REFRESH_START_DELAY_MS 10U
#define SSD1681_WAVESHARE_BUSY_POLL_INTERVAL_MS 5U
#define SSD1681_WAVESHARE_PARTIAL_REFRESH_TIMEOUT_MS 5000U

static const char *TAG = "ssd1681_waveshare";

static esp_err_t load_waveform_lut(esp_lcd_panel_io_handle_t panel_io,
                                   const uint8_t *lut)
{
    /* The six trailing bytes configure registers outside the waveform RAM.
     * The managed component's loader incorrectly sends the end option to 0x22.
     */
    const uint8_t *settings = lut + SSD1681_WAVESHARE_LUT_DATA_SIZE;
    esp_err_t err =
        esp_lcd_panel_io_tx_param(panel_io, SSD1681_CMD_SET_LUT_REG, lut,
                                  SSD1681_WAVESHARE_LUT_DATA_SIZE);
    if (err == ESP_OK) {
        err = esp_lcd_panel_io_tx_param(panel_io, SSD1681_CMD_SET_END_OPTION,
                                        &settings[0], 1);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_io_tx_param(
            panel_io, SSD1681_CMD_SET_GATE_DRIVING_VOLTAGE, &settings[1], 1);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_io_tx_param(
            panel_io, SSD1681_CMD_SET_SRC_DRIVING_VOLTAGE, &settings[2], 3);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_io_tx_param(panel_io, SSD1681_CMD_SET_VCOM_REG,
                                        &settings[5], 1);
    }
    return err;
}

bool ssd1681_waveshare_wait_refresh(gpio_num_t busy_pin, TickType_t timeout)
{
    if (busy_pin < 0) {
        return false;
    }

    const TickType_t start = xTaskGetTickCount();
    const TickType_t poll_ticks =
        pdMS_TO_TICKS(SSD1681_WAVESHARE_BUSY_POLL_INTERVAL_MS);
    bool saw_busy = false;

    /* Ignore idle-low, then wait for BUSY to assert and deassert. */
    vTaskDelay(pdMS_TO_TICKS(SSD1681_WAVESHARE_REFRESH_START_DELAY_MS));
    while ((TickType_t)(xTaskGetTickCount() - start) < timeout) {
        if (gpio_get_level(busy_pin) != 0) {
            saw_busy = true;
        } else if (saw_busy) {
            return true;
        }
        vTaskDelay(poll_ticks > 0 ? poll_ticks : 1);
    }
    return false;
}

static bool wait_until_idle(gpio_num_t busy_pin, TickType_t timeout)
{
    const TickType_t start = xTaskGetTickCount();
    const TickType_t poll_ticks =
        pdMS_TO_TICKS(SSD1681_WAVESHARE_BUSY_POLL_INTERVAL_MS);
    while ((TickType_t)(xTaskGetTickCount() - start) < timeout) {
        if (gpio_get_level(busy_pin) == 0) {
            return true;
        }
        vTaskDelay(poll_ticks > 0 ? poll_ticks : 1);
    }
    return false;
}

esp_err_t
ssd1681_waveshare_start_full_refresh(esp_lcd_panel_handle_t panel,
                                     esp_lcd_panel_io_handle_t panel_io,
                                     bool invert_colors)
{
    if (panel == NULL || panel_io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint8_t *full_refresh_lut =
        SSD1681_WAVESHARE_1IN54_V2_LUT_FULL_REFRESH;

    esp_err_t err = load_waveform_lut(panel_io, full_refresh_lut);
    return err == ESP_OK ? ssd1681_waveshare_activate_full_refresh(
                               panel_io, invert_colors)
                         : err;
}

esp_err_t
ssd1681_waveshare_activate_full_refresh(esp_lcd_panel_io_handle_t panel_io,
                                        bool invert_colors)
{
    if (panel_io == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Drive the light border with LUT1 and the dark border at fixed VSH1. */
    const uint8_t border_control = invert_colors
                                       ? SSD1681_WAVESHARE_BORDER_DARK
                                       : SSD1681_WAVESHARE_BORDER_LIGHT;
    const uint8_t display_control = invert_colors
                                        ? SSD1681_PARAM_COLOR_RW_INVERSE_BIT
                                        : SSD1681_PARAM_COLOR_BW_INVERSE_BIT;
    const uint8_t update_control = SSD1681_WAVESHARE_FULL_REFRESH_MODE;
    esp_err_t err = esp_lcd_panel_io_tx_param(
        panel_io, SSD1681_CMD_SET_BORDER_WAVEFORM, &border_control, 1);
    if (err == ESP_OK) {
        err = esp_lcd_panel_io_tx_param(panel_io, SSD1681_CMD_DISP_UPDATE_CTRL,
                                        &display_control, 1);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_io_tx_param(
            panel_io, SSD1681_CMD_SET_DISP_UPDATE_CTRL, &update_control, 1);
    }
    if (err == ESP_OK) {
        err = esp_lcd_panel_io_tx_param(
            panel_io, SSD1681_CMD_ACTIVE_DISP_UPDATE_SEQ, NULL, 0);
    }
    return err;
}

bool ssd1681_waveshare_partial_begin(esp_lcd_panel_handle_t panel,
                                     esp_lcd_panel_io_handle_t panel_io,
                                     gpio_num_t busy_pin, bool invert_colors)
{
    if (panel == NULL || panel_io == NULL || busy_pin < 0) {
        return false;
    }

    /* Reset and wake the controller before programming the waveform. */
    esp_err_t err = esp_lcd_panel_reset(panel);
    if (err == ESP_OK) {
        err = esp_lcd_panel_disp_on_off(panel, true);
    }
    if (err == ESP_OK) {
        const uint8_t *partial_lut =
            SSD1681_WAVESHARE_1IN54_V2_LUT_FAST_REFRESH_KEEP;
        err = load_waveform_lut(panel_io, partial_lut);
    }
    if (err == ESP_OK &&
        !wait_until_idle(
            busy_pin,
            pdMS_TO_TICKS(SSD1681_WAVESHARE_PARTIAL_REFRESH_TIMEOUT_MS))) {
        ESP_LOGE(TAG, "Timed out loading partial waveform LUT");
        return false;
    }
    if (err == ESP_OK) {
        /* Preserve the border established by the last full refresh. */
        const uint8_t border_control = SSD1681_WAVESHARE_BORDER_HIGH_IMPEDANCE;
        err = esp_lcd_panel_io_tx_param(
            panel_io, SSD1681_CMD_SET_BORDER_WAVEFORM, &border_control, 1);
    }
    if (err == ESP_OK) {
        /* Reapply the selected RAM inversion after every controller reset. */
        const uint8_t display_control =
            invert_colors ? SSD1681_PARAM_COLOR_RW_INVERSE_BIT
                          : SSD1681_PARAM_COLOR_BW_INVERSE_BIT;
        err = esp_lcd_panel_io_tx_param(panel_io, SSD1681_CMD_DISP_UPDATE_CTRL,
                                        &display_control, 1);
    }
    if (err == ESP_OK) {
        const uint8_t refresh_mode = SSD1681_WAVESHARE_PARTIAL_REFRESH_MODE;
        err = esp_lcd_panel_io_tx_param(
            panel_io, SSD1681_CMD_SET_DISP_UPDATE_CTRL, &refresh_mode, 1);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not prepare partial refresh: %s",
                 esp_err_to_name(err));
        return false;
    }
    return true;
}

esp_err_t ssd1681_waveshare_partial_write(esp_lcd_panel_handle_t panel,
                                          int x_start, int y_start, int width,
                                          int height, const uint8_t *bitmap)
{
    if (panel == NULL || bitmap == NULL || x_start < 0 || y_start < 0 ||
        width <= 0 || height <= 0 || (x_start % 8) != 0 || (width % 8) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err =
        epaper_panel_set_bitmap_color(panel, SSD1681_EPAPER_BITMAP_BLACK);
    if (err != ESP_OK) {
        return err;
    }
    return esp_lcd_panel_draw_bitmap(panel, x_start, y_start, x_start + width,
                                     y_start + height, bitmap);
}

bool ssd1681_waveshare_partial_end(esp_lcd_panel_io_handle_t panel_io,
                                   gpio_num_t busy_pin)
{
    if (panel_io == NULL || busy_pin < 0) {
        return false;
    }

    const esp_err_t err = esp_lcd_panel_io_tx_param(
        panel_io, SSD1681_CMD_ACTIVE_DISP_UPDATE_SEQ, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start partial refresh: %s",
                 esp_err_to_name(err));
        return false;
    }
    if (!ssd1681_waveshare_wait_refresh(
            busy_pin,
            pdMS_TO_TICKS(SSD1681_WAVESHARE_PARTIAL_REFRESH_TIMEOUT_MS))) {
        ESP_LOGE(TAG, "Timed out waiting for partial refresh");
        return false;
    }
    return true;
}
