#include "clock_service.h"

#include <string.h>
#include <sys/time.h>
#include "board_i2c.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "timezone_config.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "freertos/event_groups.h"

#define RTC_SYNC_PENDING_BIT BIT0
static const char *TAG = "clock";
static i2c_master_dev_handle_t s_rtc_i2c_device;
static EventGroupHandle_t s_rtc_sync_events;
static TaskHandle_t s_main_loop_task;

static uint8_t decimal_to_bcd(unsigned int value)
{
    return (uint8_t)(((value / 10U) << 4) | (value % 10U));
}

static bool bcd_to_decimal(uint8_t value, unsigned int *decimal)
{
    const unsigned int tens = (value >> 4) & 0x0fU;
    const unsigned int units = value & 0x0fU;
    if (decimal == NULL || tens > 9U || units > 9U) {
        return false;
    }
    *decimal = tens * 10U + units;
    return true;
}

static esp_err_t rtc_write_register(uint8_t address, uint8_t value)
{
    if (s_rtc_i2c_device == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const uint8_t data[] = {address, value};
    return i2c_master_transmit(s_rtc_i2c_device, data, sizeof(data), 1000);
}

static esp_err_t rtc_read_register(uint8_t address, uint8_t *value)
{
    if (s_rtc_i2c_device == NULL || value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return i2c_master_transmit_receive(s_rtc_i2c_device, &address, 1, value, 1,
                                       1000);
}

static bool rtc_read_datetime(struct tm *datetime, bool *clock_integrity)
{
    if (datetime == NULL || s_rtc_i2c_device == NULL) {
        return false;
    }

    /* The PCF85063 time/calendar registers must be read in one burst. */
    const uint8_t first_time_register = 0x04;
    uint8_t registers[7];
    esp_err_t err =
        i2c_master_transmit_receive(s_rtc_i2c_device, &first_time_register, 1,
                                    registers, sizeof(registers), 1000);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not read RTC registers: %s", esp_err_to_name(err));
        return false;
    }

    if (clock_integrity != NULL) {
        *clock_integrity = (registers[0] & 0x80U) == 0;
    }

    unsigned int seconds;
    unsigned int minutes;
    unsigned int hours;
    unsigned int day;
    unsigned int month;
    unsigned int year;
    if (!bcd_to_decimal(registers[0] & 0x7fU, &seconds) ||
        !bcd_to_decimal(registers[1] & 0x7fU, &minutes) ||
        !bcd_to_decimal(registers[2] & 0x3fU, &hours) ||
        !bcd_to_decimal(registers[3] & 0x3fU, &day) ||
        !bcd_to_decimal(registers[5] & 0x1fU, &month) ||
        !bcd_to_decimal(registers[6], &year) || seconds > 59U ||
        minutes > 59U || hours > 23U || day == 0U || day > 31U || month == 0U ||
        month > 12U || year > 99U || (registers[4] & 0x07U) > 6U) {
        ESP_LOGW(TAG, "RTC contains invalid BCD/date fields");
        return false;
    }

    const unsigned int full_year = 2000U + year;
    const bool leap_year = (full_year % 4U) == 0U;
    static const uint8_t days_in_month[] = {31U, 28U, 31U, 30U, 31U, 30U,
                                            31U, 31U, 30U, 31U, 30U, 31U};
    const unsigned int max_day =
        days_in_month[month - 1U] + ((month == 2U && leap_year) ? 1U : 0U);
    if (day > max_day) {
        ESP_LOGW(TAG, "RTC calendar date is out of range");
        return false;
    }

    memset(datetime, 0, sizeof(*datetime));
    datetime->tm_sec = (int)seconds;
    datetime->tm_min = (int)minutes;
    datetime->tm_hour = (int)hours;
    datetime->tm_mday = (int)day;
    datetime->tm_mon = (int)month - 1;
    datetime->tm_year = (int)year + 100;
    datetime->tm_wday = (int)(registers[4] & 0x07U);
    datetime->tm_isdst = 0;

    ESP_LOGI(TAG, "RTC raw BCD: %02x %02x %02x %02x %02x %02x %02x",
             registers[0], registers[1], registers[2], registers[3],
             registers[4], registers[5], registers[6]);
    ESP_LOGI(TAG, "RTC: %04u-%02u-%02u %02u:%02u:%02u UTC (weekday %u)",
             full_year, month, day, hours, minutes, seconds,
             registers[4] & 0x07U);
    return true;
}

static bool rtc_write_utc_time(const struct tm *utc_time)
{
    if (utc_time == NULL || s_rtc_i2c_device == NULL ||
        utc_time->tm_year < 100 || utc_time->tm_year > 199 ||
        utc_time->tm_mon < 0 || utc_time->tm_mon > 11 ||
        utc_time->tm_mday < 1 || utc_time->tm_mday > 31 ||
        utc_time->tm_hour < 0 || utc_time->tm_hour > 23 ||
        utc_time->tm_min < 0 || utc_time->tm_min > 59 || utc_time->tm_sec < 0 ||
        utc_time->tm_sec > 59 || utc_time->tm_wday < 0 ||
        utc_time->tm_wday > 6) {
        return false;
    }

    uint8_t control_1;
    esp_err_t err = rtc_read_register(0x00, &control_1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not read RTC Control_1: %s", esp_err_to_name(err));
        return false;
    }

    /* Stop the divider while setting the calendar and select 24-hour mode. */
    const uint8_t stopped_control = (uint8_t)((control_1 | 0x20U) & ~0x02U);
    err = rtc_write_register(0x00, stopped_control);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not stop RTC for time update: %s",
                 esp_err_to_name(err));
        return false;
    }

    /* Write seconds through years as one transaction; seconds bit 7 clears OS.
     */
    const uint8_t time_registers[] = {
        0x04,
        decimal_to_bcd((unsigned int)utc_time->tm_sec),
        decimal_to_bcd((unsigned int)utc_time->tm_min),
        decimal_to_bcd((unsigned int)utc_time->tm_hour),
        decimal_to_bcd((unsigned int)utc_time->tm_mday),
        (uint8_t)utc_time->tm_wday,
        decimal_to_bcd((unsigned int)utc_time->tm_mon + 1U),
        decimal_to_bcd((unsigned int)(utc_time->tm_year - 100)),
    };
    err = i2c_master_transmit(s_rtc_i2c_device, time_registers,
                              sizeof(time_registers), 1000);

    const esp_err_t start_err =
        rtc_write_register(0x00, (uint8_t)(stopped_control & ~0x20U));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not write RTC calendar: %s", esp_err_to_name(err));
        return false;
    }
    if (start_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not restart RTC clock: %s",
                 esp_err_to_name(start_err));
        return false;
    }

    struct tm verify_time;
    bool clock_integrity = false;
    if (!rtc_read_datetime(&verify_time, &clock_integrity) ||
        !clock_integrity) {
        ESP_LOGE(
            TAG,
            "RTC did not accept synchronized time or OS flag did not clear");
        return false;
    }
    ESP_LOGI(TAG, "RTC set from SNTP: %04d-%02d-%02d %02d:%02d:%02d UTC",
             verify_time.tm_year + 1900, verify_time.tm_mon + 1,
             verify_time.tm_mday, verify_time.tm_hour, verify_time.tm_min,
             verify_time.tm_sec);
    return true;
}

esp_err_t clock_service_init(i2c_master_bus_handle_t bus)
{
    if (bus == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_rtc_i2c_device != NULL) {
        return ESP_OK;
    }
    const i2c_device_config_t rtc_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_PCF85063_I2C_ADDRESS,
        .scl_speed_hz = 100000,
    };
    const esp_err_t err =
        i2c_master_bus_add_device(bus, &rtc_config, &s_rtc_i2c_device);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not add RTC I2C device: %s", esp_err_to_name(err));
        s_rtc_i2c_device = NULL;
        return err;
    }
    return ESP_OK;
}

bool clock_service_format(char *output, size_t output_size)
{
    if (output == NULL || output_size == 0) {
        return false;
    }
    strlcpy(output, "UNAVAILABLE", output_size);

    struct tm rtc_time;
    bool clock_integrity = false;
    if (!rtc_read_datetime(&rtc_time, &clock_integrity)) {
        return false;
    }
    if (!clock_integrity) {
        ESP_LOGW(TAG,
                 "RTC oscillator-stop flag is set; awaiting network time sync");
        strlcpy(output, "RTC INVALID", output_size);
        return false;
    }

    const time_t timestamp = timegm(&rtc_time);
    if (timestamp < 0 ||
        !timezone_config_format_datetime(timestamp, output, output_size)) {
        strlcpy(output, "TIME UNAVAILABLE", output_size);
        return false;
    }
    return true;
}

void clock_service_seed_system_time(void)
{
    struct tm rtc_time;
    bool clock_integrity = false;
    if (!rtc_read_datetime(&rtc_time, &clock_integrity)) {
        ESP_LOGW(TAG, "RTC unavailable; waiting for SNTP to set the clock");
        return;
    }
    if (!clock_integrity) {
        ESP_LOGW(TAG, "RTC time is untrusted until SNTP synchronization");
        return;
    }

    /* The hardware RTC always stores UTC; do not interpret these fields as
     * local time after a timezone with a UTC offset has been selected. */
    const time_t timestamp = timegm(&rtc_time);
    if (timestamp < 0) {
        ESP_LOGW(TAG, "Could not convert RTC time to system time");
        return;
    }
    const struct timeval rtc_system_time = {.tv_sec = timestamp, .tv_usec = 0};
    if (settimeofday(&rtc_system_time, NULL) == 0) {
        ESP_LOGI(TAG, "System clock seeded from RTC");
    } else {
        ESP_LOGW(TAG, "Could not seed system clock from RTC");
    }
}

static void rtc_sntp_sync_callback(struct timeval *time_value)
{
    (void)time_value;
    if (s_rtc_sync_events != NULL) {
        xEventGroupSetBits(s_rtc_sync_events, RTC_SYNC_PENDING_BIT);
    }
    if (s_main_loop_task != NULL) {
        xTaskNotifyGive(s_main_loop_task);
    }
}

void clock_service_start_sync(TaskHandle_t notify_task)
{
    if (s_rtc_sync_events != NULL) {
        return;
    }
    s_main_loop_task = notify_task;
    s_rtc_sync_events = xEventGroupCreate();
    if (s_rtc_sync_events == NULL) {
        ESP_LOGE(TAG, "Could not create RTC time-sync event group");
        return;
    }

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    config.wait_for_sync = false;
    config.sync_cb = rtc_sntp_sync_callback;
    const esp_err_t err = esp_netif_sntp_init(&config);
    if (err == ESP_OK) {
        ESP_LOGI(
            TAG,
            "SNTP started; RTC will be set when network time is available");
    } else {
        ESP_LOGE(TAG, "Could not initialize SNTP: %s", esp_err_to_name(err));
        vEventGroupDelete(s_rtc_sync_events);
        s_rtc_sync_events = NULL;
    }
}

void clock_service_poll(void)
{
    if (s_rtc_sync_events == NULL ||
        (xEventGroupWaitBits(s_rtc_sync_events, RTC_SYNC_PENDING_BIT, pdTRUE,
                             pdFALSE, 0) &
         RTC_SYNC_PENDING_BIT) == 0) {
        return;
    }

    struct timeval current_time;
    gettimeofday(&current_time, NULL);
    const time_t timestamp = current_time.tv_sec;
    struct tm utc_time;
    if (gmtime_r(&timestamp, &utc_time) == NULL) {
        ESP_LOGE(TAG, "Could not convert synchronized system time to UTC");
        return;
    }

    const int previous_rail_level = gpio_get_level(BOARD_AUDIO_POWER_GPIO);
    if (previous_rail_level != 0) {
        if (gpio_set_level(BOARD_AUDIO_POWER_GPIO, 0) != ESP_OK) {
            ESP_LOGE(TAG, "Could not enable rail for RTC update");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    const bool rtc_set = rtc_write_utc_time(&utc_time);
    if (previous_rail_level != 0) {
        (void)gpio_set_level(BOARD_AUDIO_POWER_GPIO, 1);
    }
    if (!rtc_set) {
        ESP_LOGW(TAG, "RTC update failed; system clock remains synchronized");
    }
}
