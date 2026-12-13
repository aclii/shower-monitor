#include "active_power.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_pm.h"

static const char *TAG = "active_power";
static esp_pm_lock_handle_t s_no_light_sleep_lock;
static esp_pm_lock_handle_t s_max_cpu_frequency_lock;

void active_power_init(void)
{
    const esp_pm_config_t power_config = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = CONFIG_XTAL_FREQ,
        .light_sleep_enable = true,
    };
    ESP_ERROR_CHECK(esp_pm_configure(&power_config));
    ESP_ERROR_CHECK(esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "active_work",
                                       &s_no_light_sleep_lock));
    ESP_ERROR_CHECK(esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "active_work",
                                       &s_max_cpu_frequency_lock));
    ESP_LOGI(TAG, "Automatic light sleep enabled while the scheduler is idle");
}

void active_power_acquire(void)
{
    ESP_ERROR_CHECK(esp_pm_lock_acquire(s_no_light_sleep_lock));
    ESP_ERROR_CHECK(esp_pm_lock_acquire(s_max_cpu_frequency_lock));
}

void active_power_release(void)
{
    ESP_ERROR_CHECK(esp_pm_lock_release(s_max_cpu_frequency_lock));
    ESP_ERROR_CHECK(esp_pm_lock_release(s_no_light_sleep_lock));
}
