#include "shtc3_sensor.h"

#include <stddef.h>
#include <stdint.h>

#include "board_i2c.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define SHTC3_POWER_SETTLE_MS 50U

static const char *TAG = "shtc3_sensor";

static i2c_master_dev_handle_t s_sensor_device;

esp_err_t shtc3_sensor_read_powered(shtc3_reading_t *reading)
{
    if (reading == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = gpio_set_level(BOARD_AUDIO_POWER_GPIO, 0);
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(SHTC3_POWER_SETTLE_MS));
        err = shtc3_sensor_read(reading);
    }
    const esp_err_t rail_err = gpio_set_level(BOARD_AUDIO_POWER_GPIO, 1);
    if (rail_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not disable audio rail after SHTC3 read: %s",
                 esp_err_to_name(rail_err));
    }
    return err;
}

static esp_err_t send_command(uint16_t command)
{
    const uint8_t bytes[] = {
        (uint8_t)(command >> 8),
        (uint8_t)(command & 0xffU),
    };
    return i2c_master_transmit(s_sensor_device, bytes, sizeof(bytes), 1000);
}

static uint8_t calculate_crc(const uint8_t *data, size_t length)
{
    uint8_t crc = 0xffU;
    for (size_t index = 0; index < length; ++index) {
        crc ^= data[index];
        for (unsigned int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80U) != 0 ? (uint8_t)((crc << 1) ^ 0x31U)
                                     : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

esp_err_t shtc3_sensor_init(i2c_master_bus_handle_t bus)
{
    if (bus == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_sensor_device != NULL) {
        return ESP_OK;
    }

    const i2c_device_config_t device_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_SHTC3_I2C_ADDRESS,
        .scl_speed_hz = 100000,
    };
    esp_err_t err = i2c_master_probe(bus, BOARD_SHTC3_I2C_ADDRESS, 50);
    if (err != ESP_OK) {
        return err;
    }
    err = i2c_master_bus_add_device(bus, &device_config, &s_sensor_device);
    if (err != ESP_OK) {
        s_sensor_device = NULL;
        return err;
    }

    /* SHTC3 powers up in idle mode; put it to sleep until a reading is needed.
     */
    return send_command(0xb098U);
}

esp_err_t shtc3_sensor_read(shtc3_reading_t *reading)
{
    if (reading == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_sensor_device == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = send_command(0x3517U); /* Wake up */
    if (err != ESP_OK) {
        return err;
    }
    esp_rom_delay_us(240);

    /* Low-power mode, clock stretching disabled, temperature first. */
    err = send_command(0x609cU);
    if (err == ESP_OK) {
        /* Low-power measurement completes within 0.8 ms. */
        esp_rom_delay_us(1000);
        uint8_t data[6];
        err = i2c_master_receive(s_sensor_device, data, sizeof(data), 1000);
        if (err == ESP_OK && (calculate_crc(&data[0], 2) != data[2] ||
                              calculate_crc(&data[3], 2) != data[5])) {
            err = ESP_ERR_INVALID_CRC;
        }
        if (err == ESP_OK) {
            const uint16_t raw_temperature =
                (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
            const uint16_t raw_humidity =
                (uint16_t)(((uint16_t)data[3] << 8) | data[4]);
            reading->temperature_c =
                -45.0f + (175.0f * (float)raw_temperature / 65535.0f);
            reading->relative_humidity_percent =
                100.0f * (float)raw_humidity / 65535.0f;
        }
    }

    /* The sensor's sleep mode reduces its idle current to below 1 uA. */
    const esp_err_t sleep_err = send_command(0xb098U);
    if (err == ESP_OK) {
        err = sleep_err;
    }
    return err;
}
