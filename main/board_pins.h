#pragma once

#include "hal/adc_types.h"
#include "hal/gpio_types.h"

/** Waveshare ESP32-S3 ePaper 1.54 board and attached sensor wiring.
 *  Shared by the main application and ULP; keep free of driver dependencies.
 */

/* Power, buttons, and status. */
#define BOARD_BATTERY_POWER_LATCH_GPIO GPIO_NUM_17
#define BOARD_BUTTON_BOOT_GPIO GPIO_NUM_0
#define BOARD_BUTTON_POWER_GPIO GPIO_NUM_18
#define BOARD_AWAKE_LED_GPIO GPIO_NUM_3 /* Active low. */

/* Analog inputs use the shared ADC1 reader while the main CPU is awake. */
#define BOARD_BATTERY_ADC_CHANNEL ADC_CHANNEL_3      /* ADC1_CH3 / GPIO4. */
#define BOARD_LIGHT_SENSOR_ADC_CHANNEL ADC_CHANNEL_0 /* ADC1_CH0 / GPIO1. */
#define BOARD_LIGHT_SENSOR_POWER_GPIO GPIO_NUM_2

/* Shared I2C control bus. */
#define BOARD_I2C_SDA_GPIO GPIO_NUM_47
#define BOARD_I2C_SCL_GPIO GPIO_NUM_48
#define BOARD_I2C_PULLUP_POWER_GPIO                                            \
    GPIO_NUM_44 /* Optional board modification. */

/* Audio power and I2S signals. */
#define BOARD_AUDIO_POWER_GPIO GPIO_NUM_42
#define BOARD_AUDIO_PA_CONTROL_GPIO GPIO_NUM_46
#define BOARD_AUDIO_MCLK_GPIO GPIO_NUM_14
#define BOARD_AUDIO_BCLK_GPIO GPIO_NUM_15
#define BOARD_AUDIO_WS_GPIO GPIO_NUM_38
#define BOARD_AUDIO_DIN_GPIO GPIO_NUM_16
#define BOARD_AUDIO_DOUT_GPIO GPIO_NUM_45

/* E-paper power, control, and SPI signals. */
#define BOARD_DISPLAY_POWER_GPIO GPIO_NUM_6
#define BOARD_DISPLAY_BUSY_GPIO GPIO_NUM_8
#define BOARD_DISPLAY_SCLK_GPIO GPIO_NUM_12
#define BOARD_DISPLAY_MOSI_GPIO GPIO_NUM_13
#define BOARD_DISPLAY_DC_GPIO GPIO_NUM_10
#define BOARD_DISPLAY_CS_GPIO GPIO_NUM_11
#define BOARD_DISPLAY_RESET_GPIO GPIO_NUM_9
