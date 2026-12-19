#include "board_i2c.h"

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#include "active_power.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "sdkconfig.h"

#define BOARD_I2C_PROBE_TIMEOUT_MS 50

static const char *TAG = "board_i2c";
static i2c_master_bus_handle_t s_bus;

#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
static esp_err_t set_pullup_power(bool enabled)
{
    /* Configure the new state before releasing the previous pad hold.
     * GPIO44 uses VDD3P3_CPU, so its held low survives VDD_SPI shutdown. */
    esp_err_t err = gpio_set_level(BOARD_I2C_PULLUP_POWER_GPIO, enabled);
    if (err == ESP_OK) {
        err = gpio_set_pull_mode(BOARD_I2C_PULLUP_POWER_GPIO, GPIO_FLOATING);
    }
    if (err == ESP_OK) {
        err = gpio_set_direction(BOARD_I2C_PULLUP_POWER_GPIO, GPIO_MODE_OUTPUT);
    }
    if (err == ESP_OK) {
        err = gpio_hold_dis(BOARD_I2C_PULLUP_POWER_GPIO);
    }
    if (err == ESP_OK) {
        err = gpio_hold_en(BOARD_I2C_PULLUP_POWER_GPIO);
    }
    return err;
}
#endif

static void scan_expected_devices(void)
{
    static const uint8_t expected_addresses[] = {
        BOARD_ES8311_I2C_ADDRESS,
        BOARD_PCF85063_I2C_ADDRESS,
        BOARD_SHTC3_I2C_ADDRESS,
    };
    unsigned int found_devices = 0;
    for (size_t i = 0;
         i < sizeof(expected_addresses) / sizeof(expected_addresses[0]); ++i) {
        const uint8_t address = expected_addresses[i];
        const esp_err_t err =
            i2c_master_probe(s_bus, address, BOARD_I2C_PROBE_TIMEOUT_MS);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "I2C device found at 0x%02x", (unsigned int)address);
            ++found_devices;
        } else {
            ESP_LOGW(TAG, "Expected I2C device did not respond at 0x%02x: %s",
                     (unsigned int)address, esp_err_to_name(err));
        }
    }
    ESP_LOGI(TAG, "I2C scan complete: %u device(s) found", found_devices);
}

esp_err_t board_i2c_enable_pullups(void)
{
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    active_power_acquire();
    const esp_err_t err = set_pullup_power(true);
    active_power_release();
    return err;
#else
    return ESP_OK;
#endif
}

esp_err_t board_i2c_init(void)
{
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    const esp_err_t power_err = board_i2c_enable_pullups();
    if (power_err != ESP_OK) {
        return power_err;
    }
    ESP_LOGI(TAG, "I2C pull-up supply enabled on GPIO%d",
             (int)BOARD_I2C_PULLUP_POWER_GPIO);
#endif
    if (s_bus != NULL) {
        return ESP_OK;
    }

    const i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = BOARD_I2C_SDA_GPIO,
        .scl_io_num = BOARD_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
        .flags.enable_internal_pullup = false,
#else
        .flags.enable_internal_pullup = true,
#endif
    };
    i2c_master_bus_handle_t bus = NULL;
    const esp_err_t err = i2c_new_master_bus(&bus_config, &bus);
    if (err != ESP_OK) {
        return err;
    }
    s_bus = bus;

    ESP_LOGI(TAG, "I2C idle line levels: SDA=%d SCL=%d",
             gpio_get_level(BOARD_I2C_SDA_GPIO),
             gpio_get_level(BOARD_I2C_SCL_GPIO));
    scan_expected_devices();
    return ESP_OK;
}

esp_err_t board_i2c_prepare_standby(void)
{
    if (s_bus == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    active_power_acquire();
    const esp_err_t err = set_pullup_power(false);
    if (err != ESP_OK) {
        const esp_err_t restore_err = set_pullup_power(true);
        if (restore_err != ESP_OK) {
            ESP_LOGW(TAG, "Could not restore I2C pull-up supply: %s",
                     esp_err_to_name(restore_err));
        }
    }
    active_power_release();
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(
        TAG, "I2C pull-up supply GPIO%d held low for standby; SDA=%d SCL=%d",
        (int)BOARD_I2C_PULLUP_POWER_GPIO, gpio_get_level(BOARD_I2C_SDA_GPIO),
        gpio_get_level(BOARD_I2C_SCL_GPIO));
#endif
    return ESP_OK;
}

i2c_master_bus_handle_t board_i2c_get_bus(void) { return s_bus; }
