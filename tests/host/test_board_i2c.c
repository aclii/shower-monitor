#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "active_power.h"
#include "board_i2c.h"
#include "board_pins.h"
#include "driver/gpio.h"

struct i2c_master_bus_t {
    int unused;
};

static struct i2c_master_bus_t bus;
static unsigned creations;
static unsigned probes;
static int locks;
static bool held;
static int latch;
static int pad;
static bool fail_create;
static bool fail_level;
static bool fail_hold;
static bool missing_sensor;

void active_power_acquire(void) { ++locks; }
void active_power_release(void)
{
    assert(locks > 0);
    --locks;
}

static void check_power(void)
{
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    assert(pad == 1 && held);
#endif
}

esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level)
{
    assert(pin == BOARD_I2C_PULLUP_POWER_GPIO && level <= 1);
    if (fail_level) {
        fail_level = false;
        return ESP_FAIL;
    }
    latch = (int)level;
    if (!held) {
        pad = latch;
    }
    return ESP_OK;
}

esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode)
{
    assert(pin == BOARD_I2C_PULLUP_POWER_GPIO && mode == GPIO_MODE_OUTPUT);
    return ESP_OK;
}

esp_err_t gpio_set_pull_mode(gpio_num_t pin, gpio_pull_mode_t mode)
{
    assert(pin == BOARD_I2C_PULLUP_POWER_GPIO && mode == GPIO_FLOATING);
    return ESP_OK;
}

esp_err_t gpio_hold_dis(gpio_num_t pin)
{
    assert(pin == BOARD_I2C_PULLUP_POWER_GPIO);
    held = false;
    pad = latch;
    return ESP_OK;
}

esp_err_t gpio_hold_en(gpio_num_t pin)
{
    assert(pin == BOARD_I2C_PULLUP_POWER_GPIO);
    if (fail_hold) {
        fail_hold = false;
        return ESP_FAIL;
    }
    held = true;
    return ESP_OK;
}

int gpio_get_level(gpio_num_t pin)
{
    assert(pin == BOARD_I2C_SDA_GPIO || pin == BOARD_I2C_SCL_GPIO);
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    assert(held);
    return pad;
#else
    return 1;
#endif
}

esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *config,
                             i2c_master_bus_handle_t *result)
{
    ++creations;
    check_power();
    assert(config->sda_io_num == BOARD_I2C_SDA_GPIO);
    assert(config->scl_io_num == BOARD_I2C_SCL_GPIO);
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    assert(!config->flags.enable_internal_pullup);
#else
    assert(config->flags.enable_internal_pullup);
#endif
    if (fail_create) {
        return ESP_FAIL;
    }
    *result = &bus;
    return ESP_OK;
}

esp_err_t i2c_master_probe(i2c_master_bus_handle_t handle, uint16_t address,
                           int timeout_ms)
{
    assert(handle == &bus && timeout_ms > 0);
    check_power();
    ++probes;
    return missing_sensor && address == BOARD_SHTC3_I2C_ADDRESS ? ESP_FAIL
                                                                : ESP_OK;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    assert(board_i2c_get_bus() == NULL);
    assert(board_i2c_prepare_standby() == ESP_ERR_INVALID_STATE);

#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    /* Deep sleep leaves GPIO44 held low until audio startup. */
    held = true;
    fail_level = true;
    assert(board_i2c_enable_pullups() == ESP_FAIL);
    assert(pad == 0 && held && locks == 0);
#endif
    assert(board_i2c_enable_pullups() == ESP_OK);
    assert(creations == 0 && probes == 0 && locks == 0);
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    check_power();
#else
    assert(!held && pad == 0);
#endif

    if (strcmp(argv[1], "bus-error") == 0) {
        fail_create = true;
        assert(board_i2c_init() == ESP_FAIL);
        assert(board_i2c_get_bus() == NULL && probes == 0 && locks == 0);
        fail_create = false;
    }
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    if (strcmp(argv[1], "pin-error") == 0) {
        fail_level = true;
        assert(board_i2c_init() == ESP_FAIL);
        assert(creations == 0 && board_i2c_get_bus() == NULL && locks == 0);
    }
#endif
    missing_sensor = strcmp(argv[1], "missing-device") == 0;
    assert(board_i2c_init() == ESP_OK);
    assert(board_i2c_get_bus() == &bus && probes == 3 && locks == 0);
    const unsigned initial_creations = creations;

    /* After a water match, active mode cycles the rail with an existing bus. */
    assert(board_i2c_enable_pullups() == ESP_OK);
    check_power();
    assert(creations == initial_creations && probes == 3 && locks == 0);
    assert(board_i2c_init() == ESP_OK);
    check_power();
    assert(creations == initial_creations && probes == 3 && locks == 0);

#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
    if (strcmp(argv[1], "sleep-error") == 0) {
        fail_hold = true;
        assert(board_i2c_prepare_standby() == ESP_FAIL);
        /* Failed sleep preparation must leave the bus usable. */
        assert(pad == 1 && held && locks == 0);
    }
#endif

    for (unsigned i = 0; i < 3; ++i) {
        assert(board_i2c_prepare_standby() == ESP_OK);
        assert(board_i2c_prepare_standby() == ESP_OK);
#ifdef CONFIG_SHOWER_MONITOR_SWITCHED_I2C_PULLUPS
        assert(pad == 0 && held);
#else
        assert(!held && pad == 0);
#endif
        assert(locks == 0);
        assert(board_i2c_init() == ESP_OK);
        check_power();
        /* Wake restores supply without leaking buses or reprobes. */
        assert(creations == initial_creations && probes == 3 && locks == 0);
    }
    puts("I2C pull-up supply lifecycle checks passed");
    return 0;
}
