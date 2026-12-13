#include "display_service.h"

#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_ssd1681.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wifi_setup.h"

#define DISPLAY_WIDTH 200
#define DISPLAY_HEIGHT 200
#define DISPLAY_BYTES ((DISPLAY_WIDTH * DISPLAY_HEIGHT) / 8)
#define COUNTDOWN_SECONDS 5U
#define DISPLAY_COUNTDOWN_INTERVAL_MS 1000U
#define DISPLAY_REBOOT_DELAY_MS 100U

static const char *TAG = "display";
static esp_lcd_panel_io_handle_t s_display_panel_io;
static esp_lcd_panel_handle_t s_display_panel;

void display_service_reboot(void)
{
    ESP_LOGI(TAG, "PWR held for 5 seconds; starting reboot countdown");
    if (!ui_display_show_reboot_countdown(COUNTDOWN_SECONDS)) {
        ESP_LOGW(TAG, "Countdown display unavailable; rebooting now");
    } else {
        for (unsigned int seconds_remaining = COUNTDOWN_SECONDS;
             seconds_remaining > 0U; --seconds_remaining) {
            ESP_LOGI(TAG, "Rebooting in %u seconds", seconds_remaining);
            vTaskDelay(pdMS_TO_TICKS(DISPLAY_COUNTDOWN_INTERVAL_MS));
            if (seconds_remaining == 1U) {
                break;
            }
            if (!ui_display_update_reboot_countdown(seconds_remaining - 1U)) {
                ESP_LOGW(TAG, "Countdown display unavailable; rebooting now");
                break;
            }
        }
    }

    ui_display_power_down();

    ESP_LOGI(TAG, "Rebooting now");
    vTaskDelay(pdMS_TO_TICKS(DISPLAY_REBOOT_DELAY_MS));
    esp_restart();
}

static void initialize_display_hardware(void)
{
    gpio_config_t display_power_config = {
        .pin_bit_mask = 1ULL << BOARD_DISPLAY_POWER_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&display_power_config));

    /* GPIO6 is active-low for the e-paper power rail on the V2 board. */
    ESP_ERROR_CHECK(gpio_set_level(BOARD_DISPLAY_POWER_GPIO, 1));

    ESP_LOGI(TAG, "Initializing SPI bus for 200x200 e-paper");
    spi_bus_config_t bus_config = {
        .sclk_io_num = BOARD_DISPLAY_SCLK_GPIO,
        .mosi_io_num = BOARD_DISPLAY_MOSI_GPIO,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = DISPLAY_BYTES,
    };
    ESP_ERROR_CHECK(
        spi_bus_initialize(SPI2_HOST, &bus_config, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = BOARD_DISPLAY_DC_GPIO,
        .cs_gpio_num = BOARD_DISPLAY_CS_GPIO,
        /* Follow the Waveshare SSD1681 example's conservative SPI clock. */
        .pclk_hz = 1 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 4,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(
        (esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_config, &s_display_panel_io));

    esp_lcd_ssd1681_config_t ssd1681_config = {
        .busy_gpio_num = BOARD_DISPLAY_BUSY_GPIO,
        .non_copy_mode = false,
    };
    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = BOARD_DISPLAY_RESET_GPIO,
        .bits_per_pixel = 1,
        .flags.reset_active_high = false,
        .vendor_config = &ssd1681_config,
    };

    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1681(s_display_panel_io, &panel_config,
                                              &s_display_panel));
}

bool display_service_init(bool setup_mode, const char *ssid,
                          const char *password,
                          const ui_display_dashboard_t *dashboard)
{
    if (ssid == NULL || password == NULL || dashboard == NULL) {
        return false;
    }
    initialize_display_hardware();
    if (!ui_display_init(s_display_panel, s_display_panel_io,
                         BOARD_DISPLAY_POWER_GPIO, BOARD_DISPLAY_BUSY_GPIO)) {
        return false;
    }

    bool rendered;
    if (setup_mode) {
        rendered = ui_display_show_recovery(ssid, password, WIFI_SETUP_AP_IPV4);
    } else {
        rendered = ui_display_show_dashboard(dashboard);
    }
    if (!rendered) {
        ESP_LOGW(TAG,
                 "Initial %s screen refresh failed; LVGL remains available",
                 setup_mode ? "recovery" : "dashboard");
    }
    return true;
}
